// AngelOneBroker — Angel One's SmartAPI, https://smartapi.angelone.in/docs
//
// BrokerCredentials: access_token = JWT, user_id = client code, additional_data = JSON
// {feed_token, client_code, totp_secret, token_expires_at}.

#include "trading/brokers/angelone/AngelOneBroker.h"

#include "core/crypto/Totp.h"
#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QNetworkInterface>
#include <QThread>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kAngelTag = "AngelOneBroker";
const QString kAngelId = QStringLiteral("angelone");
const QString kAngelName = QStringLiteral("Angel One");
const QString kAngelOrders = QStringLiteral("/rest/secure/angelbroking/order/v1/");
const QString kAngelGtt = QStringLiteral("/rest/secure/angelbroking/gtt/v1/");
constexpr unsigned long kAngelPauseMs = 1000;

// Its numbers come as text in one answer and as numbers in the next.
double angel_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

QString angel_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

QString angel_error_code(const QJsonObject& answer) {
    const QString code = answer.value("errorcode").toString();
    return code.isEmpty() ? answer.value("errorCode").toString() : code;
}

// "status" in most answers, "success" in some; true or "true".
bool angel_ok(const BrokerHttpResponse& resp) {
    return resp.success &&
           (resp.json.value("status").toVariant().toBool() || resp.json.value("success").toVariant().toBool());
}

// Its gateway turns calls above the per-second limits away with HTTP 403 and plain text.
bool angel_too_many_calls(const BrokerHttpResponse& resp) {
    return resp.status_code == 429 ||
           (resp.status_code == 403 && resp.raw_body.contains(QLatin1String("exceeding"), Qt::CaseInsensitive));
}

QString angel_reason(const BrokerHttpResponse& resp) {
    if (angel_too_many_calls(resp))
        return kAngelName + ": too many requests at once. Try again in a few seconds.";
    const QString code = angel_error_code(resp.json);
    QString text = resp.json.value("message").toString().trimmed();
    if (text.isEmpty())
        text = resp.error.isEmpty() ? kAngelName + " gave no readable answer: outcome unknown." : resp.error;
    return code.isEmpty() ? text : text + " (" + code + ')';
}

// The same for a call under a session. HTTP 403 alone does not say that one is over: too many
// calls and orders from an unregistered address (AG7002) end that way too.
QString angel_error(const BrokerHttpResponse& resp) {
    static const QSet<QString> kSessionOver{"AG8001", "AG8002", "AG8003", "AB1010", "AB1011"};
    const QString code = angel_error_code(resp.json);
    const bool over = kSessionOver.contains(code) || (code.isEmpty() && resp.status_code == 401) ||
                      resp.json.value("error_type").toString() == QLatin1String("TokenException");
    return over ? QStringLiteral("[TOKEN_EXPIRED] ") + angel_reason(resp) : http_failure(resp, angel_reason(resp));
}

// SmartAPI wants to know the machine behind every call.
QMap<QString, QString> angel_headers(const QString& api_key) {
    static const QMap<QString, QString> kMachine = [] {
        QString address = QStringLiteral("192.168.1.1"); // it refuses a loopback address
        QString mac = QStringLiteral("00:1A:2B:3C:4D:5E");
        for (const QNetworkInterface& card : QNetworkInterface::allInterfaces()) {
            const auto flags = card.flags();
            if (!flags.testFlag(QNetworkInterface::IsUp) || flags.testFlag(QNetworkInterface::IsLoopBack))
                continue;
            const auto entries = card.addressEntries();
            const auto ipv4 = std::find_if(entries.cbegin(), entries.cend(), [](const QNetworkAddressEntry& entry) {
                return entry.ip().protocol() == QAbstractSocket::IPv4Protocol;
            });
            if (ipv4 == entries.cend() || card.hardwareAddress().isEmpty())
                continue;
            address = ipv4->ip().toString();
            mac = card.hardwareAddress();
            break;
        }
        return QMap<QString, QString>{
            {"X-UserType", "USER"},         {"X-SourceID", "WEB"}, {"X-ClientLocalIP", address},
            {"X-ClientPublicIP", address},  {"X-MACAddress", mac}, {"Content-Type", "application/json"},
            {"Accept", "application/json"},
        };
    }();
    QMap<QString, QString> headers = kMachine;
    headers.insert("X-PrivateKey", api_key);
    return headers;
}

// The code of this half minute, or `secret` itself when it already is one.
QString angel_one_time_code(const QString& secret) {
    if (secret.length() == 6 && secret.toUInt() > 0)
        return secret;
    return crypto::generate_totp(secret, QDateTime::currentSecsSinceEpoch(), crypto::Base32Mode::SkipInvalid).code;
}

// A session lasts until midnight in India, or as long as its token says if that is less.
qint64 angel_session_end(const QString& jwt) {
    const QByteArray claims = QByteArray::fromBase64(jwt.section('.', 1, 1).toLatin1(), QByteArray::Base64UrlEncoding);
    const qint64 token_end = QJsonDocument::fromJson(claims).object().value("exp").toInteger();
    const qint64 midnight = next_ist_flush_epoch(0, 0);
    return token_end > 0 ? std::min(token_end, midnight) : midnight;
}

bool angel_is_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

bool angel_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

QString angel_order_type(OrderType type) {
    switch (type) {
        case OrderType::Market:
            return QStringLiteral("MARKET");
        case OrderType::Limit:
            return QStringLiteral("LIMIT");
        case OrderType::StopLoss:
            return QStringLiteral("STOPLOSS_MARKET");
        case OrderType::StopLossLimit:
            return QStringLiteral("STOPLOSS_LIMIT");
    }
    return {};
}

// Empty for what it has no product for (bracket orders are blocked for API keys).
QString angel_product(ProductType product) {
    switch (product) {
        case ProductType::Intraday:
            return QStringLiteral("INTRADAY");
        case ProductType::Delivery:
            return QStringLiteral("DELIVERY");
        case ProductType::Margin:
            return QStringLiteral("CARRYFORWARD");
        case ProductType::MTF:
            return QStringLiteral("MARGIN");
        case ProductType::CoverOrder:
        case ProductType::BracketOrder:
            break;
    }
    return {};
}

QString angel_order_state(const QString& word, double filled) {
    static const QHash<QString, QString> kOwnWords{
        {"open pending", "pending"},
        {"validation pending", "pending"},
        {"put order req received", "pending"},
        {"after market order req received", "pending"},
        {"modify after market order req received", "pending"},
        {"cancelled after market order", "cancelled"},
    };
    const QString state = kOwnWords.value(word.toLower(), order_state(word));
    return state == QLatin1String("open") && filled > 0 ? QStringLiteral("partial") : state;
}

ListingName angel_app_name(const QJsonObject& row) {
    return app_name(angel_text(row, "tradingsymbol"), angel_text(row, "exchange"), kAngelId,
                    angel_text(row, "symboltoken").toLongLong());
}

} // namespace

ProductType AngelOneBroker::product_from_wire(const QString& wire_product) const {
    if (wire_product.trimmed().compare(QLatin1String("MARGIN"), Qt::CaseInsensitive) == 0)
        return ProductType::MTF;
    return product_from_broker_str(wire_product);
}

QMap<QString, QString> AngelOneBroker::auth_headers(const BrokerCredentials& creds) const {
    QMap<QString, QString> headers = angel_headers(creds.api_key);
    headers.insert("Authorization", "Bearer " + creds.access_token);
    return headers;
}

ApiResponse<QJsonValue> AngelOneBroker::ask(const BrokerCredentials& creds, const QString& path,
                                            const QJsonObject& body) const {
    const auto send = [&] {
        auto& http = BrokerHttp::instance();
        const QString url = QLatin1String(base_url()) + path;
        return body.isEmpty() ? http.get(url, auth_headers(creds)) : http.post_json(url, body, auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    if (angel_too_many_calls(resp)) { // turned away at the door, so asking again does nothing twice
        QThread::msleep(kAngelPauseMs);
        resp = send();
    }
    if (!angel_ok(resp))
        return {false, std::nullopt, angel_error(resp)};
    return {true, resp.json.value("data")};
}

ApiResponse<QJsonArray> AngelOneBroker::book(const BrokerCredentials& creds, const QString& path,
                                             const char* none) const {
    const auto answer = ask(creds, path);
    if (answer.success || answer.error.endsWith(QLatin1Char('(') + QLatin1String(none) + QLatin1Char(')')))
        return {true, answer.data.value_or(QJsonValue()).toArray()};
    return {false, std::nullopt, answer.error};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse AngelOneBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                     const QString& auth_code) {
    const QJsonObject login = QJsonDocument::fromJson(auth_code.toUtf8()).object(); // packed by the dialog
    const QString client_code = login.value("client_code").toString().trimmed();
    const QString totp_secret = login.value("totp_secret").toString().trimmed();
    if (client_code.isEmpty())
        return {.success = false, .error = "Enter the client code you sign in to Angel One with."};
    const QString one_time_code = angel_one_time_code(totp_secret);
    if (one_time_code.isEmpty())
        return {.success = false, .error = "The TOTP secret is not one: copy the key shown with the QR code."};

    const auto resp = BrokerHttp::instance().post_json(
        QLatin1String(base_url()) + QStringLiteral("/rest/auth/angelbroking/user/v1/loginByPassword"),
        {{"clientcode", client_code}, {"password", api_secret}, {"totp", one_time_code}}, angel_headers(api_key));
    const QJsonObject session = resp.json.value("data").toObject();
    const QString jwt = session.value("jwtToken").toString();
    if (!angel_ok(resp) || jwt.isEmpty()) {
        const QString reason = angel_reason(resp);
        LOG_ERROR(kAngelTag, logf("Broker sign-in failed", {{"broker", kAngelId}, {"error", reason}}));
        return {.success = false, .error = reason};
    }
    const QJsonObject extra{
        {"feed_token", session.value("feedToken").toString()},
        {"client_code", client_code},
        {"totp_secret", totp_secret},
        {"token_expires_at", angel_session_end(jwt)},
    };
    LOG_INFO(kAngelTag, logf("Broker sign-in succeeded", {{"broker", kAngelId}, {"account", log_mask(client_code)}}));
    return {.success = true,
            .access_token = jwt,
            .refresh_token = session.value("refreshToken").toString(),
            .user_id = client_code,
            .additional_data = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact))};
}

TokenExchangeResponse AngelOneBroker::refresh_session(const BrokerCredentials& creds) {
    const auto extra = QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    const QJsonObject login{{"client_code", extra.value("client_code")}, {"totp_secret", extra.value("totp_secret")}};
    return exchange_token(creds.api_key, creds.api_secret,
                          QString::fromUtf8(QJsonDocument(login).toJson(QJsonDocument::Compact)));
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse AngelOneBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kAngelId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kAngelId, kAngelName)};
    if (listing->instrument_type == InstrumentType::INDEX)
        return {false, {}, listing->symbol + " is an index. Trade its futures or options."};
    const QString product = angel_product(order.product_type);
    if (product.isEmpty())
        return {false, {}, "Angel One takes no bracket or cover orders from an API. Place a regular order instead."};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Angel One takes DAY and IOC orders, not " + validity + '.'};
    const bool commodity = listing->exchange == QLatin1String("MCX") || listing->exchange == QLatin1String("NCO");
    if (commodity && validity == QLatin1String("IOC"))
        return {false, {}, "Angel One takes no IOC orders for commodities."};
    // It decides by the clock whether an order is an after-market one.
    if (order.amo && broker_prices_move(listing->exchange, QDateTime::currentDateTimeUtc()))
        return {false, {}, "The market is open: Angel One would send an after-market order to the exchange at once."};

    const QString tag = client_order_ref_for(order, 19); // it takes fewer than 20 characters
    const QJsonObject body{
        {"variety", angel_is_stop(order.order_type) ? "STOPLOSS" : "NORMAL"},
        {"tradingsymbol", listing->brsymbol},
        {"symboltoken", QString::number(listing->instrument_token)},
        {"transactiontype", order.side == OrderSide::Buy ? "BUY" : "SELL"},
        {"exchange", listing->brexchange},
        {"ordertype", angel_order_type(order.order_type)},
        {"producttype", product},
        {"duration", validity},
        {"price", angel_has_limit(order.order_type) ? tick_price_text(order.price, listing->tick_size) : "0"},
        {"triggerprice", angel_is_stop(order.order_type) ? tick_price_text(order.stop_price, listing->tick_size) : "0"},
        {"squareoff", "0"}, // these two are for bracket orders
        {"stoploss", "0"},
        {"quantity", QString::number(qRound64(order.quantity))},
        {"ordertag", tag},
    };
    const auto answer = ask(creds, kAngelOrders + "placeOrder", body);
    QString order_id = angel_text(answer.data.value_or(QJsonValue()).toObject(), "orderid");
    // No answer in time says nothing about the order, and Angel One does not refuse a second one
    // with the same tag: look whether the first is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const QJsonArray orders = book(creds, kAngelOrders + "getOrderBook", "AB1013").data.value_or(QJsonArray());
        for (const QJsonValue& row : orders) {
            if (angel_text(row.toObject(), "ordertag") == tag)
                order_id = angel_text(row.toObject(), "orderid");
        }
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Angel One gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    return {true, order_id};
}

OrderPlaceResponse AngelOneBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kAngelId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kAngelId, kAngelName));
    // Whether the quantity then means the whole order or its open part, Angel One does not say.
    if (change.now.filled_qty > 0)
        return refuse("This order is partly filled. Cancel what is left of it and place a new one.");

    const QJsonObject body{
        {"variety", variety_of(creds, change.now.order_id)},
        {"orderid", change.now.order_id},
        {"ordertype", angel_order_type(change.type)},
        {"producttype", change.now.product_type},
        {"duration", "DAY"}, // an IOC order does not rest
        {"price", angel_has_limit(change.type) ? tick_price_text(change.price, listing->tick_size) : "0"},
        {"quantity", QString::number(qRound64(change.quantity))},
        {"tradingsymbol", listing->brsymbol},
        {"symboltoken", QString::number(listing->instrument_token)},
        {"exchange", listing->brexchange},
        {"triggerprice", angel_is_stop(change.type) ? tick_price_text(change.stop_price, listing->tick_size) : "0"},
    };
    const auto answer = ask(creds, kAngelOrders + "modifyOrder", body);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    QString order_id = angel_text(answer.data->toObject(), "orderid");
    if (order_id.isEmpty())
        order_id = change.now.order_id;

    // Its users report changes of stop orders that were answered with "SUCCESS" and not made, and
    // its documentation does not say whether a stop order can become a plain one: look.
    const auto type_now = order_type_from_str(change.now.order_type);
    if (type_now && angel_is_stop(*type_now) != angel_is_stop(change.type)) {
        QThread::msleep(kAngelPauseMs);
        const QJsonArray orders = book(creds, kAngelOrders + "getOrderBook", "AB1013").data.value_or(QJsonArray());
        for (const QJsonValue& row : orders) {
            const auto type = order_type_from_str(angel_text(row.toObject(), "ordertype"));
            if (angel_text(row.toObject(), "orderid") == order_id && type &&
                angel_is_stop(*type) != angel_is_stop(change.type))
                return refuse("Angel One left this order as it was. Cancel it and place a new one instead.");
        }
    }
    return {true, order_id};
}

ApiResponse<QJsonObject> AngelOneBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer =
        ask(creds, kAngelOrders + "cancelOrder", {{"variety", variety_of(creds, order_id)}, {"orderid", order_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

void AngelOneBroker::remember_varieties(const QJsonArray& orders) {
    QMutexLocker lock(&varieties_mutex_);
    if (varieties_.size() > 5000) // of days gone by
        varieties_.clear();
    for (const QJsonValue& row : orders)
        varieties_.insert(angel_text(row.toObject(), "orderid"), angel_text(row.toObject(), "variety"));
}

QString AngelOneBroker::variety_of(const BrokerCredentials& creds, const QString& order_id) {
    const auto known = [this, &order_id] {
        QMutexLocker lock(&varieties_mutex_);
        return varieties_.value(order_id);
    };
    if (known().isEmpty())
        remember_varieties(book(creds, kAngelOrders + "getOrderBook", "AB1013").data.value_or(QJsonArray()));
    const QString variety = known();
    return variety.isEmpty() ? QStringLiteral("NORMAL") : variety;
}

ApiResponse<QVector<BrokerOrderInfo>> AngelOneBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = book(creds, kAngelOrders + "getOrderBook", "AB1013");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    remember_varieties(*rows.data);
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *rows.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = angel_app_name(o);
        const QString type = angel_text(o, "ordertype");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = angel_text(o, "orderid");
        info.exchange_order_id = angel_text(o, "exchangeorderid");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = angel_text(o, "transactiontype").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = angel_text(o, "producttype");
        info.quantity = angel_num(o, "quantity");
        info.price = angel_num(o, "price");
        info.trigger_price = info.stop_price = angel_num(o, "triggerprice");
        info.filled_qty = angel_num(o, "filledshares");
        info.avg_price = angel_num(o, "averageprice");
        info.status = angel_order_state(angel_text(o, "status"), info.filled_qty);
        info.timestamp = ist_iso_time(angel_text(o, "updatetime"), QStringLiteral("dd-MMM-yyyy HH:mm:ss"));
        info.message = angel_text(o, "text");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> AngelOneBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = book(creds, kAngelOrders + "getTradeBook", "AB1014");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    // Today's trades, with nothing but the time of day.
    const QString today =
        QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date().toString(QStringLiteral("yyyy-MM-dd "));
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *rows.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(angel_text(o, "transactiontype"));
        if (!side)
            continue;
        const ListingName name = angel_app_name(o);
        BrokerFill fill;
        fill.fill_id = angel_text(o, "fillid");
        fill.order_id = angel_text(o, "orderid");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = angel_text(o, "producttype");
        fill.side = *side;
        fill.quantity = angel_num(o, "fillsize");
        fill.price = angel_num(o, "fillprice");
        fill.timestamp = ist_iso_time(today + angel_text(o, "filltime"), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> AngelOneBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = book(creds, kAngelOrders + "getPosition", "AB1016");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    // Where one unit of quantity is one unit of price; a currency or commodity lot is not.
    static const QSet<QString> kPlainUnits{"NSE", "BSE", "NFO", "BFO"};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& row : *rows.data) {
        const QJsonObject o = row.toObject();
        BrokerPosition p;
        p.quantity = angel_num(o, "netqty");
        p.pnl = angel_num(o, "pnl"); // of what is open and what was closed
        if (p.quantity == 0 && p.pnl == 0)
            continue;
        const ListingName name = angel_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = angel_text(o, "producttype");
        p.avg_price = angel_num(o, "avgnetprice");
        p.ltp = angel_num(o, "ltp");
        if (kPlainUnits.contains(p.exchange))
            p.multiplier = 1; // its own "multiplier" is -1 for everything
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        if (p.quantity != 0 && p.avg_price > 0 && p.ltp > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        const double carried = angel_num(o, "cfbuyqty") - angel_num(o, "cfsellqty");
        const double close = angel_num(o, "close");
        const bool priced = p.quantity == 0 || p.ltp > 0; // else today's result is not known, which is not zero
        if (carried == 0 && priced)
            p.day_pnl = p.pnl;
        else if (carried != 0 && priced && kPlainUnits.contains(p.exchange) && close > 0)
            p.day_pnl =
                day_result(angel_num(o, "buyamount"), angel_num(o, "sellamount"), p.quantity, p.ltp, carried, close);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> AngelOneBroker::get_holdings(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "/rest/secure/angelbroking/portfolio/v1/getAllHolding");
    if (!answer.success && !answer.error.endsWith(QLatin1String("(AB1015)"))) // "Holding not found"
        return {false, std::nullopt, answer.error};
    const QJsonArray rows = answer.data.value_or(QJsonValue()).toObject().value("holdings").toArray();
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        const ListingName name = angel_app_name(o);
        BrokerHolding h;
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        // Yesterday's purchases are in it, and what was sold today (smartapi.angelone.in forum, 11509).
        h.quantity = angel_num(o, "quantity");
        h.avg_price = angel_num(o, "averageprice");
        h.ltp = angel_num(o, "ltp");
        h.prev_close = angel_num(o, "close");
        h.invested_value = h.quantity * h.avg_price;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were given have no cost price
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> AngelOneBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "/rest/secure/angelbroking/user/v1/getRMS");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    BrokerFunds funds;
    // "availablecash" is what is left to trade with: cash and pledged margin, less what is in use.
    // "utiliseddebits" is all of that, of which the other "utilised…" fields are parts.
    funds.available_balance = angel_num(o, "availablecash");
    funds.used_margin = angel_num(o, "utiliseddebits");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.collateral = angel_num(o, "collateral");
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> AngelOneBroker::full_quotes(const BrokerCredentials& creds,
                                                                     const QVector<Instrument>& listings) const {
    constexpr qsizetype kBatch = 50; // Angel One takes no more at once
    QHash<QString, QJsonObject> out;
    for (qsizetype at = 0; at < listings.size(); at += kBatch) {
        QHash<QString, QJsonArray> tokens; // exchange → numbers there
        for (const Instrument& listing : listings.mid(at, kBatch))
            tokens[listing.brexchange].append(QString::number(listing.instrument_token));
        QJsonObject by_exchange;
        for (auto it = tokens.cbegin(); it != tokens.cend(); ++it)
            by_exchange.insert(it.key(), it.value());
        const auto answer = ask(creds, "/rest/secure/angelbroking/market/v1/quote",
                                {{"mode", "FULL"}, {"exchangeTokens", by_exchange}});
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        const QJsonArray rows = answer.data->toObject().value("fetched").toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            out.insert(angel_text(o, "exchange") + QLatin1Char('|') + angel_text(o, "symbolToken"), o);
        }
    }
    return {true, out};
}

static QString angel_quote_key(const Instrument& listing) {
    return listing.brexchange + QLatin1Char('|') + QString::number(listing.instrument_token);
}

static QVector<DepthLevel> angel_levels(const QJsonObject& quote, const char* side) {
    QVector<DepthLevel> levels;
    const QJsonArray rows = quote.value("depth").toObject().value(QLatin1String(side)).toArray();
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        if (const double price = o.value("price").toDouble(); price > 0)
            levels.append({price, o.value("quantity").toInt(), o.value("orders").toInt()});
    }
    return levels;
}

ApiResponse<QVector<BrokerQuote>> AngelOneBroker::get_quotes(const BrokerCredentials& creds,
                                                             const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kAngelId);
    QVector<Instrument> listings;
    for (const QuoteTarget& t : targets)
        listings.append(t.listing);
    const auto answers = full_quotes(creds, listings);
    if (!answers.success)
        return {false, std::nullopt, answers.error};

    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& t : targets) {
        const QJsonObject o = answers.data->value(angel_quote_key(t.listing));
        if (o.isEmpty())
            continue;
        BrokerQuote quote;
        quote.ltp = o.value("ltp").toDouble();
        quote.open = o.value("open").toDouble();
        quote.high = o.value("high").toDouble();
        quote.low = o.value("low").toDouble();
        quote.close = o.value("close").toDouble(); // of the previous session
        quote.volume = o.value("tradeVolume").toDouble();
        quote.oi = o.value("opnInterest").toInteger();
        const QVector<DepthLevel> bids = angel_levels(o, "buy");
        const QVector<DepthLevel> asks = angel_levels(o, "sell");
        if (!bids.isEmpty()) {
            quote.bid = bids.first().price;
            quote.bid_size = bids.first().quantity;
        }
        if (!asks.isEmpty()) {
            quote.ask = asks.first().price;
            quote.ask_size = asks.first().quantity;
        }
        QDateTime traded = // "28-Dec-2026 15:29:59"
            QLocale::c().toDateTime(o.value("exchTradeTime").toString(), QStringLiteral("dd-MMM-yyyy HH:mm:ss"));
        traded.setTimeZone(ist_zone());
        if (traded.isValid())
            quote.timestamp = traded.toMSecsSinceEpoch();
        quotes.append(t.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> AngelOneBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                          const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kAngelId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kAngelId, kAngelName)};
    const auto answers = full_quotes(creds, {*listing});
    if (!answers.success || !answers.data)
        return {false, std::nullopt, answers.error};
    const QJsonObject o = answers.data->value(angel_quote_key(*listing));
    if (o.isEmpty())
        return {false, std::nullopt, "Angel One gave no order book for " + symbol};
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = angel_levels(o, "buy");
    depth.asks = angel_levels(o, "sell");
    depth.ltp = o.value("ltp").toDouble();
    depth.volume = o.value("tradeVolume").toDouble();
    depth.oi = o.value("opnInterest").toDouble();
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> AngelOneBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                               const QString& resolution, const QString& from_date,
                                                               const QString& to_date) {
    static const QHash<QString, const char*> kIntervals{
        {"1", "ONE_MINUTE"},      {"3", "THREE_MINUTE"},   {"5", "FIVE_MINUTE"}, {"10", "TEN_MINUTE"},
        {"15", "FIFTEEN_MINUTE"}, {"30", "THIRTY_MINUTE"}, {"60", "ONE_HOUR"},   {"D", "ONE_DAY"},
    };
    static const QHash<QString, int> kDaysPerRequest{{"1", 30},   {"3", 60},   {"5", 100},  {"10", 100},
                                                     {"15", 200}, {"30", 200}, {"60", 400}, {"D", 2000}};
    const auto listing = broker_listing(symbol, {}, kAngelId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kAngelId, kAngelName)};

    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const auto answer = ask(creds, "/rest/secure/angelbroking/historical/v1/getCandleData",
                                {{"exchange", listing->brexchange},
                                 {"symboltoken", QString::number(listing->instrument_token)},
                                 {"interval", kIntervals.value(size)},
                                 {"fromdate", from.toString(QStringLiteral("yyyy-MM-dd HH:mm"))},
                                 {"todate", to.toString(QStringLiteral("yyyy-MM-dd HH:mm"))}});
        if (!answer.success)
            return answer.error;
        const QJsonArray rows = answer.data->toArray(); // [time, open, high, low, close, volume]
        for (const QJsonValue& row : rows) {
            const QJsonArray bar = row.toArray();
            const QDateTime time = QDateTime::fromString(bar.at(0).toString(), Qt::ISODate);
            if (time.isValid())
                bars.append({time.toMSecsSinceEpoch(), bar.at(1).toDouble(), bar.at(2).toDouble(), bar.at(3).toDouble(),
                             bar.at(4).toDouble(), bar.at(5).toDouble()});
        }
        return {};
    };
    return fetch_bars({kAngelName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<QJsonObject> AngelOneBroker::margin_of(const BrokerCredentials& creds,
                                                   const QVector<UnifiedOrder>& orders) const {
    if (orders.isEmpty() || orders.size() > 50)
        return {false, std::nullopt, "Angel One works out the margin of 1 to 50 orders at a time."};
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kAngelId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kAngelId, kAngelName)};
        legs.append(QJsonObject{
            {"exchange", listing->brexchange},
            {"qty", qRound64(order.quantity)},
            {"price", angel_has_limit(order.order_type) ? order.price : 0.0},
            {"productType", angel_product(order.product_type)},
            {"token", QString::number(listing->instrument_token)},
            {"tradeType", order.side == OrderSide::Buy ? "BUY" : "SELL"},
            {"orderType", angel_order_type(order.order_type)},
        });
    }
    const auto answer = ask(creds, "/rest/secure/angelbroking/margin/v1/batch", {{"positions", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<OrderMargin> AngelOneBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto answer = margin_of(creds, {order});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = angel_num(*answer.data, "totalMarginRequired");
    margin.var_margin = angel_num(answer.data->value("marginComponents").toObject(), "spanMargin");
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

ApiResponse<BasketMargin> AngelOneBroker::get_basket_margins(const BrokerCredentials& creds,
                                                             const QVector<UnifiedOrder>& orders) {
    const auto answer = margin_of(creds, orders);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    BasketMargin basket; // one total for all, what the legs save each other taken off
    basket.final_margin = angel_num(*answer.data, "totalMarginRequired");
    basket.initial_margin =
        basket.final_margin + angel_num(answer.data->value("marginComponents").toObject(), "marginBenefit");
    return {true, basket};
}

// ── GTT ─────────────────────────────────────────────────────────────────────

// Why Angel One has no such rule; empty when it does.
static QString angel_gtt_problem(const GttOrder& order) {
    if (order.type == GttOrderType::OCO || order.triggers.size() != 1)
        return QStringLiteral("Angel One's GTT orders have one trigger. It has no pair that cancels each other.");
    const GttTrigger& trigger = order.triggers.first();
    if (trigger.order_type != OrderType::Limit || !(trigger.limit_price > 0))
        return QStringLiteral("Angel One's GTT orders are limit orders: enter a limit price.");
    if (trigger.product != ProductType::Delivery && trigger.product != ProductType::MTF)
        return QStringLiteral("Angel One takes GTT orders for delivery and MTF only.");
    return {};
}

static QJsonObject angel_gtt_terms(const GttTrigger& trigger, const Instrument& listing) {
    return {
        {"symboltoken", QString::number(listing.instrument_token)},
        {"exchange", listing.brexchange},
        {"price", tick_price_text(trigger.limit_price, listing.tick_size)},
        {"triggerprice", tick_price_text(trigger.trigger_price, listing.tick_size)},
        {"qty", QString::number(qRound64(trigger.quantity))},
        {"disclosedqty", "0"},
        {"timeperiod", 365}, // days
    };
}

static GttOrder angel_gtt_order(const QJsonObject& rule, ProductType product) {
    static const QHash<QString, QString> kStates{
        {"NEW", "active"}, {"ACTIVE", "active"}, {"SENTTOEXCHANGE", "triggered"}, {"CANCELLED", "cancelled"}};
    const ListingName name = angel_app_name(rule);
    const QString state = angel_text(rule, "status").toUpper();
    GttTrigger trigger;
    trigger.trigger_price = angel_num(rule, "triggerprice");
    trigger.limit_price = angel_num(rule, "price");
    trigger.quantity = angel_num(rule, "qty");
    trigger.side = order_side_from_str(angel_text(rule, "transactiontype")).value_or(OrderSide::Buy);
    trigger.product = product;
    GttOrder order;
    order.gtt_id = angel_text(rule, "id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.status = kStates.value(state, QStringLiteral("active")); // one still waiting can be cancelled
    order.created_at = angel_text(rule, "createddate");
    order.updated_at = angel_text(rule, "updateddate");
    order.triggers.append(trigger);
    return order;
}

GttPlaceResponse AngelOneBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    if (const QString problem = angel_gtt_problem(order); !problem.isEmpty())
        return {false, {}, problem};
    const auto listing = broker_listing(order.symbol, order.exchange, kAngelId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kAngelId, kAngelName)};
    if (listing->exchange != QLatin1String("NSE") && listing->exchange != QLatin1String("BSE"))
        return {false, {}, "Angel One takes GTT orders for shares on NSE and BSE only."};
    const GttTrigger& trigger = order.triggers.first();
    QJsonObject body = angel_gtt_terms(trigger, *listing);
    body["tradingsymbol"] = listing->brsymbol;
    body["transactiontype"] = trigger.side == OrderSide::Buy ? "BUY" : "SELL";
    body["producttype"] = angel_product(trigger.product);
    const auto answer = ask(creds, kAngelGtt + "createRule", body);
    if (!answer.success || !answer.data)
        return {false, {}, answer.error};
    const QString id = angel_text(answer.data->toObject(), "id");
    if (id.isEmpty())
        return {false, {}, "Angel One gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<GttOrder> AngelOneBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, kAngelGtt + "ruleDetails", {{"id", gtt_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    QJsonObject rule = answer.data->toObject();
    rule["id"] = gtt_id; // its answer leaves this out
    return {true, angel_gtt_order(rule, product_from_wire(angel_text(rule, "producttype")))};
}

ApiResponse<QVector<GttOrder>> AngelOneBroker::gtt_list(const BrokerCredentials& creds) {
    constexpr int kPage = 10;
    QVector<GttOrder> orders;
    for (int page = 1; page <= 100; ++page) {
        const auto answer =
            ask(creds, kAngelGtt + "ruleList",
                {{"status", QJsonArray{"NEW", "ACTIVE", "SENTTOEXCHANGE"}}, {"page", page}, {"count", kPage}});
        if (!answer.success || !answer.data)
            return {false, std::nullopt, answer.error};
        // A list; its documentation shows a single rule.
        const QJsonArray rules = answer.data->isObject() ? QJsonArray{*answer.data} : answer.data->toArray();
        for (const QJsonValue& rule : rules)
            orders.append(
                angel_gtt_order(rule.toObject(), product_from_wire(angel_text(rule.toObject(), "producttype"))));
        if (rules.size() < kPage)
            break;
    }
    return {true, orders};
}

ApiResponse<GttOrder> AngelOneBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                 const GttOrder& updated) {
    if (const QString problem = angel_gtt_problem(updated); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return now;
    const GttTrigger& is = now.data->triggers.first();
    const GttTrigger& will_be = updated.triggers.first();
    if (now.data->symbol != updated.symbol || now.data->exchange != updated.exchange || is.side != will_be.side ||
        is.product != will_be.product)
        return {false, std::nullopt, "Angel One changes the prices and the quantity of a GTT order, nothing else."};
    const auto listing = broker_listing(updated.symbol, updated.exchange, kAngelId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kAngelId, kAngelName)};
    QJsonObject body = angel_gtt_terms(will_be, *listing);
    body["id"] = gtt_id;
    const auto answer = ask(creds, kAngelGtt + "modifyRule", body);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = now.data->status;
    order.created_at = now.data->created_at;
    return {true, order};
}

ApiResponse<QJsonObject> AngelOneBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto rule = ask(creds, kAngelGtt + "ruleDetails", {{"id", gtt_id}}); // for the two below
    if (!rule.success || !rule.data)
        return {false, std::nullopt, rule.error};
    const auto answer = ask(creds, kAngelGtt + "cancelRule",
                            {{"id", gtt_id},
                             {"symboltoken", angel_text(rule.data->toObject(), "symboltoken")},
                             {"exchange", angel_text(rule.data->toObject(), "exchange")}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

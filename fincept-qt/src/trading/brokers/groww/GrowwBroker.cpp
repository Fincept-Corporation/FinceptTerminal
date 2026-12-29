// GrowwBroker — Groww's trading API, https://groww.in/trade-api/docs/curl
//
// BrokerCredentials: access_token = the day's token, additional_data = JSON {token_expires_at}.

#include "trading/brokers/groww/GrowwBroker.h"

#include "core/crypto/Totp.h"
#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kGrowwTag = "GrowwBroker";
const QString kGrowwId = QStringLiteral("groww");
const QString kGrowwName = QStringLiteral("Groww");
const QString kGrowwShares = QStringLiteral("CASH"); // and indices
const QString kGrowwDerivatives = QStringLiteral("FNO");
const QString kGrowwUser = QStringLiteral("/v1/user/detail");
const QString kGrowwSmart = QStringLiteral("/v1/order-advance/");
constexpr int kGrowwOrderPage = 100; // it gives no more at once
constexpr int kGrowwTradePage = 50;
constexpr int kGrowwNamesPerCall = 50;

double groww_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble(); // some of its prices are text
}

QString groww_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

QString groww_path(const QString& path, const QUrlQuery& query) {
    return path + QLatin1Char('?') + query.toString(QUrl::FullyEncoded);
}

bool groww_ok(const BrokerHttpResponse& resp) {
    return resp.success && resp.json.value("status").toString() == QLatin1String("SUCCESS");
}

QString groww_error_code(const BrokerHttpResponse& resp) {
    return resp.json.value("error").toObject().value("code").toString();
}

QString groww_reason(const BrokerHttpResponse& resp) {
    if (resp.status_code == 429)
        return kGrowwName + ": too many requests at once. Try again in a minute.";
    const QString code = groww_error_code(resp);
    QString text = resp.json.value("error").toObject().value("message").toString().trimmed();
    if (text.isEmpty())
        text = resp.json.value("message").toString().trimmed();
    if (text.isEmpty())
        text = resp.error.isEmpty() ? kGrowwName + " gave no readable answer: outcome unknown." : resp.error;
    return code.isEmpty() ? text : text + " (" + code + ')';
}

// Turned away as a user: the session is over, or the account may not do this.
bool groww_not_allowed(const BrokerHttpResponse& resp) {
    return resp.status_code == 401 || resp.status_code == 403 || groww_error_code(resp) == QLatin1String("GA005");
}

QString groww_segment(const QString& exchange) {
    if (exchange == QLatin1String("NFO") || exchange == QLatin1String("BFO"))
        return kGrowwDerivatives;
    if (exchange == QLatin1String("MCX") || exchange == QLatin1String("NCO"))
        return QStringLiteral("COMMODITY");
    return kGrowwShares;
}

// "NSE_RELIANCE", as its price lists name an instrument
QString groww_key(const Instrument& listing) {
    return listing.brexchange + QLatin1Char('_') + listing.brsymbol;
}

// "NSE-WIPRO", "NSE-NIFTY-30Sep25-FUT", "NSE-NIFTY-30Sep25-24650-CE", as its history does
QString groww_long_name(const Instrument& listing) {
    if (listing.expiry.isEmpty())
        return listing.brexchange + QLatin1Char('-') + listing.brsymbol;
    const QString expiry = QLocale::c().toString(norm::expiry_date(listing.expiry), QStringLiteral("ddMMMyy"));
    const QString strike =
        listing.instrument_type == InstrumentType::FUT ? QString() : norm::format_strike(listing.strike) + '-';
    return listing.brexchange + '-' + listing.name + '-' + expiry + '-' + strike +
           instrument_type_str(listing.instrument_type);
}

// Its answers call the exchange of a derivative "NSE" or "BSE" too.
ListingName groww_app_name(const QJsonObject& row, const QString& segment) {
    const QString exchange = groww_text(row, "exchange");
    return app_name(groww_text(row, "trading_symbol"), segment == kGrowwDerivatives ? exchange + "_FNO" : exchange,
                    kGrowwId);
}

// Seconds since 1970, or "2025-09-24T10:30:00" on India's clock.
QDateTime groww_time(const QJsonValue& value) {
    if (value.isDouble())
        return QDateTime::fromSecsSinceEpoch(value.toInteger(), ist_zone());
    QDateTime time = QDateTime::fromString(value.toString().trimmed().replace(' ', 'T'), Qt::ISODate);
    if (time.timeSpec() == Qt::LocalTime)
        time.setTimeZone(ist_zone());
    return time;
}

QString groww_iso_time(const QJsonObject& row, const char* key) {
    const QDateTime time = groww_time(row.value(QLatin1String(key)));
    return time.isValid() ? time.toString(Qt::ISODate) : QString();
}

// {"open": 149.5, …} or, as documented, a text: "{open: 149.50,high: 150.50,low: 148.50,close: 149.50}"
void groww_put_day(BrokerQuote& quote, const QJsonValue& ohlc) {
    const QString text = ohlc.isString()
                             ? ohlc.toString()
                             : QString::fromUtf8(QJsonDocument(ohlc.toObject()).toJson(QJsonDocument::Compact));
    static const QRegularExpression kPrice(QStringLiteral("(open|high|low|close)\"?\\s*:\\s*([\\d.]+)"));
    for (auto it = kPrice.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const QString name = match.captured(1);
        double& price = name == QLatin1String("open")   ? quote.open
                        : name == QLatin1String("high") ? quote.high
                        : name == QLatin1String("low")  ? quote.low
                                                        : quote.close; // of the previous session
        price = match.captured(2).toDouble();
    }
}

bool groww_is_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

bool groww_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

QString groww_order_type(OrderType type) {
    switch (type) {
        case OrderType::Market:
            return QStringLiteral("MARKET");
        case OrderType::Limit:
            return QStringLiteral("LIMIT");
        case OrderType::StopLoss:
            return QStringLiteral("SL_M");
        case OrderType::StopLossLimit:
            return QStringLiteral("SL");
    }
    return {};
}

// Empty for what it has no product for.
QString groww_product(ProductType product) {
    switch (product) {
        case ProductType::Intraday:
            return QStringLiteral("MIS");
        case ProductType::Delivery:
            return QStringLiteral("CNC");
        case ProductType::Margin:
            return QStringLiteral("NRML");
        case ProductType::MTF:
        case ProductType::CoverOrder:
        case ProductType::BracketOrder:
            break;
    }
    return {};
}

QString groww_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("BUY") : QStringLiteral("SELL");
}

double groww_price(double price, const Instrument& listing) {
    return tick_price_text(price, listing.tick_size).toDouble();
}

// Why Groww trades no such thing through its API; empty when it does.
QString groww_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (groww_segment(listing.exchange) == QLatin1String("COMMODITY"))
        return QStringLiteral("Groww's API trades shares, futures and options of NSE and BSE, but no commodities.");
    if (groww_product(product).isEmpty())
        return QStringLiteral("Groww's API takes MIS, CNC and NRML orders, but no MTF, bracket or cover orders.");
    // The series of a bond can share one name, and an order says nothing but that.
    if (InstrumentService::instance().from_brsymbol(listing.brsymbol, listing.brexchange, kGrowwId) != listing.symbol)
        return "Groww calls several securities " + listing.brsymbol + ". Trade this one in its own app.";
    return {};
}

QJsonObject groww_order_terms(const Instrument& listing, const UnifiedOrder& order) {
    QJsonObject terms{
        {"trading_symbol", listing.brsymbol},
        {"quantity", qRound64(order.quantity)},
        {"exchange", listing.brexchange},
        {"segment", groww_segment(listing.exchange)},
        {"product", groww_product(order.product_type)},
        {"order_type", groww_order_type(order.order_type)},
        {"transaction_type", groww_side(order.side)},
    };
    if (groww_has_limit(order.order_type))
        terms["price"] = groww_price(order.price, listing);
    return terms;
}

QString groww_order_state(const QJsonObject& order) {
    static const QHash<QString, QString> kOwnWords{
        {"NEW", "pending"}, {"FAILED", "rejected"}, {"DELIVERY_AWAITED", "filled"}};
    const QString word = groww_text(order, "order_status").toUpper();
    const QString state = kOwnWords.value(word, order_state(word));
    if (state != QLatin1String("open"))
        return state;
    if (groww_text(order, "amo_status") == QLatin1String("PARKED")) // until the market opens
        return QStringLiteral("pending");
    return groww_num(order, "filled_quantity") > 0 ? QStringLiteral("partial") : state;
}

// The secret of a TOTP token is Base32; that of an API key is not.
bool groww_is_totp_secret(const QString& secret) {
    static const QRegularExpression kBase32(QStringLiteral("^[A-Z2-7]{16,}=*$"));
    return kBase32.match(secret).hasMatch();
}

} // namespace

QMap<QString, QString> GrowwBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"Authorization", "Bearer " + creds.access_token}, {"X-API-VERSION", "1.0"}};
}

ApiResponse<QJsonObject> GrowwBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                          const QJsonValue& body) const {
    const auto send = [&](const QString& verb, const QString& where, const QByteArray& bytes) {
        return BrokerHttp::instance().send(
            verb, QLatin1String(base_url()) + where, bytes,
            verb == QLatin1String("GET") ? QString() : QStringLiteral("application/json"), auth_headers(creds));
    };
    const QByteArray bytes = body.isArray()    ? QJsonDocument(body.toArray()).toJson(QJsonDocument::Compact)
                             : body.isObject() ? QJsonDocument(body.toObject()).toJson(QJsonDocument::Compact)
                                               : QByteArray();
    BrokerHttpResponse resp = send(QLatin1String(method), path, bytes);
    for (int pause = 1; resp.status_code == 429 && pause <= 2; ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send(QLatin1String(method), path, bytes);
    }
    if (groww_ok(resp))
        return {true, resp.json.value("payload").toObject()};

    // The same answer means that the session is over and that the account may not do this one thing
    // (trade a segment it has not enabled). Its own details it may always see.
    const bool over =
        resp.status_code == 401 ||
        (groww_not_allowed(resp) && (path == kGrowwUser || groww_not_allowed(send("GET", kGrowwUser, {}))));
    return {false, std::nullopt,
            over ? "[TOKEN_EXPIRED] " + groww_reason(resp) : http_failure(resp, groww_reason(resp))};
}

bool GrowwBroker::nothing_there(const BrokerCredentials& creds, const QString& segment, const QString& error) const {
    if (error.endsWith(QLatin1String("(GA004)"))) // "Requested entity does not exist"
        return true;
    if (segment != kGrowwDerivatives || error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
        return false;
    const auto user = ask(creds, "GET", kGrowwUser);
    return user.success && user.data && !user.data->value("active_segments").toArray().contains(kGrowwDerivatives);
}

ApiResponse<GrowwBroker::Rows> GrowwBroker::book(const BrokerCredentials& creds, const char* path, const char* list,
                                                 int page) const {
    Rows rows;
    for (const QString& segment : {kGrowwShares, kGrowwDerivatives}) {
        for (int at = 0; at < 200; ++at) {
            const auto answer = ask(creds, "GET",
                                    groww_path(QLatin1String(path), {{"segment", segment},
                                                                     {"page", QString::number(at)},
                                                                     {"page_size", QString::number(page)}}));
            if (!answer.success && nothing_there(creds, segment, answer.error))
                break;
            if (!answer.success || !answer.data)
                return {false, std::nullopt, answer.error};
            const QJsonArray batch = answer.data->value(QLatin1String(list)).toArray();
            for (const QJsonValue& row : batch)
                rows.append({segment, row.toObject()});
            if (batch.size() < page)
                break;
        }
    }
    return {true, rows};
}

void GrowwBroker::remember_place(const QString& id, const QString& place) {
    QMutexLocker lock(&mutex_);
    if (places_.size() > 5000) // of days gone by
        places_.clear();
    places_.insert(id, place);
}

QString GrowwBroker::place_of(const QString& id) const {
    QMutexLocker lock(&mutex_);
    return places_.value(id);
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse GrowwBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                  const QString& /*auth_code*/) {
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const QString secret = api_secret.simplified().remove(' ');
    const bool by_totp = groww_is_totp_secret(secret);
    QJsonObject login;
    if (by_totp) {
        login = {{"key_type", "totp"}, {"totp", crypto::generate_totp(secret, now).code}};
    } else {
        const QString stamp = QString::number(now);
        const QByteArray checksum = QCryptographicHash::hash((secret + stamp).toUtf8(), QCryptographicHash::Sha256);
        login = {{"key_type", "approval"}, {"checksum", QString::fromLatin1(checksum.toHex())}, {"timestamp", stamp}};
    }
    BrokerCredentials key;
    key.access_token = api_key.trimmed();
    const auto resp =
        BrokerHttp::instance().post_json(QLatin1String(base_url()) + "/v1/token/api/access", login, auth_headers(key));
    const QString token = resp.json.value("token").toString();
    if (token.isEmpty() || !resp.json.value("isActive").toBool(true)) {
        QString reason =
            token.isEmpty() ? groww_reason(resp) : QStringLiteral("Groww gave a token that is not active.");
        const bool refused = resp.status_code >= 200 && resp.status_code < 500 && resp.status_code != 429;
        if (refused && !by_totp)
            reason += QStringLiteral(" Check the key and its secret, and that it is approved for today at "
                                     "groww.in/trade-api/api-keys.");
        LOG_ERROR(kGrowwTag, logf("Broker sign-in failed", {{"broker", kGrowwId}, {"error", reason}}));
        return {.success = false, .error = reason};
    }
    LOG_INFO(kGrowwTag, logf("Broker sign-in succeeded", {{"broker", kGrowwId}}));
    return {
        .success = true, .access_token = token, .additional_data = with_token_expiry({}, next_ist_flush_epoch(6, 0))};
}

TokenExchangeResponse GrowwBroker::refresh_session(const BrokerCredentials& creds) {
    return exchange_token(creds.api_key, creds.api_secret, {});
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse GrowwBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kGrowwId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kGrowwId, kGrowwName)};
    if (const QString problem = groww_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    if (!order.validity.isEmpty() && order.validity.toUpper() != QLatin1String("DAY"))
        return {false, {}, "Groww's API takes DAY orders, not " + order.validity.toUpper() + '.'};
    // It decides by the clock whether an order is an after-market one.
    if (order.amo && broker_prices_move(listing->exchange, QDateTime::currentDateTimeUtc()))
        return {false, {}, "The market is open: Groww would send an after-market order to the exchange at once."};

    const QString reference = client_order_ref_for(order, 20);
    QJsonObject body = groww_order_terms(*listing, order);
    body["validity"] = "DAY";
    body["order_reference_id"] = reference;
    if (groww_is_stop(order.order_type))
        body["trigger_price"] = groww_price(order.stop_price, *listing);
    const auto answer = ask(creds, "POST", "/v1/order/create", body);

    const QString segment = groww_segment(listing->exchange);
    QJsonObject placed = answer.data.value_or(QJsonObject());
    // No answer in time says nothing about the order, and "duplicate order reference id" (GA007)
    // says that an earlier try with this reference got through: look for it.
    if (answer.success ? groww_text(placed, "groww_order_id").isEmpty()
                       : answer_lost(answer.error) || answer.error.endsWith(QLatin1String("(GA007)")))
        placed = ask(creds, "GET", groww_path("/v1/order/status/reference/" + reference, {{"segment", segment}}))
                     .data.value_or(QJsonObject());
    const QString order_id = groww_text(placed, "groww_order_id");
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Groww gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    remember_place(order_id, segment);
    if (groww_order_state(placed) == QLatin1String("rejected")) {
        const QString remark = groww_text(placed, "remark");
        return {false, order_id, remark.isEmpty() ? QStringLiteral("Groww rejected the order.") : remark};
    }
    return {true, order_id};
}

OrderPlaceResponse GrowwBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kGrowwId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kGrowwId, kGrowwName));
    QJsonObject body{
        {"groww_order_id", change.now.order_id},
        {"segment", groww_segment(listing->exchange)},
        {"order_type", groww_order_type(change.type)},
    };
    if (change.quantity != change.now.quantity) {
        // Whether it would mean the whole order or its open part, Groww does not say.
        if (change.now.filled_qty > 0)
            return refuse("This order is partly filled: its quantity cannot be changed. Cancel what is left of it and "
                          "place a new one.");
        body["quantity"] = qRound64(change.quantity);
    }
    if (groww_has_limit(change.type))
        body["price"] = groww_price(change.price, *listing);
    if (groww_is_stop(change.type))
        body["trigger_price"] = groww_price(change.stop_price, *listing);
    const auto answer = ask(creds, "POST", "/v1/order/modify", body);
    if (!answer.success)
        return refuse(answer.error);
    const QString order_id = groww_text(*answer.data, "groww_order_id");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id};
}

ApiResponse<QJsonObject> GrowwBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    if (place_of(order_id).isEmpty()) {
        if (const auto orders = order_book(creds); !orders.success)
            return {false, std::nullopt, orders.error};
    }
    const QString segment = place_of(order_id);
    if (segment.isEmpty())
        return {false, std::nullopt, "Groww's order book has no order " + order_id + '.'};
    return ask(creds, "POST", "/v1/order/cancel", QJsonObject{{"segment", segment}, {"groww_order_id", order_id}});
}

ApiResponse<GrowwBroker::Rows> GrowwBroker::order_book(const BrokerCredentials& creds) {
    const auto rows = book(creds, "/v1/order/list", "order_list", kGrowwOrderPage);
    for (const auto& row : rows.data.value_or(Rows()))
        remember_place(groww_text(row.second, "groww_order_id"), row.first);
    return rows;
}

ApiResponse<QVector<BrokerOrderInfo>> GrowwBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = order_book(creds);
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerOrderInfo> orders;
    for (const auto& row : *rows.data) {
        const QJsonObject& o = row.second;
        const ListingName name = groww_app_name(o, row.first);
        const QString type = groww_text(o, "order_type");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = groww_text(o, "groww_order_id");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = groww_text(o, "transaction_type").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = groww_text(o, "product");
        info.quantity = groww_num(o, "quantity");
        info.price = groww_num(o, "price");
        info.trigger_price = info.stop_price = groww_num(o, "trigger_price");
        info.filled_qty = groww_num(o, "filled_quantity");
        info.avg_price = groww_num(o, "average_fill_price");
        info.status = groww_order_state(o);
        info.timestamp = groww_iso_time(o, "created_at");
        info.message = groww_text(o, "remark");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> GrowwBroker::fills_of(const BrokerCredentials& creds, const QString& segment,
                                                       const QJsonObject& order) {
    const QString order_id = groww_text(order, "groww_order_id");
    {
        QMutexLocker lock(&mutex_);
        double known = 0;
        const QVector<BrokerFill> fills = fills_.value(order_id);
        for (const BrokerFill& fill : fills)
            known += fill.quantity;
        if (known == groww_num(order, "filled_quantity"))
            return {true, fills};
    }
    QVector<BrokerFill> fills;
    for (int page = 0; page < 200; ++page) {
        const auto answer =
            ask(creds, "GET",
                groww_path("/v1/order/trades/" + order_id, {{"segment", segment},
                                                            {"page", QString::number(page)},
                                                            {"page_size", QString::number(kGrowwTradePage)}}));
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        const QJsonArray batch = answer.data->value("trade_list").toArray();
        for (const QJsonValue& row : batch) {
            const QJsonObject t = row.toObject();
            const auto side = order_side_from_str(groww_text(t, "transaction_type"));
            if (!side)
                continue;
            const ListingName name = groww_app_name(t, segment);
            BrokerFill fill;
            fill.fill_id = groww_text(t, "groww_trade_id");
            fill.order_id = order_id;
            fill.symbol = name.symbol;
            fill.exchange = name.exchange;
            fill.product_type = groww_text(t, "product");
            fill.side = *side;
            fill.quantity = groww_num(t, "quantity");
            fill.price = groww_num(t, "price");
            fill.timestamp = groww_iso_time(t, "trade_date_time");
            fills.append(fill);
        }
        if (batch.size() < kGrowwTradePage)
            break;
    }
    QMutexLocker lock(&mutex_);
    if (fills_.size() > 5000)
        fills_.clear();
    fills_.insert(order_id, fills);
    return {true, fills};
}

ApiResponse<QVector<BrokerFill>> GrowwBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = order_book(creds);
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerFill> fills;
    for (const auto& row : *rows.data) {
        if (!(groww_num(row.second, "filled_quantity") > 0))
            continue;
        const auto of_order = fills_of(creds, row.first, row.second);
        if (!of_order.success)
            return of_order;
        fills += *of_order.data;
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> GrowwBroker::get_positions(const BrokerCredentials& creds) {
    Rows rows;
    for (const QString& segment : {kGrowwShares, kGrowwDerivatives}) {
        const auto answer = ask(creds, "GET", groww_path("/v1/positions/user", {{"segment", segment}}));
        if (!answer.success && !nothing_there(creds, segment, answer.error))
            return {false, std::nullopt, answer.error};
        const QJsonArray list = answer.data.value_or(QJsonObject()).value("positions").toArray();
        for (const QJsonValue& row : list)
            rows.append({segment, row.toObject()});
    }

    QVector<BrokerPosition> positions;
    QStringList keys; // of the open ones; empty for the others
    Names names;
    for (const auto& row : std::as_const(rows)) {
        const QJsonObject& o = row.second;
        BrokerPosition p;
        p.quantity = groww_num(o, "quantity");
        p.pnl = groww_num(o, "realised_pnl"); // of what was closed
        if (p.quantity == 0 && p.pnl == 0)
            continue;
        const double bought = groww_num(o, "credit_quantity") + groww_num(o, "carry_forward_credit_quantity");
        const double sold = groww_num(o, "debit_quantity") + groww_num(o, "carry_forward_debit_quantity");
        if (bought - sold == -p.quantity) // a short position whose quantity came without its sign
            p.quantity = bought - sold;
        const ListingName name = groww_app_name(o, row.first);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = groww_text(o, "product");
        p.avg_price = groww_num(o, "net_price");
        p.multiplier = 1; // shares and pieces of contracts
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        // Nothing came in from yesterday: all of the result is today's.
        if (groww_num(o, "net_carry_forward_quantity") == 0 && groww_num(o, "carry_forward_credit_quantity") == 0 &&
            groww_num(o, "carry_forward_debit_quantity") == 0)
            p.day_pnl = p.pnl;
        positions.append(p);
        keys.append(p.quantity == 0 ? QString() : groww_text(o, "exchange") + '_' + groww_text(o, "trading_symbol"));
        if (!keys.last().isEmpty())
            names[row.first].append(keys.last());
    }

    // The last prices come separately. Without them a position shows what was booked, and no price.
    const auto prices = live_data(creds, "ltp", names);
    if (!prices.success)
        LOG_WARN(kGrowwTag, logf("No last prices for the positions", {{"broker", kGrowwId}, {"error", prices.error}}));
    for (qsizetype i = 0; i < positions.size(); ++i) {
        BrokerPosition& p = positions[i];
        if (p.quantity == 0)
            continue;
        p.ltp = prices.data.value_or(QJsonObject()).value(keys.at(i)).toDouble();
        if (!(p.ltp > 0 && p.avg_price > 0)) {
            p.day_pnl.reset();
            continue;
        }
        const double open = (p.ltp - p.avg_price) * p.quantity;
        p.pnl += open;
        p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        if (p.day_pnl)
            p.day_pnl = p.pnl;
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> GrowwBroker::get_holdings(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/v1/holdings/user");
    if (!answer.success && !nothing_there(creds, kGrowwShares, answer.error))
        return {false, std::nullopt, answer.error};
    const QJsonArray rows = answer.data.value_or(QJsonObject()).value("holdings").toArray();

    // They come without an exchange: the one that lists the share, NSE before BSE.
    QVector<BrokerHolding> holdings;
    QStringList keys;
    Names names;
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        const QString share = groww_text(o, "trading_symbol");
        const auto listing = broker_listing(share, {}, kGrowwId);
        BrokerHolding h;
        h.symbol = listing ? listing->symbol : share;
        h.exchange = listing ? listing->exchange : QStringLiteral("NSE");
        h.quantity = groww_num(o, "quantity"); // T1 and pledged ones included; of today's sales, it says nothing
        h.avg_price = groww_num(o, "average_price");
        h.invested_value = h.quantity * h.avg_price;
        holdings.append(h);
        keys.append(listing ? groww_key(*listing) : QString());
        if (listing)
            names[kGrowwShares].append(keys.last());
    }
    const auto prices = live_data(creds, "ltp", names);
    if (!prices.success)
        LOG_WARN(kGrowwTag, logf("No last prices for the holdings", {{"broker", kGrowwId}, {"error", prices.error}}));
    for (qsizetype i = 0; i < holdings.size(); ++i) {
        BrokerHolding& h = holdings[i];
        h.ltp = prices.data.value_or(QJsonObject()).value(keys.at(i)).toDouble();
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were given have no cost price
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> GrowwBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/v1/margins/detail/user");
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QJsonObject& o = *answer.data;
    BrokerFunds funds;
    funds.collateral = groww_num(o, "collateral_available");
    funds.available_balance = groww_num(o, "clear_cash") + funds.collateral;
    funds.used_margin = groww_num(o, "net_margin_used");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonObject> GrowwBroker::live_data(const BrokerCredentials& creds, const char* what,
                                                const Names& names) const {
    QJsonObject values;
    QString error;
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        for (qsizetype at = 0; at < it->size(); at += kGrowwNamesPerCall) {
            const auto answer = ask(
                creds, "GET",
                groww_path(QStringLiteral("/v1/live-data/") + what,
                           {{"segment", it.key()}, {"exchange_symbols", it->mid(at, kGrowwNamesPerCall).join(',')}}));
            if (!answer.success || !answer.data) {
                error = answer.error;
                if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
                    return answer;
                continue; // the others may still have an answer
            }
            const auto& part = *answer.data;
            for (auto value = part.begin(); value != part.end(); ++value)
                values.insert(value.key(), value.value());
        }
    }
    if (values.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, values};
}

QHash<QString, QJsonObject> GrowwBroker::chain_quotes(const BrokerCredentials& creds,
                                                      const QVector<QuoteTarget>& targets) const {
    constexpr int kWorthIt = 5;                // contracts of one expiry
    QMap<QPair<QString, QString>, int> chains; // (exchange, path) → contracts asked for
    for (const QuoteTarget& t : targets) {
        const InstrumentType type = t.listing.instrument_type;
        if ((type != InstrumentType::CE && type != InstrumentType::PE) ||
            groww_segment(t.listing.exchange) != kGrowwDerivatives)
            continue;
        const QString path = "/v1/option-chain/exchange/" + t.listing.brexchange + "/underlying/" +
                             QString::fromLatin1(QUrl::toPercentEncoding(t.listing.name));
        const QString expiry = norm::expiry_date(t.listing.expiry).toString(Qt::ISODate);
        ++chains[{t.listing.brexchange, groww_path(path, {{"expiry_date", expiry}})}];
    }
    QHash<QString, QJsonObject> contracts;
    for (auto it = chains.cbegin(); it != chains.cend(); ++it) {
        if (it.value() < kWorthIt)
            continue;
        const QJsonObject strikes =
            ask(creds, "GET", it.key().second).data.value_or(QJsonObject()).value("strikes").toObject();
        for (const QJsonValue& strike : strikes) {
            for (const char* side : {"CE", "PE"}) {
                const QJsonObject contract = strike.toObject().value(QLatin1String(side)).toObject();
                contracts.insert(it.key().first + '_' + groww_text(contract, "trading_symbol"), contract);
            }
        }
    }
    return contracts;
}

ApiResponse<QJsonObject> GrowwBroker::full_quote(const BrokerCredentials& creds, const Instrument& listing) const {
    return ask(creds, "GET",
               groww_path("/v1/live-data/quote", {{"exchange", listing.brexchange},
                                                  {"segment", groww_segment(listing.exchange)},
                                                  {"trading_symbol", listing.brsymbol}}));
}

ApiResponse<QVector<BrokerQuote>> GrowwBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kGrowwId);
    // The full quote (bid, ask, volume, open interest) is one symbol a call. For several there are
    // last prices and the day's range, and for the options of an expiry its option chain.
    if (targets.size() == 1) {
        const auto answer = full_quote(creds, targets.first().listing);
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        const QJsonObject& o = *answer.data;
        BrokerQuote quote;
        quote.ltp = groww_num(o, "last_price");
        groww_put_day(quote, o.value("ohlc"));
        if (const double change = groww_num(o, "day_change"); change != 0)
            quote.close = quote.ltp - change;
        quote.volume = groww_num(o, "volume");
        quote.oi = qRound64(groww_num(o, "open_interest"));
        quote.bid = groww_num(o, "bid_price");
        quote.bid_size = groww_num(o, "bid_quantity");
        quote.ask = groww_num(o, "offer_price");
        quote.ask_size = groww_num(o, "offer_quantity");
        quote.timestamp = o.value("last_trade_time").toInteger();
        QVector<BrokerQuote> quotes;
        if (quote.ltp > 0)
            quotes.append(targets.first().named(quote));
        return {true, quotes};
    }

    const QHash<QString, QJsonObject> contracts = chain_quotes(creds, targets);
    Names all, unpriced;
    for (const QuoteTarget& t : targets) {
        const QString segment = groww_segment(t.listing.exchange);
        all[segment].append(groww_key(t.listing));
        if (!(groww_num(contracts.value(groww_key(t.listing)), "ltp") > 0))
            unpriced[segment].append(groww_key(t.listing));
    }
    const auto prices = live_data(creds, "ltp", unpriced);
    if (!prices.success && contracts.isEmpty())
        return {false, std::nullopt, prices.error};
    const QJsonObject last = prices.data.value_or(QJsonObject());
    const QJsonObject days = live_data(creds, "ohlc", all).data.value_or(QJsonObject());
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& t : targets) {
        const QString key = groww_key(t.listing);
        const QJsonObject contract = contracts.value(key);
        BrokerQuote quote;
        quote.ltp = last.contains(key) ? last.value(key).toDouble() : groww_num(contract, "ltp");
        if (!(quote.ltp > 0))
            continue;
        quote.volume = groww_num(contract, "volume");
        quote.oi = qRound64(groww_num(contract, "open_interest"));
        groww_put_day(quote, days.value(key));
        quotes.append(t.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> GrowwBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kGrowwId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kGrowwId, kGrowwName)};
    const auto answer = full_quote(creds, *listing);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QJsonObject& quote = *answer.data;
    const auto side = [&quote](const char* name) {
        QVector<DepthLevel> levels;
        const QJsonArray rows = quote.value("depth").toObject().value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            if (const double price = groww_num(o, "price"); price > 0)
                levels.append({price, o.value("quantity").toInt(), o.value("orders").toInt()});
        }
        return levels;
    };
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = side("buy");
    depth.asks = side("sell");
    depth.ltp = groww_num(quote, "last_price");
    depth.volume = groww_num(quote, "volume");
    depth.oi = groww_num(quote, "open_interest");
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> GrowwBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    // Groww's bars of 2, 10 and 30 minutes, of an hour and of four start on the full hour, so the
    // first one of a day has the minutes before the opening in it. These start with the market, and
    // the longer ones are made of them.
    static const QHash<QString, int> kDaysPerRequest{{"1", 30}, {"3", 30}, {"5", 30}, {"15", 90}, {"D", 1000}};
    const auto listing = broker_listing(symbol, {}, kGrowwId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kGrowwId, kGrowwName)};
    const int opens = day_opens_at(listing->exchange);

    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        QUrlQuery span{{"exchange", listing->brexchange},
                       {"segment", groww_segment(listing->exchange)},
                       {"start_time", from.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
                       {"end_time", to.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))}};
        QUrlQuery old = span;
        old.addQueryItem("trading_symbol", listing->brsymbol);
        old.addQueryItem("interval_in_minutes", "1440");
        span.addQueryItem("groww_symbol", groww_long_name(*listing));
        span.addQueryItem("candle_interval", days ? "1day" : size + "minute");

        // Groww means to close this older address, but the daily bars of the other one lack most of
        // their opening prices.
        ApiResponse<QJsonObject> answer;
        if (days)
            answer = ask(creds, "GET", groww_path("/v1/historical/candle/range", old));
        if (!answer.success && !answer.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
            answer = ask(creds, "GET", groww_path("/v1/historical/candles", span));
        if (!answer.success)
            return answer.error;

        const QJsonArray rows = answer.data->value("candles").toArray(); // [time, open, high, low, close, volume, …]
        for (const QJsonValue& row : rows) {
            const QJsonArray bar = row.toArray();
            const QDateTime time = groww_time(bar.at(0)).toTimeZone(ist_zone());
            if (!time.isValid())
                continue;
            if (bar.at(1).isNull() && days)
                return QStringLiteral("Groww gave daily bars without their opening prices.");
            const bool early = !days && time.time().msecsSinceStartOfDay() / 60'000 < opens;
            if (early || bar.at(1).isNull()) // of the auction before the market opens
                continue;
            const QDateTime start = days ? QDateTime(time.date(), QTime(0, 0), ist_zone()) : time;
            bars.append({start.toMSecsSinceEpoch(), bar.at(1).toDouble(), bar.at(2).toDouble(), bar.at(3).toDouble(),
                         bar.at(4).toDouble(), bar.at(5).toDouble()});
        }
        return {};
    };
    return fetch_bars({kGrowwName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> GrowwBroker::margin_of(const BrokerCredentials& creds,
                                                const QVector<UnifiedOrder>& orders) const {
    // It nets a basket of derivatives; shares it takes one order at a time.
    QVector<QPair<QString, QJsonArray>> requests;
    QJsonArray derivatives;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kGrowwId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kGrowwId, kGrowwName)};
        if (const QString problem = groww_trade_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        const QJsonObject terms = groww_order_terms(*listing, order);
        if (groww_segment(listing->exchange) == kGrowwDerivatives)
            derivatives.append(terms);
        else
            requests.append({kGrowwShares, QJsonArray{terms}});
    }
    if (!derivatives.isEmpty())
        requests.append({kGrowwDerivatives, derivatives});

    OrderMargin sum;
    for (const auto& request : std::as_const(requests)) {
        const auto answer =
            ask(creds, "POST", groww_path("/v1/margins/detail/orders", {{"segment", request.first}}), request.second);
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        const QJsonObject& o = *answer.data;
        sum.total += groww_num(o, "total_requirement");
        sum.var_margin += groww_num(o, "span_required");
        sum.elm += groww_num(o, "exposure_required");
        sum.additional += groww_num(o, "option_buy_premium");
        sum.cash += groww_num(o, "cash_cnc_margin_required") + groww_num(o, "cash_mis_margin_required");
    }
    return {true, sum};
}

ApiResponse<OrderMargin> GrowwBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    auto margin = margin_of(creds, {order});
    if (!margin.success || !margin.data)
        return margin;
    margin.data->symbol = order.symbol;
    margin.data->exchange = order.exchange;
    margin.data->side = groww_side(order.side);
    margin.data->quantity = order.quantity;
    margin.data->price = order.price;
    if (margin.data->total > 0)
        margin.data->leverage = order.price * order.quantity / margin.data->total;
    return margin;
}

ApiResponse<BasketMargin> GrowwBroker::get_basket_margins(const BrokerCredentials& creds,
                                                          const QVector<UnifiedOrder>& orders) {
    const auto margin = margin_of(creds, orders);
    if (!margin.success || !margin.data)
        return {false, std::nullopt, margin.error};
    BasketMargin basket; // it says only what is needed after netting
    basket.initial_margin = basket.final_margin = margin.data->total;
    return {true, basket};
}

// ── Smart orders ────────────────────────────────────────────────────────────

static GttOrder groww_smart_order(const QJsonObject& o, const QString& place) {
    static const QHash<QString, QString> kStates{
        {"ACTIVE", "active"},       {"COMPLETED", "triggered"}, {"TRIGGERED", "triggered"}, {"EXECUTED", "triggered"},
        {"CANCELLED", "cancelled"}, {"EXPIRED", "expired"},     {"REJECTED", "rejected"},   {"FAILED", "rejected"}};
    const ListingName name = groww_app_name(o, place.section('/', 0, 0));
    GttOrder order;
    order.gtt_id = groww_text(o, "smart_order_id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.status = kStates.value(groww_text(o, "status").toUpper(), QStringLiteral("active"));
    order.created_at = groww_iso_time(o, "created_at");
    order.updated_at = groww_iso_time(o, "updated_at");
    GttTrigger leg;
    leg.quantity = groww_num(o, "quantity");
    leg.product = product_from_broker_str(groww_text(o, "product_type"));
    const auto add = [&order, &leg](const QJsonObject& terms, double trigger) {
        leg.trigger_price = trigger;
        leg.limit_price = groww_num(terms, "price");
        leg.order_type = leg.limit_price > 0 ? OrderType::Limit : OrderType::Market;
        order.triggers.append(leg);
    };
    if (place.endsWith(QLatin1String("OCO"))) {
        order.type = GttOrderType::OCO;
        const QJsonObject stop = o.value("stop_loss").toObject();
        const QJsonObject target = o.value("target").toObject();
        // Its answer leaves out the side: whoever sells has the target above the stop.
        const double stop_at = groww_num(stop, "trigger_price"), target_at = groww_num(target, "trigger_price");
        leg.side = target_at > stop_at ? OrderSide::Sell : OrderSide::Buy;
        add(stop, stop_at);
        add(target, target_at);
    } else {
        const QJsonObject terms = o.value("order").toObject();
        leg.side = order_side_from_str(groww_text(terms, "transaction_type")).value_or(OrderSide::Buy);
        add(terms, groww_num(o, "trigger_price"));
    }
    return order;
}

static QJsonValue groww_price_text(double price, const Instrument& listing) {
    return price > 0 ? QJsonValue(tick_price_text(price, listing.tick_size)) : QJsonValue();
}

ApiResponse<QJsonObject> GrowwBroker::trigger_terms(const BrokerCredentials& creds, const GttOrder& order) const {
    const auto refuse = [](const QString& why) { return ApiResponse<QJsonObject>{false, std::nullopt, why}; };
    const auto listing = broker_listing(order.symbol, order.exchange, kGrowwId);
    if (!listing)
        return refuse(no_listing_reason(order.symbol, order.exchange, kGrowwId, kGrowwName));
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1))
        return refuse("Groww's trigger orders have one trigger, or a stop and a target.");
    const GttTrigger& first = order.triggers.first();
    if (const QString problem = groww_trade_problem(*listing, first.product); !problem.isEmpty())
        return refuse(problem);
    QJsonObject body{
        {"smart_order_type", pair ? "OCO" : "GTT"},
        {"segment", groww_segment(listing->exchange)},
        {"trading_symbol", listing->brsymbol},
        {"exchange", listing->brexchange},
        {"quantity", qRound64(first.quantity)},
        {"product_type", groww_product(first.product)},
        {"duration", "DAY"},
    };
    if (!pair) {
        double last = order.last_price;
        if (!(last > 0)) {
            const Names name{{groww_segment(listing->exchange), {groww_key(*listing)}}};
            last = live_data(creds, "ltp", name).data.value_or(QJsonObject()).value(groww_key(*listing)).toDouble();
        }
        if (!(last > 0))
            return refuse("Groww gave no last price for " + listing->symbol +
                          ", which tells it from which side the trigger is reached.");
        body["trigger_price"] = groww_price_text(first.trigger_price, *listing);
        body["trigger_direction"] = first.trigger_price > last ? "UP" : "DOWN";
        body["order"] = QJsonObject{{"order_type", first.limit_price > 0 ? "LIMIT" : "MARKET"},
                                    {"price", groww_price_text(first.limit_price, *listing)},
                                    {"transaction_type", groww_side(first.side)}};
        return {true, body};
    }

    const bool shares = groww_segment(listing->exchange) == kGrowwShares;
    if (first.product != (shares ? ProductType::Intraday : ProductType::Margin))
        return refuse("Groww links a stop and a target only for intraday shares (MIS) and for NRML derivatives.");
    // Whoever sells has the target above the stop.
    const bool selling = first.side == OrderSide::Sell;
    const bool first_is_target = (first.trigger_price > order.triggers.last().trigger_price) == selling;
    const GttTrigger& target = first_is_target ? first : order.triggers.last();
    const GttTrigger& stop = first_is_target ? order.triggers.last() : first;
    body["transaction_type"] = groww_side(first.side);
    body["target"] = QJsonObject{{"trigger_price", groww_price_text(target.trigger_price, *listing)},
                                 {"order_type", target.limit_price > 0 ? "LIMIT" : "MARKET"},
                                 {"price", groww_price_text(target.limit_price, *listing)}};
    body["stop_loss"] = QJsonObject{{"trigger_price", groww_price_text(stop.trigger_price, *listing)},
                                    {"order_type", stop.limit_price > 0 ? "SL" : "SL_M"},
                                    {"price", groww_price_text(stop.limit_price, *listing)}};
    return {true, body};
}

GttPlaceResponse GrowwBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    auto terms = trigger_terms(creds, order);
    if (!terms.success)
        return {false, {}, terms.error};
    QJsonObject& body = *terms.data;
    body["reference_id"] = make_client_order_ref(20);
    if (order.type == GttOrderType::OCO) {
        // Groww takes a pair for an open position only, and wants to hear its size.
        const auto positions = get_positions(creds);
        if (!positions.success)
            return {false, {}, positions.error};
        const ListingName name = groww_app_name(body, body.value("segment").toString());
        double net = 0;
        for (const BrokerPosition& p : *positions.data) {
            if (p.symbol == name.symbol && p.exchange == name.exchange &&
                product_from_wire(p.product_type) == order.triggers.first().product)
                net += p.quantity;
        }
        const double closes = order.triggers.first().quantity;
        if ((order.triggers.first().side == OrderSide::Sell ? net : -net) < closes)
            return {false, {}, "Groww links a stop and a target only for an open position of at least their quantity."};
        body["net_position_quantity"] = qRound64(net);
    }
    const auto answer = ask(creds, "POST", kGrowwSmart + "create", body);
    if (!answer.success)
        return {false, {}, answer.error};
    const QString id = groww_text(*answer.data, "smart_order_id");
    if (id.isEmpty())
        return {false, {}, "Groww gave no number for the trigger order: outcome unknown. Look in its app."};
    remember_place(id, body.value("segment").toString() + '/' + body.value("smart_order_type").toString());
    return {true, id, {}};
}

static const QStringList& groww_smart_places() {
    static const QStringList kPlaces{"CASH/GTT", "FNO/GTT", "CASH/OCO", "FNO/OCO"};
    return kPlaces;
}

ApiResponse<GttOrder> GrowwBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const QString known = place_of(gtt_id);
    QString error;
    for (const QString& place : known.isEmpty() ? groww_smart_places() : QStringList{known}) {
        const auto answer = ask(creds, "GET", kGrowwSmart + "status/" + place + "/internal/" + gtt_id);
        if (answer.success && answer.data && !answer.data->isEmpty()) {
            remember_place(gtt_id, place);
            GttOrder order = groww_smart_order(*answer.data, place);
            order.gtt_id = gtt_id;
            return {true, order};
        }
        error = answer.success ? "Groww has no trigger order " + gtt_id + '.' : answer.error;
        if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
            break;
    }
    return {false, std::nullopt, error};
}

ApiResponse<QVector<GttOrder>> GrowwBroker::gtt_list(const BrokerCredentials& creds) {
    // Groww lists the orders of a month at most, and one waits for up to a year. So this asks for
    // four weeks at a time, and no more for those before the oldest order that still waits: new
    // ones are never that old.
    constexpr int kDays = 28, kPage = 50;
    const qint64 now = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date().toJulianDay() / kDays;
    QVector<GttOrder> orders;
    for (const QString& place : groww_smart_places()) {
        const QString key = creds.api_key + place;
        qint64 oldest = now - 13;
        {
            QMutexLocker lock(&mutex_);
            oldest = oldest_waiting_.value(key, oldest);
        }
        qint64 found = now;
        for (qint64 weeks = oldest; weeks <= now; ++weeks) {
            const QDate from = QDate::fromJulianDay(weeks * kDays);
            for (int page = 0; page < 200; ++page) {
                const auto answer =
                    ask(creds, "GET",
                        groww_path(kGrowwSmart + "list",
                                   {{"segment", place.section('/', 0, 0)},
                                    {"smart_order_type", place.section('/', 1, 1)},
                                    {"status", "ACTIVE"},
                                    {"page", QString::number(page)},
                                    {"page_size", QString::number(kPage)},
                                    {"start_date_time", from.toString(Qt::ISODate) + "T00:00:00"},
                                    {"end_date_time", from.addDays(kDays - 1).toString(Qt::ISODate) + "T23:59:59"}}));
                if (!answer.success && !nothing_there(creds, place.section('/', 0, 0), answer.error))
                    return {false, std::nullopt, answer.error};
                const QJsonArray batch = answer.data.value_or(QJsonObject()).value("orders").toArray();
                for (const QJsonValue& row : batch) {
                    orders.append(groww_smart_order(row.toObject(), place));
                    remember_place(orders.last().gtt_id, place);
                    found = std::min(found, weeks);
                }
                if (batch.size() < kPage)
                    break;
            }
        }
        QMutexLocker lock(&mutex_);
        oldest_waiting_.insert(key, found);
    }
    return {true, orders};
}

ApiResponse<GttOrder> GrowwBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                              const GttOrder& updated) {
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success)
        return now;
    auto terms = trigger_terms(creds, updated);
    if (!terms.success)
        return {false, std::nullopt, terms.error};
    const GttTrigger& is = now.data->triggers.first();
    const GttTrigger& will_be = updated.triggers.first();
    const bool pair = updated.type == GttOrderType::OCO;
    if (now.data->symbol != updated.symbol || now.data->exchange != updated.exchange ||
        now.data->type != updated.type || is.side != will_be.side || is.product != will_be.product)
        return {false, std::nullopt, "Groww changes the prices and the quantity of a trigger order, nothing else."};
    QJsonObject& body = *terms.data;
    if (pair) {
        QVector<double> limits_now, limits;
        for (const GttTrigger& leg : now.data->triggers)
            limits_now.append(leg.limit_price);
        for (const GttTrigger& leg : updated.triggers)
            limits.append(leg.limit_price);
        std::sort(limits_now.begin(), limits_now.end());
        std::sort(limits.begin(), limits.end());
        if (limits_now != limits)
            return {false, std::nullopt,
                    "Groww changes the triggers and the quantity of a stop with a target, but not their limit prices. "
                    "Cancel them and place new ones."};
        for (const char* leg : {"target", "stop_loss"})
            body[QLatin1String(leg)] =
                QJsonObject{{"trigger_price", body.value(QLatin1String(leg)).toObject().value("trigger_price")}};
        body.remove("transaction_type");
    } else {
        body.remove("product_type");
        body.remove("duration");
    }
    body.remove("trading_symbol");
    body.remove("exchange");
    const auto answer = ask(creds, "PUT", kGrowwSmart + "modify/" + gtt_id, body);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = now.data->status;
    order.created_at = now.data->created_at;
    return {true, order};
}

ApiResponse<QJsonObject> GrowwBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    if (place_of(gtt_id).isEmpty()) {
        if (const auto order = gtt_get(creds, gtt_id); !order.success)
            return {false, std::nullopt, order.error};
    }
    return ask(creds, "POST", kGrowwSmart + "cancel/" + place_of(gtt_id) + '/' + gtt_id);
}

} // namespace fincept::trading

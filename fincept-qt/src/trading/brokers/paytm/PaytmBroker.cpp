// PaytmBroker — Paytm Money's open API, https://developer.paytmmoney.com/docs/
//
// BrokerCredentials: api_key and api_secret of the app, access_token = the day's session,
// additional_data = JSON {token_expires_at, feed_token: the "public access token" of its price stream}.

#include "trading/brokers/paytm/PaytmBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/instruments/InstrumentNormalize.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

namespace fincept::trading {
namespace {

constexpr const char* kPaytmTag = "PaytmBroker";
const QString kPaytmId = QStringLiteral("paytm");
const QString kPaytmName = QStringLiteral("Paytm Money");
constexpr qsizetype kPaytmQuotesPerCall = 100;

QString paytm_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double paytm_num(const QJsonObject& row, const char* key) {
    return paytm_text(row, key).toDouble(); // text in some answers
}

// "status" of orders, "meta": {"status"} of trigger orders; the other answers have none
bool paytm_ok(const BrokerHttpResponse& resp) {
    const QString status = paytm_text(resp.json, "status") + paytm_text(resp.json.value("meta").toObject(), "status");
    return resp.success && !resp.json.isEmpty() && // a web page instead of an answer is none
           (status.isEmpty() || status.compare(QLatin1String("success"), Qt::CaseInsensitive) == 0 ||
            status.compare(QLatin1String("OK"), Qt::CaseInsensitive) == 0);
}

QString paytm_reason(const BrokerHttpResponse& resp) {
    if (resp.status_code == 429)
        return kPaytmName + ": too many requests at once. Try again in a minute.";
    const QJsonObject meta = resp.json.value("meta").toObject();
    const QJsonObject error = resp.json.value("errors").toArray().at(0).toObject();
    for (const QString& text : {paytm_text(resp.json, "message"), paytm_text(error, "message"),
                                paytm_text(meta, "displayMessage"), paytm_text(meta, "message")}) {
        if (!text.isEmpty())
            return text;
    }
    return resp.error.isEmpty() ? kPaytmName + " gave no readable answer: outcome unknown." : resp.error;
}

bool paytm_nothing_there(const QString& reason) {
    static const QRegularExpression kNone(
        QStringLiteral("\\bno (data|records?|orders?|trades?|positions?|holdings?|gtts?)"
                       "\\b|\\b(data|records?|orders?|positions?|holdings?) not found"),
        QRegularExpression::CaseInsensitiveOption);
    return kNone.match(reason).hasMatch();
}

bool paytm_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

// Shares and contracts are on "NSE" and "BSE" alike; "segment" tells them apart.
QString paytm_segment(const Instrument& listing) {
    return paytm_is_contract(listing) ? QStringLiteral("D") : QStringLiteral("E");
}

ListingName paytm_app_name(const QJsonObject& row) {
    QString exchange = paytm_text(row, "exchange");
    if (paytm_text(row, "segment") == QLatin1String("D"))
        exchange = exchange == QLatin1String("BSE") ? QStringLiteral("BFO") : QStringLiteral("NFO");
    return app_name(paytm_text(row, "display_name"), exchange, kPaytmId, paytm_text(row, "security_id").toLongLong());
}

// "2023-01-31 18:17:25", and "31-07-2019 14:55:00" in the trades; "0001-01-01 …" stands for none
QString paytm_iso_time(const QString& text) {
    const QString time = ist_iso_time(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (time.startsWith(QLatin1String("0001")))
        return {};
    return time.isEmpty() ? ist_iso_time(text, QStringLiteral("dd-MM-yyyy HH:mm:ss")) : time;
}

QString paytm_product(ProductType product) {
    return product == ProductType::Delivery ? QStringLiteral("C")
           : product == ProductType::Margin ? QStringLiteral("M")
                                            : QStringLiteral("I");
}

QString paytm_product_name(const QString& code) {
    static const QHash<QString, QString> kNames{{"C", "CNC"}, {"I", "MIS"}, {"M", "NRML"}, {"V", "CO"}, {"B", "BO"}};
    return kNames.value(code, code);
}

QString paytm_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("B") : QStringLiteral("S");
}

double paytm_price(double price, const Instrument& listing) {
    return tick_price_text(price, listing.tick_size).toDouble();
}

// Why Paytm trades no such thing through its API; empty when it does.
QString paytm_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX) // its number is another company's as a share
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (product != ProductType::Intraday && product != ProductType::Delivery && product != ProductType::Margin)
        return QStringLiteral("Paytm Money takes MIS, CNC and NRML orders here, but no MTF, bracket or cover orders.");
    if (product == ProductType::Delivery && paytm_is_contract(listing))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    if (product == ProductType::Margin && !paytm_is_contract(listing))
        return QStringLiteral("Margin (NRML) is for futures and options. Shares are Delivery (CNC) or Intraday (MIS).");
    return {};
}

// The type and the prices of an order.
void paytm_put_terms(QJsonObject& body, OrderType type, double price, double stop_price, const Instrument& listing) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const bool limit = type == OrderType::Limit || type == OrderType::StopLossLimit;
    body["order_type"] = stop ? (limit ? "SL" : "SLM") : (limit ? "LMT" : "MKT");
    body["price"] = limit ? paytm_price(price, listing) : 0;
    if (stop)
        body["trigger_price"] = paytm_price(stop_price, listing);
    else
        body.remove("trigger_price");
}

QString paytm_order_state(const QJsonObject& order) {
    // "O-Pending": an after-market order. "Pending" is in the exchange's book, or waits for its trigger.
    const QString word = paytm_text(order, "status").toLower();
    QString state = order_state(word.startsWith(QLatin1String("o-")) ? word.mid(2) : word);
    if (state == QLatin1String("pending") && !word.startsWith(QLatin1String("o-")))
        state = paytm_text(order, "order_type").startsWith(QLatin1String("SL")) ? QStringLiteral("trigger_pending")
                                                                                : QStringLiteral("open");
    if (state == QLatin1String("open")) { // or a word that is not known; there is a second one for the reader
        const QString shown = paytm_text(order, "display_status").toLower();
        const QString other = shown == QLatin1String("successful") ? QStringLiteral("filled") : order_state(shown);
        if (order_is_done(other))
            state = other;
    }
    return !order_is_done(state) && paytm_num(order, "traded_qty") > 0 ? QStringLiteral("partial") : state;
}

} // namespace

QMap<QString, QString> PaytmBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"x-jwt-token", creds.access_token}, {"Accept", "application/json"}};
}

ApiResponse<QJsonObject> PaytmBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                          const QJsonObject& body) const {
    const auto send = [&] {
        return BrokerHttp::instance().send(QLatin1String(method), QLatin1String(base_url()) + path,
                                           body.isEmpty() ? QByteArray()
                                                          : QJsonDocument(body).toJson(QJsonDocument::Compact),
                                           QStringLiteral("application/json"), auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    for (int pause = 1; pause <= 2 && resp.status_code == 429; ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send();
    }
    if (paytm_ok(resp))
        return {true, resp.json};
    const QString reason = paytm_reason(resp);
    return {false, std::nullopt, resp.status_code == 401 ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> PaytmBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success && !paytm_nothing_there(answer.error))
        return {false, std::nullopt, answer.error};
    return {true, answer.data.value_or(QJsonObject()).value("data").toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse PaytmBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                  const QString& auth_code) {
    const QUrlQuery address(QUrl(auth_code.trimmed()));
    QString request_token = auth_code.trimmed();
    for (const char* key : {"requestToken", "request_token"}) {
        if (address.hasQueryItem(QLatin1String(key)))
            request_token = address.queryItemValue(QLatin1String(key), QUrl::FullyDecoded);
    }
    const auto resp = BrokerHttp::instance().post_json(
        QLatin1String(base_url()) + "/accounts/v2/gettoken",
        {{"api_key", api_key.trimmed()}, {"api_secret_key", api_secret.trimmed()}, {"request_token", request_token}});
    const QString token = paytm_text(resp.json, "access_token");
    if (token.isEmpty()) {
        const QString reason = paytm_reason(resp);
        LOG_ERROR(kPaytmTag, logf("Broker sign-in failed", {{"broker", kPaytmId}, {"error", reason}}));
        return {.success = false, .error = reason};
    }
    LOG_INFO(kPaytmTag, logf("Broker sign-in succeeded", {{"broker", kPaytmId}}));
    const QJsonObject extra{{"feed_token", paytm_text(resp.json, "public_access_token")}};
    return {.success = true,
            .access_token = token,
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 next_ist_flush_epoch(0, 0))};
}

// ── Orders ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonObject> PaytmBroker::order_row(const BrokerCredentials& creds, const QString& order_id) const {
    const auto book = rows(creds, "/orders/v1/user/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    for (const QJsonValue& row : *book.data) {
        if (paytm_text(row.toObject(), "order_no") != order_id)
            continue;
        const QString product = paytm_text(row.toObject(), "product");
        if (product == QLatin1String("V") || product == QLatin1String("B"))
            return {false, std::nullopt, "Change or cancel a cover or bracket order in Paytm Money's own app."};
        return {true, row.toObject()};
    }
    return {false, std::nullopt, "Paytm Money has no order " + order_id + " today."};
}

QString PaytmBroker::find_order(const BrokerCredentials& creds, const QJsonObject& body, const QDateTime& sent) const {
    QStringList found;
    for (const QJsonValue& row : rows(creds, "/orders/v1/user/orders").data.value_or(QJsonArray())) {
        const QJsonObject o = row.toObject();
        const auto same = [&](const char* key) { return paytm_text(o, key) == paytm_text(body, key); };
        const QDateTime time = QDateTime::fromString(paytm_iso_time(paytm_text(o, "order_date_time")), Qt::ISODate);
        if (same("exchange") && same("security_id") && same("txn_type") && same("product") && same("order_type") &&
            paytm_num(o, "quantity") == paytm_num(body, "quantity") &&
            paytm_num(o, "price") == paytm_num(body, "price") && time >= sent)
            found << paytm_text(o, "order_no");
    }
    return found.size() == 1 ? found.first() : QString();
}

OrderPlaceResponse PaytmBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kPaytmId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kPaytmId, kPaytmName)};
    if (const QString problem = paytm_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Paytm Money takes DAY and IOC orders here, not " + validity + '.'};

    QJsonObject body{{"txn_type", paytm_side(order.side)},
                     {"exchange", listing->brexchange},
                     {"segment", paytm_segment(*listing)},
                     {"product", paytm_product(order.product_type)},
                     {"security_id", listing->broker_token},
                     {"quantity", qRound64(order.quantity)},
                     {"validity", validity},
                     {"off_mkt_flag", order.amo ? "true" : "false"},
                     {"source", "N"}};
    paytm_put_terms(body, order.order_type, order.price, order.stop_price, *listing);
    const QDateTime sent = QDateTime::currentDateTimeUtc().addSecs(-30); // its clock may be behind
    const auto answer = ask(creds, "POST", "/orders/v1/place/regular", body);
    QString order_id =
        paytm_text(answer.data.value_or(QJsonObject()).value("data").toArray().at(0).toObject(), "order_no");
    // An order has no reference of ours in it. After an answer that got lost, one like it that came in
    // just then is this one.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error)))
        order_id = find_order(creds, body, sent);
    if (!order_id.isEmpty())
        return {true, order_id};
    return {false,
            {},
            answer.success ? "Paytm Money gave no number for the order: outcome unknown. Look in the order book."
                           : answer.error};
}

OrderPlaceResponse PaytmBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kPaytmId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kPaytmId, kPaytmName));
    const auto now = order_row(creds, change.now.order_id);
    if (!now.success || !now.data)
        return refuse(now.error);
    // The quantity has to be repeated, and whether it means the whole order or its open part, it does not say.
    if (paytm_num(*now.data, "traded_qty") > 0)
        return refuse(
            "This order is partly filled and cannot be changed. Cancel what is left of it and place a new one.");
    QJsonObject body{{"source", "N"}, {"quantity", qRound64(change.quantity)}};
    for (const char* key : {"txn_type", "exchange", "segment", "product", "security_id", "validity", "off_mkt_flag",
                            "mkt_type", "order_no", "serial_no", "group_id"})
        body.insert(QLatin1String(key), now.data->value(QLatin1String(key)));
    paytm_put_terms(body, change.type, change.price, change.stop_price, *listing);
    const auto answer = ask(creds, "POST", "/orders/v1/modify/regular", body);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString order_id = paytm_text(answer.data->value("data").toArray().at(0).toObject(), "order_no");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id};
}

ApiResponse<QJsonObject> PaytmBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto now = order_row(creds, order_id);
    if (!now.success || !now.data)
        return now;
    QJsonObject body{{"source", "N"}};
    for (const char* key :
         {"txn_type", "exchange", "segment", "product", "security_id", "quantity", "validity", "order_type", "price",
          "trigger_price", "off_mkt_flag", "mkt_type", "order_no", "serial_no", "group_id"})
        body.insert(QLatin1String(key), now.data->value(QLatin1String(key)));
    return ask(creds, "POST", "/orders/v1/cancel/regular", body);
}

ApiResponse<QVector<BrokerOrderInfo>> PaytmBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/orders/v1/user/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = paytm_app_name(o);
        const auto side = order_side_from_str(paytm_text(o, "txn_type"));
        const QString type = paytm_text(o, "order_type");
        const auto known_type = order_type_from_str(type);
        const QString reason = paytm_text(o, "reason_description");
        BrokerOrderInfo info;
        info.order_id = paytm_text(o, "order_no");
        if (const QString number = paytm_text(o, "exch_order_no"); number != QLatin1String("0"))
            info.exchange_order_id = number;
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = side ? QLatin1String(order_side_str(*side)) : paytm_text(o, "txn_type");
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = paytm_product_name(paytm_text(o, "product"));
        info.quantity = paytm_num(o, "quantity");
        info.price = paytm_num(o, "price");
        info.trigger_price = info.stop_price = paytm_num(o, "trigger_price");
        info.filled_qty = paytm_num(o, "traded_qty");
        info.avg_price = paytm_num(o, "avg_traded_price");
        info.status = paytm_order_state(o);
        info.timestamp = paytm_iso_time(paytm_text(o, "order_date_time"));
        if (reason != QLatin1String("CONFIRMED"))
            info.message = reason;
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> PaytmBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/orders/v1/user/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> all;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(paytm_text(o, "txn_type"));
        const double filled = paytm_num(o, "traded_qty");
        if (!(filled > 0) || !side)
            continue;
        const QString order_id = paytm_text(o, "order_no"), leg = paytm_text(o, "leg_no");
        const QString key = order_id + '/' + leg;
        QVector<BrokerFill> fills;
        {
            QMutexLocker lock(&mutex_);
            fills = fills_.value(key);
        }
        double known = 0;
        for (const BrokerFill& fill : std::as_const(fills))
            known += fill.quantity;
        if (known != filled) {
            const QUrlQuery query{{"order_no", order_id}, {"leg_no", leg}, {"segment", paytm_text(o, "segment")}};
            const auto trades = rows(creds, "/orders/v1/trade-details?" + query.toString(QUrl::FullyEncoded));
            if (!trades.success)
                return {false, std::nullopt, trades.error};
            const ListingName name = paytm_app_name(o);
            fills.clear();
            for (const QJsonValue& trade : *trades.data) {
                const QJsonObject t = trade.toObject();
                BrokerFill fill;
                fill.fill_id = paytm_text(t, "trade_no");
                fill.order_id = order_id;
                fill.symbol = name.symbol;
                fill.exchange = name.exchange;
                fill.product_type = paytm_product_name(paytm_text(o, "product"));
                fill.side = *side;
                fill.quantity = paytm_num(t, "quantity");
                fill.price = paytm_num(t, "traded_price");
                fill.timestamp = paytm_iso_time(paytm_text(t, "exch_trade_time"));
                fills.append(fill);
            }
            QMutexLocker lock(&mutex_);
            if (fills_.size() > 5000)
                fills_.clear();
            fills_.insert(key, fills);
        }
        all += fills;
    }
    return {true, all};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> PaytmBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/orders/v1/position");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        const double booked = paytm_num(o, "realised_profit");
        BrokerPosition p;
        p.quantity = paytm_num(o, "net_qty");
        if (p.quantity == 0 && booked == 0)
            continue;
        const ListingName name = paytm_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = paytm_product_name(paytm_text(o, "product"));
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        p.avg_price = paytm_num(o, p.quantity < 0 ? "sell_avg" : "buy_avg");
        if (!(p.avg_price > 0))
            p.avg_price = paytm_num(o, "cost_price");
        p.ltp = paytm_num(o, "last_traded_price");
        p.multiplier = 1; // shares and pieces of contracts
        p.pnl = booked;
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0) {
            p.pnl += (p.ltp - p.avg_price) * p.quantity;
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        }
        // Nothing in it is older than today, and what is open has a price.
        if (paytm_num(o, "tot_buy_qty_cf") == 0 && paytm_num(o, "tot_sell_qty_cf") == 0 &&
            (p.quantity == 0 || (p.ltp > 0 && p.avg_price > 0)))
            p.day_pnl = p.pnl;
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> PaytmBroker::get_holdings(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/holdings/v1/get-user-holdings-data");
    if (!answer.success && !paytm_nothing_there(answer.error))
        return {false, std::nullopt, answer.error};
    const QJsonArray list = answer.data.value_or(QJsonObject()).value("data").toObject().value("results").toArray();
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : list) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        // With what was sold today, by the names of the fields beside it: "utilized_quantity" and
        // "remaining_quantity" make it up.
        h.quantity = paytm_num(o, "quantity");
        if (h.quantity == 0)
            continue;
        // "exchange" is "ALL" for a share that is on both; it has its number and its ticker for each.
        const bool nse = !paytm_text(o, "nse_security_id").isEmpty();
        const ListingName name =
            app_name(paytm_text(o, nse ? "nse_symbol" : "bse_symbol"), nse ? "NSE" : "BSE", kPaytmId,
                     paytm_text(o, nse ? "nse_security_id" : "bse_security_id").toLongLong());
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = paytm_num(o, "cost_price");
        h.ltp = paytm_num(o, "last_traded_price");
        h.prev_close = paytm_num(o, "pc");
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

ApiResponse<BrokerFunds> PaytmBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/accounts/v1/funds/summary?config=false");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject summary = answer.data->value("data").toObject().value("funds_summary").toObject();
    BrokerFunds funds;
    funds.available_balance =
        paytm_num(summary, summary.contains("available_cash") ? "available_cash" : "trade_balance");
    funds.used_margin = paytm_num(summary, "utilised_amount");
    funds.collateral = paytm_num(summary, "collaterals");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = summary;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> PaytmBroker::live_prices(const BrokerCredentials& creds,
                                                                  const QVector<Instrument>& listings) {
    QHash<QString, QJsonObject> found;
    QVector<Instrument> missing = listings;
    for (int attempt = 0; attempt < 2 && !missing.isEmpty(); ++attempt) {
        QStringList preferences; // "NSE:2885:EQUITY"
        {
            QMutexLocker lock(&mutex_);
            for (const Instrument& listing : std::as_const(missing)) {
                const QString number = listing.brexchange + ':' + listing.broker_token;
                const char* kind = listing.instrument_type == InstrumentType::INDEX ? "INDEX"
                                   : listing.instrument_type == InstrumentType::FUT ? "FUTURE"
                                   : paytm_is_contract(listing)                     ? "OPTION"
                                   : traded_funds_.contains(number)                 ? "ETF"
                                                                                    : "EQUITY";
                preferences << number + ':' + QLatin1String(kind);
            }
        }
        const auto answer = rows(creds, "/data/v1/price/live?mode=FULL&pref=" +
                                            QString::fromUtf8(QUrl::toPercentEncoding(preferences.join(','))));
        if (!answer.success)
            return {false, std::nullopt, answer.error};
        for (const QJsonValue& row : *answer.data) {
            if (row.toObject().value("found").toBool(true))
                found.insert(paytm_text(row.toObject(), "security_id"), row.toObject());
        }
        // No share: perhaps a traded fund, which the instrument list does not tell from one.
        QVector<Instrument> funds;
        QMutexLocker lock(&mutex_);
        for (const Instrument& listing : std::as_const(missing)) {
            const QString number = listing.brexchange + ':' + listing.broker_token;
            if (found.contains(listing.broker_token) || listing.instrument_type != InstrumentType::EQ ||
                traded_funds_.remove(number))
                continue;
            traded_funds_.insert(number);
            funds.append(listing);
        }
        missing = funds;
    }
    return {true, found};
}

static QVector<DepthLevel> paytm_levels(const QJsonObject& price, const char* side) {
    QVector<DepthLevel> levels;
    const QJsonArray rows = price.value("depth").toObject().value(QLatin1String(side)).toArray();
    for (const QJsonValue& row : rows) {
        const QJsonObject o = row.toObject();
        if (const double p = paytm_num(o, "price"); p > 0)
            levels.append({p, qRound(paytm_num(o, "quantity")), qRound(paytm_num(o, "orders"))});
    }
    return levels;
}

ApiResponse<QVector<BrokerQuote>> PaytmBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    QVector<BrokerQuote> quotes;
    QString error;
    QVector<QuoteTarget> rest = quote_targets(symbols, kPaytmId);
    while (!rest.isEmpty()) {
        // The answer names an instrument by its number alone, so one number may come up once a call.
        QHash<QString, QString> places; // of the numbers in this call
        QVector<Instrument> asked;
        QVector<QuoteTarget> now, later;
        for (const QuoteTarget& t : std::as_const(rest)) {
            const bool known = places.contains(t.listing.broker_token);
            const bool fits =
                known ? places.value(t.listing.broker_token) == t.listing.exchange : asked.size() < kPaytmQuotesPerCall;
            (fits ? now : later).append(t);
            if (fits && !known) {
                places.insert(t.listing.broker_token, t.listing.exchange);
                asked.append(t.listing);
            }
        }
        rest = later;
        const auto prices = live_prices(creds, asked);
        if (!prices.success) {
            error = prices.error;
            continue;
        }
        for (const QuoteTarget& t : std::as_const(now)) {
            const QJsonObject o = prices.data->value(t.listing.broker_token);
            const QJsonObject ohlc = o.value("ohlc").toObject();
            const QVector<DepthLevel> bids = paytm_levels(o, "buy"), asks = paytm_levels(o, "sell");
            BrokerQuote quote;
            quote.ltp = paytm_num(o, "last_price");
            if (!(quote.ltp > 0))
                continue;
            quote.open = paytm_num(ohlc, "open");
            quote.high = paytm_num(ohlc, "high");
            quote.low = paytm_num(ohlc, "low");
            quote.close = paytm_num(ohlc, "close"); // of the previous session
            quote.volume = paytm_num(o, "volume_traded");
            quote.oi = qRound64(paytm_num(o, "oi"));
            if (const double before = quote.oi - paytm_num(o, "change_oi"); before > 0)
                quote.oi_change_pct = paytm_num(o, "change_oi") / before * 100.0;
            if (const qint64 seconds = o.value("last_trade_time").toInteger(); seconds > 0)
                quote.timestamp = (seconds + 315532800) * 1000; // counted from 1980
            if (!bids.isEmpty()) {
                quote.bid = bids.first().price;
                quote.bid_size = bids.first().quantity;
            }
            if (!asks.isEmpty()) {
                quote.ask = asks.first().price;
                quote.ask_size = asks.first().quantity;
            }
            quotes.append(t.named(quote));
        }
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> PaytmBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kPaytmId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kPaytmId, kPaytmName)};
    const auto prices = live_prices(creds, {*listing});
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    if (prices.data->isEmpty())
        return {false, std::nullopt, "Paytm Money has no prices of " + listing->symbol + " now."};
    const QJsonObject price = prices.data->value(listing->broker_token);
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = paytm_levels(price, "buy");
    depth.asks = paytm_levels(price, "sell");
    depth.ltp = paytm_num(price, "last_price");
    depth.volume = paytm_num(price, "volume_traded");
    depth.oi = paytm_num(price, "oi");
    return {true, depth};
}

// "FUTIDX", "OPTSTK": whether a contract is on an index or on a share.
static QString paytm_contract_kind(const Instrument& listing) {
    const QString index =
        listing.exchange == QLatin1String("BFO") ? QStringLiteral("BSE_INDEX") : QStringLiteral("NSE_INDEX");
    return (listing.instrument_type == InstrumentType::FUT ? QStringLiteral("FUT") : QStringLiteral("OPT")) +
           (broker_listing(listing.name, index, kPaytmId) ? QStringLiteral("IDX") : QStringLiteral("STK"));
}

ApiResponse<QVector<BrokerCandle>> PaytmBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    static const QHash<QString, int> kDaysPerRequest{{"1", 5}, {"D", 365}};
    const auto listing = broker_listing(symbol, {}, kPaytmId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kPaytmId, kPaytmName)};
    const bool future = listing->instrument_type == InstrumentType::FUT;
    if (paytm_is_contract(*listing) && !future)
        return {false, std::nullopt, "Paytm Money gives no price history of options."};
    const bool index = listing->instrument_type == InstrumentType::INDEX;

    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        QUrlQuery query{{"symbol", future ? listing->name : listing->brsymbol},
                        {"exchange", listing->brexchange},
                        {"instType", future  ? paytm_contract_kind(*listing)
                                     : index ? "INDEX"
                                             : "EQUITY"},
                        {"interval", size == QLatin1String("D") ? "DAY" : "MINUTE"},
                        {"fromDate", from.toString(QStringLiteral("yyyy-MM-dd"))},
                        {"toDate", to.toString(QStringLiteral("yyyy-MM-dd"))},
                        {"cont", "false"}};
        if (future)
            query.addQueryItem("expiry", norm::expiry_date(listing->expiry).toString(Qt::ISODate));
        const auto list = rows(creds, "/data/v1/price-charts/sym?" + query.toString(QUrl::FullyEncoded));
        if (!list.success)
            return list.error;
        const qsizetype before = bars.size();
        for (const QJsonValue& row : *list.data) { // time, open, high, low, close, volume
            const auto at = [&row](int i) { return row.toArray().at(i).toVariant().toString(); };
            // Seconds, milliseconds or "2022-02-10T09:15:00": its clients do not say which
            const qint64 number = at(0).toLongLong();
            QDateTime time =
                QDateTime::fromMSecsSinceEpoch(number < 100'000'000'000 ? number * 1000 : number, ist_zone());
            if (number <= 0)
                time = QDateTime(QDate::fromString(at(0).left(10), Qt::ISODate),
                                 QTime::fromString(at(0).mid(11, 8), Qt::ISODate), ist_zone());
            if (size == QLatin1String("D"))
                time = QDateTime(time.date(), QTime(0, 0), ist_zone());
            if (time.isValid() && at(4).toDouble() > 0)
                bars.append({time.toMSecsSinceEpoch(), at(1).toDouble(), at(2).toDouble(), at(3).toDouble(),
                             at(4).toDouble(), at(5).toDouble()});
        }
        return bars.size() > before || list.data->isEmpty() ? QString() : "Paytm Money gave no readable price history.";
    };
    return fetch_bars({kPaytmName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> PaytmBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kPaytmId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kPaytmId, kPaytmName)};
    if (const QString problem = paytm_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const QUrlQuery query{{"source", "N"},
                          {"exchange", listing->brexchange},
                          {"segment", paytm_segment(*listing)},
                          {"security_id", listing->broker_token},
                          {"txn_type", paytm_side(order.side)},
                          {"quantity", QString::number(qRound64(order.quantity))},
                          {"price", tick_price_text(order.price, listing->tick_size)},
                          {"product", paytm_product(order.product_type)},
                          {"trigger_price", tick_price_text(order.stop_price, listing->tick_size)}};
    const auto answer = ask(creds, "GET", "/margin/v1/order/calculator?" + query.toString(QUrl::FullyEncoded));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->value("data").toObject();
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = paytm_num(o, "t_total_margin");
    margin.var_margin = paytm_num(o, "t_var_margin");
    margin.additional = paytm_num(o, "t_span_margin") + paytm_num(o, "t_exposure_margin");
    if (!(margin.total > 0))
        return {false, std::nullopt, "Paytm Money gave no margin."};
    margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

ApiResponse<BasketMargin> PaytmBroker::get_basket_margins(const BrokerCredentials& creds,
                                                          const QVector<UnifiedOrder>& orders) {
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kPaytmId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kPaytmId, kPaytmName)};
        if (const QString problem = paytm_trade_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        legs.append(QJsonObject{
            {"exchange", listing->brexchange},
            {"segment", paytm_segment(*listing)},
            {"security_id", listing->broker_token},
            {"txn_type", paytm_side(order.side)},
            {"quantity", QString::number(qRound64(order.quantity))},
            {"strike_price", norm::format_strike(listing->strike)},
            {"trigger_price", tick_price_text(order.stop_price, listing->tick_size)},
            {"instrument", paytm_is_contract(*listing) ? paytm_contract_kind(*listing) : QStringLiteral("EQUITY")}});
    }
    const auto answer = ask(creds, "POST", "/margin/v1/scrips/calculator", {{"source", "N"}, {"margin_list", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject total = answer.data->value("data").toObject().value("marginTotal").toObject();
    BasketMargin basket;
    basket.final_margin = paytm_num(total, "t_total_margin");
    basket.initial_margin = basket.final_margin + paytm_num(total, "t_spread_benefit");
    if (!(basket.final_margin > 0))
        return {false, std::nullopt, "Paytm Money gave no margin."};
    return {true, basket};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

static GttOrder paytm_trigger_order(const QJsonObject& o) {
    const ListingName name = paytm_app_name(o);
    GttOrder order;
    order.gtt_id = paytm_text(o, "id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.type = paytm_text(o, "trigger_type") == QLatin1String("OCO") ? GttOrderType::OCO : GttOrderType::Single;
    order.last_price = paytm_num(o, "set_price");
    order.created_at = paytm_iso_time(paytm_text(o, "created_at"));
    order.updated_at = paytm_iso_time(paytm_text(o, "updated_at"));
    // Each leg has a state, and the order had one before it could have two legs.
    QStringList states{paytm_text(o, "status")};
    const QJsonArray legs = o.value("transaction_details").toArray();
    for (const QJsonValue& row : legs) {
        const QJsonObject leg = row.toObject();
        GttTrigger trigger;
        trigger.trigger_price = paytm_num(leg, "trigger_price");
        trigger.limit_price = paytm_num(leg, "limit_price");
        trigger.order_type = trigger.limit_price > 0 ? OrderType::Limit : OrderType::Market;
        trigger.quantity = paytm_num(leg, "quantity");
        trigger.side = order_side_from_str(paytm_text(o, "transaction_type")).value_or(OrderSide::Buy);
        trigger.product = product_from_broker_str(paytm_text(o, "product_type"));
        // The stop first, whatever the order here
        if (paytm_text(leg, "sub_type") == QLatin1String("STOPLOSS"))
            order.triggers.prepend(trigger);
        else
            order.triggers.append(trigger);
        states << paytm_text(leg, "status");
    }
    const auto any = [&states](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(),
                           [&states](const char* word) { return states.contains(QLatin1String(word)); });
    };
    order.status = any({"TRIGGERED", "NOTIFIED"}) ? QStringLiteral("triggered")
                   : any({"ACTIVE", "CREATED"})   ? QStringLiteral("active")
                   : any({"EXPIRED"})             ? QStringLiteral("expired")
                   : any({"DELETED"})             ? QStringLiteral("cancelled")
                                                  : QStringLiteral("active");
    return order;
}

QJsonObject PaytmBroker::trigger_terms(const BrokerCredentials& creds, const GttOrder& order, QString& problem) {
    const auto listing = broker_listing(order.symbol, order.exchange, kPaytmId);
    if (!listing) {
        problem = no_listing_reason(order.symbol, order.exchange, kPaytmId, kPaytmName);
        return {};
    }
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1)) {
        problem = QStringLiteral("A trigger order has one leg, a pair has two.");
        return {};
    }
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    problem =
        first.product == ProductType::Intraday
            ? QStringLiteral("Paytm Money's trigger orders are for CNC and NRML here. Use a stop-loss order for MIS.")
            : paytm_trade_problem(*listing, first.product);
    if (problem.isEmpty() && pair && (first.side != OrderSide::Sell || last.side != OrderSide::Sell))
        problem = QStringLiteral("Paytm Money's pairs of a stop and a target are for selling only.");
    if (!problem.isEmpty())
        return {};

    double last_price = order.last_price;
    if (!(last_price > 0)) {
        const auto price = live_prices(creds, {*listing});
        last_price =
            paytm_num(price.data.value_or(QHash<QString, QJsonObject>()).value(listing->broker_token), "last_price");
        if (!(last_price > 0)) {
            problem =
                "Paytm Money wants the last price with a trigger order, and gives none of " + listing->symbol + '.';
            return {};
        }
    }
    QJsonArray legs;
    for (const GttTrigger& trigger : order.triggers) {
        const bool limit = trigger.limit_price > 0;
        QJsonObject leg{{"trigger_price", tick_price_text(trigger.trigger_price, listing->tick_size)},
                        {"order_type", limit ? "LMT" : "MKT"},
                        {"limit_price", limit ? tick_price_text(trigger.limit_price, listing->tick_size) : "0"},
                        {"quantity", qRound64(trigger.quantity)}};
        if (pair) // whoever sells has the stop below the target
            leg["sub_type"] =
                trigger.trigger_price == std::min(first.trigger_price, last.trigger_price) ? "STOPLOSS" : "TARGET";
        legs.append(leg);
    }
    return {{"segment", paytm_segment(*listing)},
            {"exchange", listing->brexchange},
            {"security_id", listing->broker_token},
            {"product_type", paytm_product(first.product)},
            {"set_price", tick_price_text(last_price, listing->tick_size)},
            {"transaction_type", paytm_side(first.side)},
            {"trigger_type", pair ? "OCO" : "SINGLE"},
            {"transaction_details", legs}};
}

GttPlaceResponse PaytmBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    QString problem;
    const QJsonObject terms = trigger_terms(creds, order, problem);
    if (!problem.isEmpty())
        return {false, {}, problem};
    const auto answer = ask(creds, "POST", "/gtt/v2/gtt", terms);
    if (!answer.success || !answer.data)
        return {false, {}, answer.error};
    const QString id = paytm_text(answer.data->value("data").toObject(), "id");
    if (id.isEmpty())
        return {false, {}, "Paytm Money gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<GttOrder> PaytmBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "GET", "/gtt/v2/gtt/" + gtt_id);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, paytm_trigger_order(answer.data->value("data").toObject())};
}

ApiResponse<QVector<GttOrder>> PaytmBroker::gtt_list(const BrokerCredentials& creds) {
    QVector<GttOrder> orders;
    // Without a state it lists the active and the triggered ones. New ones are neither for a few seconds.
    for (const char* query : {"", "?status=CREATED"}) {
        const auto answer = ask(creds, "GET", QStringLiteral("/gtt/v2/gtt") + QLatin1String(query));
        if (!answer.success && !paytm_nothing_there(answer.error))
            return {false, std::nullopt, answer.error};
        for (const QJsonValue& row :
             answer.data.value_or(QJsonObject()).value("data").toObject().value("gtts").toArray())
            orders.append(paytm_trigger_order(row.toObject()));
    }
    return {true, orders};
}

ApiResponse<GttOrder> PaytmBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                              const GttOrder& updated) {
    const auto now = ask(creds, "GET", "/gtt/v2/gtt/" + gtt_id);
    if (!now.success)
        return {false, std::nullopt, now.error};
    QString problem;
    const QJsonObject terms = trigger_terms(creds, updated, problem);
    if (!problem.isEmpty())
        return {false, std::nullopt, problem};
    const QJsonObject is = now.data->value("data").toObject();
    for (const char* key : {"exchange", "security_id", "product_type", "transaction_type", "trigger_type"}) {
        if (paytm_text(is, key) != paytm_text(terms, key))
            return {false, std::nullopt,
                    "Paytm Money changes the prices and the quantity of a trigger order, nothing else."};
    }
    // The legs of a pair have numbers of their own.
    QHash<QString, QJsonValue> numbers;
    for (const QJsonValue& leg : is.value("transaction_details").toArray())
        numbers.insert(paytm_text(leg.toObject(), "sub_type"), leg.toObject().value("id"));
    QJsonArray legs;
    for (const QJsonValue& row : terms.value("transaction_details").toArray()) {
        QJsonObject leg = row.toObject();
        if (leg.contains("sub_type"))
            leg["id"] = numbers.value(paytm_text(leg, "sub_type"));
        legs.append(leg);
    }
    const auto answer = ask(creds, "PUT", "/gtt/v2/gtt/" + gtt_id,
                            {{"set_price", terms.value("set_price")},
                             {"transaction_type", terms.value("transaction_type")},
                             {"trigger_type", terms.value("trigger_type")},
                             {"transaction_details", legs}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    const QString id = paytm_text(answer.data->value("data").toObject(), "id");
    order.gtt_id = id.isEmpty() ? gtt_id : id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> PaytmBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    return ask(creds, "DELETE", "/gtt/v1/gtt/" + gtt_id); // for either version
}

} // namespace fincept::trading

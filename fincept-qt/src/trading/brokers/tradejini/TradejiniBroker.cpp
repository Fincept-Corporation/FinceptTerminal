// TradejiniBroker — Tradejini's API, https://developer.tradejini.com/docs
//
// BrokerCredentials: api_key of the app, api_secret = the account's password, access_token = the
// session of 24 hours, additional_data = JSON {token_expires_at, totp: the authenticator's secret, if given}.

#include "trading/brokers/tradejini/TradejiniBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/TotpEntry.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QThread>
#include <QUrl>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kTradejiniTag = "TradejiniBroker";
const QString kTradejiniId = QStringLiteral("tradejini");
const QString kTradejiniName = QStringLiteral("Tradejini");
const QString kTradejiniOrders = QStringLiteral("/api/oms/orders?symDetails=true");
const QString kTradejiniTriggers = QStringLiteral("/api/oms/orders/gtt");
constexpr int kTradejiniDaysPerRequest = 30;

QString tradejini_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double tradejini_num(const QJsonObject& row, const char* key) {
    return tradejini_text(row, key).toDouble();
}

// QUrlQuery leaves a "+" as it is, which a server reads as a space. Passwords have them.
QByteArray tradejini_form(const QMap<QString, QString>& fields) {
    QByteArrayList pairs;
    for (auto it = fields.begin(); it != fields.end(); ++it)
        pairs << it.key().toLatin1() + '=' + QUrl::toPercentEncoding(it.value());
    return pairs.join('&');
}

QString tradejini_query(const char* path, const QMap<QString, QString>& fields) {
    return QLatin1String(path) + QLatin1Char('?') + QString::fromLatin1(tradejini_form(fields));
}

QString tradejini_reason(const BrokerHttpResponse& resp) {
    switch (resp.status_code) { // its own words are "Unauthorized" and "Forbidden"
        case 401:
            return "Tradejini: the session has ended, or your internet address is not the one registered with your app "
                   "at developer.tradejini.com.";
        case 403:
            return "Tradejini does not allow this. Is your internet address registered with your app at "
                   "developer.tradejini.com?";
        case 429:
            return kTradejiniName + ": too many requests at once. Try again in a minute.";
        default:
            break;
    }
    for (const QString& text :
         {tradejini_text(resp.json, "msg"), tradejini_text(resp.json.value("d").toObject(), "msg")}) {
        if (!text.isEmpty())
            return text;
    }
    return resp.error.isEmpty() ? kTradejiniName + " gave no readable answer: outcome unknown." : resp.error;
}

// Whatever is asked next fails alike: it is not about the one instrument.
bool tradejini_ask_no_more(const QString& error) {
    return error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) || error.contains(QLatin1String("too many requests")) ||
           answer_lost(error);
}

bool tradejini_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

// What a row of one of its books is about.
struct TradejiniSubject {
    QString symbol;
    QString exchange;
    double lot = 1; // its books count commodities in lots
};

TradejiniSubject tradejini_subject(const QJsonObject& row) {
    const QString id = tradejini_text(row, "symId");
    if (const auto listing = broker_listing(id, {}, kTradejiniId))
        return {listing->symbol, listing->exchange,
                listing->exchange == QLatin1String("MCX") ? static_cast<double>(listing->lot_size) : 1.0};
    const QJsonObject sym = row.value("sym").toObject(); // no longer in the list
    const QString symbol = tradejini_text(sym, "tradSymbol");
    return {symbol.isEmpty() ? id : symbol, app_exchange(tradejini_text(sym, "exchange")),
            tradejini_text(sym, "exchange") == QLatin1String("MCX") ? std::max(1.0, tradejini_num(sym, "lot")) : 1.0};
}

QString tradejini_iso_time(const QString& text) {
    return ist_iso_time(text, QStringLiteral("dd-MM-yyyy HH:mm:ss"));
}

QString tradejini_product(ProductType product) {
    return product == ProductType::Delivery ? QStringLiteral("delivery")
           : product == ProductType::Margin ? QStringLiteral("normal")
                                            : QStringLiteral("intraday");
}

QString tradejini_product_name(const QString& word) {
    static const QHash<QString, QString> kNames{
        {"delivery", "CNC"}, {"intraday", "MIS"}, {"normal", "NRML"}, {"cover", "CO"}, {"bracket", "BO"}};
    return kNames.value(word, word);
}

// Why Tradejini trades no such thing here; empty when it does.
QString tradejini_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (product != ProductType::Intraday && product != ProductType::Delivery && product != ProductType::Margin)
        return QStringLiteral("Tradejini takes MIS, CNC and NRML orders here, but no MTF, bracket or cover orders.");
    if (product == ProductType::Delivery && tradejini_is_contract(listing))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    if (product == ProductType::Margin && !tradejini_is_contract(listing))
        return QStringLiteral("Margin (NRML) is for futures and options. Shares are Delivery (CNC) or Intraday (MIS).");
    // Its order call wants units, its position book counts lots: the wrong one is an order of 100 lots.
    if (listing.exchange == QLatin1String("MCX") && listing.lot_size > 1)
        return QStringLiteral("Tradejini does not say clearly whether its orders count %1 in lots or in units, and the "
                              "wrong one would be a far bigger order. Trade it in CubePlus.")
            .arg(listing.symbol);
    return {};
}

// The type, the quantity and the prices of an order.
QMap<QString, QString> tradejini_terms(const Instrument& listing, OrderType type, double quantity, double price,
                                       double stop_price) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const bool limit = type == OrderType::Limit || type == OrderType::StopLossLimit;
    QMap<QString, QString> terms{{"symId", listing.brsymbol},
                                 {"qty", QString::number(qRound64(quantity))},
                                 {"type", stop ? (limit ? "stoplimit" : "stopmarket") : (limit ? "limit" : "market")}};
    if (limit)
        terms["limitPrice"] = tick_price_text(price, listing.tick_size);
    else
        terms["mktProt"] = "2"; // per cent beyond the last price: how far a market order may go
    if (stop)
        terms["trigPrice"] = tick_price_text(stop_price, listing.tick_size);
    return terms;
}

QString tradejini_order_state(const QJsonObject& order) {
    const QString state = order_state(tradejini_text(order, "status"));
    if (order_is_done(state))
        return state;
    if (tradejini_num(order, "fillQty") > 0)
        return QStringLiteral("partial");
    const bool waits = order.value("amo").toVariant().toBool() && tradejini_text(order, "exchOrderId").isEmpty();
    return waits ? QStringLiteral("pending") : state;
}

} // namespace

QMap<QString, QString> TradejiniBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"Authorization", "Bearer " + creds.api_key + ':' + creds.access_token}};
}

ApiResponse<QJsonValue> TradejiniBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                             const QByteArray& body, const QString& kind) const {
    const auto send = [&] {
        return BrokerHttp::instance().send(QLatin1String(method), QLatin1String(base_url()) + path, body,
                                           body.isEmpty() ? QString() : kind, auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    for (int pause = 1; pause <= 2 && resp.status_code == 429; ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send();
    }
    const QString state = tradejini_text(resp.json, "s");
    if (state == QLatin1String("no-data"))
        return {true, QJsonValue()};
    if (resp.success && state == QLatin1String("ok"))
        return {true, resp.json.value("d")};
    const QString reason = tradejini_reason(resp);
    return {false, std::nullopt, resp.status_code == 401 ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> TradejiniBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toArray()};
}

ApiResponse<QJsonObject> TradejiniBroker::entry(const BrokerCredentials& creds, const QString& path,
                                                const QString& order_id) const {
    const auto book = rows(creds, path);
    if (!book.success)
        return {false, std::nullopt, book.error};
    for (const QJsonValue& row : *book.data) {
        if (tradejini_text(row.toObject(), "orderId") == order_id)
            return {true, row.toObject()};
    }
    return {false, std::nullopt,
            path == kTradejiniTriggers ? "Tradejini has no trigger order " + order_id + " waiting."
                                       : "Tradejini has no order " + order_id + " today."};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse TradejiniBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                      const QString& auth_code) {
    const TotpEntry totp = totp_entry(auth_code);
    if (totp.code.isEmpty())
        return {.success = false,
                .error = "Enter the six digits your authenticator app shows now, or the secret it was set up with."};
    const auto resp = BrokerHttp::instance().send(
        "POST", QLatin1String(base_url()) + "/api-gw/oauth/individual-token-v2",
        tradejini_form({{"password", api_secret}, {"twoFa", totp.code}, {"twoFaTyp", "totp"}}),
        "application/x-www-form-urlencoded", {{"Authorization", "Bearer " + api_key.trimmed()}});
    const QString token = tradejini_text(resp.json, "access_token");
    if (token.isEmpty()) {
        const QString reason =
            resp.status_code == 401
                ? QStringLiteral("Tradejini did not accept the API key, the password or the code, or "
                                 "your internet address is not registered with your app.")
                : tradejini_reason(resp);
        LOG_ERROR(kTradejiniTag, logf("Broker sign-in failed", {{"broker", kTradejiniId}, {"error", reason}}));
        return {.success = false, .error = reason};
    }
    LOG_INFO(kTradejiniTag, logf("Broker sign-in succeeded", {{"broker", kTradejiniId}}));
    const double seconds = tradejini_num(resp.json, "expires_in");
    const QJsonObject extra = totp.from_secret ? QJsonObject{{"totp", auth_code.trimmed()}} : QJsonObject();
    return {.success = true,
            .access_token = token,
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 rolling_expiry_epoch(seconds > 0 ? seconds / 3600.0 : 24.0))};
}

TokenExchangeResponse TradejiniBroker::refresh_session(const BrokerCredentials& creds) {
    const QString secret = tradejini_text(QJsonDocument::fromJson(creds.additional_data.toUtf8()).object(), "totp");
    if (secret.isEmpty())
        return {.success = false, .error = "Tradejini's sessions last a day. Sign in with a new code."};
    return exchange_token(creds.api_key, creds.api_secret, secret);
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse TradejiniBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kTradejiniId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kTradejiniId, kTradejiniName)};
    if (const QString problem = tradejini_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("day") : order.validity.toLower();
    if (validity != QLatin1String("day") && validity != QLatin1String("ioc"))
        return {false, {}, "Tradejini takes DAY and IOC orders here, not " + validity.toUpper() + '.'};

    const QString remark = client_order_ref_for(order, 10); // it keeps 10 characters
    Form form = tradejini_terms(*listing, order.order_type, order.quantity, order.price, order.stop_price);
    form["side"] = QLatin1String(order_side_str(order.side));
    form["product"] = tradejini_product(order.product_type);
    form["validity"] = validity;
    form["remarks"] = remark;
    if (order.amo)
        form["amo"] = "true";
    const auto answer = ask(creds, "POST", "/api/oms/place-order", tradejini_form(form));
    QString order_id = tradejini_text(answer.data.value_or(QJsonValue()).toObject(), "orderId");
    // No answer in time says nothing about the order: look whether it is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const QJsonArray book = rows(creds, kTradejiniOrders).data.value_or(QJsonArray());
        for (const QJsonValue& row : book) {
            if (tradejini_text(row.toObject(), "remarks") == remark)
                order_id = tradejini_text(row.toObject(), "orderId");
        }
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Tradejini gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    return {true, order_id};
}

OrderPlaceResponse TradejiniBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kTradejiniId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kTradejiniId, kTradejiniName));
    const auto now = entry(creds, kTradejiniOrders, change.now.order_id);
    if (!now.success)
        return refuse(now.error);
    // An order placed elsewhere may be of a kind that this call is not for.
    const QString product = tradejini_product_name(tradejini_text(*now.data, "product"));
    if (product == QLatin1String("CO") || product == QLatin1String("BO"))
        return refuse(QStringLiteral("Change a cover or bracket order in CubePlus."));
    const QString problem = tradejini_trade_problem(*listing, product_from_broker_str(product));
    if (!problem.isEmpty())
        return refuse(problem);
    Form form = tradejini_terms(*listing, change.type, change.quantity, change.price, change.stop_price);
    form["orderId"] = change.now.order_id;
    form["side"] = tradejini_text(*now.data, "side");
    form["validity"] = tradejini_text(*now.data, "validity");
    const auto answer = ask(creds, "PUT", "/api/oms/modify-order", tradejini_form(form));
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString order_id = tradejini_text(answer.data->toObject(), "orderId");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id};
}

ApiResponse<QJsonObject> TradejiniBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "DELETE", tradejini_query("/api/oms/cancel-order", {{"orderId", order_id}}));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<QVector<BrokerOrderInfo>> TradejiniBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, kTradejiniOrders);
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const TradejiniSubject subject = tradejini_subject(o);
        const QString type = tradejini_text(o, "type");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = tradejini_text(o, "orderId");
        info.exchange_order_id = tradejini_text(o, "exchOrderId");
        info.symbol = subject.symbol;
        info.exchange = subject.exchange;
        info.side = tradejini_text(o, "side");
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = tradejini_product_name(tradejini_text(o, "product"));
        info.quantity = tradejini_num(o, "qty") * subject.lot;
        info.price = tradejini_num(o, "limitPrice");
        info.trigger_price = info.stop_price = tradejini_num(o, "trigPrice");
        info.filled_qty = tradejini_num(o, "fillQty") * subject.lot;
        info.avg_price = tradejini_num(o, "avgPrice");
        info.status = tradejini_order_state(o);
        info.timestamp = tradejini_iso_time(tradejini_text(o, "orderTime"));
        info.message = tradejini_text(o, "reason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> TradejiniBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/api/oms/trades?symDetails=true");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(tradejini_text(o, "side"));
        if (!side)
            continue;
        const TradejiniSubject subject = tradejini_subject(o);
        BrokerFill fill;
        fill.fill_id = tradejini_text(o, "fillId");
        fill.order_id = tradejini_text(o, "orderId");
        fill.symbol = subject.symbol;
        fill.exchange = subject.exchange;
        fill.product_type = tradejini_product_name(tradejini_text(o, "product"));
        fill.side = *side;
        fill.quantity = tradejini_num(o, "fillQty") * subject.lot;
        fill.price = tradejini_num(o, "fillPrice");
        fill.timestamp = tradejini_iso_time(tradejini_text(o, "time"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> TradejiniBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/api/oms/positions?symDetails=true");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerPosition> positions;
    bool prices = true;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        const TradejiniSubject subject = tradejini_subject(o);
        BrokerPosition p;
        p.quantity = tradejini_num(o, "netQty") * subject.lot;
        // Realised: since the purchase, and since yesterday's settlement
        p.pnl = tradejini_num(o, "realizedOrgPnl");
        double today = tradejini_num(o, "realizedPnl");
        if (p.quantity == 0 && p.pnl == 0 && today == 0)
            continue;
        p.symbol = subject.symbol;
        p.exchange = subject.exchange;
        p.product_type = tradejini_product_name(tradejini_text(o, "product"));
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        p.avg_price = tradejini_num(o, "netOrgAvgPrice");
        if (p.quantity != 0 && prices) { // it leaves the open part to whoever has the price
            const auto session = session_of(creds, tradejini_text(o, "symId"));
            prices = session.success || !tradejini_ask_no_more(session.error);
            p.ltp = session.success ? session.data->last : 0.0;
            const auto factor = [&o](const char* key) {
                const double value = tradejini_num(o, key);
                return value > 0 ? value : 1.0;
            };
            p.multiplier = factor("multiplier") * factor("priceFactor");
            const double worth = p.quantity * p.multiplier;
            if (p.ltp > 0 && p.avg_price > 0) {
                p.pnl += (p.ltp - p.avg_price) * worth;
                p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
            }
            today += (p.ltp - tradejini_num(o, "netAvgPrice")) * worth;
        }
        if ((p.quantity == 0 || p.ltp > 0) && o.contains("realizedPnl")) // else it is not known, which is not zero
            p.day_pnl = today;
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> TradejiniBroker::get_holdings(const BrokerCredentials& creds) {
    constexpr int kPrices = 50; // at most: they are asked for one by one
    const auto answer = ask(creds, "GET", "/api/oms/holdings?symDetails=true");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonArray list = answer.data->toObject().value("holdings").toArray();
    QVector<BrokerHolding> holdings;
    bool prices = true;
    for (const QJsonValue& row : list) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        // Without the shares sold today, which are a negative position as well: they are added again
        // (api-service-spec.yaml, Holdings: "minus tradedQuantity").
        h.quantity = tradejini_num(o, "qty") + tradejini_num(o, "tradedQty");
        if (h.quantity <= 0)
            continue;
        const TradejiniSubject subject = tradejini_subject(o);
        h.symbol = subject.symbol;
        h.exchange = subject.exchange;
        h.avg_price = tradejini_num(o, "avgPrice");
        h.invested_value = h.quantity * h.avg_price;
        if (prices && holdings.size() < kPrices) {
            const auto session = session_of(creds, tradejini_text(o, "symId"));
            prices = session.success || !tradejini_ask_no_more(session.error);
            if (session.success && session.data) { // without its price a holding is still one
                h.ltp = session.data->last;
                h.prev_close = session.data->previous_close;
            }
        }
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were given have no cost price
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> TradejiniBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/api/oms/limits");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    if (o.isEmpty())
        return {false, std::nullopt, "Tradejini gave no funds."};
    BrokerFunds funds;
    funds.available_balance = tradejini_num(o, "availMargin");
    funds.used_margin = tradejini_num(o, "marginUsed");
    funds.total_balance = tradejini_num(o, "totalCredits");
    funds.collateral = tradejini_num(o, "stockCollateral");
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

QString TradejiniBroker::minutes(const BrokerCredentials& creds, const QString& id, qint64 from_seconds,
                                 qint64 to_seconds, QVector<BrokerCandle>& bars) const {
    const auto answer =
        ask(creds, "GET",
            tradejini_query("/api/mkt-data/chart/interval-data", {{"id", id},
                                                                  {"interval", "1"},
                                                                  {"from", QString::number(from_seconds)},
                                                                  {"to", QString::number(to_seconds)}}));
    if (!answer.success || !answer.data)
        return answer.error;
    const QJsonArray list = answer.data->toObject().value("bars").toArray();
    const qsizetype before = bars.size();
    for (const QJsonValue& row : list) { // [time, open, high, low, close, volume]; its schema also has names for them
        const auto at = [&row](int i, const char* name) {
            const QJsonValue value = row.isArray() ? row.toArray().at(i) : row.toObject().value(QLatin1String(name));
            return value.toVariant().toDouble();
        };
        BrokerCandle bar;
        bar.timestamp = static_cast<int64_t>(at(0, "time")) * 1000;
        bar.open = at(1, "open");
        bar.close = at(4, "close");
        // The first minute of a day may have traded outside the range it gives.
        bar.high = std::max({at(2, "high"), bar.open, bar.close});
        bar.low = std::min({at(3, "low"), bar.open, bar.close});
        bar.volume = at(5, "volume");
        if (bar.timestamp > 0 && bar.low > 0)
            bars.append(bar);
    }
    return bars.size() > before || list.isEmpty() ? QString() : "Tradejini gave no readable prices.";
}

ApiResponse<TradejiniBroker::Session> TradejiniBroker::session_of(const BrokerCredentials& creds, const QString& id) {
    Session known;
    {
        QMutexLocker lock(&mutex_);
        known = sessions_.value(id);
    }
    // The first time a week, which has two sessions in it; then from the bar that was still running.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QVector<BrokerCandle> bars;
    const QString error = minutes(creds, id, known.newest > 0 ? known.newest / 1000 : now - 7LL * 86400, now, bars);
    if (!error.isEmpty())
        return {false, std::nullopt, error};
    sort_bars(bars);

    QMutexLocker lock(&mutex_);
    Session& s = sessions_[id];
    for (const BrokerCandle& bar : std::as_const(bars)) {
        if (bar.timestamp < s.newest)
            continue;
        const QDate day = QDateTime::fromMSecsSinceEpoch(bar.timestamp, ist_zone()).date();
        if (day != s.day)
            s = {.day = day, .open = bar.open, .high = bar.high, .low = bar.low, .previous_close = s.last};
        if (bar.timestamp != s.newest)
            s.volume += s.newest_volume;
        s.high = std::max(s.high, bar.high);
        s.low = std::min(s.low, bar.low);
        s.last = bar.close;
        s.newest_volume = bar.volume;
        s.newest = bar.timestamp;
    }
    if (!(s.last > 0))
        return {false, std::nullopt, "Tradejini has no price of it from the last week."};
    return {true, s};
}

ApiResponse<QVector<BrokerQuote>> TradejiniBroker::get_quotes(const BrokerCredentials& creds,
                                                              const QVector<QString>& symbols) {
    QVector<BrokerQuote> quotes;
    QString error;
    for (const QuoteTarget& target : quote_targets(symbols, kTradejiniId)) {
        const auto session = session_of(creds, target.listing.brsymbol);
        if (!session.success || !session.data) {
            error = session.error;
            if (tradejini_ask_no_more(error))
                break;
            continue;
        }
        BrokerQuote quote;
        quote.ltp = session.data->last;
        quote.open = session.data->open;
        quote.high = session.data->high;
        quote.low = session.data->low;
        quote.close = session.data->previous_close;
        quote.volume = session.data->volume + session.data->newest_volume;
        quote.timestamp = session.data->newest;
        quotes.append(target.named(quote));
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> TradejiniBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                                const QString& resolution, const QString& from_date,
                                                                const QString& to_date) {
    const auto listing = broker_listing(symbol, {}, kTradejiniId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kTradejiniId, kTradejiniName)};
    const auto fetch = [&](const QString&, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        return minutes(creds, listing->brsymbol, from.toSecsSinceEpoch(), to.toSecsSinceEpoch(), bars);
    };
    const QString size = bar_size(resolution);
    if (size.toInt() > 0)
        return fetch_bars({kTradejiniName, resolution, from_date, to_date, listing->exchange},
                          {{"1", kTradejiniDaysPerRequest}}, fetch);
    if (size.isEmpty())
        return {false, std::nullopt, no_such_bars(kTradejiniName, resolution)};

    // It has one-minute bars alone, so days are made of these: a year at most, and only as far back as it
    // keeps them. That is why the newest are asked for first.
    BarRange range = bar_range(from_date, to_date);
    if (!range.from.isValid())
        return {false, std::nullopt, "The history has no start date."};
    const QDate first = std::max(range.from.date(), range.to.date().addDays(-365));
    range.from = QDateTime(first_day_of_bar(first, size), QTime(0, 0), ist_zone());
    QVector<BrokerCandle> bars;
    for (QDateTime to = range.to; to > range.from; to = to.addDays(-kTradejiniDaysPerRequest)) {
        const QDateTime from = std::max(range.from, to.addDays(-kTradejiniDaysPerRequest).addSecs(60));
        const qsizetype before = bars.size();
        if (const QString error = fetch({}, from, to, bars); !error.isEmpty())
            return {false, std::nullopt, error};
        if (bars.size() == before)
            break;
    }
    sort_bars(bars);
    return {true, longer_bars(bars, size)};
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> TradejiniBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kTradejiniId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kTradejiniId, kTradejiniName)};
    if (const QString problem = tradejini_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, std::nullopt, problem};
    Form form = tradejini_terms(*listing, order.order_type, order.quantity, order.price, order.stop_price);
    form.remove("mktProt");
    form["side"] = QLatin1String(order_side_str(order.side));
    form["product"] = tradejini_product(order.product_type);
    const auto answer = ask(creds, "POST", "/api/oms/margin", tradejini_form(form));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = tradejini_num(o, "requiredMargin");
    if (!(margin.total > 0)) {
        const QString remarks = tradejini_text(o, "remarks");
        return {false, std::nullopt, remarks.isEmpty() ? QStringLiteral("Tradejini gave no margin.") : remarks};
    }
    margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

ApiResponse<BasketMargin> TradejiniBroker::get_basket_margins(const BrokerCredentials& creds,
                                                              const QVector<UnifiedOrder>& orders) {
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kTradejiniId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kTradejiniId, kTradejiniName)};
        if (const QString problem = tradejini_trade_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        const Form terms = tradejini_terms(*listing, order.order_type, order.quantity, order.price, order.stop_price);
        QJsonObject leg{{"symId", terms.value("symId")},
                        {"qty", qRound64(order.quantity)},
                        {"side", order_side_str(order.side)},
                        {"type", terms.value("type")},
                        {"product", tradejini_product(order.product_type)}};
        for (const QString& price : {QStringLiteral("limitPrice"), QStringLiteral("trigPrice")}) {
            if (terms.contains(price))
                leg[price] = terms.value(price).toDouble();
        }
        legs.append(leg);
    }
    const auto answer =
        ask(creds, "POST", "/api/oms/basket-margin",
            QJsonDocument(QJsonObject{{"basketOrders", legs}}).toJson(QJsonDocument::Compact), "application/json");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    BasketMargin basket;
    basket.initial_margin = tradejini_num(answer.data->toObject(), "requiredMargin");
    basket.final_margin = tradejini_num(answer.data->toObject(), "finalMargin");
    if (!(basket.initial_margin > 0))
        return {false, std::nullopt, "Tradejini gave no margin."};
    return {true, basket};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

static GttOrder tradejini_trigger_order(const QJsonObject& o) {
    const TradejiniSubject subject = tradejini_subject(o);
    GttOrder order;
    order.gtt_id = tradejini_text(o, "orderId");
    order.symbol = subject.symbol;
    order.exchange = subject.exchange;
    order.type = tradejini_text(o, "triggerType") == QLatin1String("OCO") ? GttOrderType::OCO : GttOrderType::Single;
    order.status = QStringLiteral("active"); // it lists those that wait
    for (const char* name : {"single", "stopLoss", "target"}) {
        const QJsonObject leg = o.value(QLatin1String(name)).toObject();
        if (leg.isEmpty())
            continue;
        GttTrigger trigger;
        trigger.trigger_price = tradejini_num(leg, "trigPrice");
        trigger.limit_price = tradejini_num(leg, "price");
        trigger.quantity = tradejini_num(leg, "qty") * subject.lot;
        trigger.side = order_side_from_str(tradejini_text(o, "side")).value_or(OrderSide::Buy);
        trigger.order_type = OrderType::Limit;
        trigger.product = product_from_broker_str(tradejini_product_name(tradejini_text(leg, "product")));
        order.triggers.append(trigger);
    }
    return order;
}

TradejiniBroker::Form TradejiniBroker::trigger_terms(const BrokerCredentials& creds, const GttOrder& order,
                                                     QString& problem) {
    const auto listing = broker_listing(order.symbol, order.exchange, kTradejiniId);
    if (!listing) {
        problem = no_listing_reason(order.symbol, order.exchange, kTradejiniId, kTradejiniName);
        return {};
    }
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1)) {
        problem = QStringLiteral("A trigger order has one leg, a pair has two.");
        return {};
    }
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    problem = first.product == ProductType::Intraday
                  ? QStringLiteral("Tradejini's trigger orders are for CNC and NRML. Use a stop-loss order for MIS.")
                  : tradejini_trade_problem(*listing, first.product);
    if (problem.isEmpty() && !(first.limit_price > 0 && last.limit_price > 0))
        problem = QStringLiteral("Tradejini's trigger orders are limit orders: give a limit price.");
    if (problem.isEmpty() && first.side != last.side)
        problem = QStringLiteral("Both legs of a pair buy, or both sell.");
    if (!problem.isEmpty())
        return {};

    const auto price = [&listing](double value) { return tick_price_text(value, listing->tick_size); };
    const auto quantity = [](const GttTrigger& leg) { return QString::number(qRound64(leg.quantity)); };
    const QString product = tradejini_product(first.product);
    Form form{{"symId", listing->brsymbol}, {"side", QLatin1String(order_side_str(first.side))}};
    if (pair) { // the stop of a sale is below its target, that of a purchase above
        const bool in_order = (first.trigger_price < last.trigger_price) == (first.side == OrderSide::Sell);
        const GttTrigger& stop = in_order ? first : last;
        const GttTrigger& target = in_order ? last : first;
        form.insert(Form{{"stopLossType", "limit"},
                         {"stopLossProduct", product},
                         {"stopTrigPrice", price(stop.trigger_price)},
                         {"stopPrice", price(stop.limit_price)},
                         {"stopQty", quantity(stop)},
                         {"targetType", "limit"},
                         {"targetProduct", product},
                         {"targetTrigPrice", price(target.trigger_price)},
                         {"targetPrice", price(target.limit_price)},
                         {"targetQty", quantity(target)}});
        return form;
    }
    double last_price = order.last_price;
    if (!(last_price > 0)) {
        const auto session = session_of(creds, listing->brsymbol);
        if (!session.success) {
            problem = session.error;
            return {};
        }
        last_price = session.data->last;
    }
    const double distance = (first.trigger_price - last_price) / last_price * 100.0;
    form.insert(Form{{"type", "limit"},
                     {"product", product},
                     {"trigPrice", price(first.trigger_price)},
                     {"trigPricePer", QString::number(distance, 'f', 2)},
                     {"limitPrice", price(first.limit_price)},
                     {"qty", quantity(first)}});
    return form;
}

static QString tradejini_trigger_path(const char* call, GttOrderType type) {
    return QStringLiteral("/api/oms/%1-order/%2")
        .arg(QLatin1String(call), QLatin1String(type == GttOrderType::OCO ? "oco" : "gtt"));
}

GttPlaceResponse TradejiniBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    QString problem;
    const Form form = trigger_terms(creds, order, problem);
    if (!problem.isEmpty())
        return {false, {}, problem};
    const auto answer = ask(creds, "POST", tradejini_trigger_path("place", order.type), tradejini_form(form));
    if (!answer.success || !answer.data)
        return {false, {}, answer.error};
    const QString id = tradejini_text(answer.data->toObject(), "orderId");
    if (id.isEmpty())
        return {false, {}, "Tradejini gave no number for the trigger order: outcome unknown. Look in CubePlus."};
    return {true, id, {}};
}

ApiResponse<GttOrder> TradejiniBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto row = entry(creds, kTradejiniTriggers, gtt_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    return {true, tradejini_trigger_order(*row.data)};
}

ApiResponse<QVector<GttOrder>> TradejiniBroker::gtt_list(const BrokerCredentials& creds) {
    const auto list = rows(creds, kTradejiniTriggers);
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<GttOrder> orders;
    for (const QJsonValue& row : *list.data)
        orders.append(tradejini_trigger_order(row.toObject()));
    return {true, orders};
}

ApiResponse<GttOrder> TradejiniBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                  const GttOrder& updated) {
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return now;
    if (now.data->type != updated.type)
        return {false, std::nullopt,
                "A trigger order stays what it is, single or a pair. Cancel it and place another."};
    QString problem;
    Form form = trigger_terms(creds, updated, problem);
    if (!problem.isEmpty())
        return {false, std::nullopt, problem};
    form["orderId"] = gtt_id;
    const auto answer = ask(creds, "PUT", tradejini_trigger_path("modify", updated.type), tradejini_form(form));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    const QString id = tradejini_text(answer.data->toObject(), "orderId");
    order.gtt_id = id.isEmpty() ? gtt_id : id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> TradejiniBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto now = gtt_get(creds, gtt_id); // there is one call for single orders and one for pairs
    if (!now.success || !now.data)
        return {false, std::nullopt, now.error};
    const auto answer = ask(creds, "DELETE",
                            tradejini_trigger_path("cancel", now.data->type) + QLatin1Char('?') +
                                QString::fromLatin1(tradejini_form({{"orderNo", gtt_id}})));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

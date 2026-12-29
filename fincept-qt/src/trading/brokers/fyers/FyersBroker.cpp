// FyersBroker — Fyers' API v3, https://fyers.in/api-docs/v3
//
// BrokerCredentials: api_key = the App ID ("ABCXYZ-200"), api_secret = the secret of the app, access_token =
// the session until half past six in the morning, additional_data = JSON {token_expires_at}.

#include "trading/brokers/fyers/FyersBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/OptionChainSlice.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/brokers/fyers/FyersPace.h"
#include "trading/instruments/InstrumentNormalize.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kFyersTag = "FyersBroker";
const QString kFyersId = QStringLiteral("fyers");
const QString kFyersName = QStringLiteral("Fyers");
const QString kFyersProfile = QStringLiteral("/api/v3/profile");
const QString kFyersOrders = QStringLiteral("/api/v3/orders/sync");
const QString kFyersTriggers = QStringLiteral("/api/v3/gtt/orders/sync");
constexpr int kFyersUnconfirmed = 201; // the exchange has not answered yet
constexpr qsizetype kFyersQuotesPerCall = 50;
constexpr int kFyersStrikesPerSide = 50;
constexpr qsizetype kFyersOrdersPerMargin = 50;

QString fyers_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double fyers_num(const QJsonObject& row, const char* key) {
    return fyers_text(row, key).toDouble(); // text in some answers
}

int fyers_int(const QJsonObject& row, const char* key) {
    return qRound(fyers_num(row, key));
}

QString fyers_encoded(const QString& text) {
    return QString::fromLatin1(QUrl::toPercentEncoding(text));
}

// {"s": "error", "code": -50, "message": …}
bool fyers_too_fast(const BrokerHttpResponse& resp) {
    const int code = fyers_int(resp.json, "code");
    return resp.status_code == 429 || code == -429 || code == -360;
}

bool fyers_session_over(const BrokerHttpResponse& resp) {
    const int code = fyers_int(resp.json, "code");
    return resp.status_code == 401 || code == -8 || (code >= -17 && code <= -15);
}

QString fyers_reason(const BrokerHttpResponse& resp) {
    if (fyers_too_fast(resp))
        return kFyersName + ": too many requests at once. Try again in a minute.";
    const QString text = fyers_text(resp.json, "message");
    if (text.contains(QLatin1String("not allowed from this app")) || text.contains(QLatin1String("whitelisted IP")))
        return "Fyers takes orders only from an app made for trading (its App ID ends in 200) and from the internet "
               "address registered for it at myapi.fyers.in/dashboard. It says: " +
               text;
    const int code = fyers_int(resp.json, "code");
    if (!text.isEmpty())
        return code < 0 ? text + QStringLiteral(" (%1)").arg(code) : text;
    return resp.error.isEmpty() ? kFyersName + " gave no readable answer: outcome unknown." : resp.error;
}

// The questions about prices that went out for one app.
struct FyersAccount {
    FyersPace pace;
    QString plan_of; // the session its plan was looked up in
};

struct FyersAccounts {
    QMutex mutex;
    QHash<QString, FyersAccount> by_app;
};

FyersAccounts& fyers_accounts() {
    static FyersAccounts accounts;
    return accounts;
}

bool fyers_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

QString fyers_ticker(const Instrument& listing) {
    return listing.brexchange + ':' + listing.brsymbol;
}

// Our name of the exchange, by the first four digits of an instrument's number.
QString fyers_segment_name(const QString& number) {
    static const QHash<QString, QString> kSegments{{"1010", "NSE"}, {"1011", "NFO"}, {"1012", "CDS"}, {"1020", "NCO"},
                                                   {"1120", "MCX"}, {"1210", "BSE"}, {"1211", "BFO"}, {"1212", "BCD"}};
    return kSegments.value(number.left(4));
}

// Whose row of one of its books it is, by our name.
ListingName fyers_name(const QJsonObject& row) {
    QString number;
    for (const char* key : {"fyToken", "fytoken", "fy_token"}) {
        if (number.isEmpty())
            number = fyers_text(row, key);
    }
    const QString ticker = fyers_text(row, "symbol"); // "NSE:SBIN-EQ"
    const QString exchange = fyers_segment_name(number);
    QString symbol = ticker.section(':', 1);
    if (symbol.endsWith(QLatin1String("-EQ")))
        symbol.chop(3);
    return app_name(symbol, exchange.isEmpty() ? ticker.section(':', 0, 0) : exchange, kFyersId, number.toLongLong());
}

// Empty for a kind of order that Fyers does not take.
QString fyers_product(ProductType product) {
    return product == ProductType::Intraday   ? QStringLiteral("INTRADAY")
           : product == ProductType::Delivery ? QStringLiteral("CNC")
           : product == ProductType::Margin   ? QStringLiteral("MARGIN")
           : product == ProductType::MTF      ? QStringLiteral("MTF")
                                              : QString();
}

QString fyers_product_name(const QString& word) {
    return word == QLatin1String("INTRADAY") ? QStringLiteral("MIS")
           : word == QLatin1String("MARGIN") ? QStringLiteral("NRML")
                                             : word;
}

// Why Fyers trades no such thing; empty when it does. Commodities and currencies go by the lot, as its list
// has them.
QString fyers_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (fyers_product(product).isEmpty())
        return QStringLiteral("Fyers has ended cover and bracket orders. Give an ordinary order a stop-loss and a "
                              "target instead.");
    if (fyers_is_contract(listing) && (product == ProductType::Delivery || product == ProductType::MTF))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    if (!fyers_is_contract(listing) && product == ProductType::Margin)
        return QStringLiteral(
            "Margin (NRML) is for futures and options. Shares are Delivery (CNC), MTF or Intraday (MIS).");
    return {};
}

double fyers_price(const Instrument& listing, double price) {
    return tick_price_text(price, listing.tick_size).toDouble();
}

// The type and the prices of an order. Fyers itself puts the limit on a market order that the exchanges want.
QJsonObject fyers_terms(const Instrument& listing, OrderType type, double price, double stop_price) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const bool limit = type == OrderType::Limit || type == OrderType::StopLossLimit;
    return {{"type", stop ? (limit ? 4 : 3) : (limit ? 1 : 2)},
            {"limitPrice", limit ? fyers_price(listing, price) : 0.0},
            {"stopPrice", stop ? fyers_price(listing, stop_price) : 0.0}};
}

QString fyers_order_state(const QJsonObject& order) {
    const int status = fyers_int(order, "status"), type = fyers_int(order, "type");
    switch (status) {
        case 1:
            return QStringLiteral("cancelled");
        case 2:
            return QStringLiteral("filled");
        case 5:
            return QStringLiteral("rejected");
        case 7:
            return QStringLiteral("expired");
        default: // 4 on its way to the exchange, 6 there
            break;
    }
    if (fyers_num(order, "filledQty") > 0)
        return QStringLiteral("partial");
    if (type == 3 || type == 4) // it does not say when a stop-limit order has gone off
        return QStringLiteral("trigger_pending");
    return status == 6 ? QStringLiteral("open") : QStringLiteral("pending");
}

QString fyers_iso_time(const QString& text) {
    return ist_iso_time(text, QStringLiteral("dd-MMM-yyyy HH:mm:ss"));
}

BrokerPosition fyers_position(const QJsonObject& o) {
    const ListingName name = fyers_name(o);
    const double held = fyers_num(o, "netQty");
    BrokerPosition p;
    p.symbol = name.symbol;
    p.exchange = name.exchange;
    p.product_type = fyers_product_name(fyers_text(o, "productType"));
    p.quantity = held;
    p.side = held > 0 ? "LONG" : held < 0 ? "SHORT" : "";
    p.ltp = fyers_num(o, "ltp");
    p.pnl = fyers_num(o, "pl");
    if (held != 0) { // "netAvg" has what was booked already taken out of the price
        p.avg_price = fyers_num(o, held > 0 ? "buyAvg" : "sellAvg");
        if (!(p.avg_price > 0))
            p.avg_price = fyers_num(o, "netAvg");
        if (p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (held > 0 ? 100.0 : -100.0);
    }
    // It gives this for commodities. Of a currency contract it would have to be the lot.
    const bool currency = p.exchange == QLatin1String("CDS") || p.exchange == QLatin1String("BCD");
    const double worth = fyers_num(o, "qtyMulti_com");
    if (worth > 1 || !currency)
        p.multiplier = worth;
    if (fyers_text(o, "crossCurrency") == QLatin1String("Y"))
        p.multiplier *= fyers_num(o, "rbiRefRate");
    // All of it is of today when nothing came in from yesterday.
    const bool all_today = fyers_num(o, "cfBuyQty") == 0 && fyers_num(o, "cfSellQty") == 0 &&
                           fyers_num(o, "dayBuyQty") == fyers_num(o, "buyQty") &&
                           fyers_num(o, "daySellQty") == fyers_num(o, "sellQty");
    if (all_today)
        p.day_pnl = p.pnl;
    return p;
}

QVector<DepthLevel> fyers_levels(const QJsonObject& price, const char* side) {
    QVector<DepthLevel> levels;
    const QJsonArray list = price.value(QLatin1String(side)).toArray();
    for (const QJsonValue& row : list) {
        const QJsonObject o = row.toObject();
        if (const double at = fyers_num(o, "price"); at > 0)
            levels.append({at, fyers_int(o, "volume"), fyers_int(o, "ord")});
    }
    return levels;
}

BrokerQuote fyers_price_quote(const QJsonObject& o) {
    BrokerQuote quote; // "tt" is the day, not the time of the price
    quote.ltp = fyers_num(o, "lp");
    quote.open = fyers_num(o, "open_price");
    quote.high = fyers_num(o, "high_price");
    quote.low = fyers_num(o, "low_price");
    quote.close = fyers_num(o, "prev_close_price");
    quote.volume = fyers_num(o, "volume");
    quote.bid = fyers_num(o, "bid");
    quote.ask = fyers_num(o, "ask");
    return quote;
}

TokenExchangeResponse fyers_no_session(const QString& why) {
    LOG_ERROR(kFyersTag, logf("Broker sign-in failed", {{"broker", kFyersId}, {"error", why}}));
    return {.success = false, .error = why};
}

} // namespace

QString FyersBroker::fyers_login_url(const QString& client_id, const QString& redirect_uri) {
    return QStringLiteral("https://api-t1.fyers.in/api/v3/generate-authcode?client_id=%1&redirect_uri=%2"
                          "&response_type=code&state=%3")
        .arg(fyers_encoded(client_id), fyers_encoded(redirect_uri),
             QString::number(QDateTime::currentMSecsSinceEpoch()));
}

QMap<QString, QString> FyersBroker::auth_headers(const BrokerCredentials& creds) const {
    return {
        {"Authorization", creds.api_key + ':' + creds.access_token}, {"Accept", "application/json"}, {"version", "3"}};
}

bool FyersBroker::wait_for_prices(const BrokerCredentials& creds) const {
    constexpr qint64 kPatienceMs = 20'000;
    FyersAccounts& accounts = fyers_accounts();
    const qint64 now = QDeadlineTimer::current().deadline(); // runs on when the clock is set
    QMutexLocker lock(&accounts.mutex);
    std::optional<qint64> turn = accounts.by_app[creds.api_key].pace.take_turn(now, kPatienceMs);
    if (!turn && accounts.by_app[creds.api_key].plan_of != creds.access_token) {
        // Now it matters whether the account has the paid plan, with ten times as many a minute.
        accounts.by_app[creds.api_key].plan_of = creds.access_token;
        lock.unlock();
        const auto profile = ask(creds, "GET", kFyersProfile);
        lock.relock();
        if (profile.success && profile.data && profile.data->value("data").toObject().value("is_prime").toBool()) {
            FyersPace& pace = accounts.by_app[creds.api_key].pace;
            pace.set_allowance(10, 500);
            turn = pace.take_turn(now, kPatienceMs);
        }
    }
    lock.unlock();
    if (!turn)
        return false;
    if (*turn > now)
        QThread::msleep(static_cast<unsigned long>(*turn - now));
    return true;
}

ApiResponse<QJsonObject> FyersBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                          const QJsonObject& body) const {
    const bool prices = path.startsWith(QLatin1String("/data/"));
    if (prices && !wait_for_prices(creds))
        return {false, std::nullopt, "Fyers answers only so many questions about prices. Try again in a minute."};
    const BrokerHttpResponse resp = BrokerHttp::instance().send(
        QLatin1String(method), QLatin1String(base_url()) + path,
        body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact),
        body.isEmpty() ? QString() : QStringLiteral("application/json"), auth_headers(creds));
    const QString state = fyers_text(resp.json, "s");
    if (resp.success && (state == QLatin1String("ok") || state == QLatin1String("no_data")))
        return {true, resp.json};
    if (prices && fyers_too_fast(resp)) {
        QMutexLocker lock(&fyers_accounts().mutex);
        fyers_accounts().by_app[creds.api_key].pace.turned_away(QDeadlineTimer::current().deadline());
    }
    const QString reason = fyers_reason(resp);
    return {false, std::nullopt, fyers_session_over(resp) ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> FyersBroker::rows(const BrokerCredentials& creds, const QString& path, const char* list) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->value(QLatin1String(list)).toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse FyersBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                  const QString& auth_code) {
    const QString app = api_key.trimmed(), secret = api_secret.trimmed(), typed = auth_code.trimmed();
    if (app.isEmpty() || secret.isEmpty() || typed.isEmpty())
        return fyers_no_session(QStringLiteral("Enter the App ID and the secret of your Fyers app, sign in at Fyers in "
                                               "a browser and paste the address it ends at."));
    // "http://127.0.0.1:5011/?s=ok&code=200&auth_code=eyJ0…&state=…"
    const QString found =
        QUrlQuery(typed.section('?', -1)).queryItemValue(QStringLiteral("auth_code"), QUrl::FullyDecoded);
    const QByteArray key = QCryptographicHash::hash((app + ':' + secret).toUtf8(), QCryptographicHash::Sha256).toHex();
    const QJsonObject body{{"grant_type", "authorization_code"},
                           {"appIdHash", QString::fromLatin1(key)},
                           {"code", found.isEmpty() ? typed : found}};
    const BrokerHttpResponse resp =
        BrokerHttp::instance().send("POST", QLatin1String(base_url()) + QStringLiteral("/api/v3/validate-authcode"),
                                    QJsonDocument(body).toJson(QJsonDocument::Compact),
                                    QStringLiteral("application/json"), {{"Accept", "application/json"}});
    const QString token = fyers_text(resp.json, "access_token");
    if (token.isEmpty())
        return fyers_no_session(fyers_reason(resp));
    // Whose session it is, the answer does not say.
    BrokerCredentials creds;
    creds.api_key = app;
    creds.access_token = token;
    const auto profile = ask(creds, "GET", kFyersProfile);
    const QJsonObject user = profile.data.value_or(QJsonObject()).value("data").toObject();
    LOG_INFO(kFyersTag, logf("Broker sign-in succeeded", {{"broker", kFyersId}}));
    return {.success = true,
            .access_token = token,
            .user_id = fyers_text(user, "fy_id"),
            .additional_data = with_token_expiry({}, next_ist_flush_epoch(6, 30))};
}

SessionCheck FyersBroker::validate_session(const BrokerCredentials& creds) {
    const auto profile = ask(creds, "GET", kFyersProfile);
    if (profile.success)
        return {SessionCheck::Status::Valid, 0, {}};
    return {profile.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) ? SessionCheck::Status::Expired
                                                                       : SessionCheck::Status::Inconclusive,
            0, profile.error};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse FyersBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kFyersId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kFyersId, kFyersName)};
    if (const QString problem = fyers_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Fyers takes DAY and IOC orders, not " + validity + '.'};
    if (order.amo)
        return {false,
                {},
                "Fyers takes no orders for the next session from other programs. Send it while the market is "
                "open, or place it in Fyers' own app."};
    const bool stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
    if (stop && !(order.stop_price > 0))
        return {false, {}, "A stop order needs its trigger price."};

    const QString reference = client_order_ref_for(order);
    QJsonObject body = fyers_terms(*listing, order.order_type, order.price, order.stop_price);
    body["symbol"] = fyers_ticker(*listing);
    body["side"] = order.side == OrderSide::Buy ? 1 : -1;
    body["qty"] = qRound64(order.quantity);
    body["productType"] = fyers_product(order.product_type);
    body["validity"] = validity;
    body["disclosedQty"] = 0;
    body["offlineOrder"] = false;
    body["isSliceOrder"] = false; // UnifiedTrading has done that
    body["orderTag"] = reference;
    const auto answer = ask(creds, "POST", kFyersOrders, body);
    const QJsonObject said = answer.data.value_or(QJsonObject());
    QString order_id = fyers_text(said, "id");
    bool confirmed = !order_id.isEmpty() && fyers_int(said, "code") != kFyersUnconfirmed;
    // No clear answer says nothing about the order: look whether it is there.
    if (!confirmed && (answer.success || answer_lost(answer.error))) {
        const auto found = rows(creds, "/api/v3/orders?order_tag=1:" + reference, "orderBook");
        if (const QJsonArray orders = found.data.value_or(QJsonArray()); !orders.isEmpty()) {
            order_id = fyers_text(orders.first().toObject(), "id");
            confirmed = true;
        }
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Fyers gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    return {true,
            order_id,
            {},
            confirmed ? QString() : "The exchange has not confirmed the order yet. Look in the order book."};
}

OrderPlaceResponse FyersBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const QString id = change.now.order_id;
    const auto refuse = [&id](const QString& why) { return OrderPlaceResponse{false, id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kFyersId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kFyersId, kFyersName));
    QJsonObject body = fyers_terms(*listing, change.type, change.price, change.stop_price);
    body["id"] = id;
    if (change.quantity != change.now.quantity) {
        // Fyers does not say whether it takes the new quantity for the whole order or for what is left of it.
        const auto now = rows(creds, "/api/v3/orders?id=" + id, "orderBook");
        if (!now.success)
            return refuse(now.error);
        if (fyers_num(now.data->at(0).toObject(), "filledQty") > 0)
            return refuse(QStringLiteral("Part of the order has filled. Its price can be changed here, its quantity "
                                         "cannot: cancel the rest and place a new order."));
        body["qty"] = qRound64(change.quantity);
    }
    const auto answer = ask(creds, "PATCH", kFyersOrders, body);
    if (!answer.success)
        return refuse(answer.error);
    const bool confirmed = fyers_int(*answer.data, "code") != kFyersUnconfirmed;
    return {
        true, id, {}, confirmed ? QString() : "The exchange has not confirmed the change yet. Look in the order book."};
}

ApiResponse<QJsonObject> FyersBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "DELETE", kFyersOrders, {{"id", order_id}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    if (fyers_int(*answer.data, "code") == kFyersUnconfirmed) {
        const auto now = rows(creds, "/api/v3/orders?id=" + order_id, "orderBook");
        if (fyers_order_state(now.data.value_or(QJsonArray()).at(0).toObject()) != QLatin1String("cancelled"))
            return {false, std::nullopt,
                    "The exchange has not confirmed the cancellation yet: outcome unknown. Look in the order book."};
    }
    return {true, *answer.data};
}

ApiResponse<QVector<BrokerOrderInfo>> FyersBroker::get_orders(const BrokerCredentials& creds) {
    static const QHash<int, OrderType> kTypes{
        {1, OrderType::Limit}, {2, OrderType::Market}, {3, OrderType::StopLoss}, {4, OrderType::StopLossLimit}};
    const auto book = rows(creds, "/api/v3/orders", "orderBook");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = fyers_name(o);
        const auto type = kTypes.constFind(fyers_int(o, "type"));
        BrokerOrderInfo info;
        info.order_id = fyers_text(o, "id");
        info.exchange_order_id = fyers_text(o, "exchOrdId");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = order_side_str(fyers_num(o, "side") < 0 ? OrderSide::Sell : OrderSide::Buy);
        info.order_type = type == kTypes.cend() ? fyers_text(o, "type") : QLatin1String(order_type_str(*type));
        info.product_type = fyers_product_name(fyers_text(o, "productType"));
        info.quantity = fyers_num(o, "qty");
        info.price = fyers_num(o, "limitPrice");
        info.trigger_price = info.stop_price = fyers_num(o, "stopPrice");
        info.filled_qty = fyers_num(o, "filledQty");
        info.avg_price = fyers_num(o, "tradedPrice");
        info.status = fyers_order_state(o);
        info.timestamp = fyers_iso_time(fyers_text(o, "orderDateTime"));
        info.message = fyers_text(o, "message");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> FyersBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/api/v3/tradebook", "tradeBook");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = fyers_name(o);
        BrokerFill fill;
        fill.fill_id = fyers_text(o, "tradeNumber");
        fill.order_id = fyers_text(o, "orderNumber");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = fyers_product_name(fyers_text(o, "productType"));
        fill.side = fyers_num(o, "side") < 0 ? OrderSide::Sell : OrderSide::Buy;
        fill.quantity = fyers_num(o, "tradedQty");
        fill.price = fyers_num(o, "tradePrice");
        fill.timestamp = fyers_iso_time(fyers_text(o, "orderDateTime")); // of the trade
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> FyersBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/api/v3/positions", "netPositions");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        if (fyers_num(o, "netQty") != 0 || fyers_num(o, "buyQty") > 0 || fyers_num(o, "sellQty") > 0)
            positions.append(fyers_position(o));
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> FyersBroker::get_holdings(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/api/v3/holdings", "holdings");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QMap<QString, BrokerHolding> owned; // shares bought yesterday ("T1") can have a row of their own
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        // What was there when the day began (Holdings: "quantity"). Sold ones are taken off only in
        // "remainingQuantity".
        double quantity = fyers_num(o, "quantity");
        if (!(quantity > 0))
            quantity = fyers_num(o, "qty_t1");
        if (!(quantity > 0))
            continue;
        const ListingName name = fyers_name(o);
        BrokerHolding& h = owned[name.exchange + ':' + name.symbol];
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.quantity += quantity;
        h.invested_value += quantity * fyers_num(o, "costPrice");
        h.ltp = fyers_num(o, "ltp");
    }
    QVector<BrokerHolding> holdings;
    for (BrokerHolding h : std::as_const(owned)) {
        h.avg_price = h.invested_value / h.quantity;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) {
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> FyersBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/api/v3/funds");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    QHash<int, double> sums; // by the number of the line
    const QJsonArray lines = answer.data->value("fund_limit").toArray();
    for (const QJsonValue& line : lines) {
        const QJsonObject o = line.toObject();
        sums.insert(fyers_int(o, "id"), fyers_num(o, "equityAmount") + fyers_num(o, "commodityAmount"));
    }
    if (!sums.contains(10))
        return {false, std::nullopt, "Fyers gave no funds."};
    BrokerFunds funds;
    funds.total_balance = sums.value(1);
    funds.used_margin = sums.value(2);
    funds.collateral = sums.value(5);
    funds.available_balance = sums.value(10);
    funds.raw_data = *answer.data;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> FyersBroker::live_prices(const BrokerCredentials& creds,
                                                                  const QStringList& tickers) const {
    QHash<QString, QJsonObject> found;
    for (qsizetype i = 0; i < tickers.size(); i += kFyersQuotesPerCall) {
        const auto list =
            rows(creds, "/data/quotes?symbols=" + fyers_encoded(tickers.mid(i, kFyersQuotesPerCall).join(',')), "d");
        if (!list.success && found.isEmpty())
            return {false, std::nullopt, list.error};
        if (!list.success) // what has come is still right
            break;
        for (const QJsonValue& row : *list.data) {
            const QJsonObject o = row.toObject(); // one it does not know has "s": "error"
            if (fyers_text(o, "s") == QLatin1String("ok"))
                found.insert(fyers_text(o, "n"), o.value("v").toObject());
        }
    }
    return {true, found};
}

ApiResponse<QVector<BrokerQuote>> FyersBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kFyersId);
    QStringList tickers;
    for (const QuoteTarget& target : targets)
        tickers << fyers_ticker(target.listing);
    tickers.removeDuplicates();
    const auto prices = live_prices(creds, tickers);
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const auto& price_of = *prices.data;
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& target : targets) {
        const BrokerQuote quote = fyers_price_quote(price_of.value(fyers_ticker(target.listing)));
        if (quote.ltp > 0)
            quotes.append(target.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> FyersBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kFyersId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kFyersId, kFyersName)};
    const QString ticker = fyers_ticker(*listing);
    const auto answer = ask(creds, "GET", "/data/depth?symbol=" + fyers_encoded(ticker) + "&ohlcv_flag=1");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject price = answer.data->value("d").toObject().value(ticker).toObject();
    if (price.isEmpty())
        return {false, std::nullopt, "Fyers has no prices of " + listing->symbol + " now."};
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = fyers_levels(price, "bids");
    depth.asks = fyers_levels(price, "ask");
    depth.ltp = fyers_num(price, "ltp");
    depth.volume = fyers_num(price, "v");
    depth.oi = fyers_num(price, "oi");
    return {true, depth};
}

ApiResponse<QVector<OptionChainEntry>> FyersBroker::get_option_chain(const BrokerCredentials& creds,
                                                                     const QString& underlying, const QString& exchange,
                                                                     const QString& expiry, int strike_count) {
    const QString home = exchange == QLatin1String("BFO")                         ? QStringLiteral("BSE")
                         : exchange.isEmpty() || exchange == QLatin1String("NFO") ? QStringLiteral("NSE")
                                                                                  : exchange;
    if (!home.startsWith(QLatin1String("NSE")) && !home.startsWith(QLatin1String("BSE")))
        return {false, std::nullopt, "Fyers has option chains of indices and shares only."};
    const auto listing = broker_listing(underlying, home, kFyersId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(underlying, {}, kFyersId, kFyersName)};
    if (fyers_is_contract(*listing))
        return {false, std::nullopt, listing->symbol + " is a contract. Name what it is on."};
    const int per_side =
        strike_count > 0 ? std::clamp((strike_count + 1) / 2, 1, kFyersStrikesPerSide) : kFyersStrikesPerSide;
    const QString path = QStringLiteral("/data/options-chain-v3?symbol=%1&strikecount=%2")
                             .arg(fyers_encoded(fyers_ticker(*listing)), QString::number(per_side));
    auto answer = ask(creds, "GET", path);
    // It takes an expiry only by the stamp it gives it itself. Without one, the answer is about the next.
    if (const QDate day = norm::expiry_date(expiry); answer.success && answer.data && day.isValid()) {
        const QJsonArray days = answer.data->value("data").toObject().value("expiryData").toArray();
        const auto wanted = std::find_if(days.begin(), days.end(), [&day](const QJsonValue& row) {
            return fyers_text(row.toObject(), "date") == day.toString(QStringLiteral("dd-MM-yyyy"));
        });
        if (wanted == days.end())
            return {false, std::nullopt,
                    "Fyers has no options on " + listing->symbol + " that expire on " + day.toString(Qt::ISODate) +
                        '.'};
        if (wanted != days.begin())
            answer = ask(creds, "GET", path + "&timestamp=" + fyers_text(wanted->toObject(), "expiry"));
    }
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};

    const auto put = [](const QJsonObject& leg, QString& symbol, BrokerQuote& quote) {
        const QString number = fyers_text(leg, "fyToken");
        const auto contract =
            InstrumentService::instance().find_by_token(number.toLongLong(), fyers_segment_name(number), kFyersId);
        symbol = contract ? contract->symbol : QString();
        quote.ltp = fyers_num(leg, "ltp");
        quote.close = quote.ltp > 0 ? quote.ltp - fyers_num(leg, "ltpch") : 0.0;
        quote.volume = fyers_num(leg, "volume");
        quote.oi = qRound64(fyers_num(leg, "oi"));
        quote.oi_change_pct = fyers_num(leg, "oichp");
        quote.bid = fyers_num(leg, "bid");
        quote.ask = fyers_num(leg, "ask");
        if (contract)
            quote = QuoteTarget{symbol, *contract}.named(quote);
    };
    QMap<double, OptionChainEntry> entries;
    double spot = 0.0;
    const QJsonArray legs = answer.data->value("data").toObject().value("optionsChain").toArray();
    for (const QJsonValue& row : legs) {
        const QJsonObject o = row.toObject();
        const QString type = fyers_text(o, "option_type");
        const double strike = fyers_num(o, "strike_price");
        if (type.isEmpty()) { // what the options are on
            spot = fyers_num(o, "ltp");
            continue;
        }
        if (!(strike > 0))
            continue;
        OptionChainEntry& entry = entries[strike];
        entry.strike_price = strike;
        if (type == QLatin1String("CE"))
            put(o, entry.ce_symbol, entry.ce_quote);
        else
            put(o, entry.pe_symbol, entry.pe_quote);
    }
    if (entries.isEmpty())
        return {false, std::nullopt, "Fyers has no options on " + listing->symbol + '.'};
    return {true, slice_around_atm(entries.values(), strike_count, spot)};
}

ApiResponse<QVector<BrokerCandle>> FyersBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    // A hundred days of minutes at a time, and a year of days
    static const QHash<QString, int> kDaysPerRequest{{"1", 99},  {"2", 99},   {"3", 99},   {"5", 99},
                                                     {"10", 99}, {"15", 99},  {"20", 99},  {"30", 99},
                                                     {"60", 99}, {"120", 99}, {"240", 99}, {"D", 365}};
    const auto listing = broker_listing(symbol, {}, kFyersId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kFyersId, kFyersName)};
    const QString ticker = fyers_encoded(fyers_ticker(*listing));
    const QString extra = fyers_is_contract(*listing) ? QStringLiteral("&oi_flag=1") : QString();
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        const auto list =
            rows(creds,
                 QStringLiteral("/data/history?symbol=%1&resolution=%2&date_format=0&range_from=%3&range_to=%4%5")
                     .arg(ticker, days ? QStringLiteral("1D") : size, QString::number(from.toSecsSinceEpoch()),
                          QString::number(to.toSecsSinceEpoch()), extra),
                 "candles");
        if (!list.success)
            return list.error;
        for (const QJsonValue& row : *list.data) { // [seconds, open, high, low, close, volume, open interest]
            const QJsonArray c = row.toArray();
            QDateTime time = QDateTime::fromSecsSinceEpoch(qRound64(c.at(0).toDouble()), ist_zone());
            if (days) // it has them begin at half past five, midnight in London
                time.setTime(QTime(0, 0));
            BrokerCandle bar;
            bar.timestamp = time.toMSecsSinceEpoch();
            bar.open = c.at(1).toDouble();
            bar.high = c.at(2).toDouble();
            bar.low = c.at(3).toDouble();
            bar.close = c.at(4).toDouble();
            bar.volume = c.at(5).toDouble();
            bar.oi = c.at(6).toDouble();
            bars.append(bar);
        }
        return {};
    };
    return fetch_bars({kFyersName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

ApiResponse<MarketClock> FyersBroker::get_clock(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/data/marketStatus", "marketStatus");
    if (!list.success || !list.data)
        return {false, std::nullopt, list.error};
    MarketClock clock;
    clock.timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    clock.is_open = std::any_of(list.data->begin(), list.data->end(), [](const QJsonValue& row) {
        const QJsonObject o = row.toObject();
        return fyers_int(o, "exchange") == 10 && fyers_int(o, "segment") == 10 &&
               fyers_text(o, "market_type") == QLatin1String("NORMAL") &&
               fyers_text(o, "status") == QLatin1String("OPEN");
    });
    return {true, clock};
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<BasketMargin> FyersBroker::get_basket_margins(const BrokerCredentials& creds,
                                                          const QVector<UnifiedOrder>& orders) {
    if (orders.size() > kFyersOrdersPerMargin)
        return {false, std::nullopt,
                QStringLiteral("Fyers works out the margin of %1 orders at most.").arg(kFyersOrdersPerMargin)};
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kFyersId);
        const QString problem = listing ? fyers_trade_problem(*listing, order.product_type)
                                        : no_listing_reason(order.symbol, order.exchange, kFyersId, kFyersName);
        if (!problem.isEmpty())
            return {false, std::nullopt, problem};
        QJsonObject leg = fyers_terms(*listing, order.order_type, order.price, order.stop_price);
        leg["symbol"] = fyers_ticker(*listing);
        leg["side"] = order.side == OrderSide::Buy ? 1 : -1;
        leg["qty"] = qRound64(order.quantity);
        leg["productType"] = fyers_product(order.product_type);
        leg["stopLoss"] = 0.0;
        leg["takeProfit"] = 0.0;
        legs.append(leg);
    }
    const auto answer = ask(creds, "POST", "/api/v3/multiorder/margin", {{"data", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    // "margin_new_order" would have in it what is in use already.
    const QJsonObject data = answer.data->value("data").toObject();
    if (!data.contains("margin_total"))
        return {false, std::nullopt, "Fyers gave no margin."};
    BasketMargin basket;
    basket.initial_margin = basket.final_margin = fyers_num(data, "margin_total");
    return {true, basket};
}

ApiResponse<OrderMargin> FyersBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto basket = get_basket_margins(creds, {order});
    if (!basket.success || !basket.data)
        return {false, std::nullopt, basket.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = basket.data->final_margin;
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

static bool fyers_trades_at_market(const GttTrigger& leg) {
    return leg.order_type == OrderType::Market || !(leg.limit_price > 0);
}

static QString fyers_trigger_problem(const GttOrder& order, const Instrument& listing) {
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1))
        return QStringLiteral("A trigger order has one trigger, or a stop and a target.");
    const GttTrigger& first = order.triggers.first();
    for (const GttTrigger& leg : order.triggers) {
        if (leg.product == ProductType::Intraday)
            return QStringLiteral("Fyers has no trigger orders for intraday positions (MIS).");
        if (const QString problem = fyers_trade_problem(listing, leg.product); !problem.isEmpty())
            return problem;
        if (!(leg.trigger_price > 0))
            return QStringLiteral("A trigger order needs its trigger price.");
        if (fyers_trades_at_market(leg) && listing.exchange == QLatin1String("BFO"))
            return QStringLiteral("On contracts of the BSE, Fyers takes trigger orders only with a limit price.");
        if (leg.side != first.side || leg.product != first.product)
            return QStringLiteral("Both legs of a pair have to be on the same side and for the same product.");
    }
    if (pair && first.trigger_price == order.triggers.last().trigger_price)
        return QStringLiteral("The stop and the target need different trigger prices.");
    return {};
}

// "leg1", and of a pair "leg2": the first one lies above the last price, the second below it.
static QJsonObject fyers_legs(const GttOrder& order, const Instrument& listing) {
    QVector<GttTrigger> triggers = order.triggers;
    std::sort(triggers.begin(), triggers.end(),
              [](const GttTrigger& a, const GttTrigger& b) { return a.trigger_price > b.trigger_price; });
    QJsonObject legs;
    for (qsizetype i = 0; i < triggers.size(); ++i) {
        const GttTrigger& leg = triggers.at(i);
        const bool market = fyers_trades_at_market(leg);
        legs.insert(QStringLiteral("leg%1").arg(i + 1),
                    QJsonObject{{"type", market ? 2 : 1},
                                {"price", market ? 0.0 : fyers_price(listing, leg.limit_price)},
                                {"triggerPrice", fyers_price(listing, leg.trigger_price)},
                                {"qty", qRound64(leg.quantity)}});
    }
    return legs;
}

static GttOrder fyers_trigger_order(const QJsonObject& row) {
    static const QHash<int, QString> kStates{
        {1, "cancelled"}, {2, "triggered"}, {5, "rejected"}, {7, "expired"}}; // 4 on its way, 6 waiting
    const ListingName name = fyers_name(row);
    GttOrder order;
    order.gtt_id = fyers_text(row, "id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.last_price = fyers_num(row, "ltp");
    order.status = kStates.value(fyers_int(row, "ord_status"), QStringLiteral("active"));
    order.created_at = fyers_iso_time(fyers_text(row, "create_time"));
    GttTrigger leg;
    leg.side = fyers_num(row, "tran_side") < 0 ? OrderSide::Sell : OrderSide::Buy;
    leg.product = product_from_broker_str(fyers_product_name(fyers_text(row, "product_type")));
    const auto add = [&](const char* trigger, const char* limit, const char* quantity, const char* type) {
        leg.trigger_price = fyers_num(row, trigger);
        leg.limit_price = fyers_num(row, limit);
        leg.quantity = fyers_num(row, quantity);
        leg.order_type = fyers_int(row, type) == 2 ? OrderType::Market : OrderType::Limit;
        order.triggers.append(leg);
    };
    add("price_trigger", "price_limit", "qty", "ord_type");
    if (fyers_int(row, "gtt_oco_ind") == 2) {
        order.type = GttOrderType::OCO;
        add("price2_trigger", "price2_limit", "qty2", "ord_type2");
        // The stop first: of a sale the lower trigger, of a purchase the higher one
        const bool sale = leg.side == OrderSide::Sell;
        std::sort(order.triggers.begin(), order.triggers.end(), [sale](const GttTrigger& a, const GttTrigger& b) {
            return sale ? a.trigger_price < b.trigger_price : a.trigger_price > b.trigger_price;
        });
    }
    return order;
}

GttPlaceResponse FyersBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kFyersId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kFyersId, kFyersName)};
    if (const QString problem = fyers_trigger_problem(order, *listing); !problem.isEmpty())
        return {false, {}, problem};
    const auto answer = ask(creds, "POST", kFyersTriggers,
                            {{"symbol", fyers_ticker(*listing)},
                             {"side", order.triggers.first().side == OrderSide::Buy ? 1 : -1},
                             {"productType", fyers_product(order.triggers.first().product)},
                             {"orderInfo", fyers_legs(order, *listing)}});
    if (!answer.success)
        return {false, {}, answer.error};
    const QString id = fyers_text(*answer.data, "id");
    if (id.isEmpty())
        return {false, {}, "Fyers gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<QVector<GttOrder>> FyersBroker::gtt_list(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/api/v3/gtt/orders", "orderBook");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<GttOrder> orders;
    for (const QJsonValue& row : *list.data)
        orders.append(fyers_trigger_order(row.toObject()));
    return {true, orders};
}

ApiResponse<GttOrder> FyersBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = gtt_list(creds);
    if (!list.success)
        return {false, std::nullopt, list.error};
    for (const GttOrder& order : *list.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, "Fyers has no trigger order " + gtt_id + '.'};
}

ApiResponse<GttOrder> FyersBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                              const GttOrder& updated) {
    const auto listing = broker_listing(updated.symbol, updated.exchange, kFyersId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kFyersId, kFyersName)};
    if (const QString problem = fyers_trigger_problem(updated, *listing); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return {false, std::nullopt, now.error};
    if (now.data->status != QLatin1String("active"))
        return {false, std::nullopt, "The trigger order " + gtt_id + " does not wait any more."};
    const GttTrigger& was = now.data->triggers.first();
    const GttTrigger& leg = updated.triggers.first();
    if (now.data->symbol != listing->symbol || now.data->exchange != listing->exchange ||
        now.data->type != updated.type || was.side != leg.side || was.product != leg.product)
        return {false, std::nullopt,
                "Fyers changes the prices and the quantity of a trigger order, nothing else. Cancel it and place a new "
                "one."};
    const auto answer =
        ask(creds, "PATCH", kFyersTriggers, {{"id", gtt_id}, {"orderInfo", fyers_legs(updated, *listing)}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QString id = fyers_text(*answer.data, "id");
    GttOrder order = updated;
    order.gtt_id = id.isEmpty() ? gtt_id : id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> FyersBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "DELETE", kFyersTriggers, {{"id", gtt_id}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    return {true, *answer.data};
}

} // namespace fincept::trading

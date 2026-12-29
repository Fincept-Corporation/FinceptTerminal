// UpstoxBroker — Upstox's API, https://upstox.com/developer/api-documentation
//
// BrokerCredentials: api_key = the key of the app, api_secret = what exchange_token() takes, access_token =
// the session until half past three in the morning, additional_data = JSON {token_expires_at}.

#include "trading/brokers/upstox/UpstoxBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/OptionChainSlice.h"
#include "trading/brokers/TotpEntry.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kUpstoxTag = "UpstoxBroker";
const QString kUpstoxId = QStringLiteral("upstox");
const QString kUpstoxName = QStringLiteral("Upstox");
const QString kUpstoxOrders = QStringLiteral("https://api-hft.upstox.com/v3/order/"); // a server of their own
const QString kUpstoxTriggers = QStringLiteral("/v3/order/gtt");
constexpr qsizetype kUpstoxQuotesPerCall = 500;

QString upstox_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double upstox_num(const QJsonObject& row, const char* key) {
    return upstox_text(row, key).toDouble(); // text, or null, in some answers
}

QString upstox_encoded(const QString& text) {
    return QString::fromLatin1(QUrl::toPercentEncoding(text));
}

// {"status": "error", "errors": [{"error_code": "UDAPI100050", "message": …}]}
QString upstox_error_code(const BrokerHttpResponse& resp) {
    const QJsonObject error = resp.json.value("errors").toArray().at(0).toObject();
    const QString code = upstox_text(error, "error_code");
    return code.isEmpty() ? upstox_text(error, "errorCode") : code;
}

bool upstox_too_fast(const BrokerHttpResponse& resp) {
    return resp.status_code == 429 || upstox_error_code(resp) == QLatin1String("UDAPI10005");
}

bool upstox_session_over(const BrokerHttpResponse& resp) {
    const QString code = upstox_error_code(resp);
    return code == QLatin1String("UDAPI100050") || (code.isEmpty() && resp.status_code == 401);
}

QString upstox_reason(const BrokerHttpResponse& resp) {
    const QString code = upstox_error_code(resp);
    if (upstox_too_fast(resp))
        return kUpstoxName + ": too many requests at once. Try again in a minute.";
    if (code == QLatin1String("UDAPI1154"))
        return QStringLiteral("Upstox takes orders only from the internet address registered at "
                              "account.upstox.com/developer/apps. (UDAPI1154)");
    const QString text = upstox_text(resp.json.value("errors").toArray().at(0).toObject(), "message");
    if (!text.isEmpty() && !code.isEmpty())
        return text + " (" + code + ')' + (code == QLatin1String("UDAPI100500") ? ": outcome unknown" : "");
    if (!text.isEmpty())
        return text;
    return resp.error.isEmpty() ? kUpstoxName + " gave no readable answer: outcome unknown." : resp.error;
}

bool upstox_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

// How much the terminal counts for one of Upstox's: there commodities of MCX go by the lot, here by what is
// in it.
int upstox_lot(const Instrument& listing) {
    return listing.exchange == QLatin1String("MCX") ? std::max(1, listing.lot_size) : 1;
}

// A row of one of its books: whose it is, by our name.
struct UpstoxItem {
    ListingName name{};
    double lot = 1;
};

UpstoxItem upstox_item(const QJsonObject& row) {
    const QString key = upstox_text(row, "instrument_token"); // "NSE_FO|52567"
    const QString symbol = upstox_text(row, row.contains("trading_symbol") ? "trading_symbol" : "tradingsymbol");
    UpstoxItem item;
    item.name = key.contains('|') ? app_name(symbol, key.section('|', 0, 0), kUpstoxId, norm::stable_token(key))
                                  : app_name(symbol, upstox_text(row, "exchange"), kUpstoxId);
    if (const auto listing = InstrumentService::instance().find(item.name.symbol, item.name.exchange, kUpstoxId))
        item.lot = upstox_lot(*listing);
    return item;
}

// Empty for a kind of order that Upstox does not take.
QString upstox_product(ProductType product) {
    return product == ProductType::Intraday                                     ? QStringLiteral("I")
           : product == ProductType::Delivery || product == ProductType::Margin ? QStringLiteral("D")
           : product == ProductType::MTF                                        ? QStringLiteral("MTF")
                                                                                : QString();
}

QString upstox_product_name(const QString& word, const QString& exchange) {
    if (word == QLatin1String("D"))
        return exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE") ? QStringLiteral("CNC")
                                                                                    : QStringLiteral("NRML");
    return word == QLatin1String("I") ? QStringLiteral("MIS") : word;
}

// Why Upstox trades no such thing, or not `quantity` of it; empty when it does.
QString upstox_trade_problem(const Instrument& listing, ProductType product, double quantity) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (upstox_product(product).isEmpty())
        return QStringLiteral("Upstox takes MIS, CNC, MTF and NRML orders, but no bracket or cover orders.");
    if (upstox_is_contract(listing) && (product == ProductType::Delivery || product == ProductType::MTF))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    if (!upstox_is_contract(listing) && product == ProductType::Margin)
        return QStringLiteral(
            "Margin (NRML) is for futures and options. Shares are Delivery (CNC), MTF or Intraday (MIS).");
    if (qRound64(quantity) % upstox_lot(listing) != 0)
        return listing.symbol + QStringLiteral(" is traded in lots of %1.").arg(upstox_lot(listing));
    return {};
}

double upstox_price(const Instrument& listing, double price) {
    return tick_price_text(price, listing.tick_size).toDouble();
}

// The type and the prices of an order. -1: Upstox sets the limit that the exchanges want of a market order.
QJsonObject upstox_terms(const Instrument& listing, OrderType type, double price, double stop_price) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const bool limit = type == OrderType::Limit || type == OrderType::StopLossLimit;
    QJsonObject terms{{"order_type", stop ? (limit ? "SL" : "SL-M") : (limit ? "LIMIT" : "MARKET")},
                      {"price", limit ? upstox_price(listing, price) : 0.0},
                      {"trigger_price", stop ? upstox_price(listing, stop_price) : 0.0}};
    if (!limit)
        terms["market_protection"] = -1;
    return terms;
}

QString upstox_order_state(const QJsonObject& order) {
    static const QHash<QString, QString> kStates{
        {"cancelled after market order", "cancelled"},
        {"put order req received", "pending"},
        {"validation pending", "pending"},
        {"open pending", "pending"},
        {"after market order req received", "pending"}, // for the next session
        {"modify after market order req received", "pending"},
    };
    const QString word = upstox_text(order, "status").toLower();
    const QString state = kStates.value(word, order_state(word));
    return !order_is_done(state) && upstox_num(order, "filled_quantity") > 0 ? QStringLiteral("partial") : state;
}

// "2023-10-19 09:23:23", and "03-Aug-2017 15:03:42" in the list of trades
QString upstox_iso_time(const QString& text) {
    const QString time = ist_iso_time(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    return time.isEmpty() ? ist_iso_time(text, QStringLiteral("dd-MMM-yyyy HH:mm:ss")) : time;
}

BrokerPosition upstox_position(const QJsonObject& o) {
    const UpstoxItem item = upstox_item(o);
    const double held = upstox_num(o, "quantity"), price = upstox_num(o, "last_price");
    const double bought = upstox_num(o, "day_buy_quantity"), sold = upstox_num(o, "day_sell_quantity");
    const double came_in = upstox_num(o, "overnight_buy_quantity"), went_out = upstox_num(o, "overnight_sell_quantity");
    const double buy_price = upstox_num(o, "buy_price"), sell_price = upstox_num(o, "sell_price");
    const double close = upstox_num(o, "close_price"), given = upstox_num(o, "multiplier");
    const double worth = given > 0 ? given : 1.0;
    // Its multiplier shows whether it counts lots. Where it does not, the smaller of the two readings: an
    // order to close the position is never too large then.
    const double lot = worth > 1 || std::fmod(held, item.lot) != 0 ? item.lot : 1.0;
    BrokerPosition p;
    p.symbol = item.name.symbol;
    p.exchange = item.name.exchange;
    p.product_type = upstox_product_name(upstox_text(o, "product"), p.exchange);
    p.quantity = held * lot;
    p.multiplier = worth / lot;
    p.side = held > 0 ? "LONG" : held < 0 ? "SHORT" : "";
    p.ltp = price;
    p.avg_price = upstox_num(o, "average_price"); // null for some
    if (!(p.avg_price > 0))
        p.avg_price = held < 0 ? sell_price : buy_price;
    if (held != 0 && price > 0 && p.avg_price > 0)
        p.pnl_pct = (price - p.avg_price) / p.avg_price * (held > 0 ? 100.0 : -100.0);
    // Its own result of a position from yesterday can leave out what was paid for it: worked out from the
    // trades when these make up the position.
    const double carried = came_in - went_out;
    const bool complete = carried + bought - sold == held && (held == 0 || price > 0);
    p.pnl = complete ? worth * ((went_out + sold) * sell_price - (came_in + bought) * buy_price + held * price)
                     : upstox_num(o, "pnl");
    if (complete && (carried == 0 || close > 0))
        p.day_pnl = worth * day_result(bought * upstox_num(o, "day_buy_price"), sold * upstox_num(o, "day_sell_price"),
                                       held, price, carried, close);
    return p;
}

QVector<DepthLevel> upstox_levels(const QJsonObject& price, const char* side) {
    QVector<DepthLevel> levels;
    const QJsonArray list = price.value("depth").toObject().value(QLatin1String(side)).toArray();
    for (const QJsonValue& row : list) {
        const QJsonObject o = row.toObject();
        if (const double at = upstox_num(o, "price"); at > 0)
            levels.append({at, qRound(upstox_num(o, "quantity")), qRound(upstox_num(o, "orders"))});
    }
    return levels;
}

BrokerQuote upstox_quote(const QJsonObject& o) {
    const QJsonObject ohlc = o.value("ohlc").toObject();
    const QVector<DepthLevel> bids = upstox_levels(o, "buy"), asks = upstox_levels(o, "sell");
    BrokerQuote quote;
    quote.ltp = std::round(upstox_num(o, "last_price") * 1e4) / 1e4; // 76.58999633789062
    quote.open = upstox_num(ohlc, "open");
    quote.high = upstox_num(ohlc, "high");
    quote.low = upstox_num(ohlc, "low");
    quote.close = upstox_num(o, "prev_close_price"); // the "close" beside the others is the day's own
    quote.volume = upstox_num(o, "volume");
    quote.oi = qRound64(upstox_num(o, "oi"));
    if (const double before = upstox_num(o, "previous_oi"); before > 0)
        quote.oi_change_pct = (static_cast<double>(quote.oi) - before) / before * 100.0;
    quote.timestamp = upstox_text(o, "last_trade_time").toLongLong();
    if (!bids.isEmpty()) {
        quote.bid = bids.first().price;
        quote.bid_size = bids.first().quantity;
    }
    if (!asks.isEmpty()) {
        quote.ask = asks.first().price;
        quote.ask_size = asks.first().quantity;
    }
    return quote;
}

TokenExchangeResponse upstox_no_session(const QString& why) {
    LOG_ERROR(kUpstoxTag, logf("Broker sign-in failed", {{"broker", kUpstoxId}, {"error", why}}));
    return {.success = false, .error = why};
}

} // namespace

QMap<QString, QString> UpstoxBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"Authorization", "Bearer " + creds.access_token}, {"Accept", "application/json"}};
}

ApiResponse<QJsonValue> UpstoxBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                          const QJsonObject& body) const {
    const QString address = path.startsWith('/') ? QLatin1String(base_url()) + path : path;
    const auto send = [&] {
        return BrokerHttp::instance().send(
            QLatin1String(method), address,
            body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact),
            body.isEmpty() ? QString() : QStringLiteral("application/json"), auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    for (int pause = 1; pause <= 2 && upstox_too_fast(resp); ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send();
    }
    if (resp.success && upstox_text(resp.json, "status") == QLatin1String("success"))
        return {true, resp.json.value("data")};
    const QString reason = upstox_reason(resp);
    return {false, std::nullopt, upstox_session_over(resp) ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> UpstoxBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    if (!answer.data->isArray() && !answer.data->isNull())
        return {false, std::nullopt, "Upstox gave no readable answer."};
    return {true, answer.data->toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse UpstoxBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                   const QString& auth_code) {
    const QString key = api_key.trimmed(), entry = api_secret.trimmed(), typed = auth_code.trimmed();
    if (key.isEmpty() || entry.isEmpty())
        return upstox_no_session(QStringLiteral("Enter the API key of your Upstox app, and your PIN, ::: and TOTP."));
    BrokerHttpResponse resp;
    if (entry.contains(QLatin1String(":::"))) {
        const TotpEntry totp = totp_entry(entry.section(QStringLiteral(":::"), 1));
        if (totp.code.isEmpty())
            return upstox_no_session(QStringLiteral("Enter your PIN, then ::: and the six digits your authenticator "
                                                    "app shows now, or the secret it was set up with."));
        const QJsonObject body{{"totp", totp.code}, {"pin", entry.section(QStringLiteral(":::"), 0, 0).trimmed()}};
        resp = BrokerHttp::instance().send(
            "POST", QLatin1String(base_url()) + QStringLiteral("/v2/totp-login/authorization/token"),
            QJsonDocument(body).toJson(QJsonDocument::Compact), QStringLiteral("application/json"),
            {{"x-api-key", key}, {"Accept", "application/json"}});
    } else {
        if (typed.isEmpty())
            return upstox_no_session(QStringLiteral(
                "With the API secret, open api.upstox.com/v2/login/authorization/dialog?response_type=code&"
                "client_id=(your API key)&redirect_uri=(your app's redirect URL) in a browser, sign in and paste the "
                "address it ends at. With PIN:::TOTP there is no need to."));
        // "http://127.0.0.1/?code=mk404x&state=…"; the token call wants the address as the app has it.
        const QUrl landed(typed);
        const QString found = QUrlQuery(landed).queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
        QString redirect = QStringLiteral("http://127.0.0.1");
        if (!found.isEmpty() && !landed.host().isEmpty())
            redirect = landed
                           .adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment |
                                     (landed.path() == QLatin1String("/") ? QUrl::RemovePath : QUrl::None))
                           .toString();
        const QString form =
            QStringLiteral("code=%1&client_id=%2&client_secret=%3&redirect_uri=%4&grant_type=%5")
                .arg(upstox_encoded(found.isEmpty() ? typed : found), upstox_encoded(key), upstox_encoded(entry),
                     upstox_encoded(redirect), QStringLiteral("authorization_code"));
        resp = BrokerHttp::instance().send(
            "POST", QLatin1String(base_url()) + QStringLiteral("/v2/login/authorization/token"), form.toUtf8(),
            QStringLiteral("application/x-www-form-urlencoded"), {{"Accept", "application/json"}});
    }
    const QString token = upstox_text(resp.json, "access_token");
    if (token.isEmpty())
        return upstox_no_session(upstox_reason(resp));
    LOG_INFO(kUpstoxTag, logf("Broker sign-in succeeded", {{"broker", kUpstoxId}}));
    return {.success = true,
            .access_token = token,
            .user_id = upstox_text(resp.json, "user_id"),
            .additional_data = with_token_expiry({}, next_ist_flush_epoch(3, 30))};
}

TokenExchangeResponse UpstoxBroker::refresh_session(const BrokerCredentials& creds) {
    if (!creds.api_secret.contains(QLatin1String(":::")) ||
        !totp_entry(creds.api_secret.section(QStringLiteral(":::"), 1)).from_secret)
        return {.success = false, .error = "Upstox ends every session at 3:30 in the morning. Sign in again."};
    return exchange_token(creds.api_key, creds.api_secret, {});
}

SessionCheck UpstoxBroker::validate_session(const BrokerCredentials& creds) {
    const auto profile = ask(creds, "GET", "/v2/user/profile");
    if (profile.success)
        return {SessionCheck::Status::Valid, 0, {}};
    return {profile.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) ? SessionCheck::Status::Expired
                                                                       : SessionCheck::Status::Inconclusive,
            0, profile.error};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse UpstoxBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kUpstoxId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kUpstoxId, kUpstoxName)};
    if (const QString problem = upstox_trade_problem(*listing, order.product_type, order.quantity); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Upstox takes DAY and IOC orders, not " + validity + '.'};
    const bool stop = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
    if (stop && !(order.stop_price > 0))
        return {false, {}, "A stop order needs its trigger price."};
    // It goes by the clock, whatever "is_amo" says: an order for tomorrow would trade at once.
    const bool open_now = broker_prices_move(listing->exchange, QDateTime::currentDateTimeUtc());
    if (order.amo && open_now)
        return {false, {}, "The market is open. Upstox takes orders for the next session only after it has closed."};

    const QString reference = client_order_ref_for(order);
    QJsonObject body = upstox_terms(*listing, order.order_type, order.price, order.stop_price);
    body["instrument_token"] = listing->broker_token;
    body["transaction_type"] = order.side == OrderSide::Buy ? "BUY" : "SELL";
    body["quantity"] = qRound64(order.quantity) / upstox_lot(*listing);
    body["product"] = upstox_product(order.product_type);
    body["validity"] = validity;
    body["disclosed_quantity"] = 0;
    body["is_amo"] = order.amo;
    body["slice"] = false; // UnifiedTrading has done that
    body["tag"] = reference;
    const auto answer = ask(creds, "POST", kUpstoxOrders + "place", body);
    QString order_id =
        answer.data.value_or(QJsonValue()).toObject().value("order_ids").toArray().at(0).toVariant().toString();
    // No answer in time says nothing about the order: look whether it is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const auto history = rows(creds, "/v2/order/history?tag=" + reference);
        order_id = upstox_text(history.data.value_or(QJsonArray()).last().toObject(), "order_id");
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Upstox gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    return {true,
            order_id,
            {},
            order.amo || open_now ? QString() : "The market is closed. Upstox keeps the order for the next session."};
}

OrderPlaceResponse UpstoxBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kUpstoxId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kUpstoxId, kUpstoxName));
    if (qRound64(change.quantity) % upstox_lot(*listing) != 0)
        return refuse(listing->symbol + QStringLiteral(" is traded in lots of %1.").arg(upstox_lot(*listing)));
    // The validity has to be told again.
    const auto now = ask(creds, "GET", "/v2/order/details?order_id=" + change.now.order_id);
    if (!now.success || !now.data)
        return refuse(now.error);
    const QJsonObject row = now.data->toObject();
    if (upstox_text(row, "product") == QLatin1String("CO"))
        return refuse(QStringLiteral("Change a cover order in Upstox's own app."));
    QJsonObject body = upstox_terms(*listing, change.type, change.price, change.stop_price);
    body["order_id"] = change.now.order_id;
    // What has filled included. As long as it stays the same, just as Upstox has it.
    body["quantity"] = change.quantity == change.now.quantity ? qRound64(upstox_num(row, "quantity"))
                                                              : qRound64(change.quantity) / upstox_lot(*listing);
    body["validity"] = upstox_text(row, "validity").isEmpty() ? "DAY" : upstox_text(row, "validity");
    if (const qint64 shown = qRound64(upstox_num(row, "disclosed_quantity")); shown > 0)
        body["disclosed_quantity"] = shown;
    const auto answer = ask(creds, "PUT", kUpstoxOrders + "modify", body);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString order_id = upstox_text(answer.data->toObject(), "order_id");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id, {}, {}};
}

ApiResponse<QJsonObject> UpstoxBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "DELETE", kUpstoxOrders + "cancel?order_id=" + order_id);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<QVector<BrokerOrderInfo>> UpstoxBroker::get_orders(const BrokerCredentials& creds) {
    static const QHash<QString, OrderType> kTypes{{"LIMIT", OrderType::Limit},
                                                  {"MARKET", OrderType::Market},
                                                  {"SL", OrderType::StopLossLimit},
                                                  {"SL-M", OrderType::StopLoss}};
    const auto book = rows(creds, "/v2/order/retrieve-all");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const UpstoxItem item = upstox_item(o);
        const auto side = order_side_from_str(upstox_text(o, "transaction_type"));
        const QString type = upstox_text(o, "order_type");
        const auto known_type = kTypes.constFind(type);
        BrokerOrderInfo info;
        info.order_id = upstox_text(o, "order_id");
        info.exchange_order_id = upstox_text(o, "exchange_order_id");
        info.symbol = item.name.symbol;
        info.exchange = item.name.exchange;
        info.side = side ? QLatin1String(order_side_str(*side)) : upstox_text(o, "transaction_type");
        info.order_type = known_type == kTypes.cend() ? type : QLatin1String(order_type_str(*known_type));
        info.product_type = upstox_product_name(upstox_text(o, "product"), info.exchange);
        info.quantity = upstox_num(o, "quantity") * item.lot;
        info.price = upstox_num(o, "price");
        info.trigger_price = info.stop_price = upstox_num(o, "trigger_price");
        info.filled_qty = upstox_num(o, "filled_quantity") * item.lot;
        info.avg_price = upstox_num(o, "average_price");
        info.status = upstox_order_state(o);
        info.timestamp = upstox_iso_time(upstox_text(o, "order_timestamp"));
        info.message = upstox_text(o, "status_message");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> UpstoxBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/v2/order/trades/get-trades-for-day");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(upstox_text(o, "transaction_type"));
        if (!side)
            continue;
        const UpstoxItem item = upstox_item(o);
        BrokerFill fill;
        fill.fill_id = upstox_text(o, "trade_id");
        fill.order_id = upstox_text(o, "order_id");
        fill.symbol = item.name.symbol;
        fill.exchange = item.name.exchange;
        fill.product_type = upstox_product_name(upstox_text(o, "product"), fill.exchange);
        fill.side = *side;
        fill.quantity = upstox_num(o, "quantity") * item.lot;
        fill.price = upstox_num(o, "average_price");
        fill.timestamp = upstox_iso_time(upstox_text(o, "exchange_timestamp"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> UpstoxBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v2/portfolio/short-term-positions");
    if (!list.success)
        return {false, std::nullopt, list.error};
    // Shares bought with margin trading are in a list of their own. An account that has no margin trading may
    // be refused; any other failure would leave positions out.
    const auto financed = rows(creds, "/v3/portfolio/mtf-positions");
    if (!financed.success) {
        const bool refused = financed.error.contains(QLatin1String("(UDAPI")) && !answer_lost(financed.error) &&
                             !financed.error.startsWith(QLatin1String("[TOKEN_EXPIRED]"));
        if (!refused)
            return {false, std::nullopt, financed.error};
        LOG_WARN(kUpstoxTag, logf("No margin trading positions", {{"reason", financed.error}}));
    }
    QVector<BrokerPosition> positions;
    for (const QJsonArray& part : {*list.data, financed.data.value_or(QJsonArray())}) {
        for (const QJsonValue& row : part) {
            const QJsonObject o = row.toObject();
            const bool traded = upstox_num(o, "day_buy_quantity") > 0 || upstox_num(o, "day_sell_quantity") > 0;
            if (upstox_num(o, "quantity") != 0 || traded)
                positions.append(upstox_position(o));
        }
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> UpstoxBroker::get_holdings(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v2/portfolio/long-term-holdings");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        // All of them, sold today or not: that is in "cnc_used_quantity" (Get Holdings; community topic 5770).
        h.quantity = upstox_num(o, "quantity");
        if (h.quantity <= 0 || upstox_text(o, "product") == QLatin1String("MTF")) // those are positions here
            continue;
        const UpstoxItem item = upstox_item(o);
        h.symbol = item.name.symbol;
        h.exchange = item.name.exchange;
        h.avg_price = upstox_num(o, "average_price"); // null for shares that were received, not bought
        h.ltp = upstox_num(o, "last_price");
        h.prev_close = upstox_num(o, "close_price");
        h.invested_value = h.quantity * h.avg_price;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.avg_price > 0) {
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> UpstoxBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/v3/user/get-funds-and-margin");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject data = answer.data->toObject(), usable = data.value("available_to_trade").toObject();
    const QJsonObject cash = usable.value("cash_available_to_trade").toObject(),
                      pledge = usable.value("pledge_available_to_trade").toObject();
    if (cash.isEmpty())
        return {false, std::nullopt, "Upstox gave no funds."};
    BrokerFunds funds;
    funds.collateral = upstox_num(pledge.value("margin_from_pledge").toObject(), "total");
    const double pledge_used = upstox_num(pledge.value("margin_used").toObject(), "total");
    funds.available_balance = usable.contains("total") ? upstox_num(usable, "total")
                                                       : upstox_num(cash, "total") + funds.collateral - pledge_used;
    funds.used_margin = upstox_num(cash.value("margin_used").toObject(), "total") + pledge_used;
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = data;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> UpstoxBroker::live_prices(const BrokerCredentials& creds,
                                                                   const QStringList& keys) const {
    QHash<QString, QJsonObject> found;
    for (qsizetype i = 0; i < keys.size(); i += kUpstoxQuotesPerCall) {
        QStringList wanted;
        for (const QString& key : keys.mid(i, kUpstoxQuotesPerCall))
            wanted << upstox_encoded(key); // they contain '|' and spaces
        const auto answer = ask(creds, "GET", "/v3/market-quote/quotes?instrument_key=" + wanted.join(','));
        if (!answer.success || !answer.data)
            return {false, std::nullopt, answer.error};
        const QJsonObject prices = answer.data->toObject(); // by "NSE_EQ:NHPC"
        for (const QJsonValue& price : prices)
            found.insert(upstox_text(price.toObject(), "instrument_token"), price.toObject());
    }
    return {true, found};
}

ApiResponse<QVector<BrokerQuote>> UpstoxBroker::get_quotes(const BrokerCredentials& creds,
                                                           const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kUpstoxId);
    QStringList keys;
    for (const QuoteTarget& target : targets) {
        if (!keys.contains(target.listing.broker_token))
            keys << target.listing.broker_token;
    }
    const auto prices = live_prices(creds, keys);
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const auto& price_of = *prices.data;
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& target : targets) {
        const BrokerQuote quote = upstox_quote(price_of.value(target.listing.broker_token));
        if (quote.ltp > 0)
            quotes.append(target.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> UpstoxBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                        const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kUpstoxId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kUpstoxId, kUpstoxName)};
    const auto prices = live_prices(creds, {listing->broker_token});
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const QJsonObject price = prices.data->value(listing->broker_token);
    if (price.isEmpty())
        return {false, std::nullopt, "Upstox has no prices of " + listing->symbol + " now."};
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = upstox_levels(price, "buy");
    depth.asks = upstox_levels(price, "sell");
    depth.ltp = upstox_quote(price).ltp;
    depth.volume = upstox_num(price, "volume");
    depth.oi = upstox_num(price, "oi");
    return {true, depth};
}

ApiResponse<QVector<OptionChainEntry>> UpstoxBroker::get_option_chain(const BrokerCredentials& creds,
                                                                      const QString& underlying,
                                                                      const QString& exchange, const QString& expiry,
                                                                      int strike_count) {
    const QString home = exchange == QLatin1String("BFO")                         ? QStringLiteral("BSE")
                         : exchange.isEmpty() || exchange == QLatin1String("NFO") ? QStringLiteral("NSE")
                                                                                  : exchange;
    if (!home.startsWith(QLatin1String("NSE")) && !home.startsWith(QLatin1String("BSE")))
        return {false, std::nullopt, "Upstox has option chains of indices and shares only."};
    const auto listing = broker_listing(underlying, home, kUpstoxId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(underlying, {}, kUpstoxId, kUpstoxName)};
    if (upstox_is_contract(*listing))
        return {false, std::nullopt, listing->symbol + " is a contract. Name what it is on."};
    const QDate day = norm::expiry_date(expiry);
    // Only some have options that expire every week.
    const QStringList days = day.isValid()
                                 ? QStringList{day.toString(Qt::ISODate)}
                                 : QStringList{QStringLiteral("current_week"), QStringLiteral("current_month")};
    const QString path = "/v2/option/chain?instrument_key=" + upstox_encoded(listing->broker_token) + "&expiry_date=";
    ApiResponse<QJsonArray> answer;
    for (const QString& when : days) {
        answer = rows(creds, path + when);
        if (answer.success && answer.data && !answer.data->isEmpty())
            break;
    }
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    if (answer.data->isEmpty())
        return {false, std::nullopt,
                "Upstox has no options on " + listing->symbol +
                    (day.isValid() ? " that expire on " + days.first() + '.' : QStringLiteral("."))};

    const auto put = [](const QJsonObject& leg, QString& symbol, BrokerQuote& quote) {
        const QString key = upstox_text(leg, "instrument_key");
        if (key.isEmpty())
            return;
        const auto contract = InstrumentService::instance().find_by_token(
            norm::stable_token(key), app_exchange(key.section('|', 0, 0)), kUpstoxId);
        const QJsonObject market = leg.value("market_data").toObject();
        symbol = contract ? contract->symbol : QString();
        quote.ltp = upstox_num(market, "ltp");
        quote.close = upstox_num(market, "close_price");
        quote.volume = upstox_num(market, "volume");
        quote.oi = qRound64(upstox_num(market, "oi"));
        if (const double before = upstox_num(market, "prev_oi"); before > 0)
            quote.oi_change_pct = (static_cast<double>(quote.oi) - before) / before * 100.0;
        quote.bid = upstox_num(market, "bid_price");
        quote.bid_size = upstox_num(market, "bid_qty");
        quote.ask = upstox_num(market, "ask_price");
        quote.ask_size = upstox_num(market, "ask_qty");
        if (contract)
            quote = QuoteTarget{symbol, *contract}.named(quote);
    };
    QMap<double, OptionChainEntry> entries;
    double spot = 0.0;
    for (const QJsonValue& row : *answer.data) {
        const QJsonObject o = row.toObject();
        const double strike = upstox_num(o, "strike_price");
        if (!(strike > 0))
            continue;
        spot = upstox_num(o, "underlying_spot_price");
        OptionChainEntry& entry = entries[strike];
        entry.strike_price = strike;
        put(o.value("call_options").toObject(), entry.ce_symbol, entry.ce_quote);
        put(o.value("put_options").toObject(), entry.pe_symbol, entry.pe_quote);
    }
    return {true, slice_around_atm(entries.values(), strike_count, spot)};
}

ApiResponse<QVector<BrokerCandle>> UpstoxBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                             const QString& resolution, const QString& from_date,
                                                             const QString& to_date) {
    // Up to a quarter of an hour, a month at a time; beyond that a quarter; days, ten years
    static const QHash<QString, int> kDaysPerRequest{{"1", 28},   {"2", 28},   {"3", 28},  {"5", 28},
                                                     {"10", 28},  {"15", 28},  {"30", 88}, {"60", 88},
                                                     {"120", 88}, {"240", 88}, {"D", 3650}};
    const auto listing = broker_listing(symbol, {}, kUpstoxId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kUpstoxId, kUpstoxName)};
    const QString key = upstox_encoded(listing->broker_token);
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const int minutes = size.toInt();
        const QString unit = minutes == 0        ? QStringLiteral("days/1")
                             : minutes % 60 == 0 ? QStringLiteral("hours/%1").arg(minutes / 60)
                                                 : QStringLiteral("minutes/%1").arg(minutes);
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const QDate first = std::max(from.date(), QDate(minutes > 0 ? 2022 : 2000, 1, 1)); // it has none before
        QStringList calls;
        if (first <= to.date() && first < today)
            calls << QStringLiteral("/v3/historical-candle/%1/%2/%3/%4")
                         .arg(key, unit, to.date().toString(Qt::ISODate), first.toString(Qt::ISODate));
        if (to.date() == today) // the running day is not among them
            calls << QStringLiteral("/v3/historical-candle/intraday/%1/%2").arg(key, unit);
        for (const QString& call : std::as_const(calls)) {
            const auto answer = ask(creds, "GET", call);
            if (!answer.success)
                return answer.error;
            const QJsonArray candles = answer.data->toObject().value("candles").toArray();
            for (const QJsonValue& row : candles) { // [time, open, high, low, close, volume, open interest]
                const QJsonArray c = row.toArray();
                const QDateTime time = QDateTime::fromString(c.at(0).toString(), Qt::ISODate);
                const QDate day = time.toTimeZone(ist_zone()).date();
                if (!time.isValid() || day < first || day > to.date())
                    continue;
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
        }
        return {};
    };
    return fetch_bars({kUpstoxName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

static OrderMargin upstox_margin(const UnifiedOrder& order, const QJsonObject& row) {
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = upstox_num(row, "total_margin");
    margin.var_margin = upstox_num(row, "span_margin");
    margin.elm = upstox_num(row, "exposure_margin");
    margin.additional = upstox_num(row, "additional_margin") + upstox_num(row, "tender_margin");
    margin.cash = upstox_num(row, "equity_margin") + upstox_num(row, "net_buy_premium");
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return margin;
}

ApiResponse<BasketMargin> UpstoxBroker::get_basket_margins(const BrokerCredentials& creds,
                                                           const QVector<UnifiedOrder>& orders) {
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kUpstoxId);
        const QString problem = listing ? upstox_trade_problem(*listing, order.product_type, order.quantity)
                                        : no_listing_reason(order.symbol, order.exchange, kUpstoxId, kUpstoxName);
        if (!listing || !problem.isEmpty())
            return {false, std::nullopt, problem};
        QJsonObject leg{{"instrument_key", listing->broker_token},
                        {"quantity", qRound64(order.quantity) / upstox_lot(*listing)},
                        {"transaction_type", order.side == OrderSide::Buy ? "BUY" : "SELL"},
                        {"product", upstox_product(order.product_type)}};
        if (order.price > 0)
            leg["price"] = order.price;
        legs.append(leg);
    }
    const auto answer = ask(creds, "POST", "/v2/charges/margin", {{"instruments", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject data = answer.data->toObject();
    const QJsonArray margins = data.value("margins").toArray();
    BasketMargin basket;
    basket.initial_margin = upstox_num(data, "required_margin");
    basket.final_margin = upstox_num(data, "final_margin");
    for (qsizetype i = 0; i < std::min(margins.size(), orders.size()); ++i)
        basket.orders.append(upstox_margin(orders.at(i), margins.at(i).toObject()));
    if (!(basket.final_margin > 0))
        return {false, std::nullopt, "Upstox gave no margin."};
    return {true, basket};
}

ApiResponse<OrderMargin> UpstoxBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto basket = get_basket_margins(creds, {order});
    if (!basket.success || !basket.data)
        return {false, std::nullopt, basket.error};
    OrderMargin margin = basket.data->orders.value(0);
    margin.total = basket.data->final_margin;
    return {true, margin};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

// How far beyond the trigger the order may trade, in percent. Upstox takes no limit price there, but whole
// percents, or -1 for its own setting, which is meant for a stop. Nothing when neither keeps the limit.
static std::optional<int> upstox_protection(const GttTrigger& leg, const Instrument& listing) {
    if (!(leg.limit_price > 0))
        return -1;
    const double beyond =
        leg.side == OrderSide::Buy ? leg.limit_price - leg.trigger_price : leg.trigger_price - leg.limit_price;
    if (const int percent = static_cast<int>(beyond / leg.trigger_price * 100.0 + 1e-6); percent >= 1)
        return std::min(percent, 25);
    const auto usual = protected_limit(market_protection(listing, leg.side, leg.trigger_price));
    return usual && std::abs(*usual - leg.limit_price) < listing.tick_size / 2 ? std::optional(-1) : std::nullopt;
}

static QString upstox_trigger_problem(const GttOrder& order, const Instrument& listing) {
    if (order.type == GttOrderType::OCO || order.triggers.size() != 1)
        return QStringLiteral("Upstox's pairs of a stop and a target always open the position first. For one that is "
                              "open already it takes single trigger orders.");
    const GttTrigger& leg = order.triggers.first();
    if (const QString problem = upstox_trade_problem(listing, leg.product, leg.quantity); !problem.isEmpty())
        return problem;
    if (!(leg.trigger_price > 0))
        return QStringLiteral("A trigger order needs its trigger price.");
    if (!upstox_protection(leg, listing))
        return QStringLiteral("Upstox's trigger orders have no limit price. They trade at the trigger or up to 1% (or "
                              "more) beyond it: set a limit that far beyond the trigger, or use a limit order.");
    return {};
}

static QJsonObject upstox_trigger_rule(const GttTrigger& leg, const Instrument& listing, double last_price) {
    return {{"strategy", "ENTRY"}, // the one of a single trigger, also when it closes a position
            {"trigger_type", leg.trigger_price > last_price ? "ABOVE" : "BELOW"},
            {"trigger_price", upstox_price(listing, leg.trigger_price)}};
}

// One set up in Upstox's own app may open a position and then close it at a stop or a target. Until it is
// open, only that part counts.
static GttOrder upstox_trigger_order(const QJsonObject& row) {
    const UpstoxItem item = upstox_item(row);
    GttOrder order;
    order.gtt_id = upstox_text(row, "gtt_order_id");
    order.symbol = item.name.symbol;
    order.exchange = item.name.exchange;
    if (const qint64 created = upstox_text(row, "created_at").toLongLong() / 1'000'000; created > 0) // microseconds
        order.created_at = QDateTime::fromSecsSinceEpoch(created, ist_zone()).toString(Qt::ISODate);
    const QString product = upstox_product_name(upstox_text(row, "product"), order.exchange);
    QMap<QString, QJsonObject> rules; // "ENTRY", "STOPLOSS", "TARGET"
    const QJsonArray list = row.value("rules").toArray();
    for (const QJsonValue& rule : list)
        rules.insert(upstox_text(rule.toObject(), "strategy"), rule.toObject());
    if (rules.size() > 1 && upstox_text(rules.value("ENTRY"), "status") == QLatin1String("COMPLETED"))
        rules.remove("ENTRY");
    else if (rules.contains("ENTRY"))
        rules = {{"ENTRY", rules.value("ENTRY")}};
    QStringList states;
    for (const QJsonObject& rule : std::as_const(rules)) {
        GttTrigger trigger;
        trigger.trigger_price = upstox_num(rule, "trigger_price");
        trigger.order_type = OrderType::Market;
        trigger.quantity = upstox_num(row, "quantity") * item.lot;
        trigger.side = order_side_from_str(upstox_text(rule, "transaction_type")).value_or(OrderSide::Buy);
        trigger.product = product_from_broker_str(product);
        order.triggers.append(trigger);
        states << upstox_text(rule, "status");
    }
    order.type = order.triggers.size() > 1 ? GttOrderType::OCO : GttOrderType::Single;
    const auto any = [&states](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(),
                           [&states](const char* word) { return states.contains(QLatin1String(word)); });
    };
    order.status = any({"TRIGGERED", "OPEN", "COMPLETED"})     ? QStringLiteral("triggered")
                   : any({"SCHEDULED", "PENDING", "INACTIVE"}) ? QStringLiteral("active")
                   : any({"EXPIRED"})                          ? QStringLiteral("expired")
                   : any({"FAILED"})                           ? QStringLiteral("rejected")
                   : any({"CANCELLED"})                        ? QStringLiteral("cancelled")
                                                               : QStringLiteral("active");
    return order;
}

GttPlaceResponse UpstoxBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kUpstoxId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kUpstoxId, kUpstoxName)};
    if (const QString problem = upstox_trigger_problem(order, *listing); !problem.isEmpty())
        return {false, {}, problem};
    // Which way the trigger lies has to be told, and the wrong way round it would go off at once.
    double last_price = order.last_price;
    if (!(last_price > 0)) {
        const auto quotes = get_quotes(creds, {listing->exchange + ':' + listing->symbol});
        last_price = quotes.data.value_or(QVector<BrokerQuote>()).value(0).ltp;
    }
    const GttTrigger& leg = order.triggers.first();
    if (!(last_price > 0) || leg.trigger_price == last_price)
        return {false, {}, "A trigger order needs a last price that is not at its trigger."};
    QJsonObject rule = upstox_trigger_rule(leg, *listing, last_price);
    rule["market_protection"] = *upstox_protection(leg, *listing);
    const auto answer = ask(creds, "POST", kUpstoxTriggers + "/place",
                            {{"type", "SINGLE"},
                             {"quantity", qRound64(leg.quantity) / upstox_lot(*listing)},
                             {"product", upstox_product(leg.product)},
                             {"instrument_token", listing->broker_token},
                             {"transaction_type", leg.side == OrderSide::Buy ? "BUY" : "SELL"},
                             {"rules", QJsonArray{rule}}});
    if (!answer.success)
        return {false, {}, answer.error};
    const QString id = answer.data->toObject().value("gtt_order_ids").toArray().at(0).toString();
    if (id.isEmpty())
        return {false, {}, "Upstox gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<QVector<GttOrder>> UpstoxBroker::gtt_list(const BrokerCredentials& creds) {
    const auto list = rows(creds, kUpstoxTriggers);
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<GttOrder> orders;
    for (const QJsonValue& row : *list.data)
        orders.append(upstox_trigger_order(row.toObject()));
    return {true, orders};
}

ApiResponse<GttOrder> UpstoxBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = rows(creds, kUpstoxTriggers + "?gtt_order_id=" + upstox_encoded(gtt_id));
    if (!list.success || !list.data)
        return {false, std::nullopt, list.error};
    if (list.data->isEmpty()) // it does not keep those that are done
        return {false, std::nullopt, "Upstox has no trigger order " + gtt_id + " any more."};
    return {true, upstox_trigger_order(list.data->at(0).toObject())};
}

ApiResponse<GttOrder> UpstoxBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                               const GttOrder& updated) {
    const auto listing = broker_listing(updated.symbol, updated.exchange, kUpstoxId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kUpstoxId, kUpstoxName)};
    if (const QString problem = upstox_trigger_problem(updated, *listing); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto list = rows(creds, kUpstoxTriggers + "?gtt_order_id=" + upstox_encoded(gtt_id));
    if (!list.success || !list.data)
        return {false, std::nullopt, list.error};
    const QJsonObject row = list.data->at(0).toObject();
    const GttOrder now = upstox_trigger_order(row);
    const GttTrigger& leg = updated.triggers.first();
    if (row.isEmpty() || now.status != QLatin1String("active"))
        return {false, std::nullopt, "Upstox has no trigger order " + gtt_id + " that still waits."};
    if (upstox_text(row, "type") != QLatin1String("SINGLE"))
        return {false, std::nullopt, "This order was set up in Upstox's own app. Change it there."};
    GttTrigger before = now.triggers.first();
    if (now.symbol != listing->symbol || now.exchange != listing->exchange || before.side != leg.side ||
        before.product != leg.product)
        return {false, std::nullopt, "Upstox changes the trigger and the quantity of a trigger order, nothing else."};
    // How far beyond the trigger it may trade was set when it was placed, and does not come back.
    before.limit_price = protected_limit(market_protection(*listing, before.side, before.trigger_price)).value_or(0.0);
    if (upstox_protection(before, *listing) != upstox_protection(leg, *listing))
        return {false, std::nullopt,
                "Upstox keeps the distance between trigger and limit an order was placed with. Cancel this one and "
                "place a new one."};
    double last_price = updated.last_price;
    if (!(last_price > 0))
        last_price = get_quotes(creds, {listing->exchange + ':' + listing->symbol})
                         .data.value_or(QVector<BrokerQuote>())
                         .value(0)
                         .ltp;
    if (!(last_price > 0) || leg.trigger_price == last_price)
        return {false, std::nullopt, "A trigger order needs a last price that is not at its trigger."};
    const auto answer = ask(creds, "PUT", kUpstoxTriggers + "/modify",
                            {{"type", "SINGLE"},
                             {"gtt_order_id", gtt_id},
                             {"quantity", qRound64(leg.quantity) / upstox_lot(*listing)},
                             {"rules", QJsonArray{upstox_trigger_rule(leg, *listing, last_price)}}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QString id = answer.data->toObject().value("gtt_order_ids").toArray().at(0).toString();
    GttOrder order = updated;
    order.gtt_id = id.isEmpty() ? gtt_id : id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> UpstoxBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "DELETE", kUpstoxTriggers + "/cancel", {{"gtt_order_id", gtt_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

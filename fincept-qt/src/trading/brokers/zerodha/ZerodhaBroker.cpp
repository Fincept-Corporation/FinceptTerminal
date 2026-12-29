#include "trading/brokers/zerodha/ZerodhaBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/OptionChainSlice.h"
#include "trading/brokers/RequestPace.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/brokers/zerodha/ZerodhaAutoLogin.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kKiteTag = "ZerodhaBroker";
const QString kKiteId = QStringLiteral("zerodha");
const QString kKiteName = QStringLiteral("Zerodha");
const QString kKiteTime = QStringLiteral("yyyy-MM-dd HH:mm:ss"); // India's

QString kite_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double kite_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

bool kite_session_ended(const BrokerHttpResponse& resp) {
    return kite_text(resp.json, "error_type") == QLatin1String("TokenException");
}

// The "data" of an answer, or why there is none
ApiResponse<QJsonValue> kite_answer(const BrokerHttpResponse& resp) {
    if (resp.success && kite_text(resp.json, "status") == QLatin1String("success"))
        return {true, resp.json.value("data")};
    const QString said = kite_text(resp.json, "message");
    if (kite_session_ended(resp))
        return {false, std::nullopt, "[TOKEN_EXPIRED] The Zerodha session has ended, sign in again. (" + said + ')'};
    if (resp.success && said.isEmpty())
        return {false, std::nullopt, "Kite gave no readable answer: outcome unknown."};
    return {false, std::nullopt, resp.success ? said : http_failure(resp, said)};
}

// What quotes are asked by: "NSE:NIFTY 50"
QString kite_key(const Instrument& listing) {
    return listing.brexchange + ':' + listing.brsymbol;
}

ListingName kite_app_name(const QJsonObject& row) {
    return app_name(kite_text(row, "tradingsymbol"), kite_text(row, "exchange"), kKiteId,
                    kite_text(row, "instrument_token").toLongLong());
}

// Milliseconds since 1970 of "2021-06-08 15:45:52", 0 for anything else
qint64 kite_ms(const QJsonObject& row, const char* key) {
    QDateTime time = QDateTime::fromString(kite_text(row, key), kKiteTime);
    time.setTimeZone(ist_zone());
    return time.isValid() ? time.toMSecsSinceEpoch() : 0;
}

QString kite_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("BUY") : QStringLiteral("SELL");
}

bool kite_is_shares(const Instrument& listing) {
    return listing.exchange == QLatin1String("NSE") || listing.exchange == QLatin1String("BSE");
}

// Why Kite has no such order; empty when it has.
QString kite_order_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + " is an index and cannot be traded itself. Choose one of its futures or options.";
    if (product == ProductType::BracketOrder)
        return "Zerodha has ended bracket orders. Place a regular order with a stop-loss and a target.";
    if (kite_is_shares(listing) && product == ProductType::Margin)
        return "Margin (NRML) is for futures and options. Choose Delivery (CNC), Intraday (MIS) or MTF for shares.";
    if (!kite_is_shares(listing) && (product == ProductType::Delivery || product == ProductType::MTF))
        return "Delivery (CNC) and MTF are for shares. Choose Margin (NRML) or Intraday (MIS).";
    return {};
}

// What an order is and at what price, as it is sent and as it is changed: every field each time, since
// what is left out of a change stays as it was.
QMap<QString, QString> kite_terms(const Instrument& listing, OrderType type, double quantity, double price,
                                  double stop) {
    static const QHash<OrderType, QString> kTypes{{OrderType::Market, "MARKET"},
                                                  {OrderType::Limit, "LIMIT"},
                                                  {OrderType::StopLoss, "SL-M"},
                                                  {OrderType::StopLossLimit, "SL"}};
    const bool at_market = type == OrderType::Market || type == OrderType::StopLoss;
    const bool with_stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    QMap<QString, QString> terms{
        {"order_type", kTypes.value(type)},
        {"quantity", QString::number(qRound64(quantity))}, // MCX: lots, as in its list
        {"price", at_market ? QStringLiteral("0") : tick_price_text(price, listing.tick_size)},
        {"trigger_price", with_stop ? tick_price_text(stop, listing.tick_size) : QStringLiteral("0")},
    };
    // An API may send no order at any price: -1 lets Kite set how far it may go.
    if (at_market)
        terms.insert("market_protection", "-1");
    return terms;
}

QString kite_order_state(const QJsonObject& row) {
    static const QHash<QString, QString> kWords{
        {"COMPLETE", "filled"},
        {"REJECTED", "rejected"},
        {"TRIGGER PENDING", "trigger_pending"},
        {"PUT ORDER REQ RECEIVED", "pending"},
        {"VALIDATION PENDING", "pending"},
        {"OPEN PENDING", "pending"},
    };
    const QString word = kite_text(row, "status").toUpper();
    if (word.startsWith(QLatin1String("CANCELLED"))) // "CANCELLED AMO"
        return QStringLiteral("cancelled");
    if (word.contains(QLatin1String("AMO"))) // "AMO REQ RECEIVED": waits for the morning
        return QStringLiteral("pending");
    const QString state = kWords.value(word, QStringLiteral("open"));
    return state == QLatin1String("open") && kite_num(row, "filled_quantity") > 0 ? QStringLiteral("partial") : state;
}

// The second leg of a cover order, its stop: to cancel it is to leave the position at the market.
bool kite_is_cover_stop(const QJsonObject& row) {
    return kite_text(row, "variety") == QLatin1String("co") && !kite_text(row, "parent_order_id").isEmpty();
}

BrokerQuote kite_quote(const QJsonObject& o) {
    const QJsonObject day = o.value("ohlc").toObject();
    const QJsonObject depth = o.value("depth").toObject();
    const QJsonObject bid = depth.value("buy").toArray().at(0).toObject();
    const QJsonObject ask = depth.value("sell").toArray().at(0).toObject();
    BrokerQuote quote;
    quote.ltp = kite_num(o, "last_price");
    quote.open = kite_num(day, "open");
    quote.high = kite_num(day, "high");
    quote.low = kite_num(day, "low");
    quote.close = kite_num(day, "close"); // of the previous session
    quote.volume = kite_num(o, "volume");
    quote.oi = qRound64(kite_num(o, "oi"));
    quote.bid = kite_num(bid, "price");
    quote.bid_size = kite_num(bid, "quantity");
    quote.ask = kite_num(ask, "price");
    quote.ask_size = kite_num(ask, "quantity");
    const qint64 traded = kite_ms(o, "last_trade_time"); // an index has none
    quote.timestamp = traded > 0 ? traded : kite_ms(o, "timestamp");
    return quote;
}

QJsonObject kite_margin_order(const Instrument& listing, const UnifiedOrder& order) {
    const bool cover = order.product_type == ProductType::CoverOrder;
    QJsonObject o{{"exchange", listing.brexchange},
                  {"tradingsymbol", listing.brsymbol},
                  {"transaction_type", kite_side(order.side)},
                  {"variety", cover ? "co" : "regular"},
                  {"product", cover ? "MIS" : product_to_broker_str(order.product_type)}};
    auto terms = kite_terms(listing, order.order_type, order.quantity, order.price, order.stop_price);
    if (cover) // its margin depends on where the stop is
        terms["trigger_price"] = tick_price_text(order.stop_loss, listing.tick_size);
    o.insert("order_type", terms.value("order_type"));
    for (const char* number : {"quantity", "price", "trigger_price"})
        o.insert(QLatin1String(number), terms.value(QLatin1String(number)).toDouble());
    return o;
}

OrderMargin kite_margin(const QJsonObject& o) {
    const QJsonObject result = o.value("pnl").toObject();
    OrderMargin margin;
    margin.symbol = kite_text(o, "tradingsymbol");
    margin.exchange = kite_text(o, "exchange");
    margin.total = kite_num(o, "total");
    margin.var_margin = kite_num(o, "var");
    margin.additional = kite_num(o, "additional");
    margin.bo_margin = kite_num(o, "bo");
    margin.cash = kite_num(o, "cash");
    margin.pnl = kite_num(result, "realised") + kite_num(result, "unrealised");
    margin.leverage = kite_num(o, "leverage");
    return margin;
}

GttOrder kite_gtt(const QJsonObject& o) {
    static const QHash<QString, QString> kStates{{"disabled", "cancelled"}, {"deleted", "cancelled"}};
    const QJsonObject condition = o.value("condition").toObject();
    const ListingName name = kite_app_name(condition);
    const QString state = kite_text(o, "status").toLower();
    GttOrder order;
    order.gtt_id = kite_text(o, "id");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.last_price = kite_num(condition, "last_price");
    order.status = kStates.value(state, state);
    order.created_at = ist_iso_time(kite_text(o, "created_at"), kKiteTime);
    order.updated_at = ist_iso_time(kite_text(o, "updated_at"), kKiteTime);
    const QJsonArray triggers = condition.value("trigger_values").toArray();
    const QJsonArray legs = o.value("orders").toArray();
    for (qsizetype i = 0; i < legs.size(); ++i) {
        const QJsonObject row = legs.at(i).toObject();
        GttTrigger leg;
        leg.trigger_price = triggers.at(i).toVariant().toDouble();
        leg.limit_price = kite_num(row, "price");
        leg.quantity = kite_num(row, "quantity");
        leg.side = order_side_from_str(kite_text(row, "transaction_type")).value_or(OrderSide::Buy);
        leg.order_type = order_type_from_str(kite_text(row, "order_type")).value_or(OrderType::Limit);
        leg.product = product_from_broker_str(kite_text(row, "product"));
        order.triggers.append(leg);
    }
    if (order.triggers.size() == 2) {
        order.type = GttOrderType::OCO;
        if (order.triggers.first().side == OrderSide::Buy) // the stop first: for a purchase the upper one
            std::swap(order.triggers[0], order.triggers[1]);
    }
    return order;
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

ProductType ZerodhaBroker::product_from_wire(const QString& wire_product) const {
    if (wire_product == QLatin1String("CO"))
        return ProductType::CoverOrder;
    return product_from_broker_str(wire_product);
}

QMap<QString, QString> ZerodhaBroker::auth_headers(const BrokerCredentials& creds) const {
    QMap<QString, QString> headers{{"X-Kite-Version", "3"}};
    if (!creds.access_token.isEmpty())
        headers.insert("Authorization", "token " + creds.api_key + ':' + creds.access_token);
    return headers;
}

BrokerHttpResponse ZerodhaBroker::send(const BrokerCredentials& creds, const char* method, const QString& path,
                                       const Fields& fields) const {
    QByteArray form;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        form += (form.isEmpty() ? "" : "&") + it.key().toLatin1() + '=' + QUrl::toPercentEncoding(it.value());
    const QString type = form.isEmpty() ? QString() : QStringLiteral("application/x-www-form-urlencoded");
    const auto once = [&] {
        return BrokerHttp::instance().send(QLatin1String(method), QLatin1String(base_url()) + path, form, type,
                                           auth_headers(creds));
    };
    BrokerHttpResponse resp = once();
    if (resp.status_code == 429) { // turned away at the door, so asking again does nothing twice
        QThread::sleep(1);
        resp = once();
    }
    return resp;
}

ApiResponse<QJsonValue> ZerodhaBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                           const Fields& fields) const {
    return kite_answer(send(creds, method, path, fields));
}

ApiResponse<QJsonValue> ZerodhaBroker::ask_price(const BrokerCredentials& creds, const QString& path,
                                                 int a_second) const {
    wait_for_turn(kKiteId + QString::number(a_second) + creds.api_key, 1000 / a_second + 1);
    const auto resp = send(creds, "GET", path);
    const auto answer = kite_answer(resp);
    if (resp.status_code != 403 || (kite_session_ended(resp) && !ask(creds, "GET", "/user/profile").success))
        return answer;
    // The login works. What is missing is the subscription.
    return {false, std::nullopt,
            "Live market data unavailable: Kite refused it (" + kite_text(resp.json, "message") +
                "). This Kite API key has no active Kite Connect subscription. Account data and orders still work; "
                "subscribe at developers.kite.trade to get prices and history."};
}

ApiResponse<QVector<QJsonObject>> ZerodhaBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    QVector<QJsonObject> list;
    const QJsonArray given = answer.data->toArray();
    for (const QJsonValue& row : given)
        list.append(row.toObject());
    return {true, list};
}

// ── Session ─────────────────────────────────────────────────────────────────

QString ZerodhaBroker::kite_login_url(const QString& api_key) {
    return QStringLiteral("https://kite.zerodha.com/connect/login?v=3&api_key=%1").arg(api_key);
}

TokenExchangeResponse ZerodhaBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                    const QString& auth_code) {
    const auto refuse = [](const QString& why) {
        LOG_ERROR(kKiteTag, logf("Broker sign-in failed", {{"broker", kKiteId}, {"error", why}}));
        return TokenExchangeResponse{.success = false, .error = why};
    };
    static const QRegularExpression kInAddress(QStringLiteral("request_token=([^&#\\s]+)"));
    const QRegularExpressionMatch address = kInAddress.match(auth_code);
    const QString token =
        address.hasMatch() ? QUrl::fromPercentEncoding(address.captured(1).toUtf8()) : auth_code.trimmed();
    if (api_key.trimmed().isEmpty() || api_secret.trimmed().isEmpty())
        return refuse("Enter the API key and the API secret from developers.kite.trade.");
    if (token.isEmpty()) // not for the log: the key is in it
        return {.success = false,
                .error = "Sign in at " + kite_login_url(api_key.trimmed()) + " and paste the address you end at."};

    const QByteArray proof = (api_key.trimmed() + token + api_secret.trimmed()).toUtf8();
    const QByteArray checksum = QCryptographicHash::hash(proof, QCryptographicHash::Sha256).toHex();
    const auto resp =
        send({}, "POST", "/session/token",
             {{"api_key", api_key.trimmed()}, {"request_token", token}, {"checksum", QString::fromLatin1(checksum)}});
    if (kite_session_ended(resp)) // of this token: there is no session yet
        return refuse(kite_text(resp.json, "message") +
                      " A request token works once and for a few minutes: sign in on Kite again for a new one.");
    const auto answer = kite_answer(resp);
    const QJsonObject session = answer.data.value_or(QJsonValue()).toObject();
    if (kite_text(session, "access_token").isEmpty())
        return refuse(answer.success ? "Kite gave no session." : answer.error);
    LOG_INFO(kKiteTag, logf("Broker sign-in succeeded", {{"broker", kKiteId}}));
    return {.success = true,
            .access_token = kite_text(session, "access_token"),
            .user_id = kite_text(session, "user_id"),
            .additional_data = with_token_expiry({}, next_ist_flush_epoch(6, 0))};
}

TokenExchangeResponse ZerodhaBroker::login_with_totp(const QString& user_id, const QString& password,
                                                     const QString& api_key, const QString& api_secret,
                                                     const QString& totp_secret,
                                                     std::function<void(const QString&)> progress) {
    const zerodha::KiteSignIn sign_in = zerodha::kite_sign_in(user_id, password, api_key, totp_secret, progress);
    if (sign_in.request_token.isEmpty())
        return {.success = false, .error = sign_in.error};
    if (progress)
        progress("Exchanging token...");
    return exchange_token(api_key, api_secret, sign_in.request_token);
}

TokenExchangeResponse ZerodhaBroker::refresh_session(const BrokerCredentials& creds) {
    const QJsonObject kept = QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    const QString password = kept.value("password").toString();
    const QString totp_secret = kept.value("totp_secret").toString();
    if (creds.user_id.isEmpty() || password.isEmpty() || totp_secret.isEmpty())
        return {.success = false,
                .error = "Kite ends every session in the morning. Sign in again, or keep your password and TOTP secret "
                         "here to be signed in by itself."};
    return login_with_totp(creds.user_id, password, creds.api_key, creds.api_secret, totp_secret);
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse ZerodhaBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kKiteId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kKiteId, kKiteName)};
    if (const QString problem = kite_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Zerodha takes DAY and IOC orders, not " + validity + '.'};

    Fields fields = kite_terms(*listing, order.order_type, order.quantity, order.price, order.stop_price);
    const bool cover = order.product_type == ProductType::CoverOrder;
    if (cover) {
        const bool stop_type = order.order_type == OrderType::StopLoss || order.order_type == OrderType::StopLossLimit;
        if (!(order.stop_loss > 0) || order.take_profit > 0 || stop_type || order.amo)
            return {false,
                    {},
                    "A cover order is a market or limit order for today with a stop-loss and no target. "
                    "Enter the stop-loss, or place a regular order."};
        fields["trigger_price"] = tick_price_text(order.stop_loss, listing->tick_size);
    }
    const QString tag = client_order_ref_for(order, 20);
    fields.insert(Fields{{"exchange", listing->brexchange},
                         {"tradingsymbol", listing->brsymbol},
                         {"transaction_type", kite_side(order.side)},
                         {"product", cover ? QStringLiteral("MIS") : product_to_broker_str(order.product_type)},
                         {"validity", validity},
                         {"tag", tag}});
    const auto answer = ask(creds, "POST",
                            cover       ? "/orders/co"
                            : order.amo ? "/orders/amo"
                                        : "/orders/regular",
                            fields);
    QString number = kite_text(answer.data.value_or(QJsonValue()).toObject(), "order_id");
    // No answer, or none with a number, says nothing about the order: look whether it is there.
    if (number.isEmpty() && (answer.success || answer_lost(answer.error)))
        number = kite_text(order_row(creds, tag).data.value_or(QJsonObject()), "order_id");
    if (!number.isEmpty())
        return {true, number, {}};
    if (answer.success)
        return {false, {}, "Kite gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

ApiResponse<QJsonObject> ZerodhaBroker::order_row(const BrokerCredentials& creds, const QString& order) const {
    const auto book = rows(creds, "/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    for (const QJsonObject& row : *book.data) {
        if (!order.isEmpty() && (kite_text(row, "order_id") == order || kite_text(row, "tag") == order))
            return {true, row};
    }
    return {false, std::nullopt, "Zerodha's order book has no order " + order + '.'};
}

OrderPlaceResponse ZerodhaBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kKiteId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kKiteId, kKiteName));
    // An order is reached only under the variety it was placed as.
    const auto row = order_row(creds, change.now.order_id);
    if (!row.success)
        return refuse(row.error);
    Fields fields = kite_terms(*listing, change.type, change.quantity, change.price, change.stop_price);
    fields["validity"] = kite_text(*row.data, "validity");
    fields["disclosed_quantity"] = QString::number(qRound64(kite_num(*row.data, "disclosed_quantity")));
    if (kite_is_cover_stop(*row.data))
        fields["parent_order_id"] = kite_text(*row.data, "parent_order_id");
    const auto answer =
        ask(creds, "PUT", "/orders/" + kite_text(*row.data, "variety") + '/' + change.now.order_id, fields);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString number = kite_text(answer.data->toObject(), "order_id");
    return {true, number.isEmpty() ? change.now.order_id : number, {}};
}

ApiResponse<QJsonObject> ZerodhaBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto row = order_row(creds, order_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    if (kite_is_cover_stop(*row.data))
        return {false, std::nullopt,
                "This is the stop-loss of a cover order: without it the position would be closed at the market. Close "
                "the position if that is what you want."};
    const auto answer = ask(creds, "DELETE", "/orders/" + kite_text(*row.data, "variety") + '/' + order_id);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

OrderPlaceResponse ZerodhaBroker::close(const BrokerCredentials& creds, const BrokerPosition& position) {
    if (product_from_wire(position.product_type) != ProductType::CoverOrder)
        return IBroker::close(creds, position);
    // One leaves a cover order by cancelling its stop; an order the other way would open another one.
    const auto book = rows(creds, "/orders");
    if (!book.success)
        return {false, {}, book.error};
    QString closed;
    for (const QJsonObject& row : *book.data) {
        const ListingName name = kite_app_name(row);
        if (!kite_is_cover_stop(row) || order_is_done(kite_order_state(row)) || name.symbol != position.symbol ||
            name.exchange != position.exchange)
            continue;
        const QString number = kite_text(row, "order_id");
        const auto answer =
            ask(creds, "DELETE", "/orders/co/" + number + "?parent_order_id=" + kite_text(row, "parent_order_id"));
        if (!answer.success)
            return {false, closed, answer.error};
        closed = number;
    }
    if (closed.isEmpty())
        return {false, {}, "Zerodha lists no open stop-loss of this cover order. Close the position in Kite."};
    return {true, closed, {}};
}

ApiResponse<QVector<BrokerOrderInfo>> ZerodhaBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonObject& o : *book.data) {
        const ListingName name = kite_app_name(o);
        const auto type = order_type_from_str(kite_text(o, "order_type"));
        BrokerOrderInfo info;
        info.order_id = kite_text(o, "order_id");
        info.exchange_order_id = kite_text(o, "exchange_order_id");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = kite_text(o, "transaction_type").toLower();
        info.order_type = type ? QLatin1String(order_type_str(*type)) : kite_text(o, "order_type");
        info.product_type = kite_text(o, "product");
        info.quantity = kite_num(o, "quantity");
        info.price = kite_num(o, "price");
        info.trigger_price = info.stop_price = kite_num(o, "trigger_price");
        info.filled_qty = kite_num(o, "filled_quantity");
        info.avg_price = kite_num(o, "average_price");
        info.status = kite_order_state(o);
        info.timestamp = ist_iso_time(kite_text(o, "order_timestamp"), kKiteTime);
        info.message = kite_text(o, "status_message");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> ZerodhaBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/trades");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *book.data) {
        const auto side = order_side_from_str(kite_text(o, "transaction_type"));
        if (!side)
            continue;
        const ListingName name = kite_app_name(o);
        BrokerFill fill;
        fill.fill_id = kite_text(o, "trade_id");
        fill.order_id = kite_text(o, "order_id");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = kite_text(o, "product");
        fill.side = *side;
        fill.quantity = kite_num(o, "quantity");
        fill.price = kite_num(o, "average_price"); // of this one trade
        fill.timestamp = ist_iso_time(kite_text(o, "fill_timestamp"), kKiteTime);
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> ZerodhaBroker::get_positions(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/portfolio/positions");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    QVector<BrokerPosition> positions;
    const QJsonArray net = answer.data->toObject().value("net").toArray();
    for (const QJsonValue& row : net) {
        const QJsonObject o = row.toObject();
        BrokerPosition p;
        p.quantity = kite_num(o, "quantity");
        p.pnl = kite_num(o, "pnl");
        p.day_pnl = kite_num(o, "m2m");
        if (p.quantity == 0 && p.pnl == 0 && *p.day_pnl == 0)
            continue;
        const ListingName name = kite_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = kite_text(o, "product");
        p.avg_price = kite_num(o, "average_price");
        p.multiplier = kite_num(o, "multiplier"); // MCX: of a lot
        p.ltp = kite_num(o, "last_price");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> ZerodhaBroker::get_holdings(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/portfolio/holdings");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonObject& o : *book.data) {
        // As of this morning. Kite counts apart what is free, not delivered yet, pledged, and bought on margin
        // (MTF), and what of it was sold today. That is a negative position as well: "The quantity of the stock
        // appears as negative in the positions window and decreases from the holdings page" (support.zerodha.com).
        const QJsonObject on_margin = o.value("mtf").toObject();
        const double own = kite_num(o, "quantity") + kite_num(o, "used_quantity") + kite_num(o, "t1_quantity") +
                           kite_num(o, "collateral_quantity");
        const double funded = kite_num(on_margin, "quantity") + kite_num(on_margin, "used_quantity");
        BrokerHolding h;
        h.quantity = own + funded;
        if (!(h.quantity > 0))
            continue;
        const ListingName name = kite_app_name(o);
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.invested_value = own * kite_num(o, "average_price") + funded * kite_num(on_margin, "average_price");
        h.avg_price = h.invested_value / h.quantity;
        h.ltp = kite_num(o, "last_price");
        h.prev_close = kite_num(o, "close_price");
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were transferred have no price here
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
        holdings.append(h);
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> ZerodhaBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/user/margins");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject accounts = answer.data->toObject();
    if (accounts.isEmpty())
        return {false, std::nullopt, "Kite's answer has no balance in it."};
    BrokerFunds funds;
    for (const char* account : {"equity", "commodity"}) { // two purses
        const QJsonObject o = accounts.value(QLatin1String(account)).toObject();
        funds.available_balance += kite_num(o, "net");
        funds.used_margin += kite_num(o.value("utilised").toObject(), "debits");
        funds.collateral += kite_num(o.value("available").toObject(), "collateral");
    }
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = accounts;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> ZerodhaBroker::quotes_of(const BrokerCredentials& creds,
                                                                  const QStringList& keys) const {
    constexpr qsizetype kAtOnce = 500;
    QHash<QString, QJsonObject> quotes;
    QString error;
    for (qsizetype at = 0; at < keys.size(); at += kAtOnce) {
        QByteArray query;
        for (const QString& key : keys.mid(at, kAtOnce)) // "M&M", "NIFTY 50"
            query += (query.isEmpty() ? "?i=" : "&i=") + QUrl::toPercentEncoding(key, ":");
        const auto answer = ask_price(creds, "/quote" + QString::fromLatin1(query), 1);
        if (!answer.success || !answer.data) {
            error = answer.error;
            if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) || error.contains(QLatin1String("subscription")))
                break;
            continue;
        }
        const QJsonObject given = answer.data->toObject();
        for (auto it = given.begin(); it != given.end(); ++it)
            quotes.insert(it.key(), it.value().toObject());
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<QVector<BrokerQuote>> ZerodhaBroker::get_quotes(const BrokerCredentials& creds,
                                                            const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kKiteId);
    QStringList keys;
    for (const QuoteTarget& target : targets)
        keys.append(kite_key(target.listing));
    keys.removeDuplicates();
    const auto given = quotes_of(creds, keys);
    if (!given.success || !given.data)
        return {false, std::nullopt, given.error};
    const auto& quote_of = *given.data;
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& target : targets) {
        const BrokerQuote quote = kite_quote(quote_of.value(kite_key(target.listing)));
        if (quote.ltp > 0)
            quotes.append(target.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> ZerodhaBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                         const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kKiteId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kKiteId, kKiteName)};
    if (listing->instrument_type == InstrumentType::INDEX)
        return {false, std::nullopt, listing->symbol + " is an index: nobody bids for it."};
    const auto given = quotes_of(creds, {kite_key(*listing)});
    if (!given.success)
        return {false, std::nullopt, given.error};
    const QJsonObject o = given.data->value(kite_key(*listing));
    if (o.isEmpty())
        return {false, std::nullopt, "Kite has no quote of " + listing->symbol + '.'};
    const auto side = [&o](const char* name) {
        QVector<DepthLevel> levels;
        const QJsonArray given_levels = o.value("depth").toObject().value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : given_levels) {
            const QJsonObject r = row.toObject();
            const DepthLevel level{kite_num(r, "price"), qRound(kite_num(r, "quantity")),
                                   qRound(kite_num(r, "orders"))};
            if (level.price > 0) // it fills up with zeros
                levels.append(level);
        }
        return levels;
    };
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = side("buy");
    depth.asks = side("sell");
    depth.ltp = kite_num(o, "last_price");
    depth.volume = kite_num(o, "volume");
    depth.oi = kite_num(o, "oi");
    return {true, depth};
}

ApiResponse<QVector<OptionChainEntry>> ZerodhaBroker::get_option_chain(const BrokerCredentials& creds,
                                                                       const QString& underlying,
                                                                       const QString& exchange, const QString& expiry,
                                                                       int strike_count) {
    const QString market = exchange.isEmpty() ? QStringLiteral("NFO") : exchange;
    auto& names = InstrumentService::instance();
    names.load_from_db_worker(kKiteId);
    const QVector<Instrument> contracts = names.find_options_for_underlying(kKiteId, underlying, expiry, market);
    const auto spot = broker_listing(underlying, {}, kKiteId);

    // What the underlying costs, and its future for when that is not known
    const QString spot_name = spot ? spot->canonical_topic_id() : QString();
    QString future_name;
    QVector<QString> wanted;
    if (spot)
        wanted.append(spot_name);
    for (const Instrument& contract : contracts) {
        if (contract.instrument_type == InstrumentType::FUT)
            future_name = contract.canonical_topic_id();
        wanted.append(contract.canonical_topic_id());
    }
    if (contracts.isEmpty())
        return {false, std::nullopt,
                "Zerodha lists no options of " + underlying + " on " + market + " that expire on " + expiry + '.'};
    const auto given = get_quotes(creds, wanted);
    if (!given.success)
        return {false, std::nullopt, given.error};
    QHash<QString, BrokerQuote> quotes;
    for (const BrokerQuote& quote : *given.data)
        quotes.insert(quote.symbol, quote);

    QMap<double, OptionChainEntry> strikes;
    for (const Instrument& contract : contracts) {
        const auto quote = quotes.constFind(contract.canonical_topic_id());
        if (contract.instrument_type == InstrumentType::FUT || quote == quotes.cend())
            continue;
        OptionChainEntry& entry = strikes[contract.strike];
        entry.strike_price = contract.strike;
        const bool call = contract.instrument_type == InstrumentType::CE;
        (call ? entry.ce_symbol : entry.pe_symbol) = contract.symbol;
        (call ? entry.ce_quote : entry.pe_quote) = *quote;
    }
    if (strikes.isEmpty())
        return {false, std::nullopt, "Kite gave no price of any option of " + underlying + " for " + expiry + '.'};
    const double level = quotes.value(spot_name).ltp > 0 ? quotes.value(spot_name).ltp : quotes.value(future_name).ltp;
    return {true, slice_around_atm(strikes.values(), strike_count, level)};
}

ApiResponse<QVector<BrokerCandle>> ZerodhaBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                              const QString& resolution, const QString& from_date,
                                                              const QString& to_date) {
    // What it has, and the days one question may ask for
    static const QHash<QString, int> kSizes{{"1", 60},   {"3", 100},  {"5", 100},  {"10", 100},
                                            {"15", 200}, {"30", 200}, {"60", 400}, {"D", 2000}};
    const auto listing = broker_listing(symbol, {}, kKiteId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kKiteId, kKiteName)};
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const QString name = size == QLatin1String("D")   ? QStringLiteral("day")
                             : size == QLatin1String("1") ? QStringLiteral("minute")
                                                          : size + QStringLiteral("minute");
        const auto when = [](const QDateTime& time) {
            return QString::fromLatin1(QUrl::toPercentEncoding(time.toString(kKiteTime), ":"));
        };
        const auto answer = ask_price(creds,
                                      QStringLiteral("/instruments/historical/%1/%2?from=%3&to=%4&oi=1")
                                          .arg(QString::number(listing->instrument_token), name, when(from), when(to)),
                                      3);
        if (!answer.success)
            return answer.error;
        const QJsonArray candles = answer.data->toObject().value("candles").toArray();
        for (const QJsonValue& row : candles) { // ["2019-12-04T09:15:00+0530", open, high, low, close, volume, oi]
            const QJsonArray f = row.toArray();
            const QDateTime time = QDateTime::fromString(f.at(0).toString().left(19) + "+05:30", Qt::ISODate);
            const BrokerCandle bar{time.toMSecsSinceEpoch(), f.at(1).toDouble(), f.at(2).toDouble(), f.at(3).toDouble(),
                                   f.at(4).toDouble(),       f.at(5).toDouble(), f.at(6).toDouble()};
            if (time.isValid())
                bars.append(bar);
        }
        return {};
    };
    return fetch_bars({kKiteName, resolution, from_date, to_date, listing->exchange}, kSizes, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> ZerodhaBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kKiteId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kKiteId, kKiteName)};
    if (const QString problem = kite_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto answer = kite_answer(
        BrokerHttp::instance().post_json_array(QLatin1String(base_url()) + "/margins/orders",
                                               QJsonArray{kite_margin_order(*listing, order)}, auth_headers(creds)));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toArray().at(0).toObject();
    if (o.isEmpty())
        return {false, std::nullopt, "Kite gave no margin."};
    OrderMargin margin = kite_margin(o);
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = kite_side(order.side);
    margin.quantity = order.quantity;
    margin.price = order.price;
    return {true, margin};
}

ApiResponse<BasketMargin> ZerodhaBroker::get_basket_margins(const BrokerCredentials& creds,
                                                            const QVector<UnifiedOrder>& orders) {
    QJsonArray wanted;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kKiteId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kKiteId, kKiteName)};
        if (const QString problem = kite_order_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        wanted.append(kite_margin_order(*listing, order));
    }
    if (wanted.isEmpty())
        return {false, std::nullopt, "There is no order to work out the margin of."};
    const auto answer = kite_answer(BrokerHttp::instance().post_json_array(
        QLatin1String(base_url()) + "/margins/basket?consider_positions=true", wanted, auth_headers(creds)));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    BasketMargin basket;
    basket.initial_margin = kite_num(o.value("initial").toObject(), "total");
    basket.final_margin = kite_num(o.value("final").toObject(), "total");
    const QJsonArray given = o.value("orders").toArray();
    for (qsizetype i = 0; i < given.size() && i < orders.size(); ++i) {
        OrderMargin margin = kite_margin(given.at(i).toObject());
        margin.symbol = orders.at(i).symbol;
        margin.exchange = orders.at(i).exchange;
        margin.side = kite_side(orders.at(i).side);
        margin.quantity = orders.at(i).quantity;
        margin.price = orders.at(i).price;
        basket.orders.append(margin);
    }
    return {true, basket};
}

// ── GTT ─────────────────────────────────────────────────────────────────────

ZerodhaBroker::Trigger ZerodhaBroker::trigger_for(const BrokerCredentials& creds, const GttOrder& order) const {
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1))
        return {.problem = "A GTT order has one trigger, a pair that cancels each other has two."};
    const auto listing = broker_listing(order.symbol, order.exchange, kKiteId);
    if (!listing)
        return {.problem = no_listing_reason(order.symbol, order.exchange, kKiteId, kKiteName)};
    double last = order.last_price;
    if (!(last > 0)) {
        const auto quotes = quotes_of(creds, {kite_key(*listing)});
        if (!quotes.success || !quotes.data)
            return {.problem = quotes.error};
        last = kite_num(quotes.data->value(kite_key(*listing)), "last_price");
    }
    if (!(last > 0))
        return {.problem = "There is no last price of " + listing->symbol + ", which a GTT order needs."};

    QVector<GttTrigger> legs = order.triggers;
    std::sort(legs.begin(), legs.end(),
              [](const GttTrigger& a, const GttTrigger& b) { return a.trigger_price < b.trigger_price; });
    if (pair && !(legs.first().trigger_price < last && last < legs.last().trigger_price))
        return {.problem = "The stop and the target have to lie on either side of the last price, " +
                           tick_price_text(last, listing->tick_size) + '.'};
    const auto on_tick = [&listing](double price) { return tick_price_text(price, listing->tick_size).toDouble(); };
    QJsonArray triggers;
    QJsonArray orders;
    for (const GttTrigger& leg : legs) {
        if (leg.product != ProductType::Delivery && leg.product != ProductType::Margin)
            return {.problem = "Zerodha takes GTT orders for delivery (CNC) and Margin (NRML) only."};
        if (const QString problem = kite_order_problem(*listing, leg.product); !problem.isEmpty())
            return {.problem = problem};
        // It sends limit orders only: one without a limit gets it where a market order at its trigger would.
        const double limit =
            leg.limit_price > 0
                ? leg.limit_price
                : protected_limit(market_protection(*listing, leg.side, leg.trigger_price)).value_or(leg.trigger_price);
        triggers.append(on_tick(leg.trigger_price));
        orders.append(QJsonObject{{"exchange", listing->brexchange},
                                  {"tradingsymbol", listing->brsymbol},
                                  {"transaction_type", kite_side(leg.side)},
                                  {"quantity", qRound64(leg.quantity)},
                                  {"order_type", "LIMIT"},
                                  {"product", product_to_broker_str(leg.product)},
                                  {"price", on_tick(limit)}});
    }
    const QJsonObject condition{{"exchange", listing->brexchange},
                                {"tradingsymbol", listing->brsymbol},
                                {"trigger_values", triggers},
                                {"last_price", last}};
    return {.fields = {{"type", pair ? "two-leg" : "single"},
                       {"condition", QString::fromUtf8(QJsonDocument(condition).toJson(QJsonDocument::Compact))},
                       {"orders", QString::fromUtf8(QJsonDocument(orders).toJson(QJsonDocument::Compact))}}};
}

GttPlaceResponse ZerodhaBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const Trigger trigger = trigger_for(creds, order);
    if (!trigger.problem.isEmpty())
        return {false, {}, trigger.problem};
    const qint64 asked = QDateTime::currentMSecsSinceEpoch();
    const auto answer = ask(creds, "POST", "/gtt/triggers", trigger.fields);
    QString number = kite_text(answer.data.value_or(QJsonValue()).toObject(), "trigger_id");
    if (number.isEmpty() && (answer.success || answer_lost(answer.error))) {
        // It carries no mark of ours: ours is the one that has come up with these terms since.
        const auto terms = [](const QJsonObject& condition) {
            QStringList text{kite_text(condition, "exchange"), kite_text(condition, "tradingsymbol")};
            const QJsonArray triggers = condition.value("trigger_values").toArray();
            for (const QJsonValue& price : triggers)
                text.append(QString::number(price.toDouble()));
            return text;
        };
        const QStringList wanted = terms(QJsonDocument::fromJson(trigger.fields.value("condition").toUtf8()).object());
        const auto listed = rows(creds, "/gtt/triggers").data.value_or(QVector<QJsonObject>());
        for (const QJsonObject& row : listed) {
            if (kite_ms(row, "created_at") > asked - 120'000 && terms(row.value("condition").toObject()) == wanted)
                number = kite_text(row, "id");
        }
    }
    if (!number.isEmpty())
        return {true, number, {}};
    if (answer.success)
        return {false, {}, "Kite gave no number for the GTT order: outcome unknown. Look at your GTT orders."};
    return {false, {}, answer.error};
}

ApiResponse<GttOrder> ZerodhaBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "GET", "/gtt/triggers/" + gtt_id);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, kite_gtt(answer.data->toObject())};
}

ApiResponse<QVector<GttOrder>> ZerodhaBroker::gtt_list(const BrokerCredentials& creds) {
    const auto listed = rows(creds, "/gtt/triggers");
    if (!listed.success)
        return {false, std::nullopt, listed.error};
    QVector<GttOrder> orders;
    for (const QJsonObject& row : *listed.data)
        orders.append(kite_gtt(row));
    return {true, orders};
}

ApiResponse<GttOrder> ZerodhaBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                const GttOrder& updated) {
    const Trigger trigger = trigger_for(creds, updated);
    if (!trigger.problem.isEmpty())
        return {false, std::nullopt, trigger.problem};
    const auto answer = ask(creds, "PUT", "/gtt/triggers/" + gtt_id, trigger.fields);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QString number = kite_text(answer.data->toObject(), "trigger_id");
    GttOrder order = updated;
    order.gtt_id = number.isEmpty() ? gtt_id : number;
    order.status = "active";
    return {true, order};
}

ApiResponse<QJsonObject> ZerodhaBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "DELETE", "/gtt/triggers/" + gtt_id);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

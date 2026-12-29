#include "trading/brokers/iifl/IIFLBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/angelone/BrokerBars.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kIiflTag = "IIFLBroker";
const QString kIiflId = QStringLiteral("iifl");
const QString kIiflName = QStringLiteral("IIFL");
const QString kIiflPrices = QStringLiteral("https://ttblaze.iifl.com/apibinarymarketdata");
const QString kIiflTriggerList = QStringLiteral("/orders/gttorderbook?clientID=");
// XTS's messages: last price, the day so far and the order book; open interest
constexpr int kIiflQuote = 1502;
constexpr int kIiflOpenInterest = 1510;

QString iifl_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

// Numbers come as such or as text, whatever the documentation says, and now and then as "NaN".
double iifl_num(const QJsonObject& row, const char* key) {
    const double value = row.value(QLatin1String(key)).toVariant().toDouble();
    return std::isfinite(value) ? value : 0.0;
}

// One of the two parts of "appKey:::secretKey" and "session:::session for prices"
QString iifl_part(const QString& packed, int index) {
    return packed.section(QStringLiteral(":::"), index, index).trimmed();
}

QString iifl_extra(const BrokerCredentials& creds, const char* key) {
    return iifl_text(QJsonDocument::fromJson(creds.additional_data.toUtf8()).object(), key);
}

struct IiflAnswer {
    QJsonValue result{};
    QString error{};         // why there is none
    bool refused = false;    // by IIFL itself
    bool signed_out = false; // the session it was asked under has ended
};

IiflAnswer iifl_send(const char* method, const QString& url, const QString& session, const QJsonObject& body = {}) {
    const auto send = [&] {
        const QByteArray bytes = body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact);
        const QString type = body.isEmpty() ? QString() : QStringLiteral("application/json");
        QMap<QString, QString> headers;
        if (!session.isEmpty())
            headers.insert(QStringLiteral("authorization"), session);
        return BrokerHttp::instance().send(QLatin1String(method), url, bytes, type, headers);
    };
    BrokerHttpResponse resp = send();
    for (int again = 0; resp.status_code == 429 && again < 2; ++again) { // most questions once a second only
        QThread::sleep(1);
        resp = send();
    }

    // Order numbers have 20 digits and more, too many for a number in JSON: as text they stay whole.
    static const QRegularExpression kOrderId(QStringLiteral("\"AppOrderID\"\\s*:\\s*(\\d+)"));
    const QString text = QString(resp.raw_body).replace(kOrderId, QStringLiteral("\"AppOrderID\":\"\\1\""));
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    const QJsonObject said = doc.isArray() ? doc.array().at(0).toObject() : doc.object();
    if (resp.success && iifl_text(said, "type") == QLatin1String("success"))
        return {said.value("result")};
    // The list of trigger orders is documented without that frame.
    if (resp.success && (said.contains("AppOrderID") || (doc.isArray() && doc.array().isEmpty())))
        return {doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(said)};

    IiflAnswer no;
    no.error = iifl_text(said, "description").simplified();
    no.refused = !no.error.isEmpty();
    const QString code = iifl_text(said, "code");
    no.signed_out = resp.status_code == 401 || code.startsWith(QLatin1String("e-session")) ||
                    code.startsWith(QLatin1String("e-token")) ||
                    no.error.contains(QLatin1String("Invalid Token"), Qt::CaseInsensitive);
    if (resp.status_code == 429)
        no.error = kIiflName + ": too many requests at once. Try again in a minute.";
    else if (no.error.isEmpty())
        no.error = resp.success ? kIiflName + " gave no readable answer: outcome unknown." : http_failure(resp);
    return no;
}

IiflAnswer iifl_price_login(const QString& keys) {
    IiflAnswer login = iifl_send("POST", kIiflPrices + "/auth/login", {},
                                 {{"appKey", iifl_part(keys, 0)}, {"secretKey", iifl_part(keys, 1)}});
    if (login.error.isEmpty() && iifl_text(login.result.toObject(), "token").isEmpty())
        login.error = kIiflName + " gave no session for prices.";
    return login;
}

// The token in "https://…/testapi?accessToken=dd273f…#!/logIn", or alone.
QString iifl_access_token(const QString& pasted) {
    static const QRegularExpression kInAddress(QStringLiteral("accessToken=([^&#\\s]+)"),
                                               QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = kInAddress.match(pasted);
    return match.hasMatch() ? QUrl::fromPercentEncoding(match.captured(1).toUtf8()) : pasted.trimmed();
}

bool iifl_own_address(const QString& address) {
    const QUrl url(address);
    return url.scheme() == QLatin1String("https") && url.host().endsWith(QLatin1String(".iifl.com"));
}

// A list, one inside an object, or a single row
QVector<QJsonObject> iifl_rows(const QJsonValue& result) {
    const QJsonObject o = result.toObject();
    const QJsonArray list = o.contains("AppOrderID")     ? QJsonArray{o}
                            : o.contains("positionList") ? o.value("positionList").toArray()
                                                         : result.toArray();
    QVector<QJsonObject> rows;
    for (const QJsonValue& row : list)
        rows.append(row.toObject());
    return rows;
}

// XTS's number for a segment; an index is listed under the exchange's name.
int iifl_segment(const QString& name) {
    static const QHash<QString, int> kNumbers{{"NSECM", 1}, {"NSE", 1},    {"NSEFO", 2},  {"NSECD", 3}, {"BSECM", 11},
                                              {"BSE", 11},  {"BSEFO", 12}, {"BSECD", 13}, {"MCXFO", 51}};
    return kNumbers.value(name, 0);
}

QString iifl_key(int segment, qint64 id) {
    return QString::number(segment) + QLatin1Char('|') + QString::number(id);
}

QString iifl_key(const Instrument& listing) {
    return iifl_key(iifl_segment(listing.brexchange), listing.instrument_token);
}

qint64 iifl_instrument_id(const QJsonObject& row) {
    const char* key = row.contains("ExchangeInstrumentID") ? "ExchangeInstrumentID" : "ExchangeInstrumentId";
    return iifl_text(row, key).toLongLong();
}

ListingName iifl_app_name(const QJsonObject& row) {
    const qint64 id = iifl_instrument_id(row);
    const QString name = iifl_text(row, "TradingSymbol"); // not in the order book
    return app_name(name.isEmpty() ? QString::number(id) : name, iifl_text(row, "ExchangeSegment"), kIiflId, id);
}

// "14-05-2021 11:17:29", "03-09-2026 11.51.23.968". In 1980 it had none.
QString iifl_time(const QJsonObject& row, const char* key) {
    const QString text = iifl_text(row, key).left(19).replace(QLatin1Char('.'), QLatin1Char(':'));
    const QString time = ist_iso_time(text, QStringLiteral("dd-MM-yyyy HH:mm:ss"));
    return time.startsWith(QLatin1String("1980")) ? QString() : time;
}

QString iifl_order_type(OrderType type) {
    switch (type) {
        case OrderType::Market:
            return QStringLiteral("MARKET");
        case OrderType::Limit:
            return QStringLiteral("LIMIT");
        case OrderType::StopLoss:
            return QStringLiteral("STOPMARKET");
        case OrderType::StopLossLimit:
            return QStringLiteral("STOPLIMIT");
    }
    return {};
}

bool iifl_is_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

double iifl_limit(OrderType type, double price, const Instrument& listing) {
    const bool has_one = type == OrderType::Limit || type == OrderType::StopLossLimit;
    return has_one ? tick_price_text(price, listing.tick_size).toDouble() : 0.0;
}

double iifl_trigger(OrderType type, double price, const Instrument& listing) {
    return iifl_is_stop(type) ? tick_price_text(price, listing.tick_size).toDouble() : 0.0;
}

QString iifl_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("BUY") : QStringLiteral("SELL");
}

// Why there is no such order at IIFL; empty when there is.
QString iifl_order_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + " is an index and cannot be traded itself. Choose one of its futures or options.";
    if (product == ProductType::CoverOrder || product == ProductType::BracketOrder)
        return "Bracket and cover orders are not sent to IIFL from here. Place a regular order.";
    const bool shares = listing.exchange == QLatin1String("NSE") || listing.exchange == QLatin1String("BSE");
    if (!shares && (product == ProductType::Delivery || product == ProductType::MTF))
        return "Delivery (CNC) and MTF are for shares. Choose Margin (NRML) or Intraday (MIS).";
    return {};
}

QString iifl_order_state(const QJsonObject& order) {
    static const QHash<QString, QString> kWords{
        {"new", "open"},
        {"replaced", "open"}, // its terms were
        {"pendingreplace", "open"},
        {"pendingcancel", "open"},
        {"pendingnew", "pending"},
        {"partiallyfilled", "partial"},
    };
    const QString word = iifl_text(order, "OrderStatus");
    const QString state = kWords.value(word.toLower(), order_state(word));
    if (state != QLatin1String("open"))
        return state;
    if (iifl_num(order, "CumulativeQuantity") > 0)
        return QStringLiteral("partial");
    const auto type = order_type_from_str(iifl_text(order, "OrderType"));
    return type && iifl_is_stop(*type) ? QStringLiteral("trigger_pending") : state;
}

BrokerQuote iifl_quote(const QJsonObject& message) {
    const QJsonObject touch = message.value("Touchline").toObject();
    const QJsonObject bid = touch.value("BidInfo").toObject();
    const QJsonObject ask = touch.value("AskInfo").toObject();
    BrokerQuote quote;
    quote.ltp = iifl_num(touch, "LastTradedPrice");
    quote.open = iifl_num(touch, "Open");
    quote.high = iifl_num(touch, "High");
    quote.low = iifl_num(touch, "Low");
    quote.close = iifl_num(touch, "Close"); // of the previous session
    quote.volume = iifl_num(touch, "TotalTradedQuantity");
    quote.bid = iifl_num(bid, "Price");
    quote.bid_size = iifl_num(bid, "Size");
    quote.ask = iifl_num(ask, "Price");
    quote.ask_size = iifl_num(ask, "Size");
    // Seconds since 1970, but at NSE since 1980 and on India's clock: 315,513,000 s later
    double given = iifl_num(touch, "LastTradedTime");
    if (!(given > 0)) // an index is not traded
        given = iifl_num(touch, "LastUpdateTime");
    const qint64 seconds = qRound64(given);
    const qint64 from_1980 = seconds + 315'513'000;
    if (seconds > 0)
        quote.timestamp = (from_1980 <= QDateTime::currentSecsSinceEpoch() + 86'400 ? from_1980 : seconds) * 1000;
    return quote;
}

// What a position has brought, per rupee of its contract, by the formula of IIFL's documentation:
// the pairs closed, and what is open at `ltp`. The two values are quantity x price.
double iifl_result(const QJsonObject& row, const char* bought_value, const char* sold_value, double ltp) {
    const double bought = iifl_num(row, "OpenBuyQuantity");
    const double sold = iifl_num(row, "OpenSellQuantity");
    const double net = iifl_num(row, "Quantity");
    const double buy_price = bought > 0 ? iifl_num(row, bought_value) / bought : 0.0;
    const double sell_price = sold > 0 ? iifl_num(row, sold_value) / sold : 0.0;
    const double closed = std::min(bought, sold) * (sell_price - buy_price);
    return ltp > 0 && net != 0 ? closed + net * (ltp - (net > 0 ? buy_price : sell_price)) : closed;
}

// Why IIFL takes no such trigger order; empty when it does.
QString iifl_trigger_problem(const Instrument& listing, const GttOrder& order) {
    if (order.type == GttOrderType::OCO || order.triggers.size() != 1)
        return "IIFL's trigger orders have one trigger: there is no pair that cancels each other.";
    const GttTrigger& leg = order.triggers.first();
    if (leg.product != ProductType::Delivery && leg.product != ProductType::Margin)
        return "Trigger orders at IIFL are for delivery (CNC) and Margin (NRML), which outlive the day.";
    if (!(leg.trigger_price > 0))
        return "A trigger order needs the price that triggers it.";
    return iifl_order_problem(listing, leg.product);
}

// The limit a trigger order goes out with. IIFL does not say on which side of the last price a trigger
// may lie; with a limit, one that fires too early waits in the book instead of trading at any price.
double iifl_trigger_limit(const Instrument& listing, const GttTrigger& leg) {
    const bool option = listing.instrument_type == InstrumentType::CE || listing.instrument_type == InstrumentType::PE;
    const double limit =
        leg.limit_price > 0
            ? leg.limit_price
            : protected_limit(
                  {.side = leg.side, .reference = leg.trigger_price, .option = option, .tick = listing.tick_size})
                  .value_or(leg.trigger_price);
    return tick_price_text(limit, listing.tick_size).toDouble();
}

GttOrder iifl_trigger_order(const QJsonObject& row) {
    const ListingName name = iifl_app_name(row);
    const QString state = iifl_order_state(row);
    GttTrigger leg;
    leg.trigger_price = iifl_num(row, "OrderStopPrice");
    leg.limit_price = iifl_num(row, "OrderPrice");
    leg.quantity = iifl_num(row, "OrderQuantity");
    leg.side = order_side_from_str(iifl_text(row, "OrderSide")).value_or(OrderSide::Buy);
    leg.order_type = order_type_from_str(iifl_text(row, "OrderType")).value_or(OrderType::Limit);
    leg.product = product_from_broker_str(iifl_text(row, "ProductType"));
    GttOrder order;
    order.gtt_id = iifl_text(row, "AppOrderID");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    const bool fired = state == QLatin1String("filled") || state == QLatin1String("partial") ||
                       iifl_text(row, "OrderStatus").compare(QLatin1String("Triggered"), Qt::CaseInsensitive) == 0;
    order.status = fired ? QStringLiteral("triggered") : order_is_done(state) ? state : QStringLiteral("active");
    order.created_at = iifl_time(row, "OrderGeneratedDateTime");
    order.updated_at = iifl_time(row, "LastUpdateDateTime");
    order.triggers = {leg};
    return order;
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

ProductType IIFLBroker::product_from_wire(const QString& wire_product) const {
    if (wire_product == QLatin1String("CO"))
        return ProductType::CoverOrder;
    return wire_product == QLatin1String("BO") ? ProductType::BracketOrder : product_from_broker_str(wire_product);
}

QMap<QString, QString> IIFLBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"authorization", iifl_part(creds.access_token, 0)}};
}

ApiResponse<QJsonValue> IIFLBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                        const QJsonObject& body) const {
    const QString given = iifl_extra(creds, "trade_url");
    const auto answer = iifl_send(method, (given.isEmpty() ? QString::fromLatin1(base_url()) : given) + path,
                                  iifl_part(creds.access_token, 0), body);
    if (answer.signed_out)
        return {false, std::nullopt,
                "[TOKEN_EXPIRED] The IIFL session has ended, sign in again. (" + answer.error + ')'};
    if (!answer.error.isEmpty())
        return {false, std::nullopt, answer.error};
    return {true, answer.result};
}

ApiResponse<QJsonValue> IIFLBroker::ask_prices(const BrokerCredentials& creds, const char* method, const QString& path,
                                               const QJsonObject& body) {
    const QString first = iifl_part(creds.access_token, 1);
    QMutexLocker lock(&mutex_);
    QString session = price_sessions_.value(first, first);
    lock.unlock();
    IiflAnswer answer = iifl_send(method, kIiflPrices + path, session, body);
    if (answer.signed_out) {
        // This session ends on its own, hours before the other one at times. Its keys renew it.
        lock.relock();
        if (price_sessions_.value(first, first) == session) { // else another thread just did
            const IiflAnswer login = iifl_price_login(creds.api_secret);
            if (!login.error.isEmpty())
                return {false, std::nullopt, "IIFL's session for prices has ended. " + login.error};
            if (price_sessions_.size() > 100) // of days gone by
                price_sessions_.clear();
            price_sessions_.insert(first, iifl_text(login.result.toObject(), "token"));
        }
        session = price_sessions_.value(first);
        lock.unlock();
        answer = iifl_send(method, kIiflPrices + path, session, body);
    }
    if (!answer.error.isEmpty())
        return {false, std::nullopt, answer.error};
    return {true, answer.result};
}

ApiResponse<QVector<QJsonObject>> IIFLBroker::book(const BrokerCredentials& creds, const QString& path) const {
    const auto answer = ask(creds, "GET", path);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    return {true, iifl_rows(*answer.data)};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse IIFLBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                 const QString& auth_code) {
    const auto refuse = [](const QString& why) {
        LOG_ERROR(kIiflTag, logf("Broker sign-in failed", {{"broker", kIiflId}, {"error", why}}));
        return TokenExchangeResponse{.success = false, .error = why};
    };
    if (iifl_part(api_key, 1).isEmpty() || iifl_part(api_secret, 1).isEmpty())
        return refuse("Enter the app key and the secret key of both, IIFL's Interactive API and its Binary Marketdata "
                      "API. It sends them by e-mail once you have subscribed at ttblaze.iifl.com/dashboard.");

    QString trade_url = QString::fromLatin1(base_url());
    QJsonObject keys{{"appKey", iifl_part(api_key, 0)}, {"secretKey", iifl_part(api_key, 1)}};
    const QString access_token = iifl_access_token(auth_code);
    if (access_token.isEmpty()) {
        keys["source"] = "WEBAPI";
    } else {
        // Both values are the same for everybody, and in the documentation.
        const auto host = iifl_send("POST", "https://ttblaze.iifl.com/hostlookup", {},
                                    {{"accesspassword", "2021HostLookUpAccess"}, {"version", "interactive_1.0.2"}});
        if (!host.error.isEmpty())
            return refuse(host.error);
        trade_url = iifl_text(host.result.toObject(), "connectionString");
        if (!iifl_own_address(trade_url)) // it gets the keys and every order
            return refuse("IIFL named no address of its own for orders. Try again later.");
        keys["uniqueKey"] = host.result.toObject().value("UniqueKey");
        keys["accessToken"] = access_token;
    }
    const auto login = iifl_send("POST", trade_url + "/user/session", {}, keys);
    if (!login.error.isEmpty())
        return refuse(login.refused && access_token.isEmpty()
                          ? login.error + ". If the keys are right, IIFL wants you to sign in on its site first: open "
                                          "https://ttblaze.iifl.com/interactive/thirdparty?appKey=<app key>&returnURL="
                                          "https://ttblaze.iifl.com/interactive/testapi#!/logIn and enter the address "
                                          "you end up at as the access token."
                          : login.error);
    const QJsonObject user = login.result.toObject();
    const QString session = iifl_text(user, "token");
    if (session.isEmpty())
        return refuse("IIFL gave no session.");
    if (!user.value("isInvestorClient").toBool(true))
        return refuse("These are a dealer's keys. Sign in with the keys of the one account that is to trade.");

    const auto prices = iifl_price_login(api_secret);
    if (!prices.error.isEmpty())
        return refuse("Binary Marketdata API: " + prices.error);
    LOG_INFO(kIiflTag, logf("Broker sign-in succeeded", {{"broker", kIiflId}}));
    const QJsonObject extra{{"client_id", iifl_text(user, "userID")}, {"trade_url", trade_url}};
    return {.success = true,
            .access_token = session + ":::" + iifl_text(prices.result.toObject(), "token"),
            .user_id = iifl_text(prices.result.toObject(), "userID"),
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 rolling_expiry_epoch(24))};
}

TokenExchangeResponse IIFLBroker::refresh_session(const BrokerCredentials& creds) {
    return exchange_token(creds.api_key, creds.api_secret, {});
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse IIFLBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kIiflId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kIiflId, kIiflName)};
    if (const QString problem = iifl_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    if (order.amo)
        return {false, {}, "IIFL's API takes no after-market orders."};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    QStringList taken{"DAY", "IOC"};
    if (listing->exchange == QLatin1String("MCX"))
        taken << "GTC" << "EOS";
    if (!taken.contains(validity))
        return {false,
                {},
                "IIFL takes " + taken.join(", ") + " orders on " + listing->exchange + ", not " + validity + '.'};

    const QString reference = client_order_ref_for(order, 20);
    const auto answer = ask(creds, "POST", "/orders",
                            {{"exchangeSegment", listing->brexchange},
                             {"exchangeInstrumentID", listing->instrument_token},
                             {"productType", product_to_broker_str(order.product_type)},
                             {"orderType", iifl_order_type(order.order_type)},
                             {"orderSide", iifl_side(order.side)},
                             {"timeInForce", validity},
                             {"disclosedQuantity", 0},
                             {"orderQuantity", qRound64(order.quantity)}, // pieces, though it says lots
                             {"limitPrice", iifl_limit(order.order_type, order.price, *listing)},
                             {"stopPrice", iifl_trigger(order.order_type, order.stop_price, *listing)},
                             {"orderUniqueIdentifier", reference}});
    QString order_id = iifl_text(answer.data.value_or(QJsonValue()).toObject(), "AppOrderID");
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const auto rows = book(creds, "/orders").data.value_or(QVector<QJsonObject>());
        for (const QJsonObject& row : rows) {
            if (iifl_text(row, "OrderUniqueIdentifier") == reference)
                order_id = iifl_text(row, "AppOrderID");
        }
    }
    if (!order_id.isEmpty())
        return {true, order_id};
    if (answer.success)
        return {false, {}, "IIFL gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

OrderPlaceResponse IIFLBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const QString order_id = change.now.order_id;
    const auto refuse = [&order_id](const QString& why) { return OrderPlaceResponse{false, order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kIiflId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kIiflId, kIiflName));

    // All of its terms are set anew: those the app does not know come from the order as it is.
    const auto rows = book(creds, "/orders");
    if (!rows.success || !rows.data)
        return refuse(rows.error);
    const auto row = std::find_if(rows.data->cbegin(), rows.data->cend(),
                                  [&order_id](const QJsonObject& o) { return iifl_text(o, "AppOrderID") == order_id; });
    if (row == rows.data->cend())
        return refuse("IIFL's order book has no order " + order_id + '.');
    if (iifl_num(*row, "CumulativeQuantity") > 0)
        return refuse(
            "This order is partly filled, and IIFL does not say whether a new quantity counts what has filled. "
            "Cancel what is left of it and place a new one.");
    const auto answer = ask(creds, "PUT", "/orders",
                            {{"appOrderID", order_id},
                             {"modifiedProductType", iifl_text(*row, "ProductType")},
                             {"modifiedOrderType", iifl_order_type(change.type)},
                             {"modifiedOrderQuantity", qRound64(change.quantity)},
                             {"modifiedDisclosedQuantity", qRound64(iifl_num(*row, "OrderDisclosedQuantity"))},
                             {"modifiedLimitPrice", iifl_limit(change.type, change.price, *listing)},
                             {"modifiedStopPrice", iifl_trigger(change.type, change.stop_price, *listing)},
                             {"modifiedTimeInForce", iifl_text(*row, "TimeInForce")},
                             {"orderUniqueIdentifier", iifl_text(*row, "OrderUniqueIdentifier")}});
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString id_now = iifl_text(answer.data->toObject(), "AppOrderID");
    return {true, id_now.isEmpty() ? order_id : id_now};
}

ApiResponse<QJsonObject> IIFLBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "DELETE", "/orders?appOrderID=" + order_id);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    return {true, iifl_rows(*answer.data).value(0)};
}

ApiResponse<QVector<BrokerOrderInfo>> IIFLBroker::get_orders(const BrokerCredentials& creds) {
    const auto rows = book(creds, "/orders");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonObject& o : *rows.data) {
        const ListingName name = iifl_app_name(o);
        const QString type = iifl_text(o, "OrderType");
        const auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.order_id = iifl_text(o, "AppOrderID");
        info.exchange_order_id = iifl_text(o, "ExchangeOrderID");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = iifl_text(o, "OrderSide").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = iifl_text(o, "ProductType");
        info.quantity = iifl_num(o, "OrderQuantity");
        info.price = iifl_num(o, "OrderPrice");
        info.trigger_price = info.stop_price = iifl_num(o, "OrderStopPrice");
        info.filled_qty = iifl_num(o, "CumulativeQuantity");
        info.avg_price = iifl_num(o, "OrderAverageTradedPrice");
        info.status = iifl_order_state(o);
        info.timestamp = iifl_time(o, "OrderGeneratedDateTime");
        info.message = iifl_text(o, "CancelRejectReason");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> IIFLBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = book(creds, "/orders/trades");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *rows.data) {
        const auto side = order_side_from_str(iifl_text(o, "OrderSide"));
        if (!side)
            continue;
        const ListingName name = iifl_app_name(o);
        BrokerFill fill;
        fill.fill_id = iifl_text(o, "ExecutionID");
        fill.order_id = iifl_text(o, "AppOrderID");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = iifl_text(o, "ProductType");
        fill.side = *side;
        fill.quantity = iifl_num(o, "LastTradedQuantity"); // the other quantities are the order's
        fill.price = iifl_num(o, "LastTradedPrice");
        fill.timestamp = iifl_time(o, "LastExecutionTransactTime");
        if (fill.timestamp.isEmpty())
            fill.timestamp = iifl_time(o, "ExchangeTransactTime");
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

double IIFLBroker::point_value(const BrokerCredentials& creds, const QString& instrument) {
    {
        QMutexLocker lock(&mutex_);
        if (const auto known = point_values_.constFind(instrument); known != point_values_.cend())
            return *known;
    }
    const QJsonObject which{{"exchangeSegment", instrument.section(QLatin1Char('|'), 0, 0).toInt()},
                            {"exchangeInstrumentID", instrument.section(QLatin1Char('|'), 1).toLongLong()}};
    const auto answer = ask_prices(creds, "POST", "/search/instrumentsbyid", {{"instruments", QJsonArray{which}}});
    if (!answer.success || !answer.data)
        return 0;
    const QJsonObject terms =
        answer.data->isArray() ? answer.data->toArray().at(0).toObject() : answer.data->toObject();
    const double divisor = iifl_num(terms, "PriceDenominator");
    const double value = divisor > 0 ? iifl_num(terms, "PriceNumerator") / divisor : 0.0;
    if (value > 0) {
        QMutexLocker lock(&mutex_);
        point_values_.insert(instrument, value);
    }
    return value;
}

ApiResponse<QVector<BrokerPosition>> IIFLBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = book(creds, "/portfolio/positions?dayOrNet=NetWise");
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    const auto key_of = [](const QJsonObject& o) {
        return iifl_key(iifl_segment(iifl_text(o, "ExchangeSegment")), iifl_instrument_id(o));
    };

    // It leaves the results to us, and has the last prices elsewhere. Without them a position shows
    // what was closed, and no price.
    QStringList open;
    for (const QJsonObject& o : *rows.data) {
        if (iifl_num(o, "Quantity") != 0)
            open.append(key_of(o));
    }
    const auto prices = prices_of(creds, open, kIiflQuote);
    if (!prices.success)
        LOG_WARN(kIiflTag, logf("No last prices for the positions", {{"broker", kIiflId}, {"error", prices.error}}));

    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : *rows.data) {
        const QString key = key_of(o);
        const ListingName name = iifl_app_name(o);
        BrokerPosition p;
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = iifl_text(o, "ProductType");
        p.quantity = iifl_num(o, "Quantity");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        p.ltp = p.quantity != 0 ? iifl_quote(prices.data.value_or(Prices()).value(key)).ltp : 0.0;

        // What came in from yesterday is in the plain fields at yesterday's close, which makes the
        // result today's; what was paid for it is in the "Actual" ones, where there are any.
        const bool has_paid = o.contains("SumOfTradedQuantityAndActualPriceBuy");
        const bool shares = p.exchange == QLatin1String("NSE") || p.exchange == QLatin1String("BSE") ||
                            p.exchange == QLatin1String("NFO") || p.exchange == QLatin1String("BFO");
        const double multiplier = std::max(1.0, iifl_num(o, "Multiplier")) * (shares ? 1.0 : point_value(creds, key));
        p.multiplier = multiplier; // 0: what a point is worth could not be learned
        const double marked =
            multiplier * iifl_result(o, "SumOfTradedQuantityAndPriceBuy", "SumOfTradedQuantityAndPriceSell", p.ltp);
        p.pnl = has_paid ? multiplier * iifl_result(o, "SumOfTradedQuantityAndActualPriceBuy",
                                                    "SumOfTradedQuantityAndActualPriceSell", p.ltp)
                         : marked;
        if (has_paid && multiplier > 0 && (p.quantity == 0 || p.ltp > 0))
            p.day_pnl = marked;
        if (p.quantity == 0 && p.pnl == 0 && marked == 0)
            continue;

        const bool is_long = p.quantity >= 0;
        p.avg_price = iifl_num(o, is_long ? "ActualBuyAveragePrice" : "ActualSellAveragePrice");
        if (!(p.avg_price > 0))
            p.avg_price = iifl_num(o, is_long ? "BuyAveragePrice" : "SellAveragePrice");
        if (p.quantity != 0 && p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (is_long ? 100.0 : -100.0);
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> IIFLBroker::get_holdings(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/portfolio/holdings");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    // {"Holdings": {"<ISIN>": {…}}} in a list or alone. Pledged shares are in both lists, once.
    QMap<QString, QJsonObject> shares;
    for (const char* list : {"RMSHoldingList", "RMSHoldings", "CollateralHoldingList"}) {
        const QJsonValue given = answer.data->toObject().value(QLatin1String(list));
        const QJsonArray blocks = given.isArray() ? given.toArray() : QJsonArray{given};
        for (const QJsonValue& block : blocks) {
            const QJsonObject held = block.toObject().value("Holdings").toObject();
            for (auto it = held.begin(); it != held.end(); ++it) {
                if (!shares.contains(it.key()))
                    shares.insert(it.key(), it.value().toObject());
            }
        }
    }

    QVector<BrokerHolding> holdings;
    QStringList keys;
    for (auto it = shares.cbegin(); it != shares.cend(); ++it) {
        BrokerHolding h;
        // As of this morning. What was sold since ("UsedQuantity") is a negative position as well: the positions
        // are all that one did that day (help.indiainfoline.com).
        h.quantity = iifl_num(*it, "HoldingQuantity");
        if (!(h.quantity > 0))
            continue;
        const qint64 nse = iifl_text(*it, "ExchangeNSEInstrumentId").toLongLong();
        const qint64 bse = iifl_text(*it, "ExchangeBSEInstrumentId").toLongLong();
        ListingName name = app_name(it.key(), "NSECM", kIiflId, nse);
        const bool on_nse = nse > 0 && (name.symbol != it.key() || bse <= 0);
        if (!on_nse)
            name = app_name(it.key(), "BSECM", kIiflId, bse);
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = iifl_num(*it, "BuyAvgPrice"); // 0 when it was not told
        h.invested_value = h.quantity * h.avg_price;
        holdings.append(h);
        keys.append(on_nse ? iifl_key(1, nse) : iifl_key(11, bse));
    }
    const auto prices = prices_of(creds, keys, kIiflQuote);
    if (!prices.success)
        LOG_WARN(kIiflTag, logf("No last prices for the holdings", {{"broker", kIiflId}, {"error", prices.error}}));
    for (qsizetype i = 0; i < holdings.size(); ++i) {
        BrokerHolding& h = holdings[i];
        const BrokerQuote quote = iifl_quote(prices.data.value_or(Prices()).value(keys.at(i)));
        h.ltp = quote.ltp;
        h.prev_close = quote.close;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.avg_price > 0) {
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> IIFLBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/user/balance");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    // One balance, or a list of them of which the first is that of all segments together
    const QJsonValue list = answer.data->toObject().value("BalanceList");
    const QJsonObject balance = list.isArray() ? list.toArray().at(0).toObject() : list.toObject();
    const QJsonObject o = balance.value("limitObject").toObject().value("RMSSubLimits").toObject();
    if (o.isEmpty())
        return {false, std::nullopt, "IIFL's answer has no balance in it."};
    BrokerFunds funds;
    funds.available_balance = iifl_num(o, "netMarginAvailable"); // cash and collateral, less what is used
    funds.used_margin = iifl_num(o, "marginUtilized");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.collateral = iifl_num(o, "collateral");
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<IIFLBroker::Prices> IIFLBroker::prices_of(const BrokerCredentials& creds, const QStringList& instruments,
                                                      int code) {
    constexpr qsizetype kAtOnce = 50; // it takes no more
    Prices prices;
    for (qsizetype at = 0; at < instruments.size(); at += kAtOnce) {
        QJsonArray batch;
        for (const QString& instrument : instruments.mid(at, kAtOnce))
            batch.append(QJsonObject{{"exchangeSegment", instrument.section(QLatin1Char('|'), 0, 0).toInt()},
                                     {"exchangeInstrumentID", instrument.section(QLatin1Char('|'), 1).toLongLong()}});
        const auto answer = ask_prices(creds, "POST", "/instruments/quotes",
                                       {{"instruments", batch}, {"xtsMessageCode", code}, {"publishFormat", "JSON"}});
        if (!answer.success || !answer.data) {
            if (prices.isEmpty())
                return {false, std::nullopt, answer.error};
            break;
        }
        const QJsonValue given = answer.data->toObject().value("listQuotes");
        const QJsonArray messages = given.isArray() ? given.toArray() : QJsonArray{given};
        for (const QJsonValue& message : messages) { // each a JSON text of its own
            const QJsonObject o =
                message.isString() ? QJsonDocument::fromJson(message.toString().toUtf8()).object() : message.toObject();
            prices.insert(iifl_key(o.value("ExchangeSegment").toInt(), iifl_instrument_id(o)), o);
        }
    }
    return {true, prices};
}

ApiResponse<QVector<BrokerQuote>> IIFLBroker::get_quotes(const BrokerCredentials& creds,
                                                         const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kIiflId);
    QStringList all, contracts;
    for (const QuoteTarget& target : targets) {
        all.append(iifl_key(target.listing));
        if (target.listing.instrument_type != InstrumentType::EQ &&
            target.listing.instrument_type != InstrumentType::INDEX)
            contracts.append(all.last());
    }
    const auto prices = prices_of(creds, all, kIiflQuote);
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    // Open interest is a message of its own; a quote is one without it too.
    const Prices interest = prices_of(creds, contracts, kIiflOpenInterest).data.value_or(Prices());
    const Prices& price_of = *prices.data;

    QVector<BrokerQuote> quotes;
    for (qsizetype i = 0; i < targets.size(); ++i) {
        BrokerQuote quote = iifl_quote(price_of.value(all.at(i)));
        if (!(quote.ltp > 0))
            continue;
        quote.oi = qRound64(iifl_num(interest.value(all.at(i)), "OpenInterest"));
        quotes.append(targets.at(i).named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> IIFLBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                      const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kIiflId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kIiflId, kIiflName)};
    const auto prices = prices_of(creds, {iifl_key(*listing)}, kIiflQuote);
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const QJsonObject message = prices.data->value(iifl_key(*listing));
    const auto side = [&message](const char* name) {
        QVector<DepthLevel> levels;
        const QJsonArray rows = message.value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : rows) {
            const QJsonObject o = row.toObject();
            if (const double price = iifl_num(o, "Price"); price > 0)
                levels.append({price, o.value("Size").toInt(), o.value("TotalOrders").toInt()});
        }
        return levels;
    };
    const BrokerQuote quote = iifl_quote(message);
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = side("Bids");
    depth.asks = side("Asks");
    depth.ltp = quote.ltp;
    depth.volume = quote.volume;
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> IIFLBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& resolution, const QString& from_date,
                                                           const QString& to_date) {
    // What it has, and the days one question goes out for. Its weekly and monthly bars are documented
    // without the day they begin on.
    static const QHash<QString, int> kSizes{{"1", 30},  {"2", 30},  {"3", 30},  {"5", 30},  {"10", 30},
                                            {"15", 30}, {"30", 30}, {"60", 30}, {"D", 2000}};
    const auto listing = broker_listing(symbol, {}, kIiflId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kIiflId, kIiflName)};
    const int opens = day_opens_at(listing->exchange);
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const int minutes = size.toInt(); // 0 for days
        const auto stamp = [](const QDateTime& time) {
            return QLocale::c().toString(time, QStringLiteral("MMM dd yyyy HHmmss"));
        };
        const QUrlQuery query{{"exchangeSegment", QString::number(iifl_segment(listing->brexchange))},
                              {"exchangeInstrumentID", QString::number(listing->instrument_token)},
                              {"startTime", stamp(from)},
                              {"endTime", stamp(to)},
                              {"compressionValue", minutes > 0 ? QString::number(minutes * 60) : size}};
        const auto answer = ask_prices(creds, "GET", "/instruments/ohlc?" + query.toString(QUrl::FullyEncoded));
        if (!answer.success)
            return answer.error;
        const QJsonObject result = answer.data->toObject();
        const QString text = iifl_text(result, result.contains("dataReponse") ? "dataReponse" : "dataResponse");
        const QStringList rows = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString& row : rows) {
            const QStringList f = row.split(QLatin1Char('|')); // time, open, high, low, close, volume, open interest
            if (f.size() < 6 || !(f.at(4).toDouble() > 0))
                continue;
            // The time is India's clock read as UTC, and the last second of the bar.
            const QDateTime end = QDateTime::fromSecsSinceEpoch(f.at(0).toLongLong(), QTimeZone::UTC);
            const QDateTime start =
                minutes > 0 ? minute_bar_start(QDateTime(end.date(), end.time(), ist_zone()), minutes, opens)
                            : QDateTime(end.date(), QTime(0, 0), ist_zone());
            bars.append({start.toMSecsSinceEpoch(), f.at(1).toDouble(), f.at(2).toDouble(), f.at(3).toDouble(),
                         f.at(4).toDouble(), f.at(5).toDouble(), f.value(6).toDouble()});
        }

        // The bar of today comes with the evening; until then it is in the quote.
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const int64_t midnight = QDateTime(today, QTime(0, 0), ist_zone()).toMSecsSinceEpoch();
        const auto is_today = [midnight](const BrokerCandle& bar) { return bar.timestamp == midnight; };
        if (minutes > 0 || to.date() < today || std::any_of(bars.cbegin(), bars.cend(), is_today))
            return {};
        const auto prices = prices_of(creds, {iifl_key(*listing)}, kIiflQuote);
        if (!prices.success)
            return bars.isEmpty() ? prices.error : QString();
        const BrokerQuote quote = iifl_quote(prices.data->value(iifl_key(*listing)));
        if (quote.timestamp >= midnight && quote.open > 0)
            bars.append({midnight, quote.open, quote.high, quote.low, quote.ltp, quote.volume});
        return {};
    };
    return fetch_bars({kIiflName, resolution, from_date, to_date, listing->exchange}, kSizes, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<BasketMargin> IIFLBroker::get_basket_margins(const BrokerCredentials& creds,
                                                         const QVector<UnifiedOrder>& orders) {
    const QString client = iifl_extra(creds, "client_id");
    QJsonArray portfolio;
    for (const UnifiedOrder& order : orders) {
        const auto listing = broker_listing(order.symbol, order.exchange, kIiflId);
        if (!listing)
            return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kIiflId, kIiflName)};
        if (const QString problem = iifl_order_problem(*listing, order.product_type); !problem.isEmpty())
            return {false, std::nullopt, problem};
        portfolio.append(QJsonObject{{"exchange", iifl_segment(listing->brexchange)},
                                     {"exchangeInstrumentId", listing->instrument_token},
                                     {"productType", product_to_broker_str(order.product_type)},
                                     {"orderType", iifl_order_type(order.order_type)},
                                     {"orderSide", iifl_side(order.side)},
                                     {"quantity", qRound64(order.quantity)},
                                     {"price", tick_price_text(order.price, listing->tick_size).toDouble()},
                                     {"stopPrice", iifl_trigger(order.order_type, order.stop_price, *listing)},
                                     {"userID", client},
                                     {"orderSessionType", "NORMAL"}});
    }
    if (portfolio.isEmpty())
        return {false, std::nullopt, "There is no order to work out the margin of."};
    const auto answer = ask(creds, "POST", "/orders/margindetails", {{"clientID", client}, {"portfolio", portfolio}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject().value("brokerageDeatils").toObject(); // its spelling
    const QString problem = iifl_text(o, "ErrorMessage");
    BasketMargin basket;
    basket.initial_margin = basket.final_margin = iifl_num(o, "MarginRequired");
    if (o.isEmpty() || (!(basket.initial_margin > 0) && !problem.isEmpty()))
        return {false, std::nullopt, problem.isEmpty() ? "IIFL gave no margin." : problem};
    return {true, basket};
}

ApiResponse<OrderMargin> IIFLBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto basket = get_basket_margins(creds, {order});
    if (!basket.success || !basket.data)
        return {false, std::nullopt, basket.error};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = iifl_side(order.side);
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = basket.data->initial_margin;
    if (margin.total > 0)
        margin.leverage = order.price * order.quantity / margin.total;
    return {true, margin};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

ApiResponse<QJsonObject> IIFLBroker::trigger_row(const BrokerCredentials& creds, const QString& gtt_id) const {
    const auto rows = book(creds, kIiflTriggerList + iifl_extra(creds, "client_id"));
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    for (const QJsonObject& row : *rows.data) {
        if (iifl_text(row, "AppOrderID") == gtt_id)
            return {true, row};
    }
    return {false, std::nullopt, "IIFL lists no trigger order " + gtt_id + '.'};
}

GttPlaceResponse IIFLBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto refuse = [](const QString& why) { return GttPlaceResponse{false, {}, why}; };
    const auto listing = broker_listing(order.symbol, order.exchange, kIiflId);
    if (!listing)
        return refuse(no_listing_reason(order.symbol, order.exchange, kIiflId, kIiflName));
    if (const QString problem = iifl_trigger_problem(*listing, order); !problem.isEmpty())
        return refuse(problem);

    // The answer comes without the order's number. It is that of the row which is new in the list.
    const QString client = iifl_extra(creds, "client_id");
    const auto before = book(creds, kIiflTriggerList + client);
    if (!before.success)
        return refuse(before.error);
    QSet<QString> known;
    for (const QJsonObject& row : *before.data)
        known.insert(iifl_text(row, "AppOrderID"));

    const GttTrigger& leg = order.triggers.first();
    const double limit = iifl_trigger_limit(*listing, leg);
    const double trigger = tick_price_text(leg.trigger_price, listing->tick_size).toDouble();
    const QString reference = make_client_order_ref(20);
    const auto answer = ask(creds, "POST", "/orders/gttorder",
                            {{"exchangeSegment", listing->brexchange},
                             {"exchangeInstrumentID", listing->instrument_token},
                             {"productType", product_to_broker_str(leg.product)},
                             {"orderType", "LIMIT"},
                             {"orderSide", iifl_side(leg.side)},
                             {"timeInForce", "DAY"},
                             {"disclosedQuantity", 0},
                             {"orderQuantity", qRound64(leg.quantity)},
                             {"limitPrice", limit},
                             {"stopPrice", trigger},
                             {"orderUniqueIdentifier", reference},
                             {"clientID", client},
                             {"userID", client}});
    if (!answer.success && !answer_lost(answer.error))
        return refuse(answer.error);
    const auto is_ours = [&](const QJsonObject& row) {
        if (known.contains(iifl_text(row, "AppOrderID")))
            return false;
        const GttTrigger there = iifl_trigger_order(row).triggers.first();
        return iifl_text(row, "OrderUniqueIdentifier") == reference ||
               (iifl_instrument_id(row) == listing->instrument_token && there.side == leg.side &&
                there.quantity == leg.quantity && std::abs(there.trigger_price - trigger) < 1e-6 &&
                std::abs(there.limit_price - limit) < 1e-6);
    };
    for (int look = 0; look < 4; ++look) {
        if (look > 0)
            QThread::sleep(1);
        const auto rows = book(creds, kIiflTriggerList + client).data.value_or(QVector<QJsonObject>());
        const auto row = std::find_if(rows.cbegin(), rows.cend(), is_ours);
        if (row == rows.cend())
            continue;
        if (iifl_order_state(*row) != QLatin1String("rejected"))
            return {true, iifl_text(*row, "AppOrderID"), {}};
        const QString why = iifl_text(*row, "CancelRejectReason");
        return refuse(why.isEmpty() ? QStringLiteral("IIFL rejected the trigger order.") : why);
    }
    return refuse(answer.success ? QStringLiteral("IIFL took the trigger order but does not list it: outcome unknown. "
                                                  "Look in its app before you place it again.")
                                 : answer.error);
}

ApiResponse<QVector<GttOrder>> IIFLBroker::gtt_list(const BrokerCredentials& creds) {
    const auto rows = book(creds, kIiflTriggerList + iifl_extra(creds, "client_id"));
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<GttOrder> orders;
    for (const QJsonObject& row : *rows.data)
        orders.append(iifl_trigger_order(row));
    return {true, orders};
}

ApiResponse<GttOrder> IIFLBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto row = trigger_row(creds, gtt_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    return {true, iifl_trigger_order(*row.data)};
}

ApiResponse<GttOrder> IIFLBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                             const GttOrder& updated) {
    const auto listing = broker_listing(updated.symbol, updated.exchange, kIiflId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kIiflId, kIiflName)};
    if (const QString problem = iifl_trigger_problem(*listing, updated); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto row = trigger_row(creds, gtt_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    const GttTrigger& leg = updated.triggers.first();
    if (iifl_instrument_id(*row.data) != listing->instrument_token ||
        iifl_trigger_order(*row.data).triggers.first().side != leg.side)
        return {false, std::nullopt,
                "A trigger order keeps its instrument and its side. Cancel it and place a new one."};
    const auto answer = ask(creds, "PUT", "/orders/gttorder",
                            {{"clientID", iifl_extra(creds, "client_id")},
                             {"orderSide", iifl_side(leg.side)},
                             {"orderSessionType", "GTT"},
                             {"exchangeInstrumentID", listing->instrument_token},
                             {"exchangeSegment", listing->brexchange},
                             {"appOrderID", gtt_id},
                             {"modifiedLimitPrice", iifl_trigger_limit(*listing, leg)},
                             {"modifiedStopPrice", tick_price_text(leg.trigger_price, listing->tick_size).toDouble()},
                             {"modifiedOrderQuantity", qRound64(leg.quantity)},
                             {"orderCategoryType", "NORMAL"},
                             {"modifiedOrderType", "Limit"},
                             {"modifiedProductType", product_to_broker_str(leg.product)}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = "active";
    return {true, order};
}

ApiResponse<QJsonObject> IIFLBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto row = trigger_row(creds, gtt_id);
    if (!row.success)
        return {false, std::nullopt, row.error};
    const QUrlQuery query{{"clientID", iifl_extra(creds, "client_id")},
                          {"appOrderID", gtt_id},
                          {"exchangeSegment", iifl_text(*row.data, "ExchangeSegment")},
                          {"exchangeInstrumentID", QString::number(iifl_instrument_id(*row.data))}};
    const auto answer = ask(creds, "DELETE", "/orders/gttorder?" + query.toString(QUrl::FullyEncoded));
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

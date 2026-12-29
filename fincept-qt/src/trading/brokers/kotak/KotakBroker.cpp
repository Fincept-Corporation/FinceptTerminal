#include "trading/brokers/kotak/KotakBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/RequestPace.h"
#include "trading/brokers/TotpEntry.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/brokers/kotak/KotakListing.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>

#include <algorithm>

namespace fincept::trading {
namespace {

constexpr const char* kKotakTag = "KotakBroker";
const QString kKotakId = QStringLiteral("kotak");
const QString kKotakName = QStringLiteral("Kotak Neo");
const QString kKotakTime = QStringLiteral("dd-MMM-yyyy HH:mm:ss"); // "22-Jan-2025 14:28:01", India's

QString kotak_text(const QJsonObject& row, const char* key) {
    const QString text = row.value(QLatin1String(key)).toVariant().toString().trimmed();
    return text == QLatin1String("--") || text == QLatin1String("NA") ? QString() : text; // its words for nothing
}

double kotak_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

// The parts of BrokerCredentials::access_token
struct KotakSession {
    QString token{};
    QString id{};
    QString server{};
    QString access_token{};
};

KotakSession kotak_session(const BrokerCredentials& creds) {
    const QStringList parts = creds.access_token.split(QStringLiteral(":::"));
    return {parts.value(0), parts.value(1), parts.value(2), parts.value(3)};
}

// ── Answers ─────────────────────────────────────────────────────────────────

// Why, in its words, for which each part of the API has a name of its own
QString kotak_said(const QJsonObject& answer) {
    for (const char* key : {"emsg", "errMsg", "message"}) {
        if (const QString said = kotak_text(answer, key); !said.isEmpty())
            return said;
    }
    const QJsonObject first = answer.value("error").toArray().at(0).toObject();
    return kotak_text(first.isEmpty() ? answer.value("fault").toObject() : first, "message");
}

QString kotak_problem(const BrokerHttpResponse& resp, const QJsonObject& answer) {
    static const QRegularExpression kSignedOut(QStringLiteral("(invalid|expired) session|session( has| is)? expired"),
                                               QRegularExpression::CaseInsensitiveOption);
    const QString said = kotak_said(answer);
    const int code = answer.value("stCode").toVariant().toInt();
    if (code == 100008) // "unauthorized", of an address, not of a session
        return "Kotak takes orders only from an internet address you have registered for the API, and this one is not. "
               "Add it in Kotak Neo under More, Trade API, then sign in here again.";
    if (code == 1037)
        return "Kotak takes orders only from the internet address the session was started from, and yours has changed. "
               "Sign in here again.";
    // 403 is its word for an ended session, unless it says something else.
    if (resp.status_code == 401 || code == 1003 || kSignedOut.match(said).hasMatch() ||
        (resp.status_code == 403 && said.isEmpty()))
        return "[TOKEN_EXPIRED] The Kotak Neo session has ended, sign in again.";
    if (resp.success && said.isEmpty())
        return "Kotak gave no readable answer: outcome unknown.";
    return resp.success ? said : http_failure(resp, said);
}

// The answer, or why there is none. It says "Ok", "ok" or "success", and nothing when it sends a list.
ApiResponse<QJsonValue> kotak_answer(const BrokerHttpResponse& resp) {
    const QJsonDocument body = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (resp.success && body.isArray())
        return {true, QJsonValue(body.array())};
    const QJsonObject answer = body.object();
    const QString word = (kotak_text(answer, "stat") + kotak_text(answer, "status")).toLower();
    if (resp.success && (word == QLatin1String("ok") || word == QLatin1String("success") ||
                         (word.isEmpty() && answer.contains("data"))))
        return {true, QJsonValue(answer)};
    return {false, std::nullopt, kotak_problem(resp, answer)};
}

// ── Names ───────────────────────────────────────────────────────────────────

bool kotak_is_shares(const QString& segment) {
    return segment.endsWith(QLatin1String("_cm"));
}

ListingName kotak_app_name(const QJsonObject& row) {
    return app_name(kotak_text(row, "trdSym"), kotak_text(row, "exSeg"), kKotakId, kotak_text(row, "tok").toLongLong());
}

// ── Shares held ─────────────────────────────────────────────────────────────

// What was paid for the shares in the list of holdings, by "nse_cm|14366"
QHash<QString, double> kotak_paid(const QVector<QJsonObject>& holdings) {
    QHash<QString, double> paid;
    for (const QJsonObject& o : holdings)
        paid.insert(kotak_text(o, "exchangeSegment") + '|' + kotak_text(o, "exchangeIdentifier"),
                    kotak_num(o, "averagePrice"));
    return paid;
}

QString kotak_position_key(const QJsonObject& position) {
    return kotak_text(position, "exSeg") + '|' + kotak_text(position, "tok");
}

bool kotak_is_delivery(const QJsonObject& position) {
    return kotak_is_shares(kotak_text(position, "exSeg")) && kotak_text(position, "prod") == QLatin1String("CNC");
}

// What a position has from earlier days ("cfBuyQty", …). Shares bought for delivery are in both books then
// (Kotak's documents look up their cost by "positions.tok == holdings.exchangeIdentifier"): they count there.
double kotak_carried(const QJsonObject& position, const char* key, const QHash<QString, double>& paid) {
    const bool held = kotak_is_delivery(position) && paid.contains(kotak_position_key(position));
    return held ? 0.0 : kotak_num(position, key);
}

double kotak_net_quantity(const QJsonObject& position, const QHash<QString, double>& paid) {
    return kotak_num(position, "flBuyQty") + kotak_carried(position, "cfBuyQty", paid) -
           kotak_num(position, "flSellQty") - kotak_carried(position, "cfSellQty", paid);
}

// ── Orders ──────────────────────────────────────────────────────────────────

// Why Kotak has no such order; empty when it has.
QString kotak_order_problem(const Instrument& listing, ProductType product) {
    const QString segment = kotak_segment(listing);
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + " is an index and cannot be traded itself. Choose one of its futures or options.";
    if (segment == QLatin1String("cde_fo"))
        return "Kotak Neo's API takes no orders for currencies.";
    if (product == ProductType::CoverOrder || product == ProductType::BracketOrder)
        return "Kotak has ended cover and bracket orders for its API. Place a regular order with a stop-loss and a "
               "target.";
    if (!kotak_is_shares(segment) && (product == ProductType::Delivery || product == ProductType::MTF))
        return "Delivery (CNC) and MTF are for shares. Choose Margin (NRML) or Intraday (MIS).";
    return {};
}

struct KotakTerms {
    QString type{};
    QString price{};
    QString trigger{};
    QString note{};    // what the user should know about it
    QString problem{}; // or why there is no such order
};

// What an order is and at what price, as it is sent and as it is changed. Zero is "0", never "0.00".
KotakTerms kotak_terms(const Instrument& listing, OrderSide side, OrderType type, double price, double stop) {
    const QString none = QStringLiteral("0");
    const QString limit = tick_price_text(price, listing.tick_size);
    const QString trigger = tick_price_text(stop, listing.tick_size);
    switch (type) {
        case OrderType::Limit:
            return {.type = "L", .price = limit, .trigger = none};
        case OrderType::StopLossLimit:
            return {.type = "SL", .price = limit, .trigger = trigger};
        case OrderType::StopLoss: {
            // "SL-M" is refused: "Market order with Algo Id not allowed".
            const auto beyond = protected_limit(market_protection(listing, side, stop));
            if (!beyond)
                return {.problem = "A stop order needs a trigger price."};
            const QString text = tick_price_text(*beyond, listing.tick_size);
            return {.type = "SL", .price = text, .trigger = trigger, .note = protection_note(kKotakName, text, true)};
        }
        case OrderType::Market:
            break;
    }
    return {.type = "MKT",
            .price = none,
            .trigger = none,
            .note =
                "Kotak sends a market order to the exchange as a limit order a little beyond the last price: it may "
                "stay open."};
}

QString kotak_side(OrderSide side) {
    return side == OrderSide::Buy ? QStringLiteral("B") : QStringLiteral("S");
}

QString kotak_order_state(const QJsonObject& row) {
    const QString word = kotak_text(row, "ordSt").toLower();
    if (word.startsWith(QLatin1String("cancelled"))) // "cancelled after market order"
        return QStringLiteral("cancelled");
    if (word.contains(QLatin1String("after market order")) || word == QLatin1String("put order req received") ||
        word == QLatin1String("validation pending") || word == QLatin1String("open pending"))
        return QStringLiteral("pending");
    const QString state = order_state(word);
    return state == QLatin1String("open") && kotak_num(row, "fldQty") > 0 ? QStringLiteral("partial") : state;
}

QString kotak_order_type(const QJsonObject& row) {
    static const QHash<QString, OrderType> kTypes{{"L", OrderType::Limit},
                                                  {"MKT", OrderType::Market},
                                                  {"SL", OrderType::StopLossLimit},
                                                  {"SL-M", OrderType::StopLoss}};
    const QString word = kotak_text(row, "prcTp");
    const auto type = kTypes.constFind(word);
    return type == kTypes.cend() ? word : QLatin1String(order_type_str(*type));
}

// ── Prices ──────────────────────────────────────────────────────────────────

BrokerQuote kotak_quote(const QJsonObject& o) {
    const QJsonObject day = o.value("ohlc").toObject();
    const QJsonObject depth = o.value("depth").toObject();
    const QJsonObject bid = depth.value("buy").toArray().at(0).toObject();
    const QJsonObject ask = depth.value("sell").toArray().at(0).toObject();
    BrokerQuote quote;
    quote.ltp = kotak_num(o, "ltp");
    quote.open = kotak_num(day, "open");
    quote.high = kotak_num(day, "high");
    quote.low = kotak_num(day, "low");
    quote.close = kotak_num(day, "close"); // of the previous session
    quote.volume = kotak_num(o, "last_volume");
    quote.oi = qRound64(kotak_num(o, "open_int"));
    quote.bid = kotak_num(bid, "price");
    quote.bid_size = kotak_num(bid, "quantity");
    quote.ask = kotak_num(ask, "price");
    quote.ask_size = kotak_num(ask, "quantity");
    quote.timestamp = std::max<qint64>(0, kotak_text(o, "lstup_time").toLongLong()) * 1000;
    return quote;
}

// It answers a time without trades, or before the first one of today, with an error.
bool kotak_has_no_bars(const QString& error) {
    static const QRegularExpression kNone(QStringLiteral("no data|data not available|not yet opened"),
                                          QRegularExpression::CaseInsensitiveOption);
    return kNone.match(error).hasMatch();
}

} // namespace

// ── Requests ────────────────────────────────────────────────────────────────

QMap<QString, QString> KotakBroker::auth_headers(const BrokerCredentials& creds) const {
    const KotakSession session = kotak_session(creds);
    return {
        {"accept", "application/json"}, {"Auth", session.token}, {"Sid", session.id}, {"neo-fin-key", "neotradeapi"}};
}

ApiResponse<QJsonObject> KotakBroker::ask(const BrokerCredentials& creds, const QString& path,
                                          const QJsonObject& fields) const {
    const KotakSession session = kotak_session(creds);
    if (session.server.isEmpty())
        return {false, std::nullopt, "[TOKEN_EXPIRED] Sign in to Kotak Neo first."};
    const auto once = [&] {
        auto& http = BrokerHttp::instance();
        if (fields.isEmpty())
            return http.get(session.server + path, auth_headers(creds));
        const QString json = QString::fromUtf8(QJsonDocument(fields).toJson(QJsonDocument::Compact));
        return http.post_form(session.server + path, {{"jData", json}}, auth_headers(creds));
    };
    BrokerHttpResponse resp = once();
    if (resp.status_code == 429) { // turned away at the door, so asking again does nothing twice
        QThread::sleep(1);
        resp = once();
    }
    const auto answer = kotak_answer(resp);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<QJsonValue> KotakBroker::ask_market(const BrokerCredentials& creds, const QString& path) const {
    const KotakSession session = kotak_session(creds);
    if (session.server.isEmpty())
        return {false, std::nullopt, "[TOKEN_EXPIRED] Sign in to Kotak Neo first."};
    const auto once = [&] {
        return BrokerHttp::instance().get(session.server + path, {{"Authorization", session.access_token}});
    };
    BrokerHttpResponse resp = once();
    if (resp.status_code == 429) {
        QThread::sleep(1);
        resp = once();
    }
    return kotak_answer(resp);
}

ApiResponse<QVector<QJsonObject>> KotakBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    static const QRegularExpression kEmpty(QStringLiteral("^no (data|record|order|trade|position|holding)"),
                                           QRegularExpression::CaseInsensitiveOption);
    const auto answer = ask(creds, path);
    QVector<QJsonObject> list;
    if (!answer.success && kEmpty.match(answer.error).hasMatch()) // an empty book is an error to it
        return {true, list};
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonArray given = answer.data->value("data").toArray();
    for (const QJsonValue& row : given)
        list.append(row.toObject());
    return {true, list};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse KotakBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                  const QString& auth_code) {
    const auto refuse = [](const QString& why) {
        LOG_ERROR(kKotakTag, logf("Broker sign-in failed", {{"broker", kKotakId}, {"error", why}}));
        return TokenExchangeResponse{.success = false, .error = why};
    };
    const QStringList parts = api_key.split(QStringLiteral("|||"));
    const QString access_token = parts.value(0).trimmed();
    const QString client_code = parts.value(2).trimmed().toUpper();
    static const QRegularExpression kNoDigit(QStringLiteral("\\D"));
    const QString mobile = parts.value(1).remove(kNoDigit).right(10); // "+91 98765 43210"
    if (access_token.isEmpty())
        return refuse("Enter the access token: Kotak Neo shows it under More, Trade API, once you have made an "
                      "application there.");
    if (mobile.size() != 10 || client_code.isEmpty())
        return refuse("Enter your mobile number and your client code (UCC), which is in your Kotak Neo profile.");
    if (api_secret.trimmed().isEmpty())
        return refuse("Enter your MPIN.");
    const TotpEntry totp = totp_entry(auth_code);
    if (totp.code.isEmpty())
        return refuse("The TOTP is neither a code of six digits nor a setup key, which consists of letters and the "
                      "digits 2 to 7. You get the key when you register for TOTP under More, Trade API.");

    const auto step = [&](const char* path, const QJsonObject& body, const QMap<QString, QString>& more) {
        QMap<QString, QString> headers{{"Authorization", access_token}, {"neo-fin-key", "neotradeapi"}};
        headers.insert(more);
        const auto resp =
            BrokerHttp::instance().post_json(QLatin1String(base_url()) + QLatin1String(path), body, headers);
        const QString said = kotak_said(resp.json);
        const auto answer = kotak_answer(resp);
        const QJsonObject data = answer.data.value_or(QJsonValue()).toObject().value("data").toObject();
        if (!kotak_text(data, "token").isEmpty())
            return ApiResponse<QJsonObject>{true, data};
        // 401 is a wrong code or MPIN here, not a session that has ended.
        return ApiResponse<QJsonObject>{false, std::nullopt, said.isEmpty() ? http_failure(resp) : said};
    };
    const auto view = step("/login/1.0/tradeApiLogin",
                           {{"mobileNumber", "+91" + mobile}, {"ucc", client_code}, {"totp", totp.code}}, {});
    if (!view.success)
        return refuse("Kotak refused the sign-in: " + view.error +
                      " Check the client code and the TOTP, and that the clock of this computer is right.");
    const auto trade = step("/login/1.0/tradeApiValidate", {{"mpin", api_secret.trimmed()}},
                            {{"sid", kotak_text(*view.data, "sid")}, {"Auth", kotak_text(*view.data, "token")}});
    if (!trade.success)
        return refuse("Kotak refused the MPIN: " + trade.error);
    QString server = kotak_text(*trade.data, "baseUrl");
    while (server.endsWith('/'))
        server.chop(1);
    if (server.isEmpty())
        return refuse("Kotak named no server for this session. Try again.");

    LOG_INFO(kKotakTag, logf("Broker sign-in succeeded", {{"broker", kKotakId}, {"account", log_mask(client_code)}}));
    QJsonObject extra{{"feed_url", kotak_text(*trade.data, "feedUrl")}};
    if (totp.from_secret)
        extra["totp_secret"] = auth_code.trimmed();
    const QStringList session{kotak_text(*trade.data, "token"), kotak_text(*trade.data, "sid"), server, access_token,
                              kotak_text(*trade.data, "dataCenter")};
    return {.success = true,
            .access_token = session.join(QStringLiteral(":::")),
            .user_id = client_code,
            .additional_data = with_token_expiry(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)),
                                                 next_ist_flush_epoch(6, 0))};
}

TokenExchangeResponse KotakBroker::refresh_session(const BrokerCredentials& creds) {
    const QString secret =
        QJsonDocument::fromJson(creds.additional_data.toUtf8()).object().value("totp_secret").toString();
    if (secret.isEmpty())
        return {.success = false,
                .error = "Kotak ends every session after a day. Sign in again, with the TOTP setup key instead of a "
                         "code to be signed in by itself from then on."};
    return exchange_token(creds.api_key, creds.api_secret, secret);
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse KotakBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kKotakId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kKotakId, kKotakName)};
    if (const QString problem = kotak_order_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString segment = kotak_segment(*listing);
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Kotak Neo takes DAY and IOC orders, not " + validity + '.'};
    if (validity == QLatin1String("IOC") && segment == QLatin1String("mcx_fo"))
        return {false, {}, "Kotak Neo takes DAY orders only for commodities."};
    const KotakTerms terms = kotak_terms(*listing, order.side, order.order_type, order.price, order.stop_price);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    const QString reference = client_order_ref_for(order, 40);
    const auto answer = ask(creds, "/quick/order/rule/ms/place",
                            {{"am", order.amo ? "YES" : "NO"},
                             {"dq", "0"},
                             {"es", segment},
                             {"ig", reference},
                             {"mp", "0"},
                             {"os", "NEOTRADEAPI"},
                             {"pc", product_to_broker_str(order.product_type)},
                             {"pf", "N"},
                             {"pr", terms.price},
                             {"pt", terms.type},
                             {"qt", QString::number(qRound64(order.quantity))},
                             {"rt", validity},
                             {"tp", terms.trigger},
                             {"ts", listing->brsymbol},
                             {"tt", kotak_side(order.side)}});
    QString number = kotak_text(answer.data.value_or(QJsonObject()), "nOrdNo");
    // Its book has the reference: the order is there after a lost answer, or when Kotak will not take
    // the same one again ("Client OrderID already exists").
    if (number.isEmpty() && (answer.success || answer_lost(answer.error) || answer.error.contains("already exists")))
        number = kotak_text(order_row(creds, reference).data.value_or(QJsonObject()), "nOrdNo");
    if (!number.isEmpty())
        return {true, number, {}, terms.note};
    if (answer.success)
        return {false, {}, "Kotak gave no number for the order: outcome unknown. Look in the order book."};
    return {false, {}, answer.error};
}

ApiResponse<QJsonObject> KotakBroker::order_row(const BrokerCredentials& creds, const QString& order) const {
    const auto book = rows(creds, "/quick/user/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    for (const QJsonObject& row : *book.data) {
        if (!order.isEmpty() && (kotak_text(row, "nOrdNo") == order || kotak_text(row, "GuiOrdId") == order))
            return {true, row};
    }
    return {false, std::nullopt, "Kotak's order book has no order " + order + '.'};
}

ApiResponse<QJsonObject> KotakBroker::act_on(const BrokerCredentials& creds, const QJsonObject& row,
                                             const QString& path, QJsonObject fields) const {
    // "am" marks an order that waits for the next day. Nothing tells when it has become one like any
    // other, so a refusal as the first is followed by the second.
    const bool amo = kotak_text(row, "ordGenTp") == QLatin1String("AMO") ||
                     kotak_text(row, "ordSt").contains("after market order", Qt::CaseInsensitive);
    fields["am"] = amo ? "YES" : "NO";
    const auto answer = ask(creds, path, fields);
    if (!amo || answer.success || answer_lost(answer.error))
        return answer;
    fields["am"] = "NO";
    const auto second = ask(creds, path, fields);
    return second.success ? second : answer;
}

OrderPlaceResponse KotakBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kKotakId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kKotakId, kKotakName));
    const auto row = order_row(creds, change.now.order_id);
    if (!row.success)
        return refuse(row.error);
    // Kotak does not say whether the new quantity is that of the whole order or of what is left of it.
    if (kotak_num(*row.data, "fldQty") > 0)
        return refuse("A part of this order is filled already. Cancel the rest and place a new order.");
    const OrderSide side = kotak_text(*row.data, "trnsTp") == QLatin1String("B") ? OrderSide::Buy : OrderSide::Sell;
    const KotakTerms terms = kotak_terms(*listing, side, change.type, change.price, change.stop_price);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);
    const auto answer = act_on(creds, *row.data, "/quick/order/vr/modify",
                               {{"no", change.now.order_id},
                                {"tk", QString::number(listing->instrument_token)},
                                {"es", kotak_segment(*listing)},
                                {"ts", listing->brsymbol},
                                {"tt", kotak_side(side)},
                                {"pc", kotak_text(*row.data, "prod")},
                                {"pt", terms.type},
                                {"pr", terms.price},
                                {"tp", terms.trigger},
                                {"qt", QString::number(qRound64(change.quantity))},
                                {"dq", QString::number(qRound64(kotak_num(*row.data, "dscQty")))},
                                {"vd", kotak_text(*row.data, "vldt")},
                                {"dd", "NA"},
                                {"mp", "0"},
                                {"os", "NEOTRADEAPI"}});
    if (!answer.success)
        return refuse(answer.error);
    const QString number = kotak_text(*answer.data, "nOrdNo");
    return {true, number.isEmpty() ? change.now.order_id : number, {}, terms.note};
}

ApiResponse<QJsonObject> KotakBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto row = order_row(creds, order_id);
    if (!row.success)
        return row;
    return act_on(creds, *row.data, "/quick/order/cancel", {{"on", order_id}, {"ts", kotak_text(*row.data, "trdSym")}});
}

ApiResponse<QVector<BrokerOrderInfo>> KotakBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/quick/user/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonObject& o : *book.data) {
        const ListingName name = kotak_app_name(o);
        BrokerOrderInfo info;
        info.order_id = kotak_text(o, "nOrdNo");
        info.exchange_order_id = kotak_text(o, "exOrdId");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = kotak_text(o, "trnsTp") == QLatin1String("B") ? "buy" : "sell";
        info.order_type = kotak_order_type(o);
        info.product_type = kotak_text(o, "prod");
        info.quantity = kotak_num(o, "qty");
        info.price = kotak_num(o, "prc");
        info.trigger_price = info.stop_price = kotak_num(o, "trgPrc");
        info.filled_qty = kotak_num(o, "fldQty");
        info.avg_price = kotak_num(o, "avgPrc");
        info.status = kotak_order_state(o);
        info.timestamp = ist_iso_time(kotak_text(o, "ordDtTm"), kKotakTime);
        info.message = kotak_text(o, "rejRsn");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> KotakBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/quick/user/trades");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonObject& o : *book.data) {
        const ListingName name = kotak_app_name(o);
        BrokerFill fill;
        fill.fill_id = kotak_text(o, "flId");
        fill.order_id = kotak_text(o, "nOrdNo");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = kotak_text(o, "prod");
        fill.side = kotak_text(o, "trnsTp") == QLatin1String("B") ? OrderSide::Buy : OrderSide::Sell;
        fill.quantity = kotak_num(o, "fldQty");
        fill.price = kotak_num(o, "avgPrc"); // of this one trade
        fill.timestamp = ist_iso_time(kotak_text(o, "exTm"), kKotakTime);
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> KotakBroker::get_positions(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/quick/user/positions");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QStringList keys;
    bool shares_from_before = false;
    for (const QJsonObject& o : *book.data) {
        if (!kotak_text(o, "tok").isEmpty())
            keys.append(kotak_position_key(o));
        shares_from_before |=
            kotak_is_shares(kotak_text(o, "exSeg")) && (kotak_num(o, "cfBuyQty") > 0 || kotak_num(o, "cfSellQty") > 0);
    }
    // Neither the price of today is in the answer, nor what a position from before today has cost: that
    // comes in at the last settlement price. For shares the holdings know it, for contracts nothing does.
    // If the holdings cannot be read, shares from before today stay in here: counted twice for a while
    // rather than not at all, which would take away their stop.
    const auto quotes = quotes_of(creds, keys).data.value_or(QHash<QString, QJsonObject>());
    QHash<QString, double> paid;
    if (shares_from_before)
        paid = kotak_paid(rows(creds, "/portfolio/v1/holdings").data.value_or(QVector<QJsonObject>()));

    QVector<BrokerPosition> positions;
    for (const QJsonObject& o : *book.data) {
        const auto factor = [&o](const char* key) { return kotak_num(o, key) > 0 ? kotak_num(o, key) : 1.0; };
        // Rupees per piece and point
        const double unit =
            factor("multiplier") * factor("genNum") / factor("genDen") * factor("prcNum") / factor("prcDen");
        const auto carried = [&](const char* key) { return kotak_carried(o, key, paid); };
        const double bought = kotak_num(o, "flBuyQty") + carried("cfBuyQty");
        const double sold = kotak_num(o, "flSellQty") + carried("cfSellQty");
        const double cost = kotak_num(o, "upldPrc") > 0 ? kotak_num(o, "upldPrc") : paid.value(kotak_position_key(o));
        const double today = kotak_num(o, "sellAmt") - kotak_num(o, "buyAmt");
        const double long_cost = cost > 0 ? carried("cfBuyQty") * cost * unit : carried("cfBuyAmt");
        const double short_cost = cost > 0 ? carried("cfSellQty") * cost * unit : carried("cfSellAmt");

        BrokerPosition p;
        p.quantity = kotak_net_quantity(o, paid);
        if (o.contains("multiplier"))
            p.multiplier = unit;
        p.ltp = kotak_quote(quotes.value(kotak_position_key(o))).ltp;
        if (p.quantity == 0 || p.ltp > 0) {
            const double value = p.quantity * p.ltp * unit;
            p.pnl = today + short_cost - long_cost + value;
            p.day_pnl = today + carried("cfSellAmt") - carried("cfBuyAmt") + value;
        }
        if (p.quantity == 0 && p.pnl == 0 && p.day_pnl.value_or(0) == 0)
            continue;
        if (p.quantity > 0)
            p.avg_price = (kotak_num(o, "buyAmt") + long_cost) / (bought * unit);
        else if (p.quantity < 0)
            p.avg_price = (kotak_num(o, "sellAmt") + short_cost) / (sold * unit);
        if (p.ltp > 0 && p.avg_price > 0)
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        const ListingName name = kotak_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = kotak_text(o, "prod");
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> KotakBroker::get_holdings(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/portfolio/v1/holdings");
    if (!book.success)
        return {false, std::nullopt, book.error};
    // As of this morning. Kotak takes off at once what is sold and has it as a negative position, too
    // (kotakneo.com/support, "Why do shares that are sold from investments reflect a new negative position?").
    const auto day = rows(creds, "/quick/user/positions");
    if (!day.success)
        return {false, std::nullopt, day.error};
    const QHash<QString, double> paid = kotak_paid(*book.data);
    QHash<QString, double> sold; // by symbol: a share is the same on either exchange
    for (const QJsonObject& o : *day.data) {
        if (kotak_is_delivery(o))
            sold[kotak_app_name(o).symbol] -= kotak_net_quantity(o, paid);
    }

    QVector<BrokerHolding> holdings;
    QStringList keys;
    const auto add = [&](const ListingName& name, const QString& key, double left, const QJsonObject& terms) {
        BrokerHolding h;
        h.quantity = left + std::max(0.0, sold.take(name.symbol));
        if (!(h.quantity > 0))
            return;
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = kotak_num(terms, "averagePrice");
        h.ltp = kotak_num(terms, "closingPrice");
        holdings.append(h);
        keys.append(key);
    };
    for (const QJsonObject& o : *book.data) {
        const QString segment = kotak_text(o, "exchangeSegment");
        const QString number = kotak_text(o, "exchangeIdentifier"); // not "instrumentToken"
        add(app_name(kotak_text(o, "symbol"), segment, kKotakId, number.toLongLong()), segment + '|' + number,
            kotak_num(o, "quantity"), o);
    }
    for (const QJsonObject& o : *day.data) { // sold altogether: the list has "only securities currently held"
        if (kotak_is_delivery(o))
            add(kotak_app_name(o), kotak_position_key(o), 0, {});
    }

    const auto quotes = quotes_of(creds, keys).data.value_or(QHash<QString, QJsonObject>());
    for (qsizetype i = 0; i < holdings.size(); ++i) {
        BrokerHolding& h = holdings[i];
        const BrokerQuote quote = kotak_quote(quotes.value(keys.at(i)));
        if (quote.ltp > 0)
            h.ltp = quote.ltp;
        h.prev_close = quote.close;
        h.invested_value = h.quantity * h.avg_price;
        h.current_value = h.quantity * h.ltp;
        if (h.ltp > 0 && h.invested_value > 0) { // shares that were transferred have no price here
            h.pnl = h.current_value - h.invested_value;
            h.pnl_pct = h.pnl / h.invested_value * 100.0;
        }
    }
    return {true, holdings};
}

ApiResponse<BrokerFunds> KotakBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "/quick/user/limits", {{"seg", "ALL"}, {"exch", "ALL"}, {"prod", "ALL"}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QJsonObject& o = *answer.data;
    if (!o.contains("Net"))
        return {false, std::nullopt, "Kotak's answer has no balance in it."};
    BrokerFunds funds;
    funds.available_balance = kotak_num(o, "Net"); // cash and pledged shares, less what is in use
    funds.used_margin = kotak_num(o, "MarginUsed");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.collateral = kotak_num(o, "Collateral"); // "CollateralValue" is the cash
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> KotakBroker::quotes_of(const BrokerCredentials& creds,
                                                                QStringList keys) const {
    constexpr qsizetype kAtOnce = 25; // it says 50 and refuses them
    QHash<QString, QJsonObject> quotes;
    QString error;
    keys.removeDuplicates();
    for (qsizetype at = 0; at < keys.size(); at += kAtOnce) {
        wait_for_turn("kotak quotes " + creds.user_id, 110); // ten a second
        const QByteArray wanted = QUrl::toPercentEncoding(keys.mid(at, kAtOnce).join(','), "|,");
        const auto answer =
            ask_market(creds, "/script-details/1.0/quotes/neosymbol/" + QString::fromLatin1(wanted) + "/all");
        if (!answer.success || !answer.data) {
            error = answer.error;
            if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
                break;
            continue;
        }
        const QJsonArray given = answer.data->toArray();
        for (const QJsonValue& row : given) {
            const QJsonObject o = row.toObject();
            const QString key = kotak_text(o, "exchange") + '|' + kotak_text(o, "exchange_token");
            const qsizetype asked = keys.indexOf(key, 0, Qt::CaseInsensitive); // "INDIA VIX"
            quotes.insert(asked < 0 ? key : keys.at(asked), o);
        }
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<QVector<BrokerQuote>> KotakBroker::get_quotes(const BrokerCredentials& creds,
                                                          const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kKotakId);
    QStringList keys;
    for (const QuoteTarget& target : targets)
        keys.append(kotak_key(target.listing));
    const auto given = quotes_of(creds, keys);
    if (!given.success || !given.data)
        return {false, std::nullopt, given.error};
    const auto& quote_of = *given.data;
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& target : targets) {
        const BrokerQuote quote = kotak_quote(quote_of.value(kotak_key(target.listing)));
        if (quote.ltp > 0)
            quotes.append(target.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> KotakBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                       const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kKotakId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kKotakId, kKotakName)};
    if (listing->instrument_type == InstrumentType::INDEX)
        return {false, std::nullopt, listing->symbol + " is an index: nobody bids for it."};
    const auto given = quotes_of(creds, {kotak_key(*listing)});
    if (!given.success)
        return {false, std::nullopt, given.error};
    const QJsonObject o = given.data->value(kotak_key(*listing));
    if (o.isEmpty())
        return {false, std::nullopt, "Kotak has no quote of " + listing->symbol + '.'};
    const auto side = [&o](const char* name) {
        QVector<DepthLevel> levels;
        const QJsonArray given_levels = o.value("depth").toObject().value(QLatin1String(name)).toArray();
        for (const QJsonValue& row : given_levels) {
            const QJsonObject r = row.toObject();
            const DepthLevel level{kotak_num(r, "price"), qRound(kotak_num(r, "quantity")),
                                   qRound(kotak_num(r, "orders"))};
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
    depth.ltp = kotak_num(o, "ltp");
    depth.volume = kotak_num(o, "last_volume");
    depth.oi = kotak_num(o, "open_int");
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> KotakBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                            const QString& resolution, const QString& from_date,
                                                            const QString& to_date) {
    // What it has, and the days one question may ask for
    static const QHash<QString, int> kSizes{{"1", 30},  {"3", 30},  {"5", 30},  {"10", 60},
                                            {"15", 60}, {"30", 90}, {"60", 90}, {"D", 180}};
    const auto listing = broker_listing(symbol, {}, kKotakId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kKotakId, kKotakName)};
    const QString segment = kotak_segment(*listing);
    if (segment == QLatin1String("mcx_fo") || segment == QLatin1String("cde_fo"))
        return {false, std::nullopt, "Kotak Neo's API has no price history of commodities and currencies."};
    // It refuses a question that begins earlier than five years ago.
    const QDate oldest = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date().addYears(-5).addDays(1);
    QString key = segment + '|' + QString::number(listing->instrument_token);
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        if (to.date() < oldest)
            return {};
        const auto ask_for = [&] {
            wait_for_turn("kotak history " + creds.user_id, 1050);
            return ask_market(creds, "/market-data/1.0/historical/details?neosymbol=" +
                                         QString::fromLatin1(QUrl::toPercentEncoding(key, "|")) +
                                         "&fromdate=" + std::max(from.date(), oldest).toString(Qt::ISODate) +
                                         "&todate=" + to.date().toString(Qt::ISODate) + "&interval=" + size +
                                         (size == QLatin1String("D") ? "" : "min"));
        };
        auto answer = ask_for();
        if (!answer.success && answer.error.contains("neosymbol") && key != kotak_key(*listing)) {
            key = kotak_key(*listing); // an index that it knows by its name only
            answer = ask_for();
        }
        if (!answer.success)
            return kotak_has_no_bars(answer.error) ? QString() : answer.error;
        const QJsonArray candles = answer.data->toObject().value("data").toObject().value("candles").toArray();
        for (const QJsonValue& row : candles) { // ["2026-08-20T09:15:00+0530", open, high, low, close, volume, oi]
            const QJsonArray f = row.toArray();
            QDateTime time = QDateTime::fromString(f.at(0).toString().left(19) + "+05:30", Qt::ISODate);
            if (size == QLatin1String("D")) // that of today has the hour of the opening
                time = QDateTime(time.toTimeZone(ist_zone()).date(), QTime(0, 0), ist_zone());
            const auto number = [&f](int at) { return f.at(at).toVariant().toDouble(); };
            const BrokerCandle bar{time.toMSecsSinceEpoch(),
                                   number(1),
                                   number(2),
                                   number(3),
                                   number(4),
                                   std::max(0.0, number(5)), // seen negative
                                   number(6)};
            if (time.isValid())
                bars.append(bar);
        }
        return {};
    };
    return fetch_bars({kKotakName, resolution, from_date, to_date, listing->exchange}, kSizes, fetch);
}

// ── Margin calculator ───────────────────────────────────────────────────────

ApiResponse<OrderMargin> KotakBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kKotakId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(order.symbol, order.exchange, kKotakId, kKotakName)};
    const KotakTerms terms = kotak_terms(*listing, order.side, order.order_type, order.price, order.stop_price);
    QString problem = kotak_order_problem(*listing, order.product_type);
    if (problem.isEmpty())
        problem = terms.problem;
    if (!problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto answer = ask(creds, "/quick/user/check-margin",
                            {{"brkName", "KOTAK"},
                             {"brnchId", "ONLINE"},
                             {"exSeg", kotak_segment(*listing)},
                             {"prc", terms.price},
                             {"prcTp", terms.type},
                             {"prod", product_to_broker_str(order.product_type)},
                             {"qty", QString::number(qRound64(order.quantity))},
                             {"tok", QString::number(listing->instrument_token)},
                             {"trgPrc", terms.trigger},
                             {"trnsTp", kotak_side(order.side)}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    if (!answer.data->contains("ordMrgn"))
        return {false, std::nullopt, "Kotak gave no margin."};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = kotak_num(*answer.data, "ordMrgn"); // "reqdMrgn" counts what other orders use, too
    return {true, margin};
}

} // namespace fincept::trading

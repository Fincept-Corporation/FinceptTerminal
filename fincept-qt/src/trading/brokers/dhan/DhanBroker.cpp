// DhanBroker — DhanHQ's API v2, https://docs.dhanhq.co/api/v2
//
// BrokerCredentials: api_key = the client id, api_secret = what exchange_token() takes, access_token = the
// session of 24 hours, additional_data = JSON {token_expires_at}.

#include "trading/brokers/dhan/DhanBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/BrokerListing.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/MarketProtection.h"
#include "trading/brokers/OptionChainSlice.h"
#include "trading/brokers/RequestPace.h"
#include "trading/brokers/TotpEntry.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/instruments/InstrumentNormalize.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kDhanTag = "DhanBroker";
const QString kDhanId = QStringLiteral("dhan");
const QString kDhanName = QStringLiteral("Dhan");
const QString kDhanTriggers = QStringLiteral("/v2/forever/orders");
constexpr qsizetype kDhanQuotesPerCall = 1000;

QString dhan_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

double dhan_num(const QJsonObject& row, const char* key) {
    return dhan_text(row, key).toDouble(); // text in some answers
}

// {"errorType", "errorCode": "DH-906", "errorMessage"}, or of the price calls
// {"status": "failed", "data": {"805": "Too many requests"}}
QString dhan_error_code(const QJsonObject& answer) {
    const QString code = dhan_text(answer, "errorCode");
    const QJsonObject data = answer.value("data").toObject();
    if (!code.isEmpty() || data.isEmpty() || !dhan_text(answer, "status").startsWith(QLatin1String("fail")))
        return code;
    return data.begin().key();
}

bool dhan_too_fast(const BrokerHttpResponse& resp) {
    static const QSet<QString> kCodes{"DH-904", "805", "RL001"};
    return resp.status_code == 429 || kCodes.contains(dhan_error_code(resp.json));
}

// HTTP 401 alone does not say it: too many questions have ended that way too.
bool dhan_session_over(const BrokerHttpResponse& resp) {
    static const QSet<QString> kCodes{"DH-901", "807", "808", "809", "810"};
    const QString code = dhan_error_code(resp.json);
    return kCodes.contains(code) || (code.isEmpty() && resp.status_code == 401);
}

QString dhan_reason(const BrokerHttpResponse& resp) {
    static const QSet<QString> kBroken{"DH-908", "DH-909"}; // something behind its API did not answer
    const QString code = dhan_error_code(resp.json);
    if (dhan_too_fast(resp))
        return kDhanName + ": too many requests at once. Try again in a minute.";
    if (code == QLatin1String("806"))
        return QStringLiteral("Dhan's prices and charts need its data subscription (web.dhan.co, DhanHQ Trading APIs). "
                              "Orders work without it.");
    if (code == QLatin1String("DH-911"))
        return QStringLiteral("Dhan takes orders only from the internet address registered at web.dhan.co, DhanHQ "
                              "Trading APIs. (DH-911)");
    for (const QString& text : {dhan_text(resp.json, "errorMessage"), dhan_text(resp.json, "message"),
                                dhan_text(resp.json.value("data").toObject(), code.toLatin1().constData())}) {
        if (!text.isEmpty())
            return code.isEmpty() ? text
                                  : text + " (" + code + ')' + (kBroken.contains(code) ? ": outcome unknown" : "");
    }
    return resp.error.isEmpty() ? kDhanName + " gave no readable answer: outcome unknown." : resp.error;
}

// An object, or the one in a list: a single order comes either way.
QJsonObject dhan_object(const QJsonValue& answer) {
    return answer.isArray() ? answer.toArray().at(0).toObject() : answer.toObject();
}

bool dhan_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

bool dhan_is_currency(const Instrument& listing) {
    return listing.exchange == QLatin1String("CDS") || listing.exchange == QLatin1String("BCD");
}

QString dhan_segment(const Instrument& listing) {
    static const QHash<QString, QString> kSegments{
        {"NSE", "NSE_EQ"},      {"BSE", "BSE_EQ"},      {"NFO", "NSE_FNO"},      {"BFO", "BSE_FNO"},
        {"MCX", "MCX_COMM"},    {"NCO", "NSE_COMM"},    {"CDS", "NSE_CURRENCY"}, {"BCD", "BSE_CURRENCY"},
        {"NSE_INDEX", "IDX_I"}, {"BSE_INDEX", "IDX_I"},
    };
    return kSegments.value(listing.exchange);
}

QString dhan_key(const Instrument& listing) {
    return dhan_segment(listing) + ':' + QString::number(listing.instrument_token);
}

// "FUTIDX", "OPTSTK": what kind of thing a price history is of
QString dhan_instrument(const Instrument& listing) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return QStringLiteral("INDEX");
    if (!dhan_is_contract(listing))
        return QStringLiteral("EQUITY");
    const bool future = listing.instrument_type == InstrumentType::FUT;
    if (dhan_is_currency(listing))
        return future ? QStringLiteral("FUTCUR") : QStringLiteral("OPTCUR");
    const bool commodity = listing.exchange == QLatin1String("MCX") || listing.exchange == QLatin1String("NCO");
    if (commodity && !listing.name.startsWith(QLatin1String("MCX"))) // "MCXBULLDEX" is an index of commodities
        return future ? QStringLiteral("FUTCOM") : QStringLiteral("OPTFUT");
    // Its list has no row for some of the indices that there are contracts on.
    bool index =
        commodity || listing.name.contains(QLatin1String("NIFTY")) || listing.name.startsWith(QLatin1String("SENSEX"));
    if (!index) {
        const bool bse = listing.exchange == QLatin1String("BFO");
        const auto underlying = broker_listing(listing.name, bse ? "BSE_INDEX" : "NSE_INDEX", kDhanId);
        index = underlying && underlying->instrument_type == InstrumentType::INDEX;
    }
    return (future ? QStringLiteral("FUT") : QStringLiteral("OPT")) +
           (index ? QStringLiteral("IDX") : QStringLiteral("STK"));
}

ListingName dhan_app_name(const QJsonObject& row) {
    const QString segment = dhan_text(row, "exchangeSegment");
    return app_name(dhan_text(row, "tradingSymbol"),
                    segment == QLatin1String("NSE_COMM") ? QStringLiteral("NCO") : segment, kDhanId,
                    dhan_text(row, "securityId").toLongLong());
}

QString dhan_iso_time(const QString& text) {
    return ist_iso_time(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

// Seconds since 1970; 0 when it is no time, or one from before there were any prices ("01/01/1980")
qint64 dhan_epoch(const QString& text, const QString& format) {
    const QDateTime time = QDateTime::fromString(ist_iso_time(text, format), Qt::ISODate);
    return time.isValid() && time.date().year() > 2000 ? time.toSecsSinceEpoch() : 0;
}

// Empty for a kind of order that Dhan takes elsewhere only.
QString dhan_product(ProductType product) {
    return product == ProductType::Intraday   ? QStringLiteral("INTRADAY")
           : product == ProductType::Delivery ? QStringLiteral("CNC")
           : product == ProductType::Margin   ? QStringLiteral("MARGIN")
           : product == ProductType::MTF      ? QStringLiteral("MTF")
                                              : QString();
}

QString dhan_product_name(const QString& word) {
    return word == QLatin1String("INTRADAY") ? QStringLiteral("MIS")
           : word == QLatin1String("MARGIN") ? QStringLiteral("NRML")
                                             : word;
}

// Why Dhan trades no such thing; empty when it does.
QString dhan_trade_problem(const Instrument& listing, ProductType product) {
    if (listing.instrument_type == InstrumentType::INDEX) // its number is a company's as well
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (dhan_product(product).isEmpty())
        return QStringLiteral("Dhan takes MIS, CNC, MTF and NRML orders here, but no bracket or cover orders.");
    if (dhan_is_contract(listing) && (product == ProductType::Delivery || product == ProductType::MTF))
        return QStringLiteral("Derivatives are traded as Intraday (MIS) or Margin (NRML).");
    if (!dhan_is_contract(listing) && product == ProductType::Margin)
        return QStringLiteral(
            "Margin (NRML) is for futures and options. Shares are Delivery (CNC), MTF or Intraday (MIS).");
    return {};
}

// The type and the prices of an order.
struct DhanTerms {
    QJsonObject fields{};
    QString note{};    // for the user, when it goes out as another type
    QString problem{}; // why there is no such order
};

DhanTerms dhan_terms(const Instrument& listing, OrderSide side, OrderType type, double price, double stop_price) {
    const bool stop = type == OrderType::StopLoss || type == OrderType::StopLossLimit;
    const auto on_tick = [&listing](double value) { return tick_price_text(value, listing.tick_size).toDouble(); };
    if (stop && !(stop_price > 0))
        return {.problem = QStringLiteral("A stop order needs its trigger price.")};
    DhanTerms terms;
    if (type == OrderType::StopLoss) {
        // Dhan makes a market order a limit order a little beyond the last price. With a stop that goes wrong:
        // it is refused, or loses its trigger and trades at once. So its limit is set here.
        const auto limit = protected_limit(market_protection(listing, side, stop_price));
        if (!limit)
            return {.problem = QStringLiteral("There is no limit price for a stop at this trigger.")};
        price = *limit;
        terms.note = protection_note(kDhanName, tick_price_text(price, listing.tick_size), true);
    }
    const bool market = type == OrderType::Market;
    terms.fields = {{"orderType", stop     ? "STOP_LOSS"
                                  : market ? "MARKET"
                                           : "LIMIT"},
                    {"price", market ? 0.0 : on_tick(price)},
                    {"triggerPrice", stop ? on_tick(stop_price) : 0.0}};
    return terms;
}

QString dhan_order_state(const QJsonObject& order) {
    const QString word = dhan_text(order, "orderStatus");
    QString state = order_state(word);
    if (order_is_done(state))
        return state;
    if (dhan_num(order, "filledQty") > 0)
        return QStringLiteral("partial");
    // "PENDING" is in the exchange's book, waits for its trigger, or for the next session.
    if (word != QLatin1String("PENDING"))
        return state;
    const bool next_session = order.value("afterMarketOrder").toBool() && dhan_text(order, "exchangeOrderId").isEmpty();
    return next_session                                                           ? QStringLiteral("pending")
           : dhan_text(order, "orderType").startsWith(QLatin1String("STOP_LOSS")) ? QStringLiteral("trigger_pending")
                                                                                  : QStringLiteral("open");
}

QVector<DepthLevel> dhan_levels(const QJsonObject& price, const char* side) {
    QVector<DepthLevel> levels;
    const QJsonArray list = price.value("depth").toObject().value(QLatin1String(side)).toArray();
    for (const QJsonValue& row : list) {
        const QJsonObject o = row.toObject();
        if (const double at = dhan_num(o, "price"); at > 0)
            levels.append({at, qRound(dhan_num(o, "quantity")), qRound(dhan_num(o, "orders"))});
    }
    return levels;
}

BrokerQuote dhan_quote(const QJsonObject& o) {
    const QJsonObject ohlc = o.value("ohlc").toObject();
    const QVector<DepthLevel> bids = dhan_levels(o, "buy"), asks = dhan_levels(o, "sell");
    BrokerQuote quote;
    quote.ltp = dhan_num(o, "last_price");
    quote.open = dhan_num(ohlc, "open");
    quote.high = dhan_num(ohlc, "high");
    quote.low = dhan_num(ohlc, "low");
    // Its "close" is the day's own once there is one; the change is since the day before.
    const double change = dhan_num(o, "net_change");
    quote.close = change != 0 ? std::round((quote.ltp - change) * 1e4) / 1e4 : dhan_num(ohlc, "close");
    quote.volume = dhan_num(o, "volume");
    quote.oi = qRound64(dhan_num(o, "oi"));
    quote.timestamp = dhan_epoch(dhan_text(o, "last_trade_time"), QStringLiteral("dd/MM/yyyy HH:mm:ss")) * 1000;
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

// {"accessToken", "expiryTime": "2025-01-01T09:00:00.000"}: a session just opened
TokenExchangeResponse dhan_new_session(const QString& client_id, const QJsonObject& answer) {
    const qint64 until = dhan_epoch(dhan_text(answer, "expiryTime").left(19), QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
    LOG_INFO(kDhanTag, logf("Broker sign-in succeeded", {{"broker", kDhanId}}));
    return {.success = true,
            .access_token = dhan_text(answer, "accessToken"),
            .user_id = client_id,
            .additional_data = with_token_expiry({}, until > 0 ? until : rolling_expiry_epoch(24))};
}

TokenExchangeResponse dhan_no_session(const QString& why) {
    LOG_ERROR(kDhanTag, logf("Broker sign-in failed", {{"broker", kDhanId}, {"error", why}}));
    return {.success = false, .error = why};
}

} // namespace

QMap<QString, QString> DhanBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"access-token", creds.access_token},
            {"client-id", creds.api_key},
            {"dhanClientId", creds.api_key},
            {"Accept", "application/json"}};
}

ApiResponse<QJsonValue> DhanBroker::ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                        const QJsonObject& body) const {
    const auto send = [&] {
        return BrokerHttp::instance().send(
            QLatin1String(method), QLatin1String(base_url()) + path,
            body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact),
            body.isEmpty() ? QString() : QStringLiteral("application/json"), auth_headers(creds));
    };
    BrokerHttpResponse resp = send();
    for (int pause = 1; pause <= 2 && dhan_too_fast(resp); ++pause) { // turned away, not carried out
        QThread::sleep(pause);
        resp = send();
    }
    const QJsonDocument answer = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (resp.success && !answer.isNull() && dhan_error_code(resp.json).isEmpty() &&
        dhan_text(resp.json, "errorType").isEmpty())
        return {true, answer.isArray() ? QJsonValue(answer.array()) : QJsonValue(answer.object())};
    const QString reason = dhan_reason(resp);
    return {false, std::nullopt, dhan_session_over(resp) ? "[TOKEN_EXPIRED] " + reason : http_failure(resp, reason)};
}

ApiResponse<QJsonArray> DhanBroker::rows(const BrokerCredentials& creds, const QString& path) const {
    // "No holdings available" is an error there.
    static const QRegularExpression kNone(QStringLiteral("(^|: )No (\\w+ )?(holdings|positions|orders|trades)\\b"),
                                          QRegularExpression::CaseInsensitiveOption);
    const auto answer = ask(creds, "GET", path);
    if (!answer.success || !answer.data)
        return kNone.match(answer.error).hasMatch() ? ApiResponse<QJsonArray>{true, QJsonArray()}
                                                    : ApiResponse<QJsonArray>{false, std::nullopt, answer.error};
    const QJsonValue list = answer.data->isArray() ? *answer.data : answer.data->toObject().value("data");
    if (!list.isArray())
        return {false, std::nullopt, "Dhan gave no readable answer."};
    return {true, list.toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse DhanBroker::session_of(const QString& client_id, const QString& token) const {
    BrokerCredentials creds;
    creds.api_key = client_id;
    creds.access_token = token;
    const auto profile = ask(creds, "GET", "/v2/profile");
    if (!profile.success || !profile.data)
        return dhan_no_session(profile.error.startsWith(QLatin1String("[TOKEN_EXPIRED]"))
                                   ? "Dhan does not accept this access token. Make a new one at web.dhan.co: they are "
                                     "good for 24 hours."
                                   : profile.error);
    const QString owner = dhan_text(profile.data->toObject(), "dhanClientId");
    if (!owner.isEmpty() && owner != client_id)
        return dhan_no_session("This access token belongs to the client id " + owner + ". Enter that one with it.");
    TokenExchangeResponse session = dhan_new_session(client_id, {{"accessToken", token}});
    const qint64 until =
        dhan_epoch(dhan_text(profile.data->toObject(), "tokenValidity"), QStringLiteral("dd/MM/yyyy HH:mm"));
    if (until > 0)
        session.additional_data = with_token_expiry({}, until);
    return session;
}

TokenExchangeResponse DhanBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                 const QString& /*auth_code*/) {
    const QString client_id = api_key.trimmed(), entry = api_secret.trimmed();
    if (client_id.isEmpty() || entry.isEmpty())
        return dhan_no_session(QStringLiteral("Enter your client id and an access token from web.dhan.co."));
    if (!entry.contains(QLatin1String(":::")))
        return session_of(client_id, entry);
    const TotpEntry totp = totp_entry(entry.section(QStringLiteral(":::"), 1));
    if (totp.code.isEmpty())
        return dhan_no_session(
            QStringLiteral("Enter your PIN, then ::: and the six digits your authenticator app shows "
                           "now, or the secret it was set up with."));
    const auto encoded = [](const QString& text) { return QString::fromLatin1(QUrl::toPercentEncoding(text)); };
    const auto resp = BrokerHttp::instance().send(
        "POST",
        QStringLiteral("https://auth.dhan.co/app/generateAccessToken?dhanClientId=%1&pin=%2&totp=%3")
            .arg(encoded(client_id), encoded(entry.section(QStringLiteral(":::"), 0, 0).trimmed()), totp.code),
        {}, {}, {{"Accept", "application/json"}});
    if (dhan_text(resp.json, "accessToken").isEmpty())
        return dhan_no_session(dhan_reason(resp));
    return dhan_new_session(client_id, resp.json);
}

TokenExchangeResponse DhanBroker::refresh_session(const BrokerCredentials& creds) {
    if (creds.api_secret.contains(QLatin1String(":::"))) {
        if (!totp_entry(creds.api_secret.section(QStringLiteral(":::"), 1)).from_secret)
            return {.success = false, .error = "Dhan's sessions last a day. Sign in with a new code."};
        return exchange_token(creds.api_key, creds.api_secret, {});
    }
    // A token made at web.dhan.co can be renewed as long as it is good.
    const auto renewed = ask(creds, "GET", "/v2/RenewToken");
    const QJsonObject answer = renewed.data.value_or(QJsonValue()).toObject();
    if (dhan_text(answer, "accessToken").isEmpty())
        return {.success = false, .error = renewed.success ? "Dhan gave no new access token." : renewed.error};
    return dhan_new_session(creds.api_key, answer);
}

SessionCheck DhanBroker::validate_session(const BrokerCredentials& creds) {
    const auto profile = ask(creds, "GET", "/v2/profile");
    if (!profile.success || !profile.data)
        return {profile.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) ? SessionCheck::Status::Expired
                                                                           : SessionCheck::Status::Inconclusive,
                0, profile.error};
    return {SessionCheck::Status::Valid,
            dhan_epoch(dhan_text(profile.data->toObject(), "tokenValidity"), QStringLiteral("dd/MM/yyyy HH:mm")),
            {}};
}

// ── Orders ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonObject> DhanBroker::order_row(const BrokerCredentials& creds, const QString& order_id) const {
    const auto answer = ask(creds, "GET", "/v2/orders/" + order_id);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    const QJsonObject row = dhan_object(*answer.data);
    if (dhan_text(row, "orderId") != order_id)
        return {false, std::nullopt, "Dhan has no order " + order_id + " today."};
    return {true, row};
}

OrderPlaceResponse DhanBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kDhanId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kDhanId, kDhanName)};
    if (const QString problem = dhan_trade_problem(*listing, order.product_type); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("DAY") : order.validity.toUpper();
    if (validity != QLatin1String("DAY") && validity != QLatin1String("IOC"))
        return {false, {}, "Dhan takes DAY and IOC orders, not " + validity + '.'};
    const DhanTerms terms = dhan_terms(*listing, order.side, order.order_type, order.price, order.stop_price);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    const QString reference = client_order_ref_for(order, 25);
    QJsonObject body = terms.fields;
    body["dhanClientId"] = creds.api_key;
    body["correlationId"] = reference;
    body["transactionType"] = order.side == OrderSide::Buy ? "BUY" : "SELL";
    body["exchangeSegment"] = dhan_segment(*listing);
    body["productType"] = dhan_product(order.product_type);
    body["validity"] = validity;
    body["securityId"] = QString::number(listing->instrument_token);
    body["quantity"] = qRound64(order.quantity); // of a commodity: lots, as in its list
    body["disclosedQuantity"] = 0;
    body["afterMarketOrder"] = order.amo;
    if (order.amo)
        body["amoTime"] = "OPEN"; // goes to the exchange when the market opens
    const auto answer = ask(creds, "POST", "/v2/orders", body);
    QJsonObject placed = dhan_object(answer.data.value_or(QJsonValue()));
    // No answer in time says nothing about the order: look whether it is there.
    if (dhan_text(placed, "orderId").isEmpty() && (answer.success || answer_lost(answer.error)))
        placed = dhan_object(ask(creds, "GET", "/v2/orders/external/" + reference).data.value_or(QJsonValue()));
    const QString order_id = dhan_text(placed, "orderId");
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "Dhan gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    if (order_state(dhan_text(placed, "orderStatus")) == QLatin1String("rejected")) {
        const QString why = dhan_text(order_row(creds, order_id).data.value_or(QJsonObject()), "omsErrorDescription");
        return {false, order_id, why.isEmpty() ? QStringLiteral("Dhan rejected the order.") : why};
    }
    return {true, order_id, {}, terms.note};
}

OrderPlaceResponse DhanBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kDhanId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kDhanId, kDhanName));
    const auto now = order_row(creds, change.now.order_id);
    if (!now.success)
        return refuse(now.error);
    const QString leg = dhan_text(*now.data, "legName");
    if (leg == QLatin1String("TARGET_LEG") || leg == QLatin1String("STOP_LOSS_LEG"))
        return refuse(QStringLiteral("Change the stop or the target of a super order in Dhan's own app."));
    const auto side = order_side_from_str(dhan_text(*now.data, "transactionType"));
    if (!side)
        return refuse(QStringLiteral("Dhan does not say whether this order buys or sells."));
    const DhanTerms terms = dhan_terms(*listing, *side, change.type, change.price, change.stop_price);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);
    QJsonObject body = terms.fields; // it replaces the whole order
    body["dhanClientId"] = creds.api_key;
    body["orderId"] = change.now.order_id;
    body["legName"] = "NA";
    body["quantity"] = qRound64(change.quantity); // what has filled included
    body["disclosedQuantity"] = qRound64(dhan_num(*now.data, "disclosedQuantity"));
    body["validity"] = dhan_text(*now.data, "validity");
    const auto answer = ask(creds, "PUT", "/v2/orders/" + change.now.order_id, body);
    if (!answer.success)
        return refuse(answer.error);
    const QJsonObject changed = dhan_object(*answer.data);
    if (order_state(dhan_text(changed, "orderStatus")) == QLatin1String("rejected"))
        return refuse(QStringLiteral("Dhan rejected the change."));
    const QString order_id = dhan_text(changed, "orderId");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id, {}, terms.note};
}

ApiResponse<QJsonObject> DhanBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto answer = ask(creds, "DELETE", "/v2/orders/" + order_id);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    return {true, dhan_object(*answer.data)};
}

ApiResponse<QVector<BrokerOrderInfo>> DhanBroker::get_orders(const BrokerCredentials& creds) {
    static const QHash<QString, OrderType> kTypes{{"LIMIT", OrderType::Limit},
                                                  {"MARKET", OrderType::Market},
                                                  {"STOP_LOSS", OrderType::StopLossLimit},
                                                  {"STOP_LOSS_MARKET", OrderType::StopLoss}};
    const auto book = rows(creds, "/v2/orders");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = dhan_app_name(o);
        const auto side = order_side_from_str(dhan_text(o, "transactionType"));
        const QString type = dhan_text(o, "orderType");
        const auto known_type = kTypes.constFind(type);
        BrokerOrderInfo info;
        info.order_id = dhan_text(o, "orderId");
        info.exchange_order_id = dhan_text(o, "exchangeOrderId");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = side ? QLatin1String(order_side_str(*side)) : dhan_text(o, "transactionType");
        info.order_type = known_type == kTypes.cend() ? type : QLatin1String(order_type_str(*known_type));
        info.product_type = dhan_product_name(dhan_text(o, "productType"));
        info.quantity = dhan_num(o, "quantity");
        info.price = dhan_num(o, "price");
        info.trigger_price = info.stop_price = dhan_num(o, "triggerPrice");
        info.filled_qty = dhan_num(o, "filledQty");
        info.avg_price = dhan_num(o, "averageTradedPrice");
        info.status = dhan_order_state(o);
        info.timestamp = dhan_iso_time(dhan_text(o, "createTime"));
        if (order_is_done(info.status) && info.status != QLatin1String("filled"))
            info.message = dhan_text(o, "omsErrorDescription");
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> DhanBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = rows(creds, "/v2/trades");
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(dhan_text(o, "transactionType"));
        if (!side)
            continue;
        const ListingName name = dhan_app_name(o);
        BrokerFill fill;
        fill.fill_id = dhan_text(o, "exchangeTradeId");
        fill.order_id = dhan_text(o, "orderId");
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = dhan_product_name(dhan_text(o, "productType"));
        fill.side = *side;
        fill.quantity = dhan_num(o, "tradedQuantity");
        fill.price = dhan_num(o, "tradedPrice");
        fill.timestamp = dhan_iso_time(dhan_text(o, "exchangeTime"));
        fills.append(fill);
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> DhanBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v2/positions");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        const double booked = dhan_num(o, "realizedProfit"), open = dhan_num(o, "unrealizedProfit");
        BrokerPosition p;
        p.quantity = dhan_num(o, "netQty");
        if (p.quantity == 0 && booked == 0)
            continue;
        const ListingName name = dhan_app_name(o);
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = dhan_product_name(dhan_text(o, "productType"));
        p.side = p.quantity > 0 ? "LONG" : p.quantity < 0 ? "SHORT" : "";
        p.avg_price = dhan_num(o, p.quantity < 0 ? "sellAvg" : "buyAvg");
        if (!(p.avg_price > 0))
            p.avg_price = dhan_num(o, "costPrice");
        p.pnl = booked + open;
        if (p.quantity != 0 && p.avg_price > 0 && !o.value("crossCurrency").toBool()) {
            // It gives no last price, but what the position has made at it. Commodities and currencies are
            // counted in lots; what a lot is worth is in "multiplier".
            const bool lots = p.exchange == QLatin1String("MCX") || p.exchange == QLatin1String("NCO") ||
                              p.exchange == QLatin1String("CDS") || p.exchange == QLatin1String("BCD");
            p.multiplier = lots ? std::max(1.0, dhan_num(o, "multiplier")) : 1.0;
            p.ltp = p.avg_price + open / (p.quantity * p.multiplier);
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        }
        // What a position carried over from yesterday made today, it does not say. Not known is not zero.
        if (o.contains("carryForwardBuyQty") && dhan_num(o, "carryForwardBuyQty") == 0 &&
            dhan_num(o, "carryForwardSellQty") == 0)
            p.day_pnl = p.pnl;
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> DhanBroker::get_holdings(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/v2/holdings");
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        // Pledged ones and those still on their way included ("T1 qty + Delivered qty"). Whether today's sales
        // are still in it, its documentation leaves open.
        h.quantity = dhan_num(o, "totalQty");
        if (h.quantity <= 0) // bought with margin trading alone, or sold
            h.quantity = dhan_num(o, "mtf_qty") + dhan_num(o, "mtf_t1_qty");
        if (h.quantity <= 0)
            continue;
        const QString exchange = dhan_text(o, "exchange"); // "ALL" for a share that is on both
        const ListingName name =
            app_name(dhan_text(o, "tradingSymbol"), exchange == QLatin1String("BSE") ? exchange : QStringLiteral("NSE"),
                     kDhanId, dhan_text(o, "securityId").toLongLong());
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = dhan_num(o, "avgCostPrice");
        h.ltp = dhan_num(o, "lastTradedPrice");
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

ApiResponse<BrokerFunds> DhanBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/v2/fundlimit");
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    if (!o.contains("availabelBalance")) // as Dhan spells it
        return {false, std::nullopt, "Dhan gave no funds."};
    BrokerFunds funds;
    funds.available_balance = dhan_num(o, "availabelBalance");
    funds.used_margin = dhan_num(o, "utilizedAmount");
    funds.collateral = dhan_num(o, "collateralAmount");
    funds.total_balance = funds.available_balance + funds.used_margin;
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QHash<QString, QJsonObject>> DhanBroker::live_prices(const BrokerCredentials& creds,
                                                                 const QVector<Instrument>& listings) const {
    QHash<QString, QJsonObject> found;
    QString error;
    // Its documentation no longer has currencies. They are asked for by themselves, so that a refusal
    // costs no other price.
    for (const bool currencies : {false, true}) {
        QVector<Instrument> wanted;
        std::copy_if(listings.begin(), listings.end(), std::back_inserter(wanted), [currencies](const Instrument& l) {
            return dhan_is_currency(l) == currencies && !dhan_segment(l).isEmpty();
        });
        for (qsizetype i = 0; i < wanted.size(); i += kDhanQuotesPerCall) {
            QMap<QString, QJsonArray> numbers;
            for (const Instrument& listing : wanted.mid(i, kDhanQuotesPerCall))
                numbers[dhan_segment(listing)].append(listing.instrument_token);
            QJsonObject body;
            for (auto it = numbers.cbegin(); it != numbers.cend(); ++it)
                body.insert(it.key(), it.value());
            wait_for_turn(kDhanId + "/quotes/" + creds.api_key, 1050); // one a second
            const auto answer = ask(creds, "POST", "/v2/marketfeed/quote", body);
            if (!answer.success) {
                error = answer.error;
                continue;
            }
            const QJsonObject segments = answer.data->toObject().value("data").toObject();
            for (auto segment = segments.begin(); segment != segments.end(); ++segment) {
                const QJsonObject prices = segment.value().toObject();
                for (auto price = prices.begin(); price != prices.end(); ++price)
                    found.insert(segment.key() + ':' + price.key(), price.value().toObject());
            }
        }
    }
    if (found.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, found};
}

ApiResponse<QVector<BrokerQuote>> DhanBroker::get_quotes(const BrokerCredentials& creds,
                                                         const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kDhanId);
    QVector<Instrument> listings;
    for (const QuoteTarget& target : targets)
        listings.append(target.listing);
    const auto prices = live_prices(creds, listings);
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const auto& price_of = *prices.data;
    QVector<BrokerQuote> quotes;
    for (const QuoteTarget& target : targets) {
        const BrokerQuote quote = dhan_quote(price_of.value(dhan_key(target.listing)));
        if (quote.ltp > 0)
            quotes.append(target.named(quote));
    }
    return {true, quotes};
}

ApiResponse<MarketDepth> DhanBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                      const QString& exchange) {
    const auto listing = broker_listing(symbol, exchange, kDhanId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, exchange, kDhanId, kDhanName)};
    const auto prices = live_prices(creds, {*listing});
    if (!prices.success || !prices.data)
        return {false, std::nullopt, prices.error};
    const QJsonObject price = prices.data->value(dhan_key(*listing));
    if (price.isEmpty())
        return {false, std::nullopt, "Dhan has no prices of " + listing->symbol + " now."};
    MarketDepth depth;
    depth.symbol = listing->symbol;
    depth.exchange = listing->exchange;
    depth.bids = dhan_levels(price, "buy");
    depth.asks = dhan_levels(price, "sell");
    depth.ltp = dhan_num(price, "last_price");
    depth.volume = dhan_num(price, "volume");
    depth.oi = dhan_num(price, "oi");
    return {true, depth};
}

ApiResponse<QVector<OptionChainEntry>> DhanBroker::get_option_chain(const BrokerCredentials& creds,
                                                                    const QString& underlying, const QString& exchange,
                                                                    const QString& expiry, int strike_count) {
    const QString home = exchange == QLatin1String("BFO")                         ? QStringLiteral("BSE")
                         : exchange.isEmpty() || exchange == QLatin1String("NFO") ? QStringLiteral("NSE")
                                                                                  : exchange;
    if (!home.startsWith(QLatin1String("NSE")) && !home.startsWith(QLatin1String("BSE")))
        return {false, std::nullopt,
                "Dhan has option chains of indices and shares, none of commodities or currencies."};
    const auto listing = broker_listing(underlying, home, kDhanId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(underlying, {}, kDhanId, kDhanName)};
    if (dhan_is_contract(*listing))
        return {false, std::nullopt, listing->symbol + " is a contract. Name what it is on."};
    QJsonObject question{{"UnderlyingScrip", listing->instrument_token}, {"UnderlyingSeg", dhan_segment(*listing)}};
    QDate day = norm::expiry_date(expiry);
    if (!day.isValid()) {
        const auto days = ask(creds, "POST", "/v2/optionchain/expirylist", question);
        if (!days.success || !days.data)
            return {false, std::nullopt, days.error};
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        for (const QJsonValue& value : days.data->toObject().value("data").toArray()) {
            const QDate next = QDate::fromString(value.toString(), Qt::ISODate);
            if (next >= today && (!day.isValid() || next < day))
                day = next;
        }
        if (!day.isValid())
            return {false, std::nullopt, "Dhan has no options on " + listing->symbol + '.'};
    }
    question["Expiry"] = day.toString(Qt::ISODate);
    // The same chain once in three seconds
    wait_for_turn(kDhanId + "/chain/" + creds.api_key + dhan_key(*listing) + day.toString(Qt::ISODate), 3050);
    const auto answer = ask(creds, "POST", "/v2/optionchain", question);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};

    const QString market =
        listing->exchange.startsWith(QLatin1String("BSE")) ? QStringLiteral("BFO") : QStringLiteral("NFO");
    const auto put = [&market](const QJsonObject& leg, QString& symbol, BrokerQuote& quote) {
        if (leg.isEmpty())
            return;
        const auto contract =
            InstrumentService::instance().find_by_token(dhan_text(leg, "security_id").toLongLong(), market, kDhanId);
        symbol = contract ? contract->symbol : QString();
        quote.ltp = dhan_num(leg, "last_price");
        quote.close = dhan_num(leg, "previous_close_price");
        quote.volume = dhan_num(leg, "volume");
        quote.oi = qRound64(dhan_num(leg, "oi"));
        if (const double before = dhan_num(leg, "previous_oi"); before > 0)
            quote.oi_change_pct = (static_cast<double>(quote.oi) - before) / before * 100.0;
        quote.bid = dhan_num(leg, "top_bid_price");
        quote.bid_size = dhan_num(leg, "top_bid_quantity");
        quote.ask = dhan_num(leg, "top_ask_price");
        quote.ask_size = dhan_num(leg, "top_ask_quantity");
        if (contract)
            quote = QuoteTarget{symbol, *contract}.named(quote);
    };
    const QJsonObject chain = answer.data->toObject().value("data").toObject();
    const QJsonObject strikes = chain.value("oc").toObject();
    QMap<double, OptionChainEntry> entries;
    for (auto it = strikes.begin(); it != strikes.end(); ++it) { // "25800.000000": {"ce": …, "pe": …}
        const double strike = it.key().toDouble();
        if (!(strike > 0))
            continue;
        OptionChainEntry& entry = entries[strike];
        entry.strike_price = strike;
        put(it.value().toObject().value("ce").toObject(), entry.ce_symbol, entry.ce_quote);
        put(it.value().toObject().value("pe").toObject(), entry.pe_symbol, entry.pe_quote);
    }
    if (entries.isEmpty())
        return {false, std::nullopt,
                "Dhan has no options on " + listing->symbol + " that expire on " + day.toString(Qt::ISODate) + '.'};
    return {true, slice_around_atm(entries.values(), strike_count, dhan_num(chain, "last_price"))};
}

ApiResponse<QVector<BrokerCandle>> DhanBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                           const QString& resolution, const QString& from_date,
                                                           const QString& to_date) {
    // 90 days of minutes at a time; daily bars go back to the first one
    static const QHash<QString, int> kDaysPerRequest{{"1", 89},  {"5", 89},  {"15", 89},
                                                     {"25", 89}, {"60", 89}, {"D", 3650}};
    const auto listing = broker_listing(symbol, {}, kDhanId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kDhanId, kDhanName)};
    const bool index = listing->instrument_type == InstrumentType::INDEX;
    const QString kind = dhan_instrument(*listing);
    QString nothing; // its error for a stretch that has no bars

    // From the day `from` to the day before `until`
    const auto candles = [&](const QString& size, const QDate& from, const QDate& until,
                             QVector<BrokerCandle>& bars) -> QString {
        const bool daily = size == QLatin1String("D");
        QJsonObject body{{"securityId", QString::number(listing->instrument_token)},
                         {"exchangeSegment", dhan_segment(*listing)},
                         {"instrument", kind},
                         {"expiryCode", 0},
                         {"oi", dhan_is_contract(*listing)},
                         {"fromDate", from.toString(Qt::ISODate)},
                         {"toDate", until.toString(Qt::ISODate)}};
        if (!daily)
            body["interval"] = size;
        wait_for_turn(kDhanId + "/charts/" + creds.api_key, 210); // five a second
        const auto answer = ask(creds, "POST", daily ? "/v2/charts/historical" : "/v2/charts/intraday", body);
        if (!answer.success) {
            if (!answer.error.endsWith(QLatin1String("(DH-907)")))
                return answer.error;
            nothing = answer.error;
            return {};
        }
        const QJsonObject o = answer.data->toObject(); // one list for each of the columns
        const QJsonArray times = o.value("timestamp").toArray(), opens = o.value("open").toArray(),
                         highs = o.value("high").toArray(), lows = o.value("low").toArray(),
                         closes = o.value("close").toArray(), volumes = o.value("volume").toArray(),
                         interests = o.value("open_interest").toArray();
        for (qsizetype i = 0; i < times.size(); ++i) {
            BrokerCandle bar;
            bar.timestamp = times.at(i).toInteger() * 1000;
            bar.open = opens.at(i).toDouble();
            bar.close = closes.at(i).toDouble();
            // Some of its bars closed outside the range they give.
            bar.high = std::max({highs.at(i).toDouble(), bar.open, bar.close});
            bar.low = std::min({lows.at(i).toDouble(), bar.open, bar.close});
            bar.volume = volumes.at(i).toDouble();
            bar.oi = interests.at(i).toDouble();
            if (bar.low > 0)
                bars.append(bar);
        }
        // After the close it adds an empty bar to an index, at the time of the question.
        if (index && !daily && !bars.isEmpty()) {
            const BrokerCandle& last = bars.last();
            const QTime time = QDateTime::fromMSecsSinceEpoch(last.timestamp, ist_zone()).time();
            if (last.high == last.low && time >= QTime(15, 30))
                bars.removeLast();
        }
        return {};
    };
    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        QString error = candles(size, from.date(), to.date().addDays(1), bars);
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        if (!error.isEmpty() || size != QLatin1String("D") || to.date() != today)
            return error;
        // The daily bars end with yesterday's: today's is made of its hours.
        const auto is_today = [&today](const BrokerCandle& bar) {
            return QDateTime::fromMSecsSinceEpoch(bar.timestamp, ist_zone()).date() == today;
        };
        if (std::any_of(bars.cbegin(), bars.cend(), is_today))
            return {};
        QVector<BrokerCandle> hours;
        error = candles(QStringLiteral("60"), today, today.addDays(1), hours);
        sort_bars(hours);
        bars += longer_bars(hours, size);
        return error;
    };
    const auto bars =
        fetch_bars({kDhanName, resolution, from_date, to_date, listing->exchange}, kDaysPerRequest, fetch);
    if (bars.success && bars.data && bars.data->isEmpty() && !nothing.isEmpty())
        return {false, std::nullopt, nothing};
    return bars;
}

// ── Margin calculator ───────────────────────────────────────────────────────

// An order as the calculators want it; `problem` instead when there is no such order.
static QJsonObject dhan_margin_question(const UnifiedOrder& order, QString& problem) {
    const auto listing = broker_listing(order.symbol, order.exchange, kDhanId);
    problem = listing ? dhan_trade_problem(*listing, order.product_type)
                      : no_listing_reason(order.symbol, order.exchange, kDhanId, kDhanName);
    if (!listing || !problem.isEmpty())
        return {};
    return {{"exchangeSegment", dhan_segment(*listing)},
            {"transactionType", order.side == OrderSide::Buy ? "BUY" : "SELL"},
            {"quantity", qRound64(order.quantity)},
            {"productType", dhan_product(order.product_type)},
            {"securityId", QString::number(listing->instrument_token)},
            {"price", order.price > 0 ? order.price : order.stop_price},
            {"triggerPrice", order.stop_price}};
}

ApiResponse<OrderMargin> DhanBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    QString problem;
    QJsonObject question = dhan_margin_question(order, problem);
    if (!problem.isEmpty())
        return {false, std::nullopt, problem};
    question["dhanClientId"] = creds.api_key;
    const auto answer = ask(creds, "POST", "/v2/margincalculator", question);
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    margin.total = dhan_num(o, "totalMargin");
    margin.var_margin = dhan_num(o, "variableMargin");
    margin.additional = dhan_num(o, "spanMargin") + dhan_num(o, "exposureMargin");
    margin.leverage = dhan_num(o, "leverage");
    if (!(margin.total > 0))
        return {false, std::nullopt, "Dhan gave no margin."};
    return {true, margin};
}

ApiResponse<BasketMargin> DhanBroker::get_basket_margins(const BrokerCredentials& creds,
                                                         const QVector<UnifiedOrder>& orders) {
    QJsonArray legs;
    for (const UnifiedOrder& order : orders) {
        QString problem;
        legs.append(dhan_margin_question(order, problem));
        if (!problem.isEmpty())
            return {false, std::nullopt, problem};
    }
    const auto answer = ask(creds, "POST", "/v2/margincalculator/multi",
                            {{"dhanClientId", creds.api_key},
                             {"includePosition", "false"},
                             {"includeOrder", "false"},
                             {"scripList", legs}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    // Two pages of its documentation spell the fields in two ways.
    const QJsonObject o = answer.data->toObject();
    BasketMargin basket;
    basket.final_margin = dhan_num(o, o.contains("totalMargin") ? "totalMargin" : "total_margin");
    basket.initial_margin = basket.final_margin + dhan_num(o, "hedge_benefit");
    if (!(basket.final_margin > 0))
        return {false, std::nullopt, "Dhan gave no margin."};
    return {true, basket};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

// Its list has a row for each leg. The stop comes first here.
static GttOrder dhan_trigger_order(const QVector<QJsonObject>& legs) {
    const QJsonObject& row = legs.first();
    const ListingName name = dhan_app_name(row);
    GttOrder order;
    order.gtt_id = dhan_text(row, "orderId");
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.type = legs.size() > 1 || dhan_text(row, "orderType") == QLatin1String("OCO") ? GttOrderType::OCO
                                                                                        : GttOrderType::Single;
    order.created_at = dhan_iso_time(dhan_text(row, "createTime"));
    order.updated_at = dhan_iso_time(dhan_text(row, "updateTime"));
    QStringList states;
    for (const QJsonObject& leg : legs) {
        GttTrigger trigger;
        trigger.trigger_price = dhan_num(leg, "triggerPrice");
        trigger.limit_price = dhan_num(leg, "price");
        trigger.order_type = trigger.limit_price > 0 ? OrderType::Limit : OrderType::Market;
        trigger.quantity = dhan_num(leg, "quantity");
        trigger.side = order_side_from_str(dhan_text(leg, "transactionType")).value_or(OrderSide::Buy);
        trigger.product = product_from_broker_str(dhan_product_name(dhan_text(leg, "productType")));
        if (dhan_text(leg, "legName") == QLatin1String("STOP_LOSS_LEG"))
            order.triggers.prepend(trigger);
        else
            order.triggers.append(trigger);
        states << dhan_text(leg, "orderStatus");
    }
    const auto any = [&states](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(),
                           [&states](const char* word) { return states.contains(QLatin1String(word)); });
    };
    order.status = any({"TRADED", "TRIGGERED"})             ? QStringLiteral("triggered")
                   : any({"CONFIRM", "PENDING", "TRANSIT"}) ? QStringLiteral("active")
                   : any({"EXPIRED"})                       ? QStringLiteral("expired")
                   : any({"REJECTED"})                      ? QStringLiteral("rejected")
                   : any({"CANCELLED"})                     ? QStringLiteral("cancelled")
                                                            : QStringLiteral("active");
    return order;
}

// The legs in Dhan's order: whoever sells has the target above the stop.
static QVector<GttTrigger> dhan_trigger_legs(const GttOrder& order) {
    QVector<GttTrigger> legs = order.triggers;
    std::stable_sort(legs.begin(), legs.end(),
                     [](const GttTrigger& a, const GttTrigger& b) { return a.trigger_price > b.trigger_price; });
    return legs;
}

static QString dhan_trigger_problem(const GttOrder& order, const Instrument& listing) {
    const bool pair = order.type == GttOrderType::OCO;
    if (order.triggers.size() != (pair ? 2 : 1))
        return QStringLiteral("A trigger order has one leg, a pair has two.");
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    if (first.product == ProductType::Intraday)
        return QStringLiteral("Dhan's trigger orders are for CNC, MTF and NRML. Use a stop-loss order for MIS.");
    if (const QString problem = dhan_trade_problem(listing, first.product); !problem.isEmpty())
        return problem;
    // Its documentation says two things about which price of a pair is the stop. For a sale its own examples
    // settle it. The wrong way round, one leg would trade at once.
    if (pair && (first.side != OrderSide::Sell || last.side != OrderSide::Sell))
        return QStringLiteral("Dhan's pairs of a stop and a target are for selling only here.");
    if ((first.limit_price > 0) != (last.limit_price > 0))
        return QStringLiteral("Both legs of a pair have a limit price, or neither has.");
    return {};
}

static QJsonObject dhan_leg_terms(const GttTrigger& leg, const Instrument& listing) {
    const auto on_tick = [&listing](double value) { return tick_price_text(value, listing.tick_size).toDouble(); };
    return {{"orderType", leg.limit_price > 0 ? "LIMIT" : "MARKET"},
            {"validity", "DAY"},
            {"quantity", qRound64(leg.quantity)},
            {"disclosedQuantity", 0},
            {"price", on_tick(leg.limit_price)},
            {"triggerPrice", on_tick(leg.trigger_price)}};
}

GttPlaceResponse DhanBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kDhanId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kDhanId, kDhanName)};
    if (const QString problem = dhan_trigger_problem(order, *listing); !problem.isEmpty())
        return {false, {}, problem};
    const QVector<GttTrigger> legs = dhan_trigger_legs(order);
    QJsonObject body = dhan_leg_terms(legs.first(), *listing);
    body["dhanClientId"] = creds.api_key;
    body["orderFlag"] = legs.size() > 1 ? "OCO" : "SINGLE";
    body["transactionType"] = legs.first().side == OrderSide::Buy ? "BUY" : "SELL";
    body["exchangeSegment"] = dhan_segment(*listing);
    body["productType"] = dhan_product(legs.first().product);
    body["securityId"] = QString::number(listing->instrument_token);
    if (legs.size() > 1) {
        const QJsonObject stop = dhan_leg_terms(legs.last(), *listing);
        for (const char* key : {"price", "triggerPrice", "quantity"})
            body.insert(QString::fromLatin1(key) + QLatin1Char('1'), stop.value(QLatin1String(key)));
    }
    const auto answer = ask(creds, "POST", kDhanTriggers, body);
    if (!answer.success)
        return {false, {}, answer.error};
    const QJsonObject placed = dhan_object(*answer.data);
    const QString id = dhan_text(placed, "orderId");
    if (id.isEmpty())
        return {false, {}, "Dhan gave no number for the trigger order: outcome unknown. Look in its app."};
    if (dhan_text(placed, "orderStatus") == QLatin1String("REJECTED"))
        return {false, {}, "Dhan rejected the trigger order."};
    return {true, id, {}};
}

ApiResponse<QVector<GttOrder>> DhanBroker::gtt_list(const BrokerCredentials& creds) {
    const auto list = rows(creds, kDhanTriggers);
    if (!list.success)
        return {false, std::nullopt, list.error};
    QStringList ids;
    QHash<QString, QVector<QJsonObject>> legs;
    for (const QJsonValue& row : *list.data) {
        const QString id = dhan_text(row.toObject(), "orderId");
        if (!legs.contains(id))
            ids << id;
        legs[id].append(row.toObject());
    }
    QVector<GttOrder> orders;
    for (const QString& id : std::as_const(ids))
        orders.append(dhan_trigger_order(legs.value(id)));
    return {true, orders};
}

ApiResponse<GttOrder> DhanBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = gtt_list(creds);
    if (!list.success)
        return {false, std::nullopt, list.error};
    for (const GttOrder& order : *list.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, "Dhan has no trigger order " + gtt_id + '.'};
}

ApiResponse<GttOrder> DhanBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                             const GttOrder& updated) {
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return now;
    const auto listing = broker_listing(updated.symbol, updated.exchange, kDhanId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kDhanId, kDhanName)};
    if (const QString problem = dhan_trigger_problem(updated, *listing); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const QVector<GttTrigger> before = dhan_trigger_legs(*now.data), legs = dhan_trigger_legs(updated);
    if (now.data->symbol != listing->symbol || now.data->exchange != listing->exchange ||
        before.size() != legs.size() || before.first().side != legs.first().side ||
        before.first().product != legs.first().product)
        return {false, std::nullopt, "Dhan changes the prices and the quantity of a trigger order, nothing else."};
    // Each leg is a call of its own.
    QString changed;
    for (qsizetype i = 0; i < legs.size(); ++i) {
        const QJsonObject terms = dhan_leg_terms(legs.at(i), *listing);
        if (terms == dhan_leg_terms(before.at(i), *listing))
            continue;
        QJsonObject body = terms;
        body["dhanClientId"] = creds.api_key;
        body["orderId"] = gtt_id;
        body["orderFlag"] = legs.size() > 1 ? "OCO" : "SINGLE";
        body["legName"] = i == 0 ? "TARGET_LEG" : "STOP_LOSS_LEG"; // the first one also of a single order
        const auto answer = ask(creds, "PUT", kDhanTriggers + '/' + gtt_id, body);
        if (!answer.success)
            return {false, std::nullopt, changed + answer.error};
        changed = QStringLiteral("The target is changed, the stop is not: ");
    }
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> DhanBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "DELETE", kDhanTriggers + '/' + gtt_id);
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    return {true, dhan_object(*answer.data)};
}

} // namespace fincept::trading

// IciciDirectBroker — ICICI Direct's Breeze API, https://api.icicidirect.com/breezeapi/documents
//
// BrokerCredentials: access_token = base64("user_id:session_key"), additional_data = JSON
// {token_expires_at, derivatives}.

#include "trading/brokers/icicidirect/IciciDirectBroker.h"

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
#include <QMap>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

namespace fincept::trading {
namespace {

constexpr const char* kIciciTag = "IciciDirect";
const QString kIciciId = QStringLiteral("icicidirect");
const QString kIciciName = QStringLiteral("ICICI Direct");
constexpr qint64 kIciciQuietSecs = 600;
constexpr qint64 kIciciInUse = -1;

// Its numbers come as text in one answer and as numbers in the next.
double icici_num(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

QString icici_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString().trimmed();
}

// {"Success": …, "Status": 200, "Error": null}; the HTTP status is often 200 all the same.
int icici_status(const BrokerHttpResponse& resp) {
    return resp.json.value("Status").toInt(resp.status_code);
}

bool icici_ok(const BrokerHttpResponse& resp) {
    return resp.success && resp.json.value("Error").toString().isEmpty() && icici_status(resp) == 200;
}

QString icici_reason(const BrokerHttpResponse& resp) {
    const QString text = resp.json.value("Error").toString().trimmed();
    return !text.isEmpty()        ? text
           : resp.error.isEmpty() ? kIciciName + " gave no readable answer: outcome unknown."
                                  : resp.error;
}

// Is the session over, or the key no longer one? ("Invalid User Details" is neither: it comes and
// goes in the middle of a session.)
bool icici_session_over(const BrokerHttpResponse& resp) {
    static const QRegularExpression kOver(
        QStringLiteral("(invalid|expired).*\\b(session|token)|\\b(session|token)\\b.*(invalid|expired)|"
                       "authentication fail|unauthori[sz]ed|public key does not exist"),
        QRegularExpression::CaseInsensitiveOption);
    return resp.status_code == 401 || icici_status(resp) == 401 || kOver.match(icici_reason(resp)).hasMatch();
}

bool icici_is_contract(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT || listing.instrument_type == InstrumentType::CE ||
           listing.instrument_type == InstrumentType::PE;
}

QString icici_product(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::FUT ? QStringLiteral("futures")
           : icici_is_contract(listing)                   ? QStringLiteral("options")
                                                          : QStringLiteral("cash");
}

QString icici_right(const Instrument& listing) {
    return listing.instrument_type == InstrumentType::CE   ? QStringLiteral("call")
           : listing.instrument_type == InstrumentType::PE ? QStringLiteral("put")
                                                           : QStringLiteral("others");
}

// "2025-02-27T06:00:00.000Z": it looks at the date only.
QString icici_day(const QDate& date) {
    return date.toString(Qt::ISODate) + QStringLiteral("T06:00:00.000Z");
}

QDate icici_today() {
    return QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
}

// How it names an instrument: the share or index by a code of its own, a contract by that of its
// underlying and the terms beside it.
QJsonObject icici_instrument(const Instrument& listing, const char* product_key) {
    QJsonObject out{{"stock_code", listing.brsymbol},
                    {"exchange_code", listing.brexchange.toUpper()},
                    {QLatin1String(product_key), icici_product(listing)}};
    if (icici_is_contract(listing)) {
        out["expiry_date"] = icici_day(norm::expiry_date(listing.expiry));
        out["right"] = icici_right(listing);
        out["strike_price"] =
            listing.instrument_type == InstrumentType::FUT ? QStringLiteral("0") : norm::format_strike(listing.strike);
    }
    return out;
}

// Our name for the instrument of an order or a position. Only by its code: some of those are the
// ticker of another company ("MAHLOG").
ListingName icici_app_name(const QJsonObject& row) {
    auto& names = InstrumentService::instance();
    names.load_from_db_worker(kIciciId);
    const QString code = icici_text(row, "stock_code").toUpper();
    const QString exchange = app_exchange(icici_text(row, "exchange_code"));
    const QString expiry = norm::expiry_to_nodash(icici_text(row, "expiry_date"));
    if (expiry.isEmpty() || exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE"))
        return {names.from_brsymbol(code, exchange, kIciciId).value_or(code), exchange};
    const QString cash = exchange == QLatin1String("BFO") ? QStringLiteral("BSE") : QStringLiteral("NSE");
    const QString right = icici_text(row, "right").toLower();
    const InstrumentType type = right == QLatin1String("call")  ? InstrumentType::CE
                                : right == QLatin1String("put") ? InstrumentType::PE
                                                                : InstrumentType::FUT;
    return {norm::synthesize_symbol(names.from_brsymbol(code, cash, kIciciId).value_or(code), type, expiry,
                                    icici_num(row, "strike_price"), {}),
            exchange};
}

// "05-Feb-2025 09:36:56", "05-FEB-2025 11:19:32", "05-Feb-2025 09:26"
QDateTime icici_time(const QString& text) {
    QDateTime time = QLocale::c().toDateTime(text, QStringLiteral("dd-MMM-yyyy HH:mm:ss"));
    if (!time.isValid())
        time = QLocale::c().toDateTime(text, QStringLiteral("dd-MMM-yyyy HH:mm"));
    time.setTimeZone(ist_zone());
    return time;
}

QString icici_iso_time(const QString& text) {
    const QDateTime time = icici_time(text);
    return time.isValid() ? time.toString(Qt::ISODate) : QString();
}

bool icici_is_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

// Why its API trades no such thing; empty when it does.
QString icici_trade_problem(const Instrument& listing, ProductType product, OrderSide side) {
    if (listing.instrument_type == InstrumentType::INDEX)
        return listing.symbol + QStringLiteral(" is an index. Trade its futures or options.");
    if (product == ProductType::Intraday)
        return QStringLiteral("ICICI Direct takes no intraday orders from an API: choose Delivery (CNC) for shares and "
                              "Margin (NRML) for derivatives.");
    if (icici_is_contract(listing))
        return product == ProductType::Margin
                   ? QString()
                   : QStringLiteral("ICICI Direct trades derivatives as Margin (NRML) only.");
    if (product == ProductType::MTF && side == OrderSide::Sell)
        return QStringLiteral("ICICI Direct sells MTF shares only in its own app and on its site.");
    if (product != ProductType::Delivery && product != ProductType::MTF)
        return QStringLiteral("ICICI Direct trades shares through an API as Delivery (CNC) or MTF only.");
    return {};
}

// How much of an order has filled. Its own count of that is missing, and what is neither open nor
// cancelled includes what was refused.
double icici_filled(const QJsonObject& order) {
    const QString state = icici_text(order, "status").toLower();
    const double quantity = icici_num(order, "quantity");
    if (state == QLatin1String("executed"))
        return quantity;
    if (!state.startsWith(QLatin1String("partially")))
        return 0;
    const double left = icici_num(order, "pending_quantity") + icici_num(order, "cancelled_quantity");
    return left > 0 ? quantity - left : 0;
}

QString icici_order_state(const QJsonObject& order) {
    static const QHash<QString, QString> kOwnWords{
        {"requested", "pending"},
        {"queued", "pending"},
        {"partially executed", "partial"},
        {"partially executed and expired", "expired"},
        {"partially executed and cancelled", "cancelled"},
    };
    const QString word = icici_text(order, "status").toLower();
    return kOwnWords.value(word, order_state(word));
}

} // namespace

QString IciciDirectBroker::icici_login_url(const QString& api_key) {
    return QStringLiteral("https://api.icicidirect.com/apiuser/login?api_key=") +
           QString::fromLatin1(QUrl::toPercentEncoding(api_key));
}

ProductType IciciDirectBroker::product_from_wire(const QString& wire_product) const {
    static const QHash<QString, ProductType> kOwnWords{{"futures", ProductType::Margin},
                                                       {"options", ProductType::Margin},
                                                       {"margin", ProductType::Intraday},
                                                       {"btst", ProductType::Delivery}};
    return kOwnWords.value(wire_product.trimmed().toLower(), product_from_broker_str(wire_product));
}

QMap<QString, QString> IciciDirectBroker::auth_headers(const BrokerCredentials& creds) const {
    return {{"X-AppKey", creds.api_key}, {"X-SessionToken", creds.access_token}};
}

ApiResponse<QJsonValue> IciciDirectBroker::ask(const BrokerCredentials& creds, const char* method, const char* path,
                                               const QJsonObject& body) const {
    const auto send = [&](const char* verb, const char* where, const QJsonObject& payload) {
        const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
        const QString now = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.000Z"));
        const QByteArray sum =
            QCryptographicHash::hash(now.toLatin1() + bytes + creds.api_secret.toUtf8(), QCryptographicHash::Sha256);
        QMap<QString, QString> headers = auth_headers(creds);
        headers.insert("X-Timestamp", now);
        headers.insert("X-Checksum", "token " + QString::fromLatin1(sum.toHex()));
        // Its reads are GET requests with a body.
        return BrokerHttp::instance().send(QLatin1String(verb), QLatin1String(base_url()) + where, bytes,
                                           "application/json", headers);
    };
    const BrokerHttpResponse resp = send(method, path, body);
    if (icici_ok(resp))
        return {true, resp.json.value("Success")};
    // 500 is its own status for any refusal, so that only the words tell a server that broke down.
    static const QRegularExpression kBrokeDown(QStringLiteral("internal server|time[d ]*out|gateway|unavailable"),
                                               QRegularExpression::CaseInsensitiveOption);
    QString reason = icici_reason(resp);
    if (!resp.json.contains("Status")) // not its own answer but a gateway's
        reason = http_failure(resp, reason);
    else if (kBrokeDown.match(reason).hasMatch())
        reason += QStringLiteral(": outcome unknown");
    // "Forbidden" is also the answer to an order from an address that is not registered. Then the
    // funds may still be seen.
    const bool over =
        icici_session_over(resp) || (resp.status_code == 403 && send("GET", "/funds", {}).status_code == 403);
    return {false, std::nullopt, over ? "[TOKEN_EXPIRED] " + reason : reason};
}

ApiResponse<QJsonArray> IciciDirectBroker::rows(const BrokerCredentials& creds, const char* path,
                                                const QJsonObject& body) const {
    const auto answer = ask(creds, "GET", path, body);
    if (!answer.success && !answer.error.contains(QLatin1String("no data found"), Qt::CaseInsensitive))
        return {false, std::nullopt, answer.error};
    return {true, answer.data.value_or(QJsonValue()).toArray()};
}

// ── Session ─────────────────────────────────────────────────────────────────

TokenExchangeResponse IciciDirectBroker::exchange_token(const QString& api_key, const QString& /*api_secret*/,
                                                        const QString& auth_code) {
    QString session = auth_code.trimmed();
    if (session.contains(QLatin1String("apisession="), Qt::CaseInsensitive)) {
        static const QRegularExpression kSession(QStringLiteral("apisession=([^&#\\s]+)"),
                                                 QRegularExpression::CaseInsensitiveOption);
        session = kSession.match(session).captured(1);
    }
    const QByteArray body = QJsonDocument(QJsonObject{{"SessionToken", session}, {"AppKey", api_key.trimmed()}})
                                .toJson(QJsonDocument::Compact);
    const auto resp = BrokerHttp::instance().send("GET", QLatin1String(base_url()) + QStringLiteral("/customerdetails"),
                                                  body, "application/json");
    const QJsonObject customer = resp.json.value("Success").toObject();
    const QString token = customer.value("session_token").toString();
    if (token.isEmpty()) {
        QString reason = icici_reason(resp);
        if (reason.startsWith(QLatin1String("Resource not available"), Qt::CaseInsensitive) ||
            reason.startsWith(QLatin1String("Invalid session"), Qt::CaseInsensitive))
            reason = QStringLiteral("The API session is not valid any more. Sign in again at ") +
                     icici_login_url(api_key.trimmed()) + QStringLiteral(" and paste the address it ends at.");
        else if (reason.startsWith(QLatin1String("Public Key"), Qt::CaseInsensitive))
            reason = QStringLiteral("ICICI Direct does not know this app key.");
        LOG_ERROR(kIciciTag, logf("Broker sign-in failed",
                                  {{"broker", kIciciId}, {"error", resp.json.value("Error").toString()}}));
        return {.success = false, .error = reason};
    }
    const QString user = QString::fromUtf8(QByteArray::fromBase64(token.toLatin1())).section(':', 0, 0);
    const QJsonObject extra{
        {"token_expires_at", next_ist_flush_epoch(0, 0)},
        {"derivatives", icici_text(customer.value("segments_allowed").toObject(), "Derivatives") != QLatin1String("N")},
    };
    LOG_INFO(kIciciTag, logf("Broker sign-in succeeded", {{"broker", kIciciId}, {"account", log_mask(user)}}));
    return {.success = true,
            .access_token = token,
            .user_id = user,
            .additional_data = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact))};
}

// ── Orders ──────────────────────────────────────────────────────────────────

IciciDirectBroker::Terms IciciDirectBroker::terms_of(const BrokerCredentials& creds, const Instrument& listing,
                                                     OrderSide side, OrderType type, double price,
                                                     double stop_price) const {
    const bool stop = icici_is_stop(type);
    Terms terms;
    if (type == OrderType::Market || type == OrderType::StopLoss) {
        MarketProtection order{.side = side,
                               .reference = stop_price,
                               .option = icici_product(listing) == QLatin1String("options"),
                               .tick = listing.tick_size};
        if (!stop) {
            const auto quote = quote_of(creds, listing);
            if (!quote.success)
                return {.problem = "ICICI Direct takes no market orders from an API, and there is no last price to set "
                                   "a limit by: " +
                                   quote.error};
            order.reference = icici_num(*quote.data, "ltp");
            order.lower_band = icici_num(*quote.data, "lower_circuit");
            order.upper_band = icici_num(*quote.data, "upper_circuit");
        }
        const auto limit = protected_limit(order);
        if (!limit)
            return {.problem = "ICICI Direct takes no market orders from an API, and there is no last price of " +
                               listing.symbol + " to set a limit by. Enter a limit price."};
        price = *limit;
        terms.note = protection_note(kIciciName, tick_price_text(price, listing.tick_size), stop);
    }
    terms.fields = {{"order_type", stop ? "stoploss" : "limit"},
                    {"price", tick_price_text(price, listing.tick_size)},
                    {"stoploss", stop ? tick_price_text(stop_price, listing.tick_size) : QString()}};
    return terms;
}

OrderPlaceResponse IciciDirectBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto listing = broker_listing(order.symbol, order.exchange, kIciciId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kIciciId, kIciciName)};
    if (listing->exchange == QLatin1String("MCX"))
        return {false, {}, "ICICI Direct trades no commodities through its API."};
    if (const QString problem = icici_trade_problem(*listing, order.product_type, order.side); !problem.isEmpty())
        return {false, {}, problem};
    const QString validity = order.validity.isEmpty() ? QStringLiteral("day") : order.validity.toLower();
    if (validity != QLatin1String("day") && validity != QLatin1String("ioc"))
        return {false, {}, "ICICI Direct takes DAY and IOC orders, not " + validity.toUpper() + '.'};
    // It has no field for that; what is sent after hours waits for the market anyway.
    if (order.amo && broker_prices_move(listing->exchange, QDateTime::currentDateTimeUtc()))
        return {
            false, {}, "The market is open: ICICI Direct would send an after-market order to the exchange at once."};
    const Terms terms = terms_of(creds, *listing, order.side, order.order_type, order.price, order.stop_price);
    if (!terms.problem.isEmpty())
        return {false, {}, terms.problem};

    const QString remark = client_order_ref_for(order, 20);
    QJsonObject body = icici_instrument(*listing, "product");
    if (order.product_type == ProductType::MTF)
        body["product"] = "mtf";
    body["action"] = order_side_str(order.side);
    body["quantity"] = QString::number(qRound64(order.quantity));
    body["validity"] = validity;
    body["disclosed_quantity"] = "0";
    body["user_remark"] = remark;
    for (auto it = terms.fields.begin(); it != terms.fields.end(); ++it)
        body.insert(it.key(), it.value());

    const QString exchange = listing->brexchange.toUpper();
    {
        QMutexLocker lock(&mutex_);
        look_again_.insert(creds.api_key + exchange, kIciciInUse);
    }
    const auto answer = ask(creds, "POST", "/order", body);
    QString order_id = icici_text(answer.data.value_or(QJsonValue()).toObject(), "order_id");
    // No answer in time says nothing about the order, and ICICI does not refuse a second one with
    // the same remark: look whether the first is there.
    if (order_id.isEmpty() && (answer.success || answer_lost(answer.error))) {
        const QJsonArray orders = orders_at(creds, exchange).data.value_or(QJsonArray());
        for (const QJsonValue& row : orders) {
            if (icici_text(row.toObject(), "user_remark") == remark)
                order_id = icici_text(row.toObject(), "order_id");
        }
    }
    if (order_id.isEmpty())
        return {false,
                {},
                answer.success ? "ICICI Direct gave no number for the order: outcome unknown. Look in the order book."
                               : answer.error};
    QMutexLocker lock(&mutex_);
    places_.insert(order_id, exchange);
    return {true, order_id, {}, terms.note};
}

OrderPlaceResponse IciciDirectBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const auto refuse = [&change](const QString& why) { return OrderPlaceResponse{false, change.now.order_id, why}; };
    const auto listing = broker_listing(change.now.symbol, change.now.exchange, kIciciId);
    if (!listing)
        return refuse(no_listing_reason(change.now.symbol, change.now.exchange, kIciciId, kIciciName));
    // It wants a quantity with every change; whether of the whole order or its open part, it does not say.
    if (change.now.filled_qty > 0)
        return refuse("This order is partly filled. Cancel what is left of it and place a new one.");
    const OrderSide side = order_side_from_str(change.now.side).value_or(OrderSide::Buy);
    const Terms terms = terms_of(creds, *listing, side, change.type, change.price, change.stop_price);
    if (!terms.problem.isEmpty())
        return refuse(terms.problem);
    QJsonObject body{{"order_id", change.now.order_id},
                     {"exchange_code", listing->brexchange.toUpper()},
                     {"quantity", QString::number(qRound64(change.quantity))},
                     {"disclosed_quantity", "0"},
                     {"validity", "day"}}; // an IOC order does not rest
    for (auto it = terms.fields.begin(); it != terms.fields.end(); ++it)
        body.insert(it.key(), it.value());
    const auto answer = ask(creds, "PUT", "/order", body);
    if (!answer.success || !answer.data)
        return refuse(answer.error);
    const QString order_id = icici_text(answer.data->toObject(), "order_id");
    return {true, order_id.isEmpty() ? change.now.order_id : order_id, {}, terms.note};
}

ApiResponse<QJsonObject> IciciDirectBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto exchange = [this, &order_id] {
        QMutexLocker lock(&mutex_);
        return places_.value(order_id);
    };
    if (exchange().isEmpty()) {
        if (const auto orders = order_book(creds); !orders.success)
            return {false, std::nullopt, orders.error};
    }
    if (exchange().isEmpty())
        return {false, std::nullopt, "ICICI Direct's order book has no order " + order_id + '.'};
    const auto answer = ask(creds, "DELETE", "/order", {{"order_id", order_id}, {"exchange_code", exchange()}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

ApiResponse<QJsonArray> IciciDirectBroker::orders_at(const BrokerCredentials& creds, const QString& exchange) {
    const QString today = icici_day(icici_today());
    const auto orders = rows(creds, "/order", {{"exchange_code", exchange}, {"from_date", today}, {"to_date", today}});
    QMutexLocker lock(&mutex_);
    if (places_.size() > 5000) // of days gone by
        places_.clear();
    for (const QJsonValue& row : orders.data.value_or(QJsonArray()))
        places_.insert(icici_text(row.toObject(), "order_id"), exchange);
    return orders;
}

ApiResponse<QJsonArray> IciciDirectBroker::order_book(const BrokerCredentials& creds) {
    // Each exchange is a call of its own, out of 5,000 a day, and few accounts trade on BSE: while
    // there is no order, it is looked at every ten minutes only. ICICI says in one place that its
    // API leaves BSE out, so that a refusal then counts as empty, too.
    const bool derivatives =
        QJsonDocument::fromJson(creds.additional_data.toUtf8()).object().value("derivatives").toBool(true);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QJsonArray all;
    for (const char* name : {"NSE", "NFO", "BSE", "BFO"}) {
        const QString exchange = QLatin1String(name);
        if (!derivatives && exchange.endsWith(QLatin1String("FO")))
            continue;
        const bool of_bse = exchange.startsWith('B');
        const QString key = creds.api_key + exchange;
        qint64 look_again = 0;
        {
            QMutexLocker lock(&mutex_);
            look_again = look_again_.value(key, 0);
        }
        if (of_bse && look_again > now)
            continue;
        const auto orders = orders_at(creds, exchange);
        const bool unused = of_bse && look_again != kIciciInUse && orders.data.value_or(QJsonArray()).isEmpty();
        if (!orders.success && (!unused || orders.error.startsWith(QLatin1String("[TOKEN_EXPIRED]"))))
            return orders;
        if (of_bse) {
            QMutexLocker lock(&mutex_);
            look_again_.insert(key, unused ? now + kIciciQuietSecs : kIciciInUse);
        }
        for (const QJsonValue& row : orders.data.value_or(QJsonArray()))
            all.append(row);
    }
    return {true, all};
}

ApiResponse<QVector<BrokerOrderInfo>> IciciDirectBroker::get_orders(const BrokerCredentials& creds) {
    const auto book = order_book(creds);
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *book.data) {
        const QJsonObject o = row.toObject();
        const ListingName name = icici_app_name(o);
        const QString type = icici_text(o, "order_type");
        auto known_type = order_type_from_str(type);
        BrokerOrderInfo info;
        info.price = icici_num(o, "price");
        if (known_type == OrderType::StopLoss && info.price > 0) // its one word for both
            known_type = OrderType::StopLossLimit;
        info.order_id = icici_text(o, "order_id");
        info.exchange_order_id = icici_text(o, "exchange_order_id");
        info.symbol = name.symbol;
        info.exchange = name.exchange;
        info.side = icici_text(o, "action").toLower();
        info.order_type = known_type ? QLatin1String(order_type_str(*known_type)) : type;
        info.product_type = icici_text(o, "product_type");
        info.quantity = icici_num(o, "quantity");
        info.trigger_price = info.stop_price = icici_num(o, "stoploss");
        info.filled_qty = icici_filled(o);
        info.avg_price = icici_num(o, "average_price");
        info.status = icici_order_state(o);
        info.timestamp = icici_iso_time(icici_text(o, "order_datetime"));
        orders.append(info);
    }
    return {true, orders};
}

ApiResponse<QVector<BrokerFill>> IciciDirectBroker::fills_of(const BrokerCredentials& creds, const QJsonObject& order) {
    const QString order_id = icici_text(order, "order_id");
    {
        QMutexLocker lock(&mutex_);
        double known = 0;
        const QVector<BrokerFill> fills = fills_.value(order_id);
        for (const BrokerFill& fill : fills)
            known += fill.quantity;
        if (known == icici_filled(order))
            return {true, fills};
    }
    const auto trades =
        rows(creds, "/trades", {{"exchange_code", icici_text(order, "exchange_code")}, {"order_id", order_id}});
    if (!trades.success)
        return {false, std::nullopt, trades.error};
    const ListingName name = icici_app_name(order);
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *trades.data) {
        const QJsonObject t = row.toObject();
        const auto side = order_side_from_str(icici_text(t, "action"));
        if (!side)
            continue;
        BrokerFill fill;
        fill.fill_id = icici_text(t, "exchange_trade_id");
        fill.order_id = order_id;
        fill.symbol = name.symbol;
        fill.exchange = name.exchange;
        fill.product_type = icici_text(order, "product_type");
        fill.side = *side;
        fill.quantity = icici_num(t, "executed_quantity");
        fill.price = icici_num(t, "execution_price");
        fill.timestamp = icici_iso_time(icici_text(t, "exchange_trade_time"));
        fills.append(fill);
    }
    QMutexLocker lock(&mutex_);
    if (fills_.size() > 5000)
        fills_.clear();
    fills_.insert(order_id, fills);
    return {true, fills};
}

ApiResponse<QVector<BrokerFill>> IciciDirectBroker::get_fills(const BrokerCredentials& creds) {
    const auto book = order_book(creds);
    if (!book.success)
        return {false, std::nullopt, book.error};
    QVector<BrokerFill> fills;
    for (const QJsonValue& row : *book.data) {
        if (!(icici_filled(row.toObject()) > 0))
            continue;
        const auto of_order = fills_of(creds, row.toObject());
        if (!of_order.success)
            return of_order;
        fills += *of_order.data;
    }
    return {true, fills};
}

// ── Portfolio ───────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> IciciDirectBroker::get_positions(const BrokerCredentials& creds) {
    const auto list = rows(creds, "/portfoliopositions", {});
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        const auto side = order_side_from_str(icici_text(o, "action")); // "NA" once it is closed
        const double size = std::abs(icici_num(o, "quantity"));
        if (size == 0 || !side)
            continue; // what a closed one made, it does not say
        const ListingName name = icici_app_name(o);
        BrokerPosition p;
        p.symbol = name.symbol;
        p.exchange = name.exchange;
        p.product_type = icici_text(o, "product_type");
        p.quantity = *side == OrderSide::Buy ? size : -size;
        p.side = *side == OrderSide::Buy ? "LONG" : "SHORT";
        p.avg_price = icici_num(o, "average_price");
        p.ltp = icici_num(o, "ltp");
        p.multiplier = 1; // shares and pieces of contracts
        if (p.ltp > 0 && p.avg_price > 0) {
            p.pnl = (p.ltp - p.avg_price) * p.quantity;
            p.pnl_pct = (p.ltp - p.avg_price) / p.avg_price * (p.quantity > 0 ? 100.0 : -100.0);
        }
        positions.append(p);
    }
    return {true, positions};
}

ApiResponse<QVector<BrokerHolding>> IciciDirectBroker::get_holdings(const BrokerCredentials& creds) {
    const auto list = rows(
        creds, "/portfolioholdings",
        {{"exchange_code", "NSE"}, {"from_date", ""}, {"to_date", ""}, {"stock_code", ""}, {"portfolio_type", ""}});
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<BrokerHolding> holdings;
    for (const QJsonValue& row : *list.data) {
        const QJsonObject o = row.toObject();
        BrokerHolding h;
        h.quantity = icici_num(o, "quantity"); // whether today's sales are still in it, Breeze does not say
        if (h.quantity == 0)                   // sold
            continue;
        const ListingName name = icici_app_name(o);
        h.symbol = name.symbol;
        h.exchange = name.exchange;
        h.avg_price = icici_num(o, "average_price");
        h.ltp = icici_num(o, "current_market_price");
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

ApiResponse<BrokerFunds> IciciDirectBroker::get_funds(const BrokerCredentials& creds) {
    const auto answer = ask(creds, "GET", "/funds", {});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    const QJsonObject o = answer.data->toObject();
    BrokerFunds funds;
    // Only money allocated to a segment can be traded with; the rest waits in the bank account.
    double allocated = 0;
    for (const char* segment : {"equity", "fno", "commodity", "currency"}) {
        allocated += icici_num(o, ("allocated_" + QByteArray(segment)).constData());
        funds.used_margin += icici_num(o, ("block_by_trade_" + QByteArray(segment)).constData());
    }
    funds.available_balance = allocated - funds.used_margin;
    funds.total_balance = icici_num(o, "total_bank_balance");
    funds.raw_data = o;
    return {true, funds};
}

// ── Prices ──────────────────────────────────────────────────────────────────

ApiResponse<QJsonObject> IciciDirectBroker::quote_of(const BrokerCredentials& creds, const Instrument& listing) const {
    QJsonObject body = icici_instrument(listing, "product_type");
    if (!icici_is_contract(listing)) {
        for (const char* key : {"expiry_date", "right", "strike_price"})
            body.insert(QLatin1String(key), QString());
    }
    const auto list = rows(creds, "/quotes", body);
    if (!list.success || !list.data)
        return {false, std::nullopt, list.error};
    for (const QJsonValue& row : *list.data) { // for a share on BSE it gives that on NSE first
        if (list.data->size() == 1 ||
            icici_text(row.toObject(), "exchange_code").compare(listing.brexchange, Qt::CaseInsensitive) == 0)
            return {true, row.toObject()};
    }
    return {false, std::nullopt, "ICICI Direct gave no quote for " + listing.symbol};
}

static QString icici_chain_key(const QString& code, const QDate& expiry, const QString& right, double strike) {
    return code + '|' + expiry.toString(Qt::ISODate) + '|' + right.toLower() + '|' + norm::format_strike(strike);
}

QHash<QString, QJsonObject> IciciDirectBroker::chain_quotes(const BrokerCredentials& creds,
                                                            const QVector<QuoteTarget>& targets) const {
    constexpr int kWorthIt = 3; // contracts for one call
    struct Chain {
        Instrument first;
        int asked = 0;
    };
    QMap<QString, Chain> chains;
    const auto expiry_of = [](const Instrument& listing) { return norm::expiry_date(listing.expiry); };
    for (const QuoteTarget& t : targets) {
        if (icici_product(t.listing) != QLatin1String("options"))
            continue;
        Chain& chain = chains[t.listing.brexchange + '|' +
                              icici_chain_key(t.listing.brsymbol, expiry_of(t.listing), icici_right(t.listing), 0)];
        chain.first = t.listing;
        ++chain.asked;
    }
    QHash<QString, QJsonObject> quotes;
    for (const Chain& chain : std::as_const(chains)) {
        if (chain.asked < kWorthIt)
            continue;
        QJsonObject body = icici_instrument(chain.first, "product_type");
        body.remove("strike_price");
        const auto list = rows(creds, "/optionchain", body);
        for (const QJsonValue& row : list.data.value_or(QJsonArray())) {
            const QJsonObject o = row.toObject();
            quotes.insert(icici_chain_key(chain.first.brsymbol, expiry_of(chain.first), icici_right(chain.first),
                                          icici_num(o, "strike_price")),
                          o);
        }
    }
    return quotes;
}

ApiResponse<QVector<BrokerQuote>> IciciDirectBroker::get_quotes(const BrokerCredentials& creds,
                                                                const QVector<QString>& symbols) {
    const QVector<QuoteTarget> targets = quote_targets(symbols, kIciciId);
    const QHash<QString, QJsonObject> chain = chain_quotes(creds, targets);
    QVector<BrokerQuote> quotes;
    QString error;
    for (const QuoteTarget& t : targets) {
        QJsonObject o = chain.value(icici_chain_key(t.listing.brsymbol, norm::expiry_date(t.listing.expiry),
                                                    icici_right(t.listing), t.listing.strike));
        if (o.isEmpty()) {
            const auto answer = quote_of(creds, t.listing); // one a call
            if (!answer.success) {
                error = answer.error;
                if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")) ||
                    error.startsWith(QLatin1String("Limit exceed")))
                    break;
                continue;
            }
            o = *answer.data;
        }
        BrokerQuote quote;
        quote.ltp = icici_num(o, "ltp");
        quote.open = icici_num(o, "open");
        quote.high = icici_num(o, "high");
        quote.low = icici_num(o, "low");
        quote.close = icici_num(o, "previous_close");
        quote.volume = icici_num(o, "total_quantity_traded");
        quote.bid = icici_num(o, "best_bid_price");
        quote.bid_size = icici_num(o, "best_bid_quantity");
        quote.ask = icici_num(o, "best_offer_price");
        quote.ask_size = icici_num(o, "best_offer_quantity");
        quote.oi = qRound64(icici_num(o, "open_interest"));
        const double oi_before = icici_num(o, "open_interest") - icici_num(o, "chnge_oi");
        if (oi_before > 0)
            quote.oi_change_pct = icici_num(o, "chnge_oi") / oi_before * 100.0;
        if (const QDateTime traded = icici_time(icici_text(o, "ltt")); traded.isValid())
            quote.timestamp = traded.toMSecsSinceEpoch();
        quotes.append(t.named(quote));
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> IciciDirectBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                                  const QString& resolution, const QString& from_date,
                                                                  const QString& to_date) {
    // Version 2 of its history: the first one's volumes are a small part of what was traded. It
    // gives 1,000 bars for a request, which is so many days (commodities trade until midnight):
    static const QHash<QString, int> kShares{{"1", 2}, {"5", 13}, {"30", 76}, {"D", 1000}};
    static const QHash<QString, int> kCommodities{{"1", 1}, {"5", 5}, {"30", 33}, {"D", 1000}};
    const auto listing = broker_listing(symbol, {}, kIciciId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(symbol, {}, kIciciId, kIciciName)};

    const auto fetch = [&](const QString& size, const QDateTime& from, const QDateTime& to,
                           QVector<BrokerCandle>& bars) -> QString {
        const bool days = size == QLatin1String("D");
        QUrlQuery query{{"interval", days ? "1day" : size + "minute"},
                        {"from_date", from.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.000Z"))}, // India's clock
                        {"to_date", to.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.000Z"))},
                        {"stock_code", listing->brsymbol},
                        {"exch_code", listing->brexchange.toUpper()},
                        {"product_type", icici_product(*listing)}};
        if (icici_is_contract(*listing)) {
            const QJsonObject contract = icici_instrument(*listing, "product_type");
            for (const char* key : {"expiry_date", "right", "strike_price"})
                query.addQueryItem(QLatin1String(key), contract.value(QLatin1String(key)).toString());
        }
        const auto resp =
            BrokerHttp::instance().get(QStringLiteral("https://breezeapi.icicidirect.com/api/v2/historicalcharts?") +
                                           query.toString(QUrl::FullyEncoded),
                                       {{"X-SessionToken", creds.access_token}, {"apikey", creds.api_key}});
        if (!icici_ok(resp)) {
            const QString reason = icici_reason(resp);
            if (reason.contains(QLatin1String("no data found"), Qt::CaseInsensitive))
                return {};
            return icici_session_over(resp) ? "[TOKEN_EXPIRED] " + reason : reason;
        }
        const QJsonArray list = resp.json.value("Success").toArray();
        for (const QJsonValue& row : list) {
            const QJsonObject o = row.toObject();
            const QString text = icici_text(o, "datetime"); // "2025-02-03 09:21:00"
            const QDate date = QDate::fromString(text.left(10), Qt::ISODate);
            const QTime time = QTime::fromString(text.mid(11), QStringLiteral("HH:mm:ss"));
            if (!date.isValid() || (!days && !time.isValid()))
                continue;
            const QDateTime start(date, days ? QTime(0, 0) : time, ist_zone());
            bars.append({start.toMSecsSinceEpoch(), icici_num(o, "open"), icici_num(o, "high"), icici_num(o, "low"),
                         icici_num(o, "close"), icici_num(o, "volume"), icici_num(o, "open_interest")});
        }
        return {};
    };
    return fetch_bars({kIciciName, resolution, from_date, to_date, listing->exchange},
                      listing->exchange == QLatin1String("MCX") ? kCommodities : kShares, fetch);
}

// ── Trigger orders ──────────────────────────────────────────────────────────

static GttOrder icici_trigger_order(const QJsonObject& o) {
    const ListingName name = icici_app_name(o);
    const QJsonArray legs = o.value("order_details").toArray();
    GttOrder order;
    order.symbol = name.symbol;
    order.exchange = name.exchange;
    order.type = legs.size() > 1 ? GttOrderType::OCO : GttOrderType::Single;
    order.created_at = icici_iso_time(icici_text(o, "order_datetime"));
    order.status = QStringLiteral("active");
    for (const QJsonValue& row : legs) {
        const QJsonObject leg = row.toObject();
        GttTrigger trigger;
        trigger.trigger_price = icici_num(leg, "trigger_price");
        trigger.limit_price = icici_num(leg, "limit_price");
        trigger.quantity = icici_num(o, "quantity");
        trigger.side = order_side_from_str(icici_text(leg, "action")).value_or(OrderSide::Buy);
        trigger.product = ProductType::Margin;
        order.triggers.append(trigger);
        order.gtt_id = icici_text(leg, "gtt_order_id");
        // Of its words only "Cancelled" is documented. One that is not known is still waiting.
        const QString state = icici_text(leg, "status").toLower();
        for (const auto& [part, word] :
             {std::pair{"cancel", "cancelled"}, std::pair{"expire", "expired"}, std::pair{"reject", "rejected"},
              std::pair{"trigger", "triggered"}, std::pair{"execut", "triggered"}}) {
            if (state.contains(QLatin1String(part)) && order.status != QLatin1String("triggered"))
                order.status = QLatin1String(word);
        }
    }
    return order;
}

// Why ICICI Direct has no such trigger order; empty when it does.
static QString icici_trigger_problem(const GttOrder& order) {
    if (order.type == GttOrderType::OCO || order.triggers.size() != 1)
        return QStringLiteral("ICICI Direct links a stop and a target only to an entry order of their own.");
    if (!(order.triggers.first().limit_price > 0))
        return QStringLiteral("ICICI Direct's trigger orders are limit orders: enter a limit price.");
    return {};
}

static QJsonArray icici_trigger_leg(const GttTrigger& trigger, const Instrument& listing) {
    return {QJsonObject{{"action", order_side_str(trigger.side)},
                        {"limit_price", tick_price_text(trigger.limit_price, listing.tick_size)},
                        {"trigger_price", tick_price_text(trigger.trigger_price, listing.tick_size)}}};
}

GttPlaceResponse IciciDirectBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    if (const QString problem = icici_trigger_problem(order); !problem.isEmpty())
        return {false, {}, problem};
    const auto listing = broker_listing(order.symbol, order.exchange, kIciciId);
    if (!listing)
        return {false, {}, no_listing_reason(order.symbol, order.exchange, kIciciId, kIciciName)};
    const GttTrigger& trigger = order.triggers.first();
    if (listing->exchange != QLatin1String("NFO"))
        return {false, {}, "ICICI Direct's API takes trigger orders for futures and options of NSE only."};
    if (const QString problem = icici_trade_problem(*listing, trigger.product, trigger.side); !problem.isEmpty())
        return {false, {}, problem};
    QJsonObject body = icici_instrument(*listing, "product");
    body["quantity"] = QString::number(qRound64(trigger.quantity));
    body["gtt_type"] = "single";
    body["index_or_stock"] =
        InstrumentService::instance().find(listing->name, "NSE_INDEX", kIciciId) ? "index" : "stock";
    body["trade_date"] = icici_day(icici_today());
    body["order_details"] = icici_trigger_leg(trigger, *listing);
    const auto answer = ask(creds, "POST", "/gttorder", body);
    if (!answer.success || !answer.data)
        return {false, {}, answer.error};
    const QString id = icici_text(answer.data->toObject(), "gtt_order_id");
    if (id.isEmpty())
        return {false, {}, "ICICI Direct gave no number for the trigger order: outcome unknown. Look in its app."};
    return {true, id, {}};
}

ApiResponse<QVector<GttOrder>> IciciDirectBroker::gtt_list(const BrokerCredentials& creds) {
    const QDate today = icici_today();
    const auto list =
        rows(creds, "/gttorder",
             {{"exchange_code", "NFO"}, {"from_date", icici_day(today.addDays(-365))}, {"to_date", icici_day(today)}});
    if (!list.success)
        return {false, std::nullopt, list.error};
    QVector<GttOrder> orders;
    for (const QJsonValue& row : *list.data)
        orders.append(icici_trigger_order(row.toObject()));
    return {true, orders};
}

ApiResponse<GttOrder> IciciDirectBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto list = gtt_list(creds); // it has no other way
    if (!list.success)
        return {false, std::nullopt, list.error};
    for (const GttOrder& order : *list.data) {
        if (order.gtt_id == gtt_id)
            return {true, order};
    }
    return {false, std::nullopt, "ICICI Direct has no trigger order " + gtt_id + '.'};
}

ApiResponse<GttOrder> IciciDirectBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                    const GttOrder& updated) {
    if (const QString problem = icici_trigger_problem(updated); !problem.isEmpty())
        return {false, std::nullopt, problem};
    const auto now = gtt_get(creds, gtt_id);
    if (!now.success || !now.data)
        return now;
    const auto listing = broker_listing(updated.symbol, updated.exchange, kIciciId);
    if (!listing)
        return {false, std::nullopt, no_listing_reason(updated.symbol, updated.exchange, kIciciId, kIciciName)};
    const GttTrigger will_be = updated.triggers.first();
    const GttTrigger is = now.data->triggers.value(0);
    if (now.data->type != GttOrderType::Single || now.data->symbol != listing->symbol ||
        now.data->exchange != listing->exchange || is.side != will_be.side || is.quantity != will_be.quantity)
        return {false, std::nullopt, "ICICI Direct changes the prices of a trigger order, nothing else."};
    const auto answer = ask(creds, "PUT", "/gttorder",
                            {{"exchange_code", listing->brexchange.toUpper()},
                             {"gtt_order_id", gtt_id},
                             {"gtt_type", "single"},
                             {"order_details", icici_trigger_leg(will_be, *listing)}});
    if (!answer.success)
        return {false, std::nullopt, answer.error};
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = now.data->status;
    order.created_at = now.data->created_at;
    return {true, order};
}

ApiResponse<QJsonObject> IciciDirectBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto answer = ask(creds, "DELETE", "/gttorder", {{"exchange_code", "NFO"}, {"gtt_order_id", gtt_id}});
    if (!answer.success || !answer.data)
        return {false, std::nullopt, answer.error};
    return {true, answer.data->toObject()};
}

} // namespace fincept::trading

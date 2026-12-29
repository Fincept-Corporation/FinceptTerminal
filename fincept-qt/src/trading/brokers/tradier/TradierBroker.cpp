// TradierBroker — shares and options at Tradier (https://docs.tradier.com/brokerage-api).
//
// BrokerCredentials: api_key and access_token are the user's token, user_id the number of the
// account. A token belongs to Tradier's live system or to its sandbox, where trades are on paper:
// signing in finds out which, and additional_data keeps it, {"environment": "live" | "sandbox"}.

#include "trading/brokers/tradier/TradierBroker.h"

#include "trading/brokers/AnswerMemory.h"
#include "trading/brokers/BarSize.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/ClosingSources.h"
#include "trading/brokers/OptionChainSlice.h"
#include "trading/brokers/TriggerLegs.h"
#include "trading/charges/ContractName.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QThread>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

// Marks the orders that were placed as trigger orders.
const QString kTrdTriggerTag = QStringLiteral("exit-");

QString trd_tr(const char* text) {
    return QCoreApplication::translate("TradierBroker", text);
}

// ── Names ───────────────────────────────────────────────────────────────────

struct TradierName {
    QString symbol;
    bool option = false;
};

// Tradier's name for "NASDAQ:AAPL", "BRK.B" (a class of shares is "BRK/B" there) or an option,
// "AAPL  250620C00100000".
TradierName trd_name(const QString& symbol) {
    const QStringList parts = symbol.trimmed().toUpper().split(QLatin1Char(':'));
    QString name = parts.value(parts.size() > 1 ? 1 : 0).trimmed();
    if (const auto contract = contract_parts(name); contract && contract->us_option)
        return {name.remove(QLatin1Char(' ')), true};
    return {name.replace(QLatin1Char('.'), QLatin1Char('/')), false};
}

QString trd_app_name(QString name) {
    return name.replace(QLatin1Char('/'), QLatin1Char('.'));
}

QString trd_exchange(const QString& code, bool option) {
    static const QHash<QString, QString> kNames{{"A", "AMEX"},   {"N", "NYSE"}, {"P", "ARCA"}, {"Q", "NASDAQ"},
                                                {"S", "NASDAQ"}, {"Z", "BATS"}, {"U", "OTC"},  {"V", "OTC"}};
    return option ? QStringLiteral("US") : kNames.value(code, QStringLiteral("US")); // options trade on all of them
}

// ── Numbers and times ───────────────────────────────────────────────────────

double trd_number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

QString trd_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString();
}

const QTimeZone& trd_new_york() {
    static const QTimeZone zone("America/New_York");
    return zone;
}

QDateTime trd_moment(const QJsonObject& row, const char* key) {
    return QDateTime::fromString(trd_text(row, key), Qt::ISODateWithMs);
}

// The day of trading that is on, or was the last one: the weekend is Friday's.
QDate trd_session_day(const QDateTime& time) {
    const QDate day = time.toTimeZone(trd_new_york()).date();
    return day.addDays(day.dayOfWeek() > Qt::Friday ? Qt::Friday - day.dayOfWeek() : 0);
}

int64_t trd_midnight(const QDate& day) {
    return QDateTime(day, QTime(0, 0), trd_new_york()).toMSecsSinceEpoch();
}

// Tradier takes cents, and hundredths of them for a share below a dollar.
QString trd_price(double price, bool option) {
    return QString::number(price, 'f', price < 1.0 && !option ? 4 : 2);
}

// ── Requests and answers ────────────────────────────────────────────────────

QString trd_environment(const BrokerCredentials& creds) {
    const QJsonObject stored = QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    const QString word = stored.value("environment").toString(creds.api_secret).trimmed().toLower();
    return word == QLatin1String("paper") ? QStringLiteral("sandbox") : word;
}

QString trd_url(const BrokerCredentials& creds) {
    return trd_environment(creds) == QLatin1String("sandbox") ? QStringLiteral("https://sandbox.tradier.com/v1")
                                                              : QStringLiteral("https://api.tradier.com/v1");
}

QMap<QString, QString> trd_headers(const BrokerCredentials& creds) {
    return {{"Authorization", "Bearer " + creds.access_token}, {"Accept", "application/json"}};
}

// Tradier's lists went through XML: several things are an array, one is an object, and none is the
// text "null".
QJsonArray trd_list(const QJsonValue& holder, const char* name) {
    const QJsonValue value = holder.toObject().value(QLatin1String(name));
    return value.isArray() ? value.toArray() : value.isObject() ? QJsonArray{value} : QJsonArray{};
}

// {"errors": {"error": "..." | ["...", "..."]}}
QString trd_errors(const QJsonValue& errors) {
    const QJsonValue error = errors.toObject().value("error");
    QStringList reasons;
    for (const QJsonValue& reason : error.isArray() ? error.toArray() : QJsonArray{error})
        reasons.append(reason.toString());
    return reasons.join(QStringLiteral("; "));
}

QString trd_error(const BrokerHttpResponse& resp) {
    QString text = trd_errors(resp.json.value("errors"));
    if (text.isEmpty())
        text = resp.json.value("fault").toObject().value("faultstring").toString();
    if (resp.raw_body.startsWith(QLatin1String("Quota Violation"))) // comes as HTTP 400
        text = trd_tr("Tradier takes no more requests this minute.");
    if (resp.status_code == 401) // said in bare words, "Invalid Access Token"
        return QStringLiteral("[TOKEN_EXPIRED] ") +
               (text.isEmpty() ? trd_tr("Tradier does not accept the access token any more.") : text);
    if (text.isEmpty() && !resp.success && resp.json.isEmpty() && resp.raw_body.size() < 200)
        text = resp.raw_body.trimmed();
    return !text.isEmpty() ? text : !resp.error.isEmpty() ? resp.error : trd_tr("Tradier's answer could not be read.");
}

AnswerMemory& trd_memory() {
    static AnswerMemory memory;
    return memory;
}

// `field` of the answer to a GET. Without it the answer is an error: "nothing" would say that
// nothing is held.
ApiResponse<QJsonValue> trd_read(const BrokerCredentials& creds, const QString& path, const char* field,
                                 int* status = nullptr) {
    const auto resp = BrokerHttp::instance().get(trd_url(creds) + path, trd_headers(creds));
    if (status)
        *status = resp.status_code;
    if (resp.success && resp.json.contains(QLatin1String(field)))
        return {true, resp.json.value(QLatin1String(field))};
    QString error = trd_error(resp);
    if (path.startsWith(QLatin1String("/markets/"))) // may be a matter of what market data the account has
        error.remove(QStringLiteral("[TOKEN_EXPIRED] "));
    return {false, std::nullopt, error};
}

// The positions, or the orders of the day.
ApiResponse<QJsonArray> trd_book(const BrokerCredentials& creds, bool orders, qint64 max_age_ms = 2'500) {
    const QString& account = creds.user_id;
    const QString what = orders ? QStringLiteral("orders") : QStringLiteral("positions");
    if (const auto known = trd_memory().recall(account, what, max_age_ms))
        return {true, known->array()};
    const int sent = trd_memory().orders_sent(account);
    constexpr int kPage = 1000; // 25 when nothing is said
    QJsonArray rows;
    for (int page = 1; page < 20; ++page) {
        const QString query =
            orders ? QStringLiteral("?includeTags=true&limit=%1&page=%2").arg(kPage).arg(page) : QString();
        const auto read = trd_read(creds, "/accounts/" + account + '/' + what + query, orders ? "orders" : "positions");
        if (!read.data)
            return {false, std::nullopt, read.error};
        const QJsonArray more = trd_list(*read.data, orders ? "order" : "position");
        for (const QJsonValue& row : more)
            rows.append(row);
        if (!orders || more.size() < kPage)
            break;
    }
    trd_memory().keep(account, what, QJsonDocument(rows), sent, true);
    return {true, rows};
}

ApiResponse<QHash<QString, QJsonObject>> trd_quotes(const BrokerCredentials& creds, QStringList names) {
    constexpr qsizetype kBatch = 100;
    names.removeDuplicates();
    QHash<QString, QJsonObject> quotes;
    for (qsizetype at = 0; at < names.size(); at += kBatch) {
        const QString symbols =
            QString::fromLatin1(QUrl::toPercentEncoding(names.mid(at, kBatch).join(QLatin1Char(',')), "/,"));
        const auto read = trd_read(creds, "/markets/quotes?greeks=false&symbols=" + symbols, "quotes");
        if (!read.data)
            return {false, std::nullopt, read.error};
        for (const QJsonValue& row : trd_list(*read.data, "quote"))
            quotes.insert(trd_text(row.toObject(), "symbol"), row.toObject());
    }
    return {true, quotes};
}

BrokerQuote trd_quote(const QJsonObject& row) {
    BrokerQuote quote;
    quote.symbol = trd_app_name(trd_text(row, "symbol"));
    quote.exchange = trd_exchange(trd_text(row, "exch"), row.value("type") == QLatin1String("option"));
    quote.ltp = trd_number(row, "last");
    quote.open = trd_number(row, "open");
    quote.high = trd_number(row, "high");
    quote.low = trd_number(row, "low");
    quote.close = trd_number(row, "prevclose");
    quote.volume = trd_number(row, "volume");
    quote.bid = trd_number(row, "bid");
    quote.ask = trd_number(row, "ask");
    quote.bid_size = trd_number(row, "bidsize");
    quote.ask_size = trd_number(row, "asksize");
    quote.oi = qint64(trd_number(row, "open_interest"));
    if (quote.ltp > 0 && quote.close > 0) {
        quote.change = quote.ltp - quote.close;
        quote.change_pct = quote.change / quote.close * 100.0;
    }
    quote.timestamp = int64_t(trd_number(row, "trade_date")); // of the last trade, in milliseconds
    return quote;
}

// ── Orders ──────────────────────────────────────────────────────────────────

// An order, or a part of a combined one.
struct TradierPart {
    QJsonObject row{};
    QString id{}; // what it is cancelled by: the number of the whole
    QString kind{};
};

QVector<TradierPart> trd_parts(const QJsonArray& orders) {
    QVector<TradierPart> parts;
    for (const QJsonValue& value : orders) {
        const QJsonObject order = value.toObject();
        QJsonArray legs = trd_list(value, "leg");
        if (legs.isEmpty())
            legs.append(order);
        for (const QJsonValue& leg : std::as_const(legs))
            parts.append({leg.toObject(), trd_text(order, "id"), trd_text(order, "class")});
    }
    return parts;
}

// Options go by OCC's name, which is in a field of its own.
QString trd_symbol_of(const QJsonObject& row) {
    const QString option = trd_text(row, "option_symbol");
    return option.isEmpty() ? trd_text(row, "symbol") : option;
}

BrokerOrderInfo trd_order(const QJsonObject& row) {
    static const QHash<QString, QString> kStates{
        {"pending", "pending"},    {"partially_filled", "partial"}, {"filled", "filled"}, {"expired", "expired"},
        {"canceled", "cancelled"}, {"rejected", "rejected"},        {"error", "rejected"}};
    BrokerOrderInfo order;
    order.order_id = trd_text(row, "id");
    order.symbol = trd_app_name(trd_symbol_of(row));
    order.side = trd_text(row, "side").startsWith(QLatin1String("buy")) ? "buy" : "sell";
    const QString type = trd_text(row, "type"); // "debit" and "credit" for a combination of options
    const auto known = order_type_from_str(type);
    order.order_type = known ? QString::fromLatin1(order_type_str(*known)) : type.toUpper();
    order.quantity = trd_number(row, "quantity");
    order.price = trd_number(row, "price");
    order.trigger_price = order.stop_price = trd_number(row, "stop_price");
    order.filled_qty = trd_number(row, "exec_quantity");
    order.avg_price = trd_number(row, "avg_fill_price");
    order.status = kStates.value(trd_text(row, "status"), QStringLiteral("open"));
    if (order.status == QLatin1String("open") && order.stop_price > 0)
        order.status = QStringLiteral("trigger_pending");
    order.message = trd_text(row, "reason_description");
    if (order.message.isEmpty())
        order.message = trd_errors(row.value("errors"));
    const QDateTime made = trd_moment(row, "create_date");
    order.timestamp = made.isValid() ? made.toUTC().toString(Qt::ISODateWithMs) : QString();
    return order;
}

bool trd_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

bool trd_has_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

// Tradier's word for what an order does to a position.
QString trd_side(OrderSide side, bool option, bool closes) {
    const bool buy = side == OrderSide::Buy;
    if (option)
        return QStringLiteral("%1_to_%2").arg(buy ? "buy" : "sell", closes ? "close" : "open");
    return buy ? (closes ? "buy_to_cover" : "buy") : (closes ? "sell" : "sell_short");
}

using TradierForm = QVector<QPair<QString, QString>>;

// Type and prices, as an order and the change of one need them. With `index` ("[1]") they are those
// of a part of a combined order.
void trd_add_terms(TradierForm& form, OrderType type, double price, double stop, bool option,
                   const QString& index = {}) {
    static const QHash<OrderType, QString> kTypes{{OrderType::Market, "market"},
                                                  {OrderType::Limit, "limit"},
                                                  {OrderType::StopLoss, "stop"},
                                                  {OrderType::StopLossLimit, "stop_limit"}};
    form.append({"type" + index, kTypes.value(type)});
    if (trd_has_limit(type))
        form.append({"price" + index, trd_price(price, option)});
    if (trd_has_stop(type))
        form.append({"stop" + index, trd_price(stop, option)});
}

// The symbol an option is for, which its order must name as well: "SPX" for "SPXW250620C05000000".
ApiResponse<QString> trd_underlying(const BrokerCredentials& creds, const TradierName& name) {
    static QMutex mutex;
    static QHash<QString, QString> known;
    if (!name.option)
        return {true, name.symbol};
    {
        QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(name.symbol); it != known.cend())
            return {true, *it};
    }
    const auto quotes = trd_quotes(creds, {name.symbol});
    if (!quotes.data)
        return {false, std::nullopt, quotes.error};
    const QString underlying = trd_text(quotes.data->value(name.symbol), "underlying");
    if (underlying.isEmpty())
        return {false, std::nullopt, trd_tr("Tradier does not have the option %1.").arg(name.symbol)};
    QMutexLocker lock(&mutex);
    known.insert(name.symbol, underlying);
    return {true, underlying};
}

struct TradierSent {
    QString id{};
    QString error{};
    bool unknown = false; // it may have been done
};

// Sends one trade request, never twice.
TradierSent trd_send(const BrokerCredentials& creds, const QString& method, const QString& path,
                     const TradierForm& form) {
    QUrlQuery query;
    for (const auto& [name, value] : form)
        query.addQueryItem(name, value);
    const QByteArray body = query.toString(QUrl::FullyEncoded).toUtf8();
    const auto resp = BrokerHttp::instance().send(
        method, trd_url(creds) + "/accounts/" + creds.user_id + "/orders" + path, body,
        body.isEmpty() ? QString() : QStringLiteral("application/x-www-form-urlencoded"), trd_headers(creds));
    trd_memory().order_sent(creds.user_id);
    const QJsonObject order = resp.json.value("order").toObject();
    const QString status = trd_text(order, "status");
    if (resp.success && (status == QLatin1String("ok") || status == QLatin1String("pending_cancel")))
        return {trd_text(order, "id")};
    const QString reasons = trd_errors(resp.json.value("errors"));
    if (resp.success ? reasons.isEmpty() : resp.status_code == 0 || resp.status_code >= 500)
        return {{},
                trd_error(resp) + ' ' +
                    trd_tr("It may have been done, outcome unknown: look at your orders before "
                           "you try again."),
                true};
    return {{}, reasons.isEmpty() ? trd_error(resp) : reasons};
}

// Sends a new order. `tag` comes back with it, so that one whose answer was lost can be found.
OrderPlaceResponse trd_place(const BrokerCredentials& creds, TradierForm form, const QString& tag) {
    form.append({"tag", tag});
    const TradierSent sent = trd_send(creds, QStringLiteral("POST"), {}, form);
    if (sent.unknown) {
        for (const QJsonValue& order : trd_book(creds, true).data.value_or(QJsonArray())) {
            if (trd_text(order.toObject(), "tag") == tag)
                return {true, trd_text(order.toObject(), "id")};
        }
    }
    return {!sent.id.isEmpty(), sent.id, sent.error};
}

// What is held of `symbol`, in Tradier's spelling; negative = sold short.
ApiResponse<double> trd_held(const BrokerCredentials& creds, const QString& symbol) {
    const auto rows = trd_book(creds, false, 0);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    double held = 0;
    for (const QJsonValue& row : *rows.data) {
        if (trd_text(row.toObject(), "symbol") == symbol)
            held += trd_number(row.toObject(), "quantity");
    }
    return {true, held};
}

// How long an order works; nothing, with the reason in `refusal`, where Tradier has no such order.
QString trd_duration(const UnifiedOrder& order, bool option, QString& refusal) {
    const QString validity = order.validity.trimmed().toUpper();
    const bool day = validity.isEmpty() || validity == QLatin1String("DAY");
    if (!day && validity != QLatin1String("GTC")) {
        refusal = trd_tr("Tradier takes orders only with the validity DAY or GTC.");
    } else if (order.amo) {
        const QString session =
            TradierBroker::extended_session(QDateTime::currentDateTimeUtc().toTimeZone(trd_new_york()).time());
        if (option || order.order_type != OrderType::Limit || !day)
            refusal =
                trd_tr("Outside regular hours Tradier takes only limit orders for shares, with the validity DAY.");
        else if (session.isEmpty())
            refusal = trd_tr("Tradier takes orders for the sessions outside regular hours only while they run: from "
                             "7:00 to 9:24 and from 16:00 to 19:55 in New York.");
        return session;
    } else if (!day && order.order_type == OrderType::Market) {
        refusal = trd_tr("Tradier takes market orders only for the day.");
    }
    return day ? QStringLiteral("day") : QStringLiteral("gtc");
}

// The order as Tradier wants it, or the reason why it cannot be placed.
ApiResponse<TradierForm> trd_form(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto refused = [](const QString& reason) { return ApiResponse<TradierForm>{false, std::nullopt, reason}; };
    const TradierName name = trd_name(order.symbol);
    QString refusal;
    const QString duration = trd_duration(order, name.option, refusal);
    if (!refusal.isEmpty())
        return refused(refusal);
    if (order.stop_loss > 0 || order.take_profit > 0)
        return refused(trd_tr("Tradier takes the stop-loss and target of an order only after it has filled."));
    if (order.quantity < 1 || order.quantity != std::floor(order.quantity))
        return refused(name.option ? trd_tr("Tradier trades whole contracts only.")
                                   : trd_tr("Tradier trades whole shares only."));
    if ((trd_has_limit(order.order_type) && order.price <= 0) ||
        (trd_has_stop(order.order_type) && order.stop_price <= 0))
        return refused(trd_tr("The order needs a price."));

    // Tradier wants to be told whether an order opens or closes a position.
    const auto held = trd_held(creds, name.symbol);
    if (!held.data)
        return refused(trd_tr("Tradier wants to know whether an order opens or closes a position, and your positions "
                              "could not be read: %1")
                           .arg(held.error));
    const double closable = order.side == OrderSide::Sell ? *held.data : -*held.data;
    if (closable <= 0 && order_only_closes(order))
        return refused(trd_tr("There is no position in %1 for this order to close.").arg(order.symbol));
    if (closable > 0 && order.quantity > closable)
        return refused(
            trd_tr("You hold %1 of %2. Tradier takes no order that closes a position and opens one the other "
                   "way: close it first.")
                .arg(*held.data)
                .arg(order.symbol));
    if (closable <= 0 && !name.option && order.side == OrderSide::Sell && duration == QLatin1String("gtc"))
        return refused(trd_tr("You do not hold %1, and Tradier takes short sales only for the day.").arg(order.symbol));

    const auto underlying = trd_underlying(creds, name);
    if (!underlying.data)
        return refused(underlying.error);
    TradierForm form{{"class", name.option ? "option" : "equity"}, {"symbol", *underlying.data}};
    if (name.option)
        form.append({"option_symbol", name.symbol});
    form.append({"side", trd_side(order.side, name.option, closable > 0)});
    form.append({"quantity", QString::number(order.quantity, 'f', 0)});
    form.append({"duration", duration});
    trd_add_terms(form, order.order_type, order.price, order.stop_price, name.option);
    return {true, form};
}

// ── Trigger orders ──────────────────────────────────────────────────────────

GttOrder trd_trigger_order(const QJsonObject& order) {
    static const QHash<QString, QString> kStates{
        {"filled", "triggered"}, {"cancelled", "cancelled"}, {"expired", "expired"}, {"rejected", "rejected"}};
    GttOrder gtt;
    gtt.gtt_id = trd_text(order, "id");
    gtt.created_at = trd_text(order, "create_date");
    gtt.updated_at = trd_text(order, "transaction_date");
    for (const TradierPart& part : trd_parts({order})) {
        const BrokerOrderInfo leg = trd_order(part.row);
        gtt.symbol = leg.symbol;
        const bool stop = leg.stop_price > 0;
        gtt.triggers.append({stop ? leg.stop_price : leg.price, leg.price, leg.quantity,
                             order_side_from_str(leg.side).value_or(OrderSide::Sell),
                             stop && leg.price <= 0 ? OrderType::Market : OrderType::Limit, ProductType::Margin});
        // The two end together, one filled and the other cancelled.
        const QString state = kStates.value(order_state(leg.status), QStringLiteral("active"));
        if (gtt.status.isEmpty() || state == QLatin1String("triggered") || state == QLatin1String("active"))
            gtt.status = gtt.status == QLatin1String("triggered") ? gtt.status : state;
    }
    gtt.type = gtt.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
    return gtt;
}

// The trigger orders of an account that are known to rest. One from an earlier day that is not in
// Tradier's list has to be asked for by its number.
QSet<QString> trd_resting_triggers(const QString& account, const QStringList& more = {}, const QStringList& over = {}) {
    static QMutex mutex;
    static QHash<QString, QSet<QString>> known;
    QMutexLocker lock(&mutex);
    QSet<QString>& ids = known[account];
    for (const QString& id : more)
        ids.insert(id);
    for (const QString& id : over)
        ids.remove(id);
    return ids;
}

// An order by its number; the list is that of the day.
ApiResponse<QJsonObject> trd_one(const BrokerCredentials& creds, const QString& id, int* status = nullptr) {
    const auto read =
        trd_read(creds, "/accounts/" + creds.user_id + "/orders/" + id + "?includeTags=true", "order", status);
    if (!read.data)
        return {false, std::nullopt, read.error};
    return {true, read.data->toObject()};
}

// ── Bars ────────────────────────────────────────────────────────────────────

// `bars` put together to longer ones, each of which begins where `start_of` says.
template <typename StartOf>
QVector<BrokerCandle> trd_longer(const QVector<BrokerCandle>& bars, StartOf start_of) {
    QVector<BrokerCandle> longer;
    for (const BrokerCandle& bar : bars) {
        const int64_t start = start_of(bar.timestamp);
        if (longer.isEmpty() || longer.last().timestamp != start) {
            longer.append(bar);
            longer.last().timestamp = start;
            continue;
        }
        BrokerCandle& last = longer.last();
        last.high = std::max(last.high, bar.high);
        last.low = std::min(last.low, bar.low);
        last.close = bar.close;
        last.volume += bar.volume;
    }
    return longer;
}

BrokerCandle trd_candle(const QJsonObject& row, int64_t start) {
    return {start,
            trd_number(row, "open"),
            trd_number(row, "high"),
            trd_number(row, "low"),
            trd_number(row, "close"),
            trd_number(row, "volume")};
}

// Bars of 1, 5 or 15 minutes of regular hours. Tradier keeps them for some weeks and gives out this
// many days at a time, so they are read from the newest backwards until there are no more.
ApiResponse<QVector<BrokerCandle>> trd_minutes(const BrokerCredentials& creds, const QString& name, int minutes,
                                               const QDate& from, const QDate& to) {
    const int days = minutes == 1 ? 20 : 40;
    QVector<BrokerCandle> bars;
    for (QDate end = to; end >= from; end = end.addDays(-days)) {
        const QDate start = std::max(from, end.addDays(1 - days));
        const QUrlQuery query{{"symbol", QString::fromLatin1(QUrl::toPercentEncoding(name))},
                              {"interval", QStringLiteral("%1min").arg(minutes)},
                              {"start", start.toString(Qt::ISODate) + " 09:30"},
                              {"end", end.toString(Qt::ISODate) + " 16:00"},
                              {"session_filter", "open"}};
        const auto read = trd_read(creds, "/markets/timesales?" + query.toString(QUrl::FullyEncoded), "series");
        if (!read.data)
            return {false, std::nullopt, read.error};
        QVector<BrokerCandle> part;
        for (const QJsonValue& row : trd_list(*read.data, "data"))
            part.append(trd_candle(row.toObject(), int64_t(trd_number(row.toObject(), "timestamp")) * 1000));
        if (part.isEmpty())
            break;
        bars = part + bars;
    }
    return {true, bars};
}

// Daily bars, the one of the running day included.
ApiResponse<QVector<BrokerCandle>> trd_days(const BrokerCredentials& creds, const QString& name, const QDate& from,
                                            const QDate& to) {
    const auto read = trd_read(creds,
                               QStringLiteral("/markets/history?symbol=%1&interval=daily&start=%2&end=%3")
                                   .arg(QString::fromLatin1(QUrl::toPercentEncoding(name)), from.toString(Qt::ISODate),
                                        to.toString(Qt::ISODate)),
                               "history");
    if (!read.data)
        return {false, std::nullopt, read.error};
    QVector<BrokerCandle> bars;
    for (const QJsonValue& row : trd_list(*read.data, "day")) {
        const QDate day = QDate::fromString(trd_text(row.toObject(), "date").left(10), Qt::ISODate);
        if (day.isValid())
            bars.append(trd_candle(row.toObject(), trd_midnight(day)));
    }
    const QJsonObject now = trd_quotes(creds, {name}).data.value_or(QHash<QString, QJsonObject>()).value(name);
    const QDate day = QDateTime::fromMSecsSinceEpoch(qint64(trd_number(now, "trade_date")), trd_new_york()).date();
    if (trd_number(now, "open") > 0 && day >= from && day <= to &&
        (bars.isEmpty() || bars.last().timestamp < trd_midnight(day))) {
        bars.append(trd_candle(now, trd_midnight(day)));
        bars.last().close = trd_number(now, "last");
    }
    return {true, bars};
}

} // namespace

QString TradierBroker::extended_session(const QTime& new_york_time) {
    if (new_york_time >= QTime(7, 0) && new_york_time < QTime(9, 24))
        return QStringLiteral("pre");
    if (new_york_time >= QTime(16, 0) && new_york_time < QTime(19, 55))
        return QStringLiteral("post");
    return {};
}

bool TradierBroker::is_paper_environment(const BrokerCredentials& creds) const {
    return trd_environment(creds) == QLatin1String("sandbox"); // where the token was accepted, or nowhere
}

QMap<QString, QString> TradierBroker::auth_headers(const BrokerCredentials& creds) const {
    return trd_headers(creds);
}

TokenExchangeResponse TradierBroker::exchange_token(const QString& api_key, const QString&, const QString&) {
    BrokerCredentials creds;
    creds.api_key = creds.access_token = api_key.trimmed();
    if (creds.api_key.isEmpty())
        return {.success = false, .error = trd_tr("Enter your access token.")};
    for (const char* environment : {"live", "sandbox"}) {
        creds.additional_data = QStringLiteral("{\"environment\":\"%1\"}").arg(QLatin1String(environment));
        const auto resp = BrokerHttp::instance().get(trd_url(creds) + "/user/profile", trd_headers(creds));
        if (resp.status_code == 401)
            continue; // a token of the other system, or of none
        if (!resp.success)
            return {.success = false, .error = trd_error(resp)};
        const QJsonArray accounts = trd_list(resp.json.value("profile"), "account");
        for (const QJsonValue& account : accounts) {
            const QString number = trd_text(account.toObject(), "account_number");
            if (number.isEmpty() || account.toObject().value("status") == QLatin1String("closed"))
                continue;
            return {.success = true,
                    .access_token = creds.access_token,
                    .user_id = number,
                    .additional_data = creds.additional_data};
        }
        return {.success = false, .error = trd_tr("There is no open account behind this token.")};
    }
    return {.success = false,
            .error = trd_tr("Tradier does not accept this token, neither for a live account nor for the sandbox.")};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse TradierBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const auto form = trd_form(creds, order);
    if (!form.data)
        return {false, {}, form.error};
    return trd_place(creds, *form.data, client_order_ref_for(order, 40));
}

ApiResponse<OrderMargin> TradierBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    auto form = trd_form(creds, order);
    if (!form.data)
        return {false, std::nullopt, form.error};
    form.data->prepend({"preview", "true"}); // checked and priced, not placed
    QUrlQuery query;
    for (const auto& [name, value] : std::as_const(*form.data))
        query.addQueryItem(name, value);
    const auto resp =
        BrokerHttp::instance().send(QStringLiteral("POST"), trd_url(creds) + "/accounts/" + creds.user_id + "/orders",
                                    query.toString(QUrl::FullyEncoded).toUtf8(),
                                    QStringLiteral("application/x-www-form-urlencoded"), trd_headers(creds));
    const QJsonObject preview = resp.json.value("order").toObject();
    if (!resp.success || !preview.contains("cost"))
        return {false, std::nullopt, trd_error(resp)};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = order.side == OrderSide::Buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = order.price;
    // A cash account has no margin: there it is the price of the whole.
    const double change = trd_number(preview, "margin_change");
    margin.total = change > 0 ? change : std::max(0.0, trd_number(preview, "cost"));
    return {true, margin};
}

OrderPlaceResponse TradierBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    if (!order_type_from_str(change.now.order_type))
        return {false, {}, trd_tr("This is an order for a combination: change it at Tradier.")};
    if (change.quantity != change.now.quantity)
        return {false, {}, trd_tr("Tradier cannot change the quantity of an order: cancel it and place a new one.")};
    if ((trd_has_limit(change.type) && change.price <= 0) || (trd_has_stop(change.type) && change.stop_price <= 0))
        return {false, {}, trd_tr("The order needs a price.")};
    TradierForm form;
    trd_add_terms(form, change.type, change.price, change.stop_price, trd_name(change.now.symbol).option);
    const TradierSent sent = trd_send(creds, QStringLiteral("PUT"), '/' + change.now.order_id, form);
    return {!sent.id.isEmpty(), sent.id, sent.error};
}

ApiResponse<QJsonObject> TradierBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const TradierSent sent = trd_send(creds, QStringLiteral("DELETE"), '/' + order_id, {});
    if (sent.id.isEmpty())
        return {false, std::nullopt, sent.error};
    return {true, QJsonObject{{"order_id", sent.id}}};
}

ApiResponse<CancelAllResult> TradierBroker::cancel_all_orders(const BrokerCredentials& creds) {
    const auto orders = trd_book(creds, true, 0);
    if (!orders.data)
        return {false, std::nullopt, orders.error};
    CancelAllResult result;
    QSet<QString> asked;
    for (const TradierPart& part : trd_parts(*orders.data)) {
        if (order_is_done(trd_order(part.row).status) || asked.contains(part.id))
            continue;
        asked.insert(part.id); // a combined order goes as a whole
        ++result.total_attempted;
        const auto cancelled = cancel_order(creds, part.id);
        if (cancelled.success)
            result.canceled_order_ids.append(part.id);
        else
            result.failed.append({part.id, cancelled.error});
    }
    return {true, result};
}

ApiResponse<QVector<BrokerOrderInfo>> TradierBroker::get_orders(const BrokerCredentials& creds) {
    static const QSet<QString> kPairs{"oco", "oto", "otoco"}; // each part is an order of its own
    const auto rows = trd_book(creds, true);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : *rows.data) {
        const QJsonObject order = row.toObject();
        if (!kPairs.contains(trd_text(order, "class"))) {
            orders.append(trd_order(order));
            continue;
        }
        for (const TradierPart& part : trd_parts({order}))
            orders.append(trd_order(part.row));
    }
    return {true, orders};
}

// Tradier lists no single executions, only what each order has filled and at what average. So an
// order is listed once it is over: before that its figures still change.
ApiResponse<QVector<BrokerFill>> TradierBroker::get_fills(const BrokerCredentials& creds) {
    const auto rows = trd_book(creds, true);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    QVector<BrokerFill> fills;
    for (const TradierPart& part : trd_parts(*rows.data)) {
        const BrokerOrderInfo order = trd_order(part.row);
        if (order.filled_qty <= 0 || !order_is_done(order.status))
            continue;
        BrokerFill fill;
        fill.order_id = order.order_id;
        fill.symbol = order.symbol;
        fill.side = order.side == QLatin1String("buy") ? OrderSide::Buy : OrderSide::Sell;
        fill.quantity = order.filled_qty;
        fill.price = order.avg_price;
        fill.timestamp = trd_moment(part.row, "transaction_date").toUTC().toString(Qt::ISODateWithMs);
        fills.append(fill);
    }
    return {true, fills};
}

// ── Positions and money ─────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> TradierBroker::get_positions(const BrokerCredentials& creds) {
    const auto rows = trd_book(creds, false);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    struct Traded {
        double bought = 0, sold = 0, paid = 0, received = 0;
    };
    const QDate today = trd_session_day(QDateTime::currentDateTimeUtc());
    const auto orders = trd_book(creds, true);
    QMap<QString, Traded> traded;
    for (const TradierPart& part : trd_parts(orders.data.value_or(QJsonArray()))) {
        const BrokerOrderInfo order = trd_order(part.row);
        if (order.filled_qty <= 0 || trd_session_day(trd_moment(part.row, "transaction_date")) != today)
            continue;
        Traded& sum = traded[trd_symbol_of(part.row)];
        const bool buy = order.side == QLatin1String("buy");
        (buy ? sum.bought : sum.sold) += order.filled_qty;
        (buy ? sum.paid : sum.received) += order.filled_qty * order.avg_price;
    }

    // The positions come without a price.
    QStringList names = traded.keys();
    for (const QJsonValue& row : *rows.data)
        names.append(trd_text(row.toObject(), "symbol"));
    const auto quotes = trd_quotes(creds, names).data.value_or(QHash<QString, QJsonObject>());
    const auto start_row = [&quotes](const QString& name) {
        const QJsonObject quote = quotes.value(name);
        const bool option = trd_name(name).option;
        BrokerPosition position;
        position.symbol = trd_app_name(name);
        position.exchange = trd_exchange(trd_text(quote, "exch"), option);
        const double size = trd_number(quote, "contract_size");
        position.multiplier = !option ? 1.0 : size > 0 ? size : 100.0; // a contract is for so many shares
        position.ltp = trd_number(quote, "last");
        return position;
    };

    QVector<BrokerPosition> positions;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        const QString name = trd_text(row, "symbol");
        const double quantity = trd_number(row, "quantity");
        if (quantity == 0)
            continue;
        BrokerPosition position = start_row(name);
        position.quantity = quantity;
        position.side = quantity > 0 ? "LONG" : "SHORT";
        // What an option cost has the shares of a contract in it, its price has not.
        position.avg_price = std::abs(trd_number(row, "cost_basis") / quantity) / position.multiplier;
        const Traded sum = traded.take(name);
        if (position.ltp > 0) {
            position.pnl = gain_per_point(position) * (position.ltp - position.avg_price);
            if (position.avg_price > 0)
                position.pnl_pct = (position.ltp / position.avg_price - 1.0) * (quantity > 0 ? 100.0 : -100.0);
            const double close = trd_number(quotes.value(name), "prevclose");
            const double carried = quantity - sum.bought + sum.sold;
            if (orders.data && (close > 0 || std::abs(carried) < 1e-9))
                position.day_pnl =
                    position.multiplier * day_result(sum.paid, sum.received, quantity, position.ltp, carried, close);
        }
        positions.append(position);
    }
    // What was closed today is no position any more, but its result is part of the day.
    for (auto it = traded.cbegin(); it != traded.cend(); ++it) {
        const double carried = it->sold - it->bought;
        const double close = trd_number(quotes.value(it.key()), "prevclose");
        if (std::abs(carried) > 1e-9 && close <= 0)
            continue; // held since before today at a price nobody tells: its result is not known
        BrokerPosition position = start_row(it.key());
        position.pnl = position.multiplier * day_result(it->paid, it->received, 0, 0, carried, close);
        position.day_pnl = position.pnl;
        positions.append(position);
    }
    return {true, positions};
}

// Shares held for long are positions as well, and counted there.
ApiResponse<QVector<BrokerHolding>> TradierBroker::get_holdings(const BrokerCredentials&) {
    return {true, QVector<BrokerHolding>()};
}

ApiResponse<BrokerFunds> TradierBroker::get_funds(const BrokerCredentials& creds) {
    const auto read = trd_read(creds, "/accounts/" + creds.user_id + "/balances", "balances");
    if (!read.data)
        return {false, std::nullopt, read.error};
    const QJsonObject balances = read.data->toObject();
    if (!balances.contains("total_equity"))
        return {false, std::nullopt, trd_tr("Tradier's answer could not be read.")};
    BrokerFunds funds;
    funds.total_balance = trd_number(balances, "total_equity");
    funds.used_margin = trd_number(balances, "current_requirement");
    funds.collateral = trd_number(balances, "long_market_value");
    // One of these is there, depending on the kind of account.
    for (const char* kind : {"margin", "pdt"}) {
        if (balances.value(QLatin1String(kind)).isObject())
            funds.available_balance = trd_number(balances.value(QLatin1String(kind)).toObject(), "stock_buying_power");
    }
    if (balances.value("cash").isObject())
        funds.available_balance = trd_number(balances.value("cash").toObject(), "cash_available");
    funds.raw_data = balances;
    return {true, funds};
}

OrderPlaceResponse TradierBroker::close(const BrokerCredentials& creds, const BrokerPosition& position) {
    const TradierName name = trd_name(position.symbol);
    const OrderSide side = closing_side_for_position(position.side, position.quantity);
    const QString word = trd_side(side, name.option, true);
    const double quantity = std::floor(std::abs(position.quantity) + 1e-9);
    if (quantity < 1)
        return {false, {}, trd_tr("Tradier takes no orders for less than a share: sell this one at its website.")};
    const auto held = trd_held(creds, name.symbol);
    if (!held.data)
        return {false, {}, held.error};

    // What resting exit orders are to sell cannot be sold a second time.
    const auto in_the_way = [&]() {
        QMap<QString, double> orders;
        for (const TradierPart& part : trd_parts(trd_book(creds, true, 0).data.value_or(QJsonArray()))) {
            const BrokerOrderInfo order = trd_order(part.row);
            if (trd_symbol_of(part.row) == name.symbol && trd_text(part.row, "side") == word &&
                !order_is_done(order.status))
                orders[part.id] = std::max(orders.value(part.id), order.quantity - order.filled_qty);
        }
        return orders;
    };
    const QMap<QString, double> resting = in_the_way();
    double taken = 0;
    for (const double part : resting)
        taken += part;
    const double whole = std::floor(std::abs(*held.data) + 1e-9);
    const bool conflict = taken > 0 && taken + quantity > whole;
    if (conflict && quantity < whole)
        return {
            false,
            {},
            trd_tr("Orders for %1 of %2 are waiting to close this position already. Cancel them first, or close all "
                   "of it.")
                .arg(taken)
                .arg(position.symbol)};
    if (conflict) {
        for (auto it = resting.cbegin(); it != resting.cend(); ++it)
            cancel_order(creds, it.key());
        for (int tries = 0; tries < 8 && !in_the_way().isEmpty(); ++tries)
            QThread::msleep(250); // cancelling takes a moment
    }

    const auto underlying = trd_underlying(creds, name);
    OrderPlaceResponse closed{false, {}, underlying.error};
    if (underlying.data) {
        // Named as what it is: without the position Tradier refuses it instead of opening another.
        TradierForm form{{"class", name.option ? "option" : "equity"}, {"symbol", *underlying.data}};
        if (name.option)
            form.append({"option_symbol", name.symbol});
        form += TradierForm{{"side", word}, {"quantity", QString::number(quantity, 'f', 0)}, {"duration", "day"}};
        trd_add_terms(form, OrderType::Market, 0, 0, name.option);
        closed = trd_place(creds, form, make_client_order_ref(40));
    }
    if (closed.success && std::abs(position.quantity) - quantity > 1e-9)
        closed.note = trd_tr("%1 of a share is left: Tradier takes no orders for that here.")
                          .arg(std::abs(position.quantity) - quantity);
    if (!closed.success && conflict)
        closed.error += ' ' + trd_tr("Its exit orders were cancelled for this, so the position may be open without a "
                                     "stop: close it again or place a new one.");
    return closed;
}

// ── Trigger orders: exits that wait at Tradier until they are cancelled ─────

GttPlaceResponse TradierBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    if (order.triggers.isEmpty() || order.triggers.size() > 2)
        return {false, {}, trd_tr("A trigger order needs one or two prices.")};
    const TradierName name = trd_name(order.symbol);
    const GttTrigger& first = order.triggers.first();
    const GttTrigger& last = order.triggers.last();
    const bool pair = order.triggers.size() == 2;
    if (first.quantity < 1 || first.quantity != std::floor(first.quantity))
        return {false, {}, trd_tr("Tradier trades whole shares only.")};
    if (pair &&
        (first.side != last.side || first.quantity != last.quantity || first.trigger_price == last.trigger_price))
        return {false, {}, trd_tr("The stop and the target must be two exits for the same quantity.")};
    double price = pair ? (first.trigger_price + last.trigger_price) / 2.0 : order.last_price;
    if (price <= 0)
        price = trd_number(
            trd_quotes(creds, {name.symbol}).data.value_or(QHash<QString, QJsonObject>()).value(name.symbol), "last");
    if (price <= 0)
        return {false, {}, trd_tr("There is no price to tell which side of it the trigger is on.")};

    // An entry that has just filled may take a moment to become a position.
    ApiResponse<double> held;
    double closable = 0;
    for (int tries = 0; tries < 4; ++tries) {
        if (tries > 0)
            QThread::msleep(600);
        held = trd_held(creds, name.symbol);
        closable = first.side == OrderSide::Sell ? held.data.value_or(0) : -held.data.value_or(0);
        if (!held.data || closable >= first.quantity)
            break;
    }
    if (!held.data)
        return {false, {}, held.error};
    if (closable < first.quantity)
        return {false, {}, trd_tr("There is no position in %1 of this size for the order to close.").arg(order.symbol)};
    const auto underlying = trd_underlying(creds, name);
    if (!underlying.data)
        return {false, {}, underlying.error};

    TradierForm form{{"class", pair ? "oco" : name.option ? "option" : "equity"}, {"duration", "gtc"}};
    for (int i = 0; i < order.triggers.size(); ++i) {
        const GttTrigger& leg = order.triggers.at(i);
        const QString index = pair ? QStringLiteral("[%1]").arg(i) : QString();
        const bool stop = trigger_is_stop(leg, price);
        const bool limited = trigger_wants_limit(leg);
        form.append({"symbol" + index, *underlying.data});
        if (name.option)
            form.append({"option_symbol" + index, name.symbol});
        form.append({"side" + index, trd_side(leg.side, name.option, true)});
        form.append({"quantity" + index, QString::number(leg.quantity, 'f', 0)});
        const OrderType type = !stop ? OrderType::Limit : limited ? OrderType::StopLossLimit : OrderType::StopLoss;
        trd_add_terms(form, type, stop ? leg.limit_price : trigger_target_price(leg), leg.trigger_price, name.option,
                      index);
    }
    const OrderPlaceResponse placed = trd_place(creds, form, kTrdTriggerTag + make_client_order_ref(30));
    if (placed.success)
        trd_resting_triggers(creds.user_id, {placed.order_id});
    return {placed.success, placed.order_id, placed.error};
}

ApiResponse<GttOrder> TradierBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto order = trd_one(creds, gtt_id);
    if (!order.data)
        return {false, std::nullopt, order.error};
    return {true, trd_trigger_order(*order.data)};
}

ApiResponse<QVector<GttOrder>> TradierBroker::gtt_list(const BrokerCredentials& creds) {
    const auto rows = trd_book(creds, true);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    QMap<QString, GttOrder> orders;
    QStringList active, over;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        if (trd_text(row, "class") == QLatin1String("oco") || trd_text(row, "tag").startsWith(kTrdTriggerTag))
            orders.insert(trd_text(row, "id"), trd_trigger_order(row));
    }
    for (const QString& id : trd_resting_triggers(creds.user_id)) {
        if (orders.contains(id))
            continue;
        int status = 0;
        const auto order = trd_one(creds, id, &status);
        if (order.data)
            orders.insert(id, trd_trigger_order(*order.data));
        else if (status == 400 || status == 404)
            over.append(id); // Tradier does not know it any more
        else
            return {false, std::nullopt, order.error}; // "gone" would be a guess
    }
    for (const GttOrder& order : std::as_const(orders))
        (order.status == QLatin1String("active") ? active : over).append(order.gtt_id);
    trd_resting_triggers(creds.user_id, active, over);
    return {true, QVector<GttOrder>(orders.cbegin(), orders.cend())};
}

ApiResponse<GttOrder> TradierBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                                const GttOrder& updated) {
    const auto resting = trd_one(creds, gtt_id);
    if (!resting.data)
        return {false, std::nullopt, resting.error};
    QVector<TradierPart> parts = trd_parts({*resting.data});
    if (parts.size() != updated.triggers.size())
        return {false, std::nullopt,
                trd_tr("Tradier cannot add or take away a price: cancel the order and place a new "
                       "one.")};
    // The stop first: it is what protects.
    std::sort(parts.begin(), parts.end(), [](const TradierPart& a, const TradierPart& b) {
        return trd_number(a.row, "stop_price") > trd_number(b.row, "stop_price");
    });
    int changes = 0;
    for (const TradierPart& part : std::as_const(parts)) {
        const BrokerOrderInfo now = trd_order(part.row);
        const bool is_stop = now.stop_price > 0;
        GttTrigger leg = updated.triggers.first();
        if (parts.size() == 2 && trigger_is_stop(leg, updated.triggers.last().trigger_price) != is_stop)
            leg = updated.triggers.last();
        const OrderChange change{
            .now = now,
            .type = order_type_from_str(now.order_type).value_or(OrderType::Limit),
            .quantity = leg.quantity > 0 ? leg.quantity : now.quantity,
            .price = is_stop ? leg.limit_price : trigger_target_price(leg),
            .stop_price = is_stop ? leg.trigger_price : 0.0,
        };
        const OrderPlaceResponse changed = change_order(creds, change);
        if (!changed.success)
            return {false, std::nullopt,
                    changes == 0 ? changed.error
                                 : trd_tr("The stop was changed, the target was not: %1").arg(changed.error)};
        ++changes;
    }
    GttOrder order = updated;
    order.gtt_id = gtt_id;
    order.status = QStringLiteral("active");
    return {true, order};
}

ApiResponse<QJsonObject> TradierBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    return cancel_order(creds, gtt_id); // the two orders of a pair go together
}

// ── Market data ─────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> TradierBroker::get_quotes(const BrokerCredentials& creds,
                                                            const QVector<QString>& symbols) {
    QStringList names;
    for (const QString& symbol : symbols)
        names.append(trd_name(symbol).symbol);
    const auto rows = trd_quotes(creds, names);
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    const auto& row_of = *rows.data;
    QVector<BrokerQuote> quotes;
    for (qsizetype i = 0; i < symbols.size(); ++i) {
        BrokerQuote quote = trd_quote(row_of.value(names.at(i)));
        if (quote.ltp <= 0)
            continue; // unknown, or never traded
        quote.symbol = symbols.at(i);
        quotes.append(quote);
    }
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> TradierBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                              const QString& resolution, const QString& from_date,
                                                              const QString& to_date) {
    const QString name = trd_name(symbol).symbol;
    const int minutes = bar_minutes(resolution);
    const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(trd_new_york()).date();
    QDate to = QDate::fromString(to_date.left(10), Qt::ISODate);
    if (!to.isValid() || to > today)
        to = today;
    QDate from = QDate::fromString(from_date.left(10), Qt::ISODate);
    if (!from.isValid())
        from = to.addDays(minutes < 1440 ? -10 : -400);

    if (minutes == 1440 || minutes == kBarWeek || minutes == kBarMonth) {
        const auto first_day = [minutes](const QDate& day) {
            return minutes == kBarWeek    ? day.addDays(1 - day.dayOfWeek())
                   : minutes == kBarMonth ? QDate(day.year(), day.month(), 1)
                                          : day;
        };
        const auto days = trd_days(creds, name, first_day(from), to);
        if (!days.data || minutes == 1440)
            return days;
        return {true, trd_longer(*days.data, [&first_day](int64_t time) {
                    return trd_midnight(first_day(QDateTime::fromMSecsSinceEpoch(time, trd_new_york()).date()));
                })};
    }
    if (minutes < 1 || minutes > 390)
        return {false, std::nullopt, trd_tr("Tradier has no bars of %1.").arg(resolution)};
    // There are bars of 1, 5 and 15 minutes. Others are made of them and begin, as these do, with the
    // opening at half past nine.
    const int finer = minutes % 15 == 0 ? 15 : minutes % 5 == 0 ? 5 : 1;
    const auto bars = trd_minutes(creds, name, finer, from, to);
    if (!bars.data || finer == minutes)
        return bars;
    return {true, trd_longer(*bars.data, [minutes](int64_t time) {
                const QDate day = QDateTime::fromMSecsSinceEpoch(time, trd_new_york()).date();
                const int64_t opening = QDateTime(day, QTime(9, 30), trd_new_york()).toMSecsSinceEpoch();
                const int64_t size = minutes * 60'000LL;
                return opening + (time - opening) / size * size;
            })};
}

ApiResponse<QVector<OptionChainEntry>> TradierBroker::get_option_chain(const BrokerCredentials& creds,
                                                                       const QString& underlying, const QString&,
                                                                       const QString& expiry, int strike_count) {
    const QString name = trd_name(underlying).symbol;
    const auto read = trd_read(creds,
                               QStringLiteral("/markets/options/chains?symbol=%1&expiration=%2&greeks=false")
                                   .arg(QString::fromLatin1(QUrl::toPercentEncoding(name)),
                                        QString::fromLatin1(QUrl::toPercentEncoding(expiry))),
                               "options");
    if (!read.data)
        return {false, std::nullopt, read.error};
    QMap<double, OptionChainEntry> strikes;
    for (const QJsonValue& value : trd_list(*read.data, "option")) {
        const QJsonObject row = value.toObject();
        const double strike = trd_number(row, "strike");
        if (strike <= 0)
            continue;
        OptionChainEntry& entry = strikes[strike];
        entry.strike_price = strike;
        const bool call = trd_text(row, "option_type") == QLatin1String("call");
        (call ? entry.ce_quote : entry.pe_quote) = trd_quote(row);
        (call ? entry.ce_symbol : entry.pe_symbol) = trd_text(row, "symbol");
    }
    if (strikes.isEmpty()) // a day on which none expire is no error to Tradier
        return {false, std::nullopt, trd_tr("There are no options of %1 that expire on %2.").arg(underlying, expiry)};
    const QVector<OptionChainEntry> chain(strikes.cbegin(), strikes.cend());
    if (strike_count <= 0 || chain.size() <= strike_count)
        return {true, chain};
    const double spot =
        trd_number(trd_quotes(creds, {name}).data.value_or(QHash<QString, QJsonObject>()).value(name), "last");
    return {true, slice_around_atm(chain, strike_count, spot)};
}

ApiResponse<QVector<MarketCalendarDay>> TradierBroker::get_calendar(const BrokerCredentials& creds,
                                                                    const QString& start, const QString& end) {
    const QDate from = QDate::fromString(start.left(10), Qt::ISODate);
    const QDate to = QDate::fromString(end.left(10), Qt::ISODate);
    QVector<MarketCalendarDay> days;
    for (QDate month(from.year(), from.month(), 1); month.isValid() && month <= to; month = month.addMonths(1)) {
        const auto read =
            trd_read(creds, QStringLiteral("/markets/calendar?month=%1&year=%2").arg(month.month()).arg(month.year()),
                     "calendar");
        if (!read.data)
            return {false, std::nullopt, read.error};
        for (const QJsonValue& value : trd_list(read.data->toObject().value("days"), "day")) {
            const QJsonObject row = value.toObject();
            const QString date = trd_text(row, "date");
            if (row.value("status") != QLatin1String("open") || date < from.toString(Qt::ISODate) ||
                date > to.toString(Qt::ISODate))
                continue;
            const QJsonObject hours = row.value("open").toObject();
            days.append({date, trd_text(hours, "start"), trd_text(hours, "end"),
                         trd_text(row.value("premarket").toObject(), "start"),
                         trd_text(row.value("postmarket").toObject(), "end")});
        }
    }
    return {true, days};
}

ApiResponse<MarketClock> TradierBroker::get_clock(const BrokerCredentials& creds) {
    const auto read = trd_read(creds, QStringLiteral("/markets/clock"), "clock");
    if (!read.data)
        return {false, std::nullopt, read.error};
    const QJsonObject row = read.data->toObject();
    MarketClock clock;
    clock.timestamp =
        QDateTime::fromSecsSinceEpoch(qint64(trd_number(row, "timestamp")), QTimeZone::UTC).toString(Qt::ISODate);
    clock.is_open = row.value("state") == QLatin1String("open");
    // Only the next change is told, which need not be the opening or the close.
    const QDateTime next(QDate::fromString(trd_text(row, "date"), Qt::ISODate),
                         QTime::fromString(trd_text(row, "next_change"), QStringLiteral("HH:mm")), trd_new_york());
    if (next.isValid() && clock.is_open)
        clock.next_close = next.toUTC().toString(Qt::ISODate);
    else if (next.isValid() && row.value("next_state") == QLatin1String("open"))
        clock.next_open = next.toUTC().toString(Qt::ISODate);
    return {true, clock};
}

} // namespace fincept::trading

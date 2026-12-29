// AlpacaBroker — Alpaca's Trading API (https://docs.alpaca.markets/us): US shares, options, coins.
//
// BrokerCredentials: api_key and api_secret are the key pair and go out with every request; they do
// not expire. access_token is the secret once more, user_id the account number, additional_data JSON
// {"environment": "live" | "paper"}.

#include "trading/brokers/alpaca/AlpacaBroker.h"

#include "core/logging/Logger.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/TriggerLegs.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimeZone>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

constexpr const char* kAlpacaTag = "AlpacaBroker";
const QString kAlpacaLive = QStringLiteral("https://api.alpaca.markets");
const QString kAlpacaPaper = QStringLiteral("https://paper-api.alpaca.markets");
const QString kAlpacaData = QStringLiteral("https://data.alpaca.markets");
// The reference of exit orders placed as trigger orders starts with this: gtt_list() finds them by it.
const QString kAlpacaTriggerRef = QStringLiteral("fingtt");

QString alpaca_tr(const char* text) {
    return QCoreApplication::translate("AlpacaBroker", text);
}

// ── Instruments ─────────────────────────────────────────────────────────────

enum class AlpacaAsset { Share, Option, Coin };

struct AlpacaInstrument {
    QString name; // as Alpaca writes it: "BRK.B", "AAPL250117C00200000", "BTC/USD"
    AlpacaAsset asset = AlpacaAsset::Share;
};

// Callers may put an exchange in front ("NASDAQ:AAPL") or use Yahoo's names ("BRK-B", "BTC-USD").
AlpacaInstrument alpaca_instrument(const QString& symbol) {
    static const QRegularExpression kOption(QStringLiteral("^[A-Z][A-Z0-9]{0,5}\\d{6}[CP]\\d{8}$"));
    static const QRegularExpression kYahooCoin(QStringLiteral("^([A-Z0-9]+)-(USD[TC]?)$"));
    QString name = symbol.section(QLatin1Char(':'), -1).trimmed().toUpper();
    const QString packed = QString(name).remove(QLatin1Char(' ')); // "AAPL  250117C00200000"
    if (kOption.match(packed).hasMatch())
        return {packed, AlpacaAsset::Option};
    name.replace(kYahooCoin, QStringLiteral("\\1/\\2"));
    if (name.contains(QLatin1Char('/')))
        return {name, AlpacaAsset::Coin};
    return {name.replace(QLatin1Char('-'), QLatin1Char('.')), AlpacaAsset::Share};
}

// The positions and executions of a coin have no slash in its name: "BTCUSD". A share has no more
// than five letters, so nothing else looks like that.
QString alpaca_held_name(const QString& symbol) {
    static const QRegularExpression kPair(QStringLiteral("^([A-Z0-9]+?)(USD[TC]?|BTC)$"));
    return symbol.size() > 5 ? QString(symbol).replace(kPair, QStringLiteral("\\1/\\2")) : symbol;
}

QString alpaca_exchange(const QString& name) {
    static const QHash<QString, QString> kNames{{"", "US"}, // options trade on all of them
                                                {"NYSEARCA", "ARCA"},
                                                {"ERSX", "CRYPTO"},
                                                {"CRXL", "CRYPTO"},
                                                {"COIN", "CRYPTO"}};
    return kNames.value(name, name);
}

// ── Numbers and times ───────────────────────────────────────────────────────

// Numbers come as text in one answer and as numbers in the next.
double alpaca_number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toDouble();
}

// Plain digits without padding, never "1e+06".
QString alpaca_decimal(double value, int decimals) {
    QString text = QString::number(value, 'f', decimals);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0')))
            text.chop(1);
        if (text.endsWith(QLatin1Char('.')))
            text.chop(1);
    }
    return text;
}

QString alpaca_quantity(double quantity) {
    return alpaca_decimal(quantity, 9);
}

// A finer price is refused: a cent from $1 up and for options, a hundredth of a cent below. Every
// coin has a step of its own, with nine decimals at most.
QString alpaca_price(double price, AlpacaAsset asset) {
    return alpaca_decimal(price, asset == AlpacaAsset::Coin ? 9 : asset == AlpacaAsset::Share && price < 1.0 ? 4 : 2);
}

// RFC 3339 with up to nine decimals of a second, of which Qt reads three.
QDateTime alpaca_moment(const QString& text) {
    static const QRegularExpression kFiner(QStringLiteral("(\\.\\d{3})\\d+"));
    return QDateTime::fromString(QString(text).replace(kFiner, QStringLiteral("\\1")), Qt::ISODateWithMs);
}

QString alpaca_iso(const QDateTime& time) {
    return time.isValid() ? time.toUTC().toString(Qt::ISODateWithMs) : QString();
}

// Shares and options keep New York's days, coins UTC's.
QTimeZone alpaca_zone(AlpacaAsset asset) {
    static const QTimeZone kNewYork("America/New_York");
    return asset == AlpacaAsset::Coin ? QTimeZone::utc() : kNewYork;
}

QDate alpaca_day(const QDateTime& time, AlpacaAsset asset) {
    return time.toTimeZone(alpaca_zone(asset)).date();
}

QDate alpaca_today(AlpacaAsset asset) {
    return alpaca_day(QDateTime::currentDateTimeUtc(), asset);
}

// ── Requests and answers ────────────────────────────────────────────────────

QMap<QString, QString> alpaca_headers(const BrokerCredentials& creds) {
    return {{"APCA-API-KEY-ID", creds.api_key},
            {"APCA-API-SECRET-KEY", creds.api_secret},
            {"Accept", "application/json"}};
}

// "?a=1&b=2" of the fields that have a value.
QString alpaca_query(const QVector<QPair<QString, QString>>& fields) {
    QString query;
    for (const auto& [name, value] : fields) {
        if (!value.isEmpty())
            query += (query.isEmpty() ? QLatin1Char('?') : QLatin1Char('&')) + name + QLatin1Char('=') +
                     QString::fromLatin1(QUrl::toPercentEncoding(value, ",:/"));
    }
    return query;
}

// Alpaca's reason. HTTP 403 is mostly a refused order or a missing data subscription; only what is
// certainly about the keys may end the session.
QString alpaca_error(const BrokerHttpResponse& resp) {
    QString text = resp.json.value("message").toString();
    if (text.isEmpty())
        text = resp.error.isEmpty() ? alpaca_tr("Alpaca gave no answer.") : resp.error;
    const int code = resp.json.value("code").toInt();
    const bool keys_refused =
        resp.status_code == 401 || code == 40110000 ||
        text.contains(QLatin1String("access key verification failed"), Qt::CaseInsensitive) ||
        (resp.status_code == 403 && code == 0 && text.startsWith(QLatin1String("forbidden"), Qt::CaseInsensitive));
    return keys_refused ? QStringLiteral("[TOKEN_EXPIRED] ") + text : text;
}

// A list. An answer that is none is an error: an empty list would say that nothing is held.
ApiResponse<QJsonArray> alpaca_rows(const BrokerHttpResponse& resp) {
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    const QJsonDocument answer = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (!answer.isArray())
        return {false, std::nullopt, alpaca_tr("Alpaca's answer could not be read.")};
    return {true, answer.array()};
}

QString alpaca_outcome_unknown() {
    return alpaca_tr("Alpaca gave no order number, outcome unknown: look at your orders before you try again.");
}

// ── Orders ──────────────────────────────────────────────────────────────────

bool alpaca_has_limit(OrderType type) {
    return type == OrderType::Limit || type == OrderType::StopLossLimit;
}

bool alpaca_has_stop(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

QString alpaca_order_type(OrderType type) {
    switch (type) {
        case OrderType::Market:
            return QStringLiteral("market");
        case OrderType::Limit:
            return QStringLiteral("limit");
        case OrderType::StopLoss:
            return QStringLiteral("stop");
        case OrderType::StopLossLimit:
            return QStringLiteral("stop_limit");
    }
    return {};
}

// How long an order works; empty, with the reason in `refusal`, when Alpaca does not have it so.
QString alpaca_time_in_force(const UnifiedOrder& order, AlpacaAsset asset, bool fraction, QString& refusal) {
    static const QSet<QString> kKnown{"day", "gtc", "ioc", "fok", "opg", "cls"};
    const QString validity = order.validity.trimmed().toLower();
    const QString tif = validity.isEmpty() ? QStringLiteral("day") : validity;
    if (!kKnown.contains(tif)) {
        refusal = alpaca_tr("Alpaca has no orders with the validity %1.").arg(validity.toUpper());
        return {};
    }
    const bool market = order.order_type == OrderType::Market;
    const bool lasting = tif == QLatin1String("day") || tif == QLatin1String("gtc");
    if (asset == AlpacaAsset::Coin) {
        if (market && lasting)
            return QStringLiteral("gtc"); // it fills at once, whatever its validity
        if (tif == QLatin1String("gtc") || (tif == QLatin1String("ioc") && !alpaca_has_stop(order.order_type)))
            return tif;
        refusal = alpaca_tr("Coins trade around the clock, and Alpaca keeps no such order for them: choose GTC.");
        return {};
    }
    if (fraction) {
        if (tif == QLatin1String("day") || (market && lasting))
            return QStringLiteral("day");
        refusal = alpaca_tr("Alpaca takes a fraction of a share only in a day order. Choose DAY or whole shares.");
        return {};
    }
    if (!lasting && (asset == AlpacaAsset::Option || order.amo || alpaca_has_stop(order.order_type))) {
        refusal = alpaca_tr("Alpaca takes this kind of order only with the validity DAY or GTC.");
        return {};
    }
    if (order.amo && asset == AlpacaAsset::Option && tif != QLatin1String("day")) {
        refusal = alpaca_tr("Outside regular hours Alpaca takes orders for options only with the validity DAY.");
        return {};
    }
    // A stop and target last as long as the entry. That one fills at once here, so they can stay.
    if (market && lasting && (order.stop_loss > 0 || order.take_profit > 0))
        return QStringLiteral("gtc");
    return tif;
}

// Why the stop-loss and target of `order` cannot go with it; empty when they can.
QString alpaca_exits_refusal(const UnifiedOrder& order, AlpacaAsset asset, bool fraction, const QString& tif) {
    if (asset != AlpacaAsset::Share)
        return alpaca_tr("Alpaca attaches a stop-loss or target only to orders for shares. Place this order without "
                         "them and protect the position once it is filled.");
    if (fraction)
        return alpaca_tr("Alpaca attaches a stop-loss or target only to orders for whole shares.");
    if (tif != QLatin1String("day") && tif != QLatin1String("gtc"))
        return alpaca_tr("Alpaca attaches a stop-loss or target only to orders with the validity DAY or GTC.");
    const bool buy = order.side == OrderSide::Buy;
    const double sign = buy ? 1.0 : -1.0;
    if (order.stop_loss > 0 && order.take_profit > 0 && (order.take_profit - order.stop_loss) * sign <= 0)
        return buy ? alpaca_tr("The target of a buy order must be above its stop-loss.")
                   : alpaca_tr("The target of a sell order must be below its stop-loss.");
    if (!alpaca_has_limit(order.order_type))
        return {}; // Alpaca checks them against the price it finds
    if (order.stop_loss > 0 && (order.price - order.stop_loss) * sign < 0.01 - 1e-9)
        return buy ? alpaca_tr("The stop-loss of a buy order must be at least a cent below its limit price.")
                   : alpaca_tr("The stop-loss of a sell order must be at least a cent above its limit price.");
    if (order.take_profit > 0 && (order.take_profit - order.price) * sign <= 0)
        return buy ? alpaca_tr("The target of a buy order must be above its limit price.")
                   : alpaca_tr("The target of a sell order must be below its limit price.");
    return {};
}

// `order` for /v2/orders; empty, with the reason in `refusal`, when Alpaca takes no such order.
QJsonObject alpaca_order_form(const UnifiedOrder& order, QString& refusal) {
    const auto [name, asset] = alpaca_instrument(order.symbol);
    const QString quantity = alpaca_quantity(order.quantity);
    const bool fraction = quantity.contains(QLatin1Char('.'));
    const bool exits = order.stop_loss > 0 || order.take_profit > 0;
    const bool extended = order.amo && asset != AlpacaAsset::Coin; // coins trade around the clock anyway

    if (name.isEmpty() || quantity.toDouble() <= 0)
        refusal = alpaca_tr("The order needs a symbol and a quantity.");
    else if (alpaca_has_limit(order.order_type) && order.price <= 0)
        refusal = alpaca_tr("The order needs a limit price.");
    else if (alpaca_has_stop(order.order_type) && order.stop_price <= 0)
        refusal = alpaca_tr("The order needs a trigger price.");
    else if (asset == AlpacaAsset::Option && fraction)
        refusal = alpaca_tr("Option contracts are traded whole.");
    else if (asset == AlpacaAsset::Coin && order.order_type == OrderType::StopLoss)
        refusal = alpaca_tr("Alpaca has no stop orders without a limit for coins: use a stop-limit order.");
    else if (extended && order.order_type != OrderType::Limit)
        refusal = alpaca_tr("Before and after regular hours Alpaca takes only limit orders.");
    else if (extended && exits)
        refusal = alpaca_tr("Alpaca attaches no stop-loss or target to an order for extended hours.");
    else if (!exits &&
             (order.product_type == ProductType::BracketOrder || order.product_type == ProductType::CoverOrder))
        refusal = alpaca_tr("A bracket order needs a stop-loss or a target.");
    if (!refusal.isEmpty())
        return {};
    const QString tif = alpaca_time_in_force(order, asset, fraction, refusal);
    if (refusal.isEmpty() && exits)
        refusal = alpaca_exits_refusal(order, asset, fraction, tif);
    if (!refusal.isEmpty())
        return {};

    QJsonObject form{{"symbol", name},
                     {"qty", quantity},
                     {"side", order_side_str(order.side)},
                     {"type", alpaca_order_type(order.order_type)},
                     {"time_in_force", tif},
                     {"client_order_id", client_order_ref_for(order, 48)}};
    if (alpaca_has_limit(order.order_type))
        form["limit_price"] = alpaca_price(order.price, asset);
    if (alpaca_has_stop(order.order_type))
        form["stop_price"] = alpaca_price(order.stop_price, asset);
    if (extended)
        form["extended_hours"] = true;
    if (exits)
        form["order_class"] = order.stop_loss > 0 && order.take_profit > 0 ? "bracket" : "oto";
    if (order.take_profit > 0)
        form["take_profit"] = QJsonObject{{"limit_price", alpaca_price(order.take_profit, asset)}};
    if (order.stop_loss > 0)
        form["stop_loss"] = QJsonObject{{"stop_price", alpaca_price(order.stop_loss, asset)}};
    return form;
}

// Alpaca's word for an order's state in ours, and what the user should know about it.
QString alpaca_order_state(const QJsonObject& row, bool stop, QString& note) {
    static const QHash<QString, QString> kFinal{{"filled", "filled"},
                                                {"canceled", "cancelled"},
                                                {"replaced", "cancelled"},
                                                {"rejected", "rejected"},
                                                {"expired", "expired"}};
    static const QSet<QString> kNotOut{"accepted", "pending_new", "accepted_for_bidding", "pending_review", "held"};
    const QString word = row.value("status").toString();
    const double filled = alpaca_number(row, "filled_qty");

    if (word == QLatin1String("replaced"))
        note = alpaca_tr("Changed: the order goes on as %1.").arg(row.value("replaced_by").toString());
    else if (word == QLatin1String("held"))
        note = alpaca_tr("Waits for the order it belongs to.");
    else if (word == QLatin1String("pending_cancel"))
        note = alpaca_tr("Is being cancelled.");
    else if (word == QLatin1String("pending_replace"))
        note = alpaca_tr("Is being changed.");
    else if (word == QLatin1String("done_for_day"))
        note = alpaca_tr("Rests until the next trading day.");
    else if (word == QLatin1String("suspended"))
        note = alpaca_tr("Suspended: it cannot trade at the moment.");
    const QString reason = row.value("broker_reason").toString();
    if (!reason.isEmpty())
        note = alpaca_tr("Placed by Alpaca: %1").arg(QString(reason).replace(QLatin1Char('_'), QLatin1Char(' ')));

    if (kFinal.contains(word))
        return kFinal.value(word);
    if (word == QLatin1String("calculated") && filled > 0 && filled >= alpaca_number(row, "qty"))
        return QStringLiteral("filled");
    if (filled > 0)
        return QStringLiteral("partial");
    // The stop of a bracket stays "held" while its target rests at the exchange.
    if (stop && (word == QLatin1String("new") || word == QLatin1String("held")))
        return QStringLiteral("trigger_pending");
    return kNotOut.contains(word) ? QStringLiteral("pending") : QStringLiteral("open");
}

BrokerOrderInfo alpaca_order(const QJsonObject& row) {
    BrokerOrderInfo order;
    order.order_id = row.value("id").toString();
    order.symbol = alpaca_held_name(row.value("symbol").toString());
    if (order.symbol.isEmpty()) { // options in one order, placed elsewhere
        QStringList legs;
        for (const QJsonValue& leg : row.value("legs").toArray())
            legs.append(leg.toObject().value("symbol").toString());
        order.symbol = legs.join(QStringLiteral(" + "));
    }
    if (row.value("asset_class").toString() == QLatin1String("crypto"))
        order.exchange = QStringLiteral("CRYPTO");
    order.side = row.value("side").toString();
    const QString type = row.value("type").toString();
    const auto known = order_type_from_str(type);
    order.order_type = known ? QString::fromLatin1(order_type_str(*known)) : type; // "trailing_stop"
    order.product_type = row.value("time_in_force").toString().toUpper();
    if (row.value("extended_hours").toBool())
        order.product_type += QStringLiteral(" EXT");
    order.quantity = alpaca_number(row, "qty");
    order.price = alpaca_number(row, "limit_price");
    order.trigger_price = order.stop_price = alpaca_number(row, "stop_price");
    order.filled_qty = alpaca_number(row, "filled_qty");
    order.avg_price = alpaca_number(row, "filled_avg_price");
    order.status = alpaca_order_state(row, order.stop_price > 0, order.message);
    if (order.quantity <= 0 && alpaca_number(row, "notional") > 0) { // for an amount of money
        order.quantity = order.filled_qty;
        order.message = alpaca_tr("For %1 USD").arg(alpaca_decimal(alpaca_number(row, "notional"), 2));
    }
    order.timestamp = alpaca_iso(alpaca_moment(row.value("submitted_at").toString()));
    return order;
}

// ── Trigger orders ──────────────────────────────────────────────────────────

GttTrigger alpaca_leg(const QJsonObject& row) {
    GttTrigger leg;
    leg.limit_price = alpaca_number(row, "limit_price");
    leg.trigger_price = alpaca_number(row, "stop_price");
    leg.order_type = leg.limit_price > 0 ? OrderType::Limit : OrderType::Market;
    if (leg.trigger_price <= 0)
        leg.trigger_price = leg.limit_price; // the target
    leg.quantity = alpaca_number(row, "qty");
    leg.side = row.value("side").toString() == QLatin1String("buy") ? OrderSide::Buy : OrderSide::Sell;
    return leg;
}

// An exit order and the one it cancels, if any. One that was changed goes on under a new number.
QVector<QJsonObject> alpaca_pair(const QJsonObject& row) {
    QVector<QJsonObject> rows{row};
    for (const QJsonValue& leg : row.value("legs").toArray())
        rows.append(leg.toObject());
    rows.removeIf([](const QJsonObject& leg) { return leg.value("status").toString() == QLatin1String("replaced"); });
    return rows;
}

GttOrder alpaca_trigger_order(const QJsonObject& row) {
    GttOrder order;
    order.gtt_id = row.value("id").toString();
    order.symbol = row.value("symbol").toString();
    order.created_at = alpaca_iso(alpaca_moment(row.value("submitted_at").toString()));
    order.updated_at = alpaca_iso(alpaca_moment(row.value("updated_at").toString()));
    const QVector<QJsonObject> rows = alpaca_pair(row);
    order.type = rows.size() > 1 ? GttOrderType::OCO : GttOrderType::Single;
    int over = 0;
    bool filled = false;
    bool expired = false;
    for (const QJsonObject& leg : rows) {
        order.triggers.append(alpaca_leg(leg));
        const QString state = alpaca_order(leg).status;
        over += order_is_done(state) ? 1 : 0;
        filled = filled || state == QLatin1String("filled");
        expired = expired || state == QLatin1String("expired");
    }
    order.status = filled ? "triggered" : over < rows.size() ? "active" : expired ? "expired" : "cancelled";
    return order;
}

// ── Market data ─────────────────────────────────────────────────────────────

QString alpaca_data_url(AlpacaAsset asset, const char* what) {
    const QString path = asset == AlpacaAsset::Share    ? QStringLiteral("/v2/stocks/")
                         : asset == AlpacaAsset::Option ? QStringLiteral("/v1beta1/options/")
                                                        : QStringLiteral("/v1beta3/crypto/us/");
    return kAlpacaData + path + QLatin1String(what);
}

// Without Alpaca's data subscription an account sees the tape of all exchanges ("sip") 15 minutes
// late, and live only the trades on IEX, a few percent of them. Asked anew every hour: a
// subscription can change.
bool alpaca_sees_live_tape(const BrokerCredentials& creds) {
    struct Answer {
        bool live = false;
        qint64 at = 0;
    };
    static QMutex mutex;
    static QHash<QString, Answer> answers; // by API key
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    {
        QMutexLocker lock(&mutex);
        const auto known = answers.constFind(creds.api_key);
        if (known != answers.cend() && now - known->at < 3600)
            return known->live;
    }
    const auto resp = BrokerHttp::instance().get(alpaca_data_url(AlpacaAsset::Share, "trades/latest") +
                                                     alpaca_query({{"symbols", "SPY"}, {"feed", "sip"}}),
                                                 alpaca_headers(creds));
    if (resp.success || resp.status_code == 403) { // anything else is no answer to the question
        QMutexLocker lock(&mutex);
        answers.insert(creds.api_key, {resp.success, now});
    }
    return resp.success;
}

// Names Alpaca called invalid today. One of them fails a request for a hundred others.
bool alpaca_is_unknown(const QString& name, bool remember = false) {
    static QMutex mutex;
    static QHash<QString, QDate> unknown;
    const QDate today = QDate::currentDate();
    QMutexLocker lock(&mutex);
    if (remember)
        unknown.insert(name, today);
    return unknown.value(name) == today;
}

const QString kAlpacaUnknown = QStringLiteral("invalid symbol: ");

// Snapshots by name. A name Alpaca does not know is taken off `names`, and the rest asked for again.
std::optional<QJsonObject> alpaca_snapshots(const BrokerCredentials& creds, AlpacaAsset asset, QStringList& names,
                                            const QString& feed, QString& error) {
    for (int tries = 0; tries < 40 && !names.isEmpty(); ++tries) {
        const auto resp =
            BrokerHttp::instance().get(alpaca_data_url(asset, "snapshots") +
                                           alpaca_query({{"symbols", names.join(QLatin1Char(','))}, {"feed", feed}}),
                                       alpaca_headers(creds));
        if (resp.success)
            return resp.json.contains("snapshots") ? resp.json.value("snapshots").toObject() : resp.json;
        error = alpaca_error(resp);
        const QString named = error.section(kAlpacaUnknown, 1); // "BTCUSD does not match ^[A-Z]+…"
        const auto bad = std::find_if(names.cbegin(), names.cend(), [&named](const QString& name) {
            return named == name || named.startsWith(name + QLatin1Char(' '));
        });
        if (bad == names.cend())
            break;
        alpaca_is_unknown(*bad, true);
        names.erase(bad);
    }
    return std::nullopt;
}

// A quote from the live snapshot of an instrument and, for an account without the live tape, the
// late one of all exchanges: the price is the newer trade, the day's figures and the previous close
// are those of the whole market. The layout is the same for shares, options and coins.
BrokerQuote alpaca_quote(const QJsonObject& live, const QJsonObject& late, AlpacaAsset asset) {
    BrokerQuote quote;
    const QJsonObject book = live.value("latestQuote").toObject();
    quote.bid = book.value("bp").toDouble();
    quote.ask = book.value("ap").toDouble();
    quote.bid_size = book.value("bs").toDouble();
    quote.ask_size = book.value("as").toDouble();
    QDateTime traded;
    for (const QJsonObject& snapshot : {live, late}) {
        const QJsonObject trade = snapshot.value("latestTrade").toObject();
        const QDateTime time = alpaca_moment(trade.value("t").toString());
        if (trade.value("p").toDouble() > 0 && time.isValid() && (!traded.isValid() || time > traded)) {
            quote.ltp = trade.value("p").toDouble();
            traded = time;
        }
    }
    if (quote.ltp <= 0 && quote.bid > 0 && quote.ask > 0) {
        quote.ltp = (quote.bid + quote.ask) / 2.0;
        traded = alpaca_moment(book.value("t").toString());
    }
    if (traded.isValid())
        quote.timestamp = traded.toMSecsSinceEpoch();

    // "dailyBar" is the last session's until this one has its first trade, so the bars say by their
    // dates which is today's and which closed before.
    const QDate today = alpaca_day(traded, asset);
    QDate closed;
    for (const QJsonObject& snapshot : {late, live}) {
        for (const char* name : {"dailyBar", "prevDailyBar"}) {
            const QJsonObject bar = snapshot.value(QLatin1String(name)).toObject();
            const QDate day = alpaca_day(alpaca_moment(bar.value("t").toString()), asset);
            if (!day.isValid() || !today.isValid() || day > today)
                continue;
            if (day == today) {
                if (quote.open <= 0) {
                    quote.open = bar.value("o").toDouble();
                    quote.volume = bar.value("v").toDouble();
                }
                quote.high = std::max(quote.high, bar.value("h").toDouble());
                quote.low = quote.low > 0 ? std::min(quote.low, bar.value("l").toDouble()) : bar.value("l").toDouble();
            } else if (!closed.isValid() || day > closed) {
                closed = day;
                quote.close = bar.value("c").toDouble();
            }
        }
    }
    if (quote.close > 0 && quote.ltp > 0) {
        quote.change = quote.ltp - quote.close;
        quote.change_pct = quote.change / quote.close * 100.0;
    }
    if (asset == AlpacaAsset::Coin)
        quote.exchange = QStringLiteral("CRYPTO");
    return quote;
}

struct AlpacaTimeframe {
    QString name;       // empty: Alpaca has none like it
    qint64 span_ms = 0; // 0 for days and longer
    int usual_days = 0; // what to show when nobody says from when
};

// The app's resolution: "5", "5m", "60", "1h", "240", "D", "1D", "1w", "M" ("1m" is a minute, "1M" a month).
AlpacaTimeframe alpaca_timeframe(const QString& resolution) {
    static const QRegularExpression kForm(QStringLiteral("^(\\d*)([A-Za-z]*)$"));
    const auto form = kForm.match(resolution.trimmed());
    const int count = form.captured(1).isEmpty() ? 1 : form.captured(1).toInt();
    const QString unit = form.captured(2) == QLatin1String("M") ? QStringLiteral("month") : form.captured(2).toLower();
    if (!form.hasMatch() || count <= 0 || resolution.trimmed().isEmpty())
        return {};
    if (unit == QLatin1String("d") || unit == QLatin1String("day"))
        return count == 1 ? AlpacaTimeframe{"1Day", 0, 400} : AlpacaTimeframe{};
    if (unit == QLatin1String("w") || unit == QLatin1String("week"))
        return count == 1 ? AlpacaTimeframe{"1Week", 0, 5 * 366} : AlpacaTimeframe{};
    if (unit == QLatin1String("month") || unit == QLatin1String("mo"))
        return QSet<int>{1, 2, 3, 4, 6, 12}.contains(count)
                   ? AlpacaTimeframe{QString::number(count) + "Month", 0, 10 * 366}
                   : AlpacaTimeframe{};
    int minutes = 0;
    if (unit.isEmpty() || unit == QLatin1String("m") || unit == QLatin1String("min"))
        minutes = count;
    else if (unit == QLatin1String("h") || unit == QLatin1String("hour"))
        minutes = count * 60;
    if (minutes == 24 * 60)
        return {"1Day", 0, 400};
    const qint64 span = minutes * 60000LL;
    if (minutes > 0 && minutes < 60)
        return {QString::number(minutes) + "Min", span, minutes <= 5 ? 5 : 10};
    if (minutes > 0 && minutes % 60 == 0 && minutes < 24 * 60)
        return {QString::number(minutes / 60) + "Hour", span, 30};
    return {};
}

// All pages of an instrument's bars, oldest first; nothing, with the reason, when one fails.
std::optional<QVector<BrokerCandle>> alpaca_bars(const BrokerCredentials& creds, const AlpacaInstrument& inst,
                                                 const QString& timeframe, const QString& feed, const QDateTime& start,
                                                 const QDateTime& end, QString& error) {
    QVector<BrokerCandle> bars;
    QString page;
    for (;;) {
        const auto resp = BrokerHttp::instance().get(
            alpaca_data_url(inst.asset, "bars") +
                alpaca_query({{"symbols", inst.name},
                              {"timeframe", timeframe},
                              {"start", start.toUTC().toString(Qt::ISODate)},
                              {"end", end.isValid() ? end.toUTC().toString(Qt::ISODate) : QString()},
                              {"limit", "10000"},
                              {"sort", "asc"},
                              {"adjustment", inst.asset == AlpacaAsset::Share ? "split" : ""},
                              {"feed", feed},
                              {"page_token", page}}),
            alpaca_headers(creds));
        if (!resp.success) {
            error = alpaca_error(resp);
            return std::nullopt;
        }
        const QJsonArray rows = resp.json.value("bars").toObject().value(inst.name).toArray();
        for (const QJsonValue& value : rows) {
            const QJsonObject row = value.toObject();
            const QDateTime time = alpaca_moment(row.value("t").toString());
            if (time.isValid())
                bars.append({time.toMSecsSinceEpoch(), row.value("o").toDouble(), row.value("h").toDouble(),
                             row.value("l").toDouble(), row.value("c").toDouble(), row.value("v").toDouble()});
        }
        const QString next = resp.json.value("next_page_token").toString();
        if (next.isEmpty() || next == page)
            return bars;
        page = next;
    }
}

// Continues `bars` of `span_ms` with minute bars, in step with the last one.
void alpaca_continue_bars(QVector<BrokerCandle>& bars, const QVector<BrokerCandle>& minutes, qint64 span_ms) {
    for (const BrokerCandle& minute : minutes) {
        const qint64 base = bars.isEmpty() ? 0 : bars.last().timestamp;
        if (minute.timestamp < base)
            continue;
        const qint64 start = base + (minute.timestamp - base) / span_ms * span_ms;
        if (bars.isEmpty() || start > base) {
            bars.append(minute);
            bars.last().timestamp = start;
            continue;
        }
        BrokerCandle& bar = bars.last();
        bar.high = std::max(bar.high, minute.high);
        bar.low = std::min(bar.low, minute.low);
        bar.close = minute.close;
        bar.volume += minute.volume;
    }
}

QStringList alpaca_words(const QJsonValue& codes) {
    if (codes.isString())
        return {codes.toString()};
    QStringList words;
    for (const QJsonValue& code : codes.toArray())
        words.append(code.toString());
    return words;
}

} // namespace

// ── Account and session ─────────────────────────────────────────────────────

namespace {

// "live", "paper", or empty when it is not known. Older logins stored the bare word.
QString alpaca_environment(const BrokerCredentials& creds) {
    const QJsonDocument stored = QJsonDocument::fromJson(creds.additional_data.toUtf8());
    const QString word =
        stored.isObject() ? stored.object().value("environment").toString() : creds.additional_data.trimmed();
    return word == QLatin1String("live") || word == QLatin1String("paper") ? word : QString();
}

bool alpaca_is_key(const BrokerCredentials& creds, const char* prefix) {
    return creds.api_key.startsWith(QLatin1String(prefix), Qt::CaseInsensitive);
}

} // namespace

// The host the keys belong to. PK* are paper keys and never go to the live one, whatever is stored.
QString AlpacaBroker::trading_url(const BrokerCredentials& creds) {
    const QString environment = alpaca_environment(creds);
    const bool live = environment == QLatin1String("live") || (environment.isEmpty() && alpaca_is_key(creds, "AK"));
    return live && !alpaca_is_key(creds, "PK") ? kAlpacaLive : kAlpacaPaper;
}

// A PAPER-mode order may reach Alpaca only for credentials positively identified as paper: a PK*
// key not marked live, or keys that signed in at paper-api and are not AK* live keys. Every set
// that is true here goes to paper-api (trading_url).
bool AlpacaBroker::is_paper_environment(const BrokerCredentials& creds) const {
    const QString environment = alpaca_environment(creds);
    if (creds.api_key.isEmpty() || environment == QLatin1String("live") || alpaca_is_key(creds, "AK"))
        return false;
    return alpaca_is_key(creds, "PK") || environment == QLatin1String("paper");
}

ProductType AlpacaBroker::product_from_wire(const QString&) const {
    return ProductType::Margin;
}

QMap<QString, QString> AlpacaBroker::auth_headers(const BrokerCredentials& creds) const {
    return alpaca_headers(creds);
}

// There is no login: the account answers to the right keys. Their prefix tells the environment; for
// others `auth_code` is what the user chose, and the other one is tried after it.
TokenExchangeResponse AlpacaBroker::exchange_token(const QString& api_key, const QString& api_secret,
                                                   const QString& auth_code) {
    BrokerCredentials creds;
    creds.api_key = api_key.trimmed();
    creds.api_secret = api_secret.trimmed();
    QStringList environments{"paper", "live"};
    if (alpaca_is_key(creds, "PK"))
        environments = QStringList{"paper"};
    else if (alpaca_is_key(creds, "AK"))
        environments = QStringList{"live"};
    else if (auth_code == QLatin1String("live"))
        environments = QStringList{"live", "paper"};

    QString error;
    for (const QString& environment : std::as_const(environments)) {
        const auto resp = BrokerHttp::instance().get(
            (environment == QLatin1String("live") ? kAlpacaLive : kAlpacaPaper) + "/v2/account", alpaca_headers(creds));
        if (resp.success) {
            const QJsonObject extra{{"environment", environment}};
            return {.success = true,
                    .access_token = creds.api_secret,
                    .user_id = resp.json.value("account_number").toString(),
                    .additional_data = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact))};
        }
        if (error.isEmpty())
            error = alpaca_error(resp).remove(QStringLiteral("[TOKEN_EXPIRED] "));
        if (resp.status_code == 0) // no answer, so nothing about the keys
            return {.success = false, .error = alpaca_tr("Alpaca could not be reached: %1").arg(error)};
    }
    LOG_WARN(kAlpacaTag, logf("Broker sign-in failed", {{"broker", "alpaca"}, {"error", error}}));
    return {.success = false,
            .error = alpaca_tr("Alpaca did not accept this key ID and secret key (%1). A live account and a paper "
                               "account have different keys.")
                         .arg(error)};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse AlpacaBroker::send_order(const BrokerCredentials& creds, const QJsonObject& form) const {
    const QString url = trading_url(creds) + "/v2/orders";
    auto resp = BrokerHttp::instance().post_json(url, form, auth_headers(creds));
    const QString error = resp.success ? QString() : alpaca_error(resp);
    if (resp.status_code == 0 || error.contains(QLatin1String("client_order_id must be unique"))) {
        const auto known = BrokerHttp::instance().get(
            url + ":by_client_order_id" + alpaca_query({{"client_order_id", form.value("client_order_id").toString()}}),
            auth_headers(creds));
        if (known.success)
            resp = known;
    }
    if (!resp.success)
        return {false, {}, error};
    const QString id = resp.json.value("id").toString();
    return id.isEmpty() ? OrderPlaceResponse{false, {}, alpaca_outcome_unknown()} : OrderPlaceResponse{true, id};
}

OrderPlaceResponse AlpacaBroker::place_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    QString refusal;
    const QJsonObject form = alpaca_order_form(order, refusal);
    if (!refusal.isEmpty())
        return {false, {}, refusal};
    OrderPlaceResponse placed = send_order(creds, form);
    if (placed.success && form.contains("order_class") &&
        form.value("time_in_force").toString() == QLatin1String("day"))
        placed.note = alpaca_tr("The stop-loss and target end with the trading day, like the order itself. With GTC "
                                "they stay.");
    return placed;
}

// Alpaca cancels the order and puts a new one in its place, with a new number.
OrderPlaceResponse AlpacaBroker::change_order(const BrokerCredentials& creds, const OrderChange& change) {
    const BrokerOrderInfo& now = change.now;
    const AlpacaAsset asset = alpaca_instrument(now.symbol).asset;
    if (order_type_from_str(now.order_type) != change.type)
        return {false, {}, alpaca_tr("Alpaca cannot change the type of an order: cancel it and place a new one.")};

    if (change.quantity <= 0 || (alpaca_has_limit(change.type) && change.price <= 0) ||
        (alpaca_has_stop(change.type) && change.stop_price <= 0))
        return {false, {}, alpaca_tr("The order needs a quantity and its prices.")};

    QJsonObject form;
    const QString quantity = alpaca_quantity(change.quantity);
    if (const QString had = alpaca_quantity(now.quantity); quantity != had) {
        if (asset == AlpacaAsset::Share && (quantity + had).contains(QLatin1Char('.')))
            return {false,
                    {},
                    alpaca_tr("Alpaca cannot change the quantity of an order for a fraction of a share: "
                              "cancel it and place a new one.")};
        form["qty"] = quantity;
    }
    const auto put_price = [&form, asset](const char* key, double wanted, double had) {
        const QString text = alpaca_price(wanted, asset);
        if (text != alpaca_price(had, asset))
            form[QLatin1String(key)] = text;
    };
    if (alpaca_has_limit(change.type))
        put_price("limit_price", change.price, now.price);
    if (alpaca_has_stop(change.type))
        put_price("stop_price", change.stop_price, now.stop_price);
    if (form.isEmpty())
        return {true, now.order_id, {}, alpaca_tr("The order was like that already.")};

    const auto resp =
        BrokerHttp::instance().patch_json(trading_url(creds) + "/v2/orders/" + now.order_id, form, auth_headers(creds));
    if (!resp.success)
        return {false, {}, alpaca_error(resp)};
    const QString id = resp.json.value("id").toString();
    return id.isEmpty() ? OrderPlaceResponse{false, {}, alpaca_outcome_unknown()} : OrderPlaceResponse{true, id};
}

ApiResponse<QJsonObject> AlpacaBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto resp = BrokerHttp::instance().del(trading_url(creds) + "/v2/orders/" + order_id, auth_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    return {true, resp.json};
}

ApiResponse<QVector<BrokerOrderInfo>> AlpacaBroker::get_orders(const BrokerCredentials& creds) {
    constexpr qsizetype kNewest = 200;
    QVector<BrokerOrderInfo> orders;
    QSet<QString> listed;
    // The newest orders. When there are more, the open ones too: a GTC order can be 90 days old.
    for (const QString& part : {QStringLiteral("all&limit=%1").arg(kNewest), QStringLiteral("open&limit=500")}) {
        const auto rows = alpaca_rows(BrokerHttp::instance().get(
            trading_url(creds) + "/v2/orders?direction=desc&status=" + part, auth_headers(creds)));
        if (!rows.success || !rows.data)
            return {false, std::nullopt, rows.error};
        for (const QJsonValue& value : *rows.data) {
            const BrokerOrderInfo order = alpaca_order(value.toObject());
            if (!listed.contains(order.order_id))
                orders.append(order);
            listed.insert(order.order_id);
        }
        if (rows.data->size() < kNewest)
            break;
    }
    return {true, orders};
}

// The executions of today: New York's day for shares and options, the UTC day for coins.
ApiResponse<QVector<BrokerFill>> AlpacaBroker::get_fills(const BrokerCredentials& creds) {
    // Positions are read every few seconds and need these too, so only what is new is fetched.
    struct Day {
        QDate date;
        QString last_id;
        QVector<BrokerFill> fills;
    };
    static QMutex mutex;
    static QHash<QString, Day> days; // by API key
    const QDate today = alpaca_today(AlpacaAsset::Share);
    Day day;
    {
        QMutexLocker lock(&mutex);
        day = days.value(creds.api_key);
    }
    if (day.date != today)
        day = {today, {}, {}};
    constexpr int kPage = 100;
    for (;;) {
        // From midnight UTC on: New York's day begins some hours later.
        const auto rows = alpaca_rows(
            BrokerHttp::instance().get(trading_url(creds) + "/v2/account/activities/FILL" +
                                           alpaca_query({{"after", today.toString(Qt::ISODate) + "T00:00:00Z"},
                                                         {"direction", "asc"},
                                                         {"page_size", QString::number(kPage)},
                                                         {"page_token", day.last_id}}),
                                       auth_headers(creds)));
        if (!rows.success || !rows.data)
            return {false, std::nullopt, rows.error};
        const QString before = day.last_id;
        for (const QJsonValue& value : *rows.data) {
            const QJsonObject row = value.toObject();
            BrokerFill fill;
            fill.fill_id = row.value("id").toString();
            fill.order_id = row.value("order_id").toString();
            fill.symbol = alpaca_held_name(row.value("symbol").toString());
            if (alpaca_instrument(fill.symbol).asset == AlpacaAsset::Coin)
                fill.exchange = QStringLiteral("CRYPTO");
            fill.side = row.value("side").toString() == QLatin1String("buy") ? OrderSide::Buy : OrderSide::Sell;
            fill.quantity = alpaca_number(row, "qty");
            fill.price = alpaca_number(row, "price");
            fill.timestamp = alpaca_iso(alpaca_moment(row.value("transaction_time").toString()));
            day.last_id = fill.fill_id;
            day.fills.append(fill);
        }
        if (rows.data->size() < kPage || day.last_id == before)
            break;
    }
    {
        QMutexLocker lock(&mutex);
        Day& kept = days[creds.api_key];
        if (kept.date != day.date || kept.fills.size() < day.fills.size())
            kept = day;
    }
    day.fills.removeIf([](const BrokerFill& fill) {
        const AlpacaAsset asset = alpaca_instrument(fill.symbol).asset;
        return alpaca_day(alpaca_moment(fill.timestamp), asset) != alpaca_today(asset);
    });
    return {true, day.fills};
}

ApiResponse<CancelAllResult> AlpacaBroker::cancel_all_orders(const BrokerCredentials& creds) {
    const auto rows = alpaca_rows(BrokerHttp::instance().del(trading_url(creds) + "/v2/orders", auth_headers(creds)));
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    CancelAllResult result;
    for (const QJsonValue& value : *rows.data) { // each order with a status of its own
        const QString id = value.toObject().value("id").toString();
        const int status = value.toObject().value("status").toInt();
        ++result.total_attempted;
        if (status >= 200 && status < 300)
            result.canceled_order_ids.append(id);
        else
            result.failed.append({id, alpaca_tr("Alpaca could not cancel it (HTTP %1).").arg(status)});
    }
    return {true, result};
}

// ── Positions and money ─────────────────────────────────────────────────────

ApiResponse<QVector<BrokerPosition>> AlpacaBroker::get_positions(const BrokerCredentials& creds) {
    struct Traded {
        double bought = 0, sold = 0, paid = 0, received = 0;
    };
    // First, so that an execution in between is missing here and not in the positions.
    const auto fills = get_fills(creds);
    QMap<QString, Traded> traded;
    for (const BrokerFill& fill : fills.data.value_or(QVector<BrokerFill>())) {
        Traded& sum = traded[fill.symbol];
        (fill.side == OrderSide::Buy ? sum.bought : sum.sold) += fill.quantity;
        (fill.side == OrderSide::Buy ? sum.paid : sum.received) += fill.quantity * fill.price;
    }
    const auto units = [](const QString& symbol) {
        return alpaca_instrument(symbol).asset == AlpacaAsset::Option ? 100.0 : 1.0; // shares in a contract
    };

    const auto rows =
        alpaca_rows(BrokerHttp::instance().get(trading_url(creds) + "/v2/positions", auth_headers(creds)));
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    QVector<BrokerPosition> positions;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        BrokerPosition position;
        position.symbol = alpaca_held_name(row.value("symbol").toString());
        position.exchange = alpaca_exchange(row.value("exchange").toString());
        position.multiplier = units(position.symbol);
        position.side = row.value("side").toString();
        position.quantity = std::abs(alpaca_number(row, "qty")) * (position.side == QLatin1String("short") ? -1 : 1);
        position.avg_price = alpaca_number(row, "avg_entry_price");
        position.ltp = alpaca_number(row, "current_price");
        position.pnl = alpaca_number(row, "unrealized_pl");
        position.pnl_pct = alpaca_number(row, "unrealized_plpc") * 100.0;
        if (traded.contains(position.symbol)) {
            // Alpaca's own figure leaves out what was sold today.
            const Traded sum = traded.take(position.symbol);
            const double carried = position.quantity - sum.bought + sum.sold;
            position.day_pnl =
                units(position.symbol) * day_result(sum.paid, sum.received, position.quantity, position.ltp, carried,
                                                    alpaca_number(row, "lastday_price"));
        } else if (fills.success) {
            position.day_pnl = alpaca_number(row, "unrealized_intraday_pl");
        }
        positions.append(position);
    }

    // What was closed today is no position any more, but its result is part of the day.
    QVector<QString> carried_over;
    for (auto it = traded.cbegin(); it != traded.cend(); ++it) {
        if (alpaca_quantity(it->bought) != alpaca_quantity(it->sold))
            carried_over.append(it.key());
    }
    QHash<QString, double> last_close;
    if (!carried_over.isEmpty()) {
        for (const BrokerQuote& quote : get_quotes(creds, carried_over).data.value_or(QVector<BrokerQuote>()))
            last_close.insert(quote.symbol, quote.close);
    }
    for (auto it = traded.cbegin(); it != traded.cend(); ++it) {
        const double close = last_close.value(it.key());
        if (carried_over.contains(it.key()) && close <= 0)
            continue; // held since before today at a price nobody tells: its result is not known
        BrokerPosition position;
        position.symbol = it.key();
        position.multiplier = units(it.key());
        position.pnl = units(it.key()) * day_result(it->paid, it->received, 0, 0, it->sold - it->bought, close);
        position.day_pnl = position.pnl;
        positions.append(position);
    }
    return {true, positions};
}

// Shares held for long are positions as well, and counted there.
ApiResponse<QVector<BrokerHolding>> AlpacaBroker::get_holdings(const BrokerCredentials&) {
    return {true, QVector<BrokerHolding>()};
}

ApiResponse<BrokerFunds> AlpacaBroker::get_funds(const BrokerCredentials& creds) {
    const auto resp = BrokerHttp::instance().get(trading_url(creds) + "/v2/account", auth_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    if (!resp.json.contains("equity"))
        return {false, std::nullopt, alpaca_tr("Alpaca's answer could not be read.")};
    BrokerFunds funds;
    funds.total_balance = alpaca_number(resp.json, "equity");
    funds.available_balance = alpaca_number(resp.json, "buying_power");
    funds.used_margin = alpaca_number(resp.json, "initial_margin");
    funds.collateral = alpaca_number(resp.json, "long_market_value");
    funds.raw_data = resp.json;
    return {true, funds};
}

OrderPlaceResponse AlpacaBroker::close(const BrokerCredentials& creds, const BrokerPosition& position) {
    auto& http = BrokerHttp::instance();
    const QString name = alpaca_instrument(position.symbol).name.remove(QLatin1Char('/'));
    const QString url = trading_url(creds) + "/v2/positions/" + QString::fromLatin1(QUrl::toPercentEncoding(name)) +
                        "?qty=" + alpaca_quantity(std::abs(position.quantity)); // without it, all there is
    auto resp = http.del(url, auth_headers(creds));

    // Shares that resting exit orders are to sell cannot be sold a second time. Those orders go
    // with the position.
    int withdrawn = 0;
    if (alpaca_number(resp.json, "held_for_orders") > 0) {
        const QString closing = order_side_str(closing_side_for_position(position.side, position.quantity));
        const auto open = alpaca_rows(
            http.get(trading_url(creds) + "/v2/orders?status=open&limit=500&symbols=" + name, auth_headers(creds)));
        for (const QJsonValue& value : open.data.value_or(QJsonArray())) {
            const BrokerOrderInfo order = alpaca_order(value.toObject());
            if (order.side == closing && cancel_order(creds, order.order_id).success)
                ++withdrawn;
        }
        for (int tries = 0; tries < 12 && alpaca_number(resp.json, "held_for_orders") > 0; ++tries) {
            QThread::msleep(250); // cancelling takes a moment
            resp = http.del(url, auth_headers(creds));
        }
    }
    const QString id = resp.json.value("id").toString();
    if (resp.success && !id.isEmpty())
        return {true, id};
    QString error = resp.success ? alpaca_outcome_unknown() : alpaca_error(resp);
    if (withdrawn > 0)
        error += QLatin1Char(' ') + alpaca_tr("Its exit orders were cancelled for this, so the position may be open "
                                              "without a stop: close it again or place a new one.");
    return {false, {}, error};
}

// ── Trigger orders: exits that wait at Alpaca until they are cancelled ──────

GttPlaceResponse AlpacaBroker::gtt_place(const BrokerCredentials& creds, const GttOrder& order) {
    const auto [name, asset] = alpaca_instrument(order.symbol);
    if (order.triggers.isEmpty() || order.triggers.size() > 2)
        return {false, {}, alpaca_tr("A trigger order needs one or two prices.")};
    GttTrigger stop = order.triggers.first();
    GttTrigger target = order.triggers.last();
    const QString reference = kAlpacaTriggerRef + make_client_order_ref(40);

    if (order.triggers.size() == 1) {
        double last = order.last_price;
        if (last <= 0)
            last = get_quotes(creds, {order.symbol}).data.value_or(QVector<BrokerQuote>()).value(0).ltp;
        if (last <= 0)
            return {false, {}, alpaca_tr("There is no price to tell which side of it the trigger is on.")};
        UnifiedOrder exit;
        exit.symbol = order.symbol;
        exit.side = stop.side;
        exit.quantity = stop.quantity;
        exit.validity = QStringLiteral("GTC");
        exit.client_order_id = reference;
        if (trigger_is_stop(stop, last)) {
            exit.order_type = trigger_wants_limit(stop) ? OrderType::StopLossLimit : OrderType::StopLoss;
            exit.stop_price = stop.trigger_price;
            exit.price = trigger_wants_limit(stop) ? stop.limit_price : 0.0;
        } else {
            exit.order_type = OrderType::Limit;
            exit.price = trigger_target_price(target);
        }
        const OrderPlaceResponse placed = place_order(creds, exit);
        return {placed.success, placed.order_id, placed.error};
    }

    if (trigger_is_stop(target, stop.trigger_price))
        std::swap(stop, target);
    const QString quantity = alpaca_quantity(stop.quantity);
    if (asset != AlpacaAsset::Share || quantity.contains(QLatin1Char('.')))
        return {false, {}, alpaca_tr("Alpaca lets a stop and a target cancel each other only for whole shares.")};
    if (stop.side != target.side || quantity != alpaca_quantity(target.quantity) ||
        stop.trigger_price == target.trigger_price)
        return {false, {}, alpaca_tr("The stop and the target must be two exits for the same quantity.")};
    QJsonObject stop_leg{{"stop_price", alpaca_price(stop.trigger_price, asset)}};
    if (trigger_wants_limit(stop))
        stop_leg["limit_price"] = alpaca_price(stop.limit_price, asset);
    const OrderPlaceResponse placed = send_order(
        creds, {{"symbol", name},
                {"qty", quantity},
                {"side", order_side_str(stop.side)},
                {"type", "limit"},
                {"time_in_force", "gtc"},
                {"order_class", "oco"},
                {"take_profit", QJsonObject{{"limit_price", alpaca_price(trigger_target_price(target), asset)}}},
                {"stop_loss", stop_leg},
                {"client_order_id", reference}});
    return {placed.success, placed.order_id, placed.error};
}

ApiResponse<GttOrder> AlpacaBroker::gtt_get(const BrokerCredentials& creds, const QString& gtt_id) {
    const auto resp =
        BrokerHttp::instance().get(trading_url(creds) + "/v2/orders/" + gtt_id + "?nested=true", auth_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    return {true, alpaca_trigger_order(resp.json)};
}

ApiResponse<QVector<GttOrder>> AlpacaBroker::gtt_list(const BrokerCredentials& creds) {
    QMap<QString, QJsonObject> rows;
    QSet<QString> legs;
    // Also what ended lately: an exit that has filled must not look like one that has vanished.
    for (const char* state : {"open", "closed"}) {
        const auto part = alpaca_rows(BrokerHttp::instance().get(
            trading_url(creds) + "/v2/orders?nested=true&limit=500&status=" + QLatin1String(state),
            auth_headers(creds)));
        if (!part.success)
            return {false, std::nullopt, part.error};
        for (const QJsonValue& value : *part.data) {
            const QJsonObject row = value.toObject();
            const bool ours = row.value("order_class").toString() == QLatin1String("oco") ||
                              row.value("client_order_id").toString().startsWith(kAlpacaTriggerRef);
            if (!ours || row.value("status").toString() == QLatin1String("replaced"))
                continue;
            rows.insert(row.value("id").toString(), row);
            for (const QJsonValue& leg : row.value("legs").toArray())
                legs.insert(leg.toObject().value("id").toString());
        }
    }
    QVector<GttOrder> orders;
    for (auto it = rows.cbegin(); it != rows.cend(); ++it) {
        if (!legs.contains(it.key()))
            orders.append(alpaca_trigger_order(*it));
    }
    return {true, orders};
}

ApiResponse<GttOrder> AlpacaBroker::gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                               const GttOrder& updated) {
    const auto resp =
        BrokerHttp::instance().get(trading_url(creds) + "/v2/orders/" + gtt_id + "?nested=true", auth_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    QVector<QJsonObject> rows = alpaca_pair(resp.json);
    if (rows.size() != updated.triggers.size())
        return {false, std::nullopt,
                alpaca_tr("Alpaca cannot add or take away a price: cancel the order and place a "
                          "new one.")};

    GttOrder changed_order = updated;
    changed_order.gtt_id = gtt_id;
    changed_order.status = QStringLiteral("active");
    int changes = 0;
    // The order whose number the pair goes by comes last: it gets a new one, which would be lost
    // if the other could not be changed after it.
    std::reverse(rows.begin(), rows.end());
    for (const QJsonObject& row : std::as_const(rows)) {
        const BrokerOrderInfo now = alpaca_order(row);
        // The updated leg of the same kind: a stop is the one the price reaches by going against
        // the position.
        const bool is_stop = now.stop_price > 0;
        GttTrigger leg = updated.triggers.first();
        if (rows.size() == 2 && trigger_is_stop(leg, updated.triggers.last().trigger_price) != is_stop)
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
                                 : alpaca_tr("One price was changed, the other was not: %1").arg(changed.error)};
        ++changes;
        if (now.order_id == gtt_id)
            changed_order.gtt_id = changed.order_id;
    }
    return {true, changed_order};
}

// The two orders of a pair end together.
ApiResponse<QJsonObject> AlpacaBroker::gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) {
    return cancel_order(creds, gtt_id);
}

// ── Market data ─────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> AlpacaBroker::get_quotes(const BrokerCredentials& creds,
                                                           const QVector<QString>& symbols) {
    QString error;
    QMap<AlpacaAsset, QStringList> names;
    QHash<QString, QStringList> asked; // Alpaca's name → the caller's
    for (const QString& symbol : symbols) {
        const auto [name, asset] = alpaca_instrument(symbol);
        if (name.isEmpty())
            continue;
        if (alpaca_is_unknown(name)) {
            error = kAlpacaUnknown + name;
            continue;
        }
        if (!asked.contains(name))
            names[asset].append(name);
        asked[name].append(symbol);
    }

    QVector<BrokerQuote> quotes;
    bool answered = false;
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        const AlpacaAsset asset = it.key();
        const bool late_tape = asset == AlpacaAsset::Share && !alpaca_sees_live_tape(creds);
        for (qsizetype at = 0; at < it->size(); at += 100) {
            QStringList part = it->mid(at, 100);
            // Without a feed Alpaca takes the best one the account has.
            const auto live = alpaca_snapshots(creds, asset, part, late_tape ? "iex" : "", error);
            if (error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
                return {false, std::nullopt, error};
            if (!live)
                continue;
            answered = true;
            QJsonObject late;
            if (late_tape) {
                QString ignored; // then the figures are those of IEX alone
                late = alpaca_snapshots(creds, asset, part, "delayed_sip", ignored).value_or(QJsonObject());
            }
            for (const QString& name : std::as_const(part)) {
                BrokerQuote quote = alpaca_quote(live->value(name).toObject(), late.value(name).toObject(), asset);
                if (quote.ltp <= 0)
                    continue;
                for (const QString& symbol : asked.value(name)) {
                    quote.symbol = symbol;
                    quotes.append(quote);
                }
            }
        }
    }
    if (!answered && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> AlpacaBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                             const QString& resolution, const QString& from_date,
                                                             const QString& to_date) {
    const AlpacaInstrument inst = alpaca_instrument(symbol);
    const AlpacaTimeframe timeframe = alpaca_timeframe(resolution);
    if (timeframe.name.isEmpty())
        return {false, std::nullopt, alpaca_tr("Alpaca has no bars of %1.").arg(resolution)};

    const QTimeZone zone = alpaca_zone(inst.asset);
    const QDate today = alpaca_today(inst.asset);
    QDate from = QDate::fromString(from_date.left(10), Qt::ISODate);
    if (!from.isValid())
        from = today.addDays(-timeframe.usual_days);
    const QDateTime start(from, QTime(0, 0), zone);
    const QDate to = QDate::fromString(to_date.left(10), Qt::ISODate);
    QDateTime end; // invalid: until now
    if (to.isValid() && to < today)
        end = QDateTime(to.addDays(1), QTime(0, 0), zone).addSecs(-1);

    QString error;
    if (inst.asset != AlpacaAsset::Share || end.isValid() || alpaca_sees_live_tape(creds)) {
        const QString feed = inst.asset == AlpacaAsset::Share ? QStringLiteral("sip") : QString();
        const auto bars = alpaca_bars(creds, inst, timeframe.name, feed, start, end, error);
        return bars ? ApiResponse<QVector<BrokerCandle>>{true, *bars}
                    : ApiResponse<QVector<BrokerCandle>>{false, std::nullopt, error};
    }

    // All exchanges until 15 minutes ago (one more for a clock that is ahead), then IEX.
    const QDateTime late = QDateTime::currentDateTimeUtc().addSecs(-16LL * 60);
    std::optional<QVector<BrokerCandle>> bars = QVector<BrokerCandle>();
    if (start < late) {
        bars = alpaca_bars(creds, inst, timeframe.name, "sip", start, late, error);
        if (!bars) // that clock was further ahead: Alpaca knows best where the 15 minutes begin
            bars = alpaca_bars(creds, inst, timeframe.name, "sip", start, {}, error);
        if (!bars)
            return {false, std::nullopt, error};
    }
    if (timeframe.span_ms > 0) {
        const QDateTime next =
            bars->isEmpty() ? start : QDateTime::fromMSecsSinceEpoch(bars->last().timestamp + timeframe.span_ms);
        if (const auto minutes = alpaca_bars(creds, inst, "1Min", "iex", std::min(next, late), {}, error))
            alpaca_continue_bars(*bars, *minutes, timeframe.span_ms);
    }
    return {true, *bars};
}

// The newest `limit` trades since `start`, oldest first.
ApiResponse<QVector<BrokerTrade>> AlpacaBroker::get_historical_trades_single(const BrokerCredentials& creds,
                                                                             const QString& symbol,
                                                                             const QString& start, const QString& end,
                                                                             int limit) {
    const auto [name, asset] = alpaca_instrument(symbol);
    // East of New York the caller's day begins before the market's has.
    const QDateTime today(alpaca_today(asset), QTime(0, 0), alpaca_zone(asset));
    const QDateTime wanted = alpaca_moment(start);
    const QString feed = asset != AlpacaAsset::Share ? "" : alpaca_sees_live_tape(creds) ? "sip" : "iex";
    const auto resp = BrokerHttp::instance().get(
        alpaca_data_url(asset, "trades") +
            alpaca_query({{"symbols", name},
                          {"start", (wanted.isValid() ? std::min(wanted, today) : today).toUTC().toString(Qt::ISODate)},
                          {"end", end},
                          {"limit", QString::number(std::clamp(limit, 1, 10000))},
                          {"sort", "desc"},
                          {"feed", feed}}),
        alpaca_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    QVector<BrokerTrade> trades;
    for (const QJsonValue& value : resp.json.value("trades").toObject().value(name).toArray()) {
        const QJsonObject row = value.toObject();
        trades.append({symbol, row.value("p").toDouble(), row.value("s").toDouble(), row.value("x").toString(),
                       alpaca_iso(alpaca_moment(row.value("t").toString())), alpaca_words(row.value("c")),
                       row.value("z").toString()});
    }
    std::reverse(trades.begin(), trades.end());
    return {true, trades};
}

ApiResponse<QVector<BrokerAuction>> AlpacaBroker::get_historical_auctions_single(const BrokerCredentials& creds,
                                                                                 const QString& symbol,
                                                                                 const QString& start,
                                                                                 const QString& end) {
    const auto [name, asset] = alpaca_instrument(symbol);
    if (asset != AlpacaAsset::Share)
        return {false, std::nullopt, alpaca_tr("Only shares have opening and closing auctions.")};
    const auto resp = BrokerHttp::instance().get(alpaca_data_url(asset, "auctions") +
                                                     alpaca_query({{"symbols", name}, {"start", start}, {"end", end}}),
                                                 alpaca_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    QVector<BrokerAuction> auctions;
    for (const QJsonValue& value : resp.json.value("auctions").toObject().value(name).toArray()) {
        const QJsonObject row = value.toObject();
        BrokerAuction day;
        day.symbol = symbol;
        day.date = row.value("d").toString();
        for (const auto& [key, type] : {std::pair{"o", "O"}, std::pair{"c", "C"}}) {
            for (const QJsonValue& print : row.value(QLatin1String(key)).toArray()) {
                const QJsonObject p = print.toObject();
                day.entries.append({alpaca_iso(alpaca_moment(p.value("t").toString())), QString::fromLatin1(type),
                                    p.value("p").toDouble(), p.value("s").toDouble(), p.value("x").toString(),
                                    alpaca_words(p.value("c"))});
            }
        }
        if (!day.entries.isEmpty())
            auctions.append(day);
    }
    return {true, auctions};
}

ApiResponse<QVector<BrokerMetaEntry>> AlpacaBroker::get_condition_codes(const BrokerCredentials& creds,
                                                                        const QString& ticktype, const QString& tape) {
    const auto resp = BrokerHttp::instance().get(alpaca_data_url(AlpacaAsset::Share, "meta/conditions/") + ticktype +
                                                     alpaca_query({{"tape", tape}}),
                                                 alpaca_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    QVector<BrokerMetaEntry> codes;
    for (auto it = resp.json.constBegin(); it != resp.json.constEnd(); ++it)
        codes.append({it.key(), it.value().toString(), {}});
    return {true, codes};
}

ApiResponse<QVector<MarketCalendarDay>> AlpacaBroker::get_calendar(const BrokerCredentials& creds, const QString& start,
                                                                   const QString& end) {
    const auto rows = alpaca_rows(BrokerHttp::instance().get(
        trading_url(creds) + "/v2/calendar" + alpaca_query({{"start", start}, {"end", end}}), auth_headers(creds)));
    if (!rows.success)
        return {false, std::nullopt, rows.error};
    const auto clock_time = [](QString text) { // the sessions are written "0400", the market's hours "09:30"
        return text.size() == 4 ? text.insert(2, QLatin1Char(':')) : text;
    };
    QVector<MarketCalendarDay> days;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        days.append({row.value("date").toString(), clock_time(row.value("open").toString()),
                     clock_time(row.value("close").toString()), clock_time(row.value("session_open").toString()),
                     clock_time(row.value("session_close").toString())});
    }
    return {true, days};
}

ApiResponse<MarketClock> AlpacaBroker::get_clock(const BrokerCredentials& creds) {
    const auto resp = BrokerHttp::instance().get(trading_url(creds) + "/v2/clock", auth_headers(creds));
    if (!resp.success)
        return {false, std::nullopt, alpaca_error(resp)};
    if (!resp.json.contains("is_open"))
        return {false, std::nullopt, alpaca_tr("Alpaca's answer could not be read.")};
    return {true, MarketClock{resp.json.value("timestamp").toString(), resp.json.value("is_open").toBool(),
                              resp.json.value("next_open").toString(), resp.json.value("next_close").toString()}};
}

} // namespace fincept::trading

// TickerAllBroker — MetaTrader 5 through TickerAll (https://tickerall.com/docs), which holds the
// connection to the broker on its servers.
//
// BrokerCredentials: api_key is the user's key at TickerAll, access_token TickerAll's id of the
// account, user_id the MetaTrader login. additional_data is JSON {"server", "platform": "mt5",
// "account_type": "demo" | "live", "demo": whether the trading server calls it one}.

#include "trading/brokers/tickerall/TickerAllBroker.h"

#include "trading/brokers/AnswerMemory.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

#include <algorithm>

namespace fincept::trading {
namespace {

const QString kTlaApi = QStringLiteral("https://api.tickerall.com/v1");
constexpr qint64 kTlaDayMs = 86'400'000;

QString tla_tr(const char* text) {
    return QCoreApplication::translate("TickerAllBroker", text);
}

QString tla_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString(); // tickets come as text or as numbers
}

double tla_number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toDouble(); // null where the broker has no figure
}

QDateTime tla_moment(const QString& text) {
    return QDateTime::fromString(text, Qt::ISODateWithMs);
}

QString tla_iso(const QDateTime& time) {
    return time.isValid() ? time.toUTC().toString(Qt::ISODateWithMs) : QString();
}

QMap<QString, QString> tla_headers(const QString& api_key) {
    return {{"Authorization", "Bearer " + api_key}, {"Accept", "application/json"}};
}

QString tla_url(const BrokerCredentials& creds) {
    return kTlaApi + "/accounts/" + creds.access_token;
}

QString tla_not_connected() {
    return QStringLiteral("[TOKEN_EXPIRED] ") +
           tla_tr("TickerAll is not connected to your broker any more: sign in again with your MetaTrader password.");
}

QString tla_error(const BrokerHttpResponse& resp) {
    // {"error": {"code", "message"}}; the candles also say {"error": "invalid_range", "message"}
    const QJsonObject error = resp.json.value("error").toObject();
    const QString code = tla_text(error, "code");
    const QString text = tla_text(error.isEmpty() ? resp.json : error, "message");
    if (code == QLatin1String("BROKER_ACCOUNT_NOT_HOT"))
        return tla_not_connected();
    if (resp.status_code == 401 && code != QLatin1String("BROKER_AUTH_FAILED"))
        return QStringLiteral("[TOKEN_EXPIRED] ") + tla_tr("TickerAll does not accept the API key: check it at "
                                                           "tickerall.com.");
    return !text.isEmpty()         ? text
           : !resp.error.isEmpty() ? resp.error
                                   : tla_tr("TickerAll's answer could not be read.");
}

AnswerMemory& tla_memory() {
    static AnswerMemory memory;
    return memory;
}

// The answer to GET <account>`what`, from memory when it is younger than `keep_ms`.
ApiResponse<QJsonObject> tla_read(const BrokerCredentials& creds, const QString& what, qint64 keep_ms) {
    auto& memory = tla_memory();
    if (const auto known = memory.recall(creds.access_token, what, keep_ms))
        return {true, known->object()};
    const int sent = memory.orders_sent(creds.access_token);
    const auto resp = BrokerHttp::instance().get(tla_url(creds) + what, tla_headers(creds.api_key));
    if (!resp.success)
        return {false, std::nullopt, tla_error(resp)};
    memory.keep(creds.access_token, what, QJsonDocument(resp.json), sent);
    return {true, resp.json};
}

// The money, the positions and the resting orders come in one answer.
ApiResponse<QJsonObject> tla_account(const BrokerCredentials& creds) {
    auto& memory = tla_memory();
    const QString what = QStringLiteral("account");
    if (const auto known = memory.recall(creds.access_token, what, 2'000))
        return {true, known->object()};
    for (int tries = 0;; ++tries) {
        const int sent = memory.orders_sent(creds.access_token);
        const auto resp = BrokerHttp::instance().get(tla_url(creds), tla_headers(creds.api_key));
        if (!resp.success)
            return {false, std::nullopt, tla_error(resp)};
        if (resp.json.value("status") == QLatin1String("online") && resp.json.value("positions").isArray() &&
            resp.json.value("account").isObject()) {
            memory.keep(creds.access_token, what, QJsonDocument(resp.json), sent, true);
            return {true, resp.json};
        }
        if (!resp.json.value("hot").toBool())
            return {false, std::nullopt, tla_not_connected()};
        if (tries >= 2) // connected, but this answer came without the figures: the next one may have them
            return {false, std::nullopt, tla_tr("TickerAll could not read the account at the moment.")};
        QThread::msleep(400);
    }
}

// "deals" or "orders" since `start`, newest first.
ApiResponse<QJsonArray> tla_history(const BrokerCredentials& creds, const QString& what, const QDateTime& start) {
    auto& memory = tla_memory();
    if (const auto known = memory.recall_past(creds.access_token, what))
        return {true, known->array()};
    const int sent = memory.orders_sent(creds.access_token);
    QJsonArray rows;
    QString cursor;
    do {
        QUrlQuery query{{"from", tla_iso(start)}, {"limit", "5000"}, {"waitMs", "2000"}};
        if (!cursor.isEmpty())
            query.addQueryItem("cursor", QString::fromLatin1(QUrl::toPercentEncoding(cursor)));
        const auto resp = BrokerHttp::instance().get(
            tla_url(creds) + '/' + what + "-history?" + query.toString(QUrl::FullyEncoded), tla_headers(creds.api_key));
        if (!resp.success || !resp.json.value(what).isArray())
            return {false, std::nullopt, tla_error(resp)};
        for (const QJsonValue& row : resp.json.value(what).toArray())
            rows.append(row);
        // On a fresh connection the history may still be on its way: used, but not remembered.
        if (resp.json.value("coverage") == QLatin1String("partial"))
            return {true, rows};
        cursor = resp.json.value("hasMore").toBool() ? tla_text(resp.json, "nextCursor") : QString();
    } while (!cursor.isEmpty());
    memory.keep(creds.access_token, what, QJsonDocument(rows), sent);
    return {true, rows};
}

// ── Trades ──────────────────────────────────────────────────────────────────

struct TlaTraded {
    bool done = false;
    bool unknown = false; // it may have been done
    QJsonObject json{};
    QString error{};
};

// Sends one trade request, never twice: TickerAll does not remember the ones that ended without an
// answer, so that the same request with the same key would be a second order.
TlaTraded tla_trade(const BrokerCredentials& creds, const QString& method, const QString& path, const QJsonObject& form,
                    const QString& key = QUuid::createUuid().toString(QUuid::Id128)) {
    auto headers = tla_headers(creds.api_key);
    headers["Idempotency-Key"] = key;
    const QByteArray body = form.isEmpty() && method != QLatin1String("POST")
                                ? QByteArray()
                                : QJsonDocument(form).toJson(QJsonDocument::Compact);
    const auto resp = BrokerHttp::instance().send(
        method, tla_url(creds) + path, body, body.isEmpty() ? QString() : QStringLiteral("application/json"), headers);
    tla_memory().order_sent(creds.access_token);
    if (resp.success)
        return {true, false, resp.json, {}};
    const QString outcome = tla_text(resp.json.value("error").toObject(), "outcome");
    const bool unknown = outcome == QLatin1String("unknown") ||
                         (outcome.isEmpty() && (resp.status_code == 0 || resp.status_code >= 500));
    QString error = tla_error(resp);
    if (unknown)
        error += ' ' + tla_tr("It may have been done, outcome unknown: look at your orders and positions before you "
                              "try again.");
    return {false, unknown, resp.json, error};
}

OrderPlaceResponse tla_changed(const TlaTraded& sent, const QString& id) {
    return {sent.done, sent.done ? id : QString(), sent.error};
}

BrokerOrderInfo tla_open_order(const QJsonObject& row) {
    const QString kind = tla_text(row, "orderType");
    BrokerOrderInfo order;
    order.order_id = tla_text(row, "ticket");
    order.symbol = tla_text(row, "symbol");
    order.side = tla_text(row, "side").toLower();
    if (kind == QLatin1String("LIMIT")) {
        order.price = tla_number(row, "price");
    } else {
        order.stop_price = tla_number(row, "price");
        order.price = tla_number(row, "limitPrice");
    }
    order.order_type = QString::fromLatin1(order_type_str(kind == QLatin1String("LIMIT")  ? OrderType::Limit
                                                          : kind == QLatin1String("STOP") ? OrderType::StopLoss
                                                                                          : OrderType::StopLossLimit));
    order.trigger_price = order.stop_price;
    order.quantity = tla_number(row, "volume");
    order.status = order.stop_price > 0 ? "trigger_pending" : "open";
    order.timestamp = tla_iso(tla_moment(tla_text(row, "setTime")));
    return order;
}

BrokerOrderInfo tla_past_order(const QJsonObject& row) {
    static const QHash<QString, QString> kStates{{"FILLED", "filled"},
                                                 {"PARTIAL", "filled"},
                                                 {"CANCELED", "cancelled"},
                                                 {"REJECTED", "rejected"},
                                                 {"EXPIRED", "expired"}};
    BrokerOrderInfo order;
    order.order_id = tla_text(row, "orderTicket");
    order.symbol = tla_text(row, "symbol");
    order.side = tla_text(row, "side").toLower();
    order.quantity = tla_number(row, "volume");
    order.status = kStates.value(tla_text(row, "state"), QStringLiteral("cancelled"));
    if (const QString ticket = tla_text(row, "positionId"); ticket.toLongLong() > 0)
        order.product_type = '#' + ticket;
    // With fills, its volume and price are what was filled and at what price.
    if (tla_number(row, "dealCount") > 0) {
        order.filled_qty = order.quantity;
        order.avg_price = tla_number(row, "price");
    } else {
        order.price = tla_number(row, "price");
    }
    order.timestamp = tla_iso(tla_moment(tla_text(row, "time")));
    return order;
}

// ── Prices ──────────────────────────────────────────────────────────────────

QString tla_timeframe(int minutes) {
    static const QHash<int, QString> kNames{{1, "M1"},   {5, "M5"},    {15, "M15"},   {30, "M30"},   {60, "H1"},
                                            {240, "H4"}, {1440, "D1"}, {10080, "W1"}, {43200, "MN1"}};
    return kNames.value(minutes);
}

ApiResponse<QVector<BrokerCandle>> tla_bars(const BrokerCredentials& creds, const QString& symbol,
                                            const QString& timeframe, const QDateTime& from, const QDateTime& to) {
    const QUrlQuery query{{"symbol", QString::fromLatin1(QUrl::toPercentEncoding(symbol))},
                          {"timeframe", timeframe},
                          {"from", tla_iso(from)},
                          {"to", tla_iso(to)}};
    const auto resp = BrokerHttp::instance().get(tla_url(creds) + "/candles?" + query.toString(QUrl::FullyEncoded),
                                                 tla_headers(creds.api_key));
    if (!resp.success || !resp.json.value("candles").isArray())
        return {false, std::nullopt, tla_error(resp)};
    QVector<BrokerCandle> bars;
    for (const QJsonValue& value : resp.json.value("candles").toArray()) {
        const QJsonObject row = value.toObject();
        const double volume = tla_number(row, "volume");
        bars.append({qint64(tla_number(row, "timestamp")) * 1000, tla_number(row, "open"), tla_number(row, "high"),
                     tla_number(row, "low"), tla_number(row, "close"),
                     volume > 0 ? volume : tla_number(row, "tickVolume")});
    }
    std::sort(bars.begin(), bars.end(),
              [](const BrokerCandle& a, const BrokerCandle& b) { return a.timestamp < b.timestamp; });
    return {true, bars};
}

} // namespace

QMap<QString, QString> TickerAllBroker::auth_headers(const BrokerCredentials& creds) const {
    return tla_headers(creds.api_key);
}

// ── Signing in ──────────────────────────────────────────────────────────────

// `auth_code` is JSON {"login", "password", "server"}. The password goes to TickerAll, which signs
// in to the broker with it, and is not kept here.
TokenExchangeResponse TickerAllBroker::exchange_token(const QString& api_key, const QString&,
                                                      const QString& auth_code) {
    const QJsonObject given = QJsonDocument::fromJson(auth_code.toUtf8()).object();
    const QString login = tla_text(given, "login").trimmed();
    const QString password = tla_text(given, "password");
    const QString server = tla_text(given, "server").trimmed();
    const qint64 account = login.toLongLong();
    if (api_key.trimmed().isEmpty() || login.isEmpty() || password.isEmpty() || server.isEmpty())
        return {.success = false,
                .error = tla_tr("Signing in needs your TickerAll API key and the login, password and server of your "
                                "MetaTrader 5 account.")};
    if (account <= 0)
        return {.success = false, .error = tla_tr("The MetaTrader login is a number.")};
    BrokerCredentials creds;
    creds.api_key = api_key.trimmed();
    const auto failed = [](QString error) {
        return TokenExchangeResponse{.success = false, .error = error.remove(QStringLiteral("[TOKEN_EXPIRED] "))};
    };
    const QJsonObject form{{"broker", "mt5"}, {"server", server}, {"account", account}, {"password", password}};
    BrokerHttpResponse resp;
    for (int tries = 0; tries < 4 && resp.status_code == 0; ++tries) // connecting may take longer than we wait
        resp = BrokerHttp::instance().post_json(kTlaApi + "/sessions", form, tla_headers(creds.api_key));
    creds.access_token = tla_text(resp.json, "accountId");
    if (!resp.success || creds.access_token.isEmpty())
        return failed(tla_error(resp));
    const auto info = tla_account(creds);
    if (!info.data)
        return failed(info.error);
    const bool demo = info.data->value("isDemo").toBool(resp.json.value("isDemo").toBool());
    const QJsonObject extra{
        {"server", server}, {"platform", "mt5"}, {"account_type", demo ? "demo" : "live"}, {"demo", demo}};
    return {.success = true,
            .access_token = creds.access_token,
            .user_id = login,
            .additional_data = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact))};
}

// ── What the account holds ──────────────────────────────────────────────────

ApiResponse<QVector<metatrader::Position>> TickerAllBroker::read_positions(const BrokerCredentials& creds) {
    const auto account = tla_account(creds);
    if (!account.data)
        return {false, std::nullopt, account.error};
    const double unit = money_unit(creds);
    QVector<metatrader::Position> positions;
    for (const QJsonValue& value : account.data->value("positions").toArray()) {
        const QJsonObject row = value.toObject();
        positions.append({tla_text(row, "ticket"), tla_text(row, "symbol"),
                          tla_text(row, "side") == QLatin1String("BUY") ? OrderSide::Buy : OrderSide::Sell,
                          tla_number(row, "volume"), tla_number(row, "entryPrice"), tla_number(row, "currentPrice"),
                          tla_number(row, "stopLoss"), tla_number(row, "takeProfit"), tla_number(row, "profit") * unit,
                          tla_number(row, "swap") * unit, tla_moment(tla_text(row, "openTime"))});
    }
    return {true, positions};
}

ApiResponse<QVector<metatrader::Deal>> TickerAllBroker::read_deals(const BrokerCredentials& creds) {
    const auto rows = tla_history(creds, QStringLiteral("deals"), history_start());
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    const double unit = money_unit(creds);
    QVector<metatrader::Deal> deals;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        metatrader::Deal deal;
        deal.ticket = tla_text(row, "positionId");
        deal.closes = tla_text(row, "entry") != QLatin1String("IN");
        deal.result = (tla_number(row, "profit") + tla_number(row, "swap") + tla_number(row, "commission")) * unit;
        deal.fill.fill_id = tla_text(row, "ticket");
        if (!deal.closes) // a position has the number of the order that opened it
            deal.fill.order_id = deal.ticket;
        deal.fill.symbol = tla_text(row, "symbol");
        deal.fill.exchange = exchange_of(creds, deal.fill.symbol);
        deal.fill.product_type = '#' + deal.ticket;
        deal.fill.side = tla_text(row, "side") == QLatin1String("BUY") ? OrderSide::Buy : OrderSide::Sell;
        deal.fill.quantity = tla_number(row, "volume");
        deal.fill.price = tla_number(row, "price");
        deal.fill.timestamp = tla_iso(tla_moment(tla_text(row, "time")));
        deals.append(deal);
    }
    return {true, deals};
}

ApiResponse<QVector<BrokerOrderInfo>> TickerAllBroker::get_orders(const BrokerCredentials& creds) {
    const auto account = tla_account(creds);
    if (!account.data)
        return {false, std::nullopt, account.error};
    if (!account.data->value("orders").isArray() || account.data->value("ordersTruncated").toBool())
        return {false, std::nullopt, tla_tr("TickerAll did not send all of the orders.")};
    const auto past = tla_history(creds, QStringLiteral("orders"), history_start());
    if (!past.data)
        return {false, std::nullopt, past.error};
    QVector<BrokerOrderInfo> orders;
    for (const QJsonValue& row : account.data->value("orders").toArray())
        orders.append(tla_open_order(row.toObject()));
    for (const QJsonValue& row : *past.data) {
        const BrokerOrderInfo order = tla_past_order(row.toObject());
        const QDateTime done = tla_moment(order.timestamp);
        if (!done.isValid() || done >= session(creds, order.symbol).start)
            orders.append(order);
    }
    for (BrokerOrderInfo& order : orders)
        order.exchange = exchange_of(creds, order.symbol);
    return {true, orders};
}

ApiResponse<BrokerFunds> TickerAllBroker::get_funds(const BrokerCredentials& creds) {
    const auto account = tla_account(creds);
    if (!account.data)
        return {false, std::nullopt, account.error};
    const QJsonObject info = account.data->value("account").toObject();
    if (!info.value("equity").isDouble())
        return {false, std::nullopt, tla_tr("TickerAll could not read the account at the moment.")};
    const double unit = money_unit(creds);
    BrokerFunds funds;
    funds.total_balance = tla_number(info, "equity") * unit;
    funds.available_balance = tla_number(info, "freeMargin") * unit;
    funds.used_margin = tla_number(info, "margin") * unit;
    funds.raw_data = info;
    funds.raw_data["currency"] = account_currency(creds);
    return {true, funds};
}

QString TickerAllBroker::own_currency(const BrokerCredentials& creds) {
    auto& memory = tla_memory();
    const QString what = QStringLiteral("account"); // it does not change while an account exists
    const auto known = memory.recall(creds.access_token, what, kTlaDayMs);
    const QJsonObject account = known ? known->object() : tla_account(creds).data.value_or(QJsonObject());
    return tla_text(account.value("account").toObject(), "currency");
}

// ── Symbols ─────────────────────────────────────────────────────────────────

QStringList TickerAllBroker::read_symbols(const BrokerCredentials& creds) {
    QStringList symbols;
    const auto read = tla_read(creds, QStringLiteral("/symbols"), kTlaDayMs);
    for (const QJsonValue& symbol : read.data.value_or(QJsonObject()).value("symbols").toArray())
        symbols.append(symbol.toString());
    return symbols;
}

ApiResponse<metatrader::Rules> TickerAllBroker::read_rules(const BrokerCredentials& creds, const QString& symbol) {
    const auto read =
        tla_read(creds, "/symbols/" + QString::fromLatin1(QUrl::toPercentEncoding(symbol)) + "/spec", kTlaDayMs);
    if (!read.data)
        return {false, std::nullopt, unknown_symbol(creds, symbol, read.error)};
    const QJsonObject row = read.data->value("spec").toObject();
    metatrader::Rules rules;
    rules.least = tla_number(row, "volumeMin");
    rules.most = tla_number(row, "volumeMax");
    rules.step = tla_number(row, "volumeStep");
    rules.tick = tla_number(row, "tickSize");
    rules.contract = tla_number(row, "contractSize");
    rules.base = tla_text(row, "baseCurrency");
    rules.earns = tla_text(row, "profitCurrency");
    if (metatrader::same_size(tla_number(row, "point"), rules.tick)) // it is said to be that of a point
        rules.tick_worth = tla_number(row, "tickValueAccount") * money_unit(creds);
    const QJsonArray ends = row.value("allowedTimeTypes").toArray(); // null = not known
    rules.day_orders = ends.isEmpty() || ends.contains(QJsonValue("DAY"));
    return {true, rules};
}

std::optional<metatrader::Days> TickerAllBroker::read_days(const BrokerCredentials& creds, const QString& symbol) {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const auto bars = tla_bars(creds, symbol, QStringLiteral("D1"), now.addDays(-12), now); // over any holidays
    if (!bars.data || bars.data->isEmpty())
        return std::nullopt;
    const qsizetype last = bars.data->size() - 1;
    return metatrader::Days{bars.data->at(last), last > 0 ? bars.data->at(last - 1) : BrokerCandle()};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse TickerAllBroker::send_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const QString reference = client_order_ref_for(order, 26);
    QJsonObject form{{"symbol", order.symbol},
                     {"side", order.side == OrderSide::Buy ? "BUY" : "SELL"},
                     {"volume", order.quantity},
                     {"comment", reference}};
    if (order.order_type == OrderType::Market) {
        form["type"] = "market";
    } else {
        const bool stop = order.order_type == OrderType::StopLoss;
        const bool gtc = order.validity.trimmed().compare(QLatin1String("GTC"), Qt::CaseInsensitive) == 0;
        form["type"] = stop ? "stop" : "limit";
        form["price"] = stop ? order.stop_price : order.price;
        form["timeType"] = gtc ? "GTC" : "DAY";
    }
    if (order.stop_loss > 0)
        form["stopLoss"] = order.stop_loss;
    if (order.take_profit > 0)
        form["takeProfit"] = order.take_profit;
    const TlaTraded sent = tla_trade(creds, QStringLiteral("POST"), QStringLiteral("/orders"), form, reference);
    if (sent.done)
        return {true, tla_text(sent.json, "ticket")};
    if (sent.unknown) {
        const QJsonObject account = tla_account(creds).data.value_or(QJsonObject());
        for (const char* list : {"orders", "positions"}) {
            for (const QJsonValue& row : account.value(QLatin1String(list)).toArray()) {
                if (tla_text(row.toObject(), "comment") == reference)
                    return {true, tla_text(row.toObject(), "ticket")};
            }
        }
    }
    return {false, {}, sent.error};
}

OrderPlaceResponse TickerAllBroker::move_order(const BrokerCredentials& creds, const BrokerOrderInfo& order,
                                               double price) {
    return tla_changed(tla_trade(creds, QStringLiteral("PATCH"), "/orders/" + order.order_id, {{"price", price}}),
                       order.order_id);
}

ApiResponse<QJsonObject> TickerAllBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const TlaTraded sent = tla_trade(creds, QStringLiteral("DELETE"), "/orders/" + order_id, {});
    if (!sent.done)
        return {false, std::nullopt, sent.error};
    return {true, sent.json};
}

ApiResponse<CancelAllResult> TickerAllBroker::cancel_all_orders(const BrokerCredentials& creds) {
    const TlaTraded sent = tla_trade(creds, QStringLiteral("POST"), QStringLiteral("/orders/cancel-all"), {});
    if (!sent.done || !sent.json.value("results").isArray())
        return {false, std::nullopt, sent.done ? tla_tr("TickerAll's answer could not be read.") : sent.error};
    CancelAllResult result;
    for (const QJsonValue& value : sent.json.value("results").toArray()) { // each order on its own
        const QJsonObject row = value.toObject();
        ++result.total_attempted;
        if (row.value("status") == QLatin1String("ok"))
            result.canceled_order_ids.append(tla_text(row, "ticket"));
        else
            result.failed.append({tla_text(row, "ticket"), tla_text(row, "reason")});
    }
    return {true, result};
}

OrderPlaceResponse TickerAllBroker::close_ticket(const BrokerCredentials& creds, const metatrader::Position& position,
                                                 double lots) {
    const bool all = metatrader::same_size(lots, position.lots);
    return tla_changed(tla_trade(creds, QStringLiteral("DELETE"), "/positions/" + position.ticket,
                                 all ? QJsonObject() : QJsonObject{{"volume", lots}}),
                       position.ticket);
}

QString TickerAllBroker::set_levels(const BrokerCredentials& creds, const metatrader::Position& position, double stop,
                                    double target) {
    return tla_trade(creds, QStringLiteral("PATCH"), "/positions/" + position.ticket,
                     {{"stopLoss", stop}, {"takeProfit", target}})
        .error;
}

// ── Market data ─────────────────────────────────────────────────────────────

ApiResponse<QVector<BrokerQuote>> TickerAllBroker::get_quotes(const BrokerCredentials& creds,
                                                              const QVector<QString>& symbols) {
    constexpr qsizetype kBatch = 50;
    QHash<QString, QJsonObject> prices;
    QStringList natives;
    for (const QString& symbol : symbols)
        natives.append(native_symbol(creds, symbol));
    natives.removeDuplicates();
    for (qsizetype at = 0; at < natives.size(); at += kBatch) {
        QStringList names;
        for (const QString& native : natives.mid(at, kBatch))
            names.append(QString::fromLatin1(QUrl::toPercentEncoding(native)));
        const auto resp = BrokerHttp::instance().get(tla_url(creds) + "/quotes?symbols=" + names.join(','),
                                                     tla_headers(creds.api_key));
        if (!resp.success || !resp.json.value("quotes").isArray())
            return {false, std::nullopt, tla_error(resp)};
        for (const QJsonValue& row : resp.json.value("quotes").toArray())
            prices.insert(tla_text(row.toObject(), "symbol"), row.toObject());
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QVector<BrokerQuote> quotes;
    for (const QString& symbol : symbols) {
        const QString native = native_symbol(creds, symbol);
        const auto price = prices.constFind(native);
        if (price == prices.cend())
            continue; // not a symbol of this broker
        BrokerQuote quote =
            metatrader::quote(tla_number(*price, "bid"), tla_number(*price, "ask"), now, days(creds, native));
        if (quote.ltp <= 0)
            continue;
        quote.symbol = symbol;
        quote.exchange = exchange_of(creds, native);
        quotes.append(quote);
    }
    return {true, quotes};
}

ApiResponse<QVector<BrokerCandle>> TickerAllBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                                const QString& resolution, const QString& from_date,
                                                                const QString& to_date) {
    const int minutes = bar_minutes(resolution);
    const QString timeframe = tla_timeframe(minutes);
    if (timeframe.isEmpty())
        return {false, std::nullopt, tla_tr("MetaTrader 5 has no bars of %1 here.").arg(resolution)};
    const auto [from, to] = metatrader::range(from_date, to_date, minutes);
    return tla_bars(creds, native_symbol(creds, symbol), timeframe, from, to);
}

} // namespace fincept::trading

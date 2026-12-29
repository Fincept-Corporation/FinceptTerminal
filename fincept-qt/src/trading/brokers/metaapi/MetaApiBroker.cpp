// MetaApiBroker — MetaTrader 4 through MetaApi (https://metaapi.cloud/docs/client), which runs the
// terminal of an account in its cloud and is paid for every one it runs.
//
// BrokerCredentials: api_key is the user's token at MetaApi, access_token MetaApi's id of the
// account, user_id the MetaTrader login. additional_data is JSON {"region", "server", "platform":
// "mt4", "account_type": "demo" | "live", "demo": whether the trading server calls it one}.

#include "trading/brokers/metaapi/MetaApiBroker.h"

#include "trading/brokers/AnswerMemory.h"
#include "trading/brokers/BrokerClientOrderId.h"
#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/metaapi/MetaApiRateLimiter.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QThread>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace fincept::trading {
namespace {

const QString kMtaAccounts =
    QStringLiteral("https://mt-provisioning-api-v1.agiliumtrade.agiliumtrade.ai/users/current/accounts");
constexpr qint64 kMtaDayMs = 86'400'000;

QString mta_tr(const char* text) {
    return QCoreApplication::translate("MetaApiBroker", text);
}

QString mta_text(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toVariant().toString(); // ids come as text or as numbers
}

double mta_number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toDouble();
}

QString mta_escaped(const QString& value) {
    return QString::fromLatin1(QUrl::toPercentEncoding(value)); // "XAUUSD#"
}

QDateTime mta_moment(const QString& text) {
    return QDateTime::fromString(text, Qt::ISODateWithMs);
}

QString mta_iso(const QDateTime& time) {
    return time.isValid() ? time.toUTC().toString(Qt::ISODateWithMs) : QString();
}

QMap<QString, QString> mta_headers(const QString& token) {
    return {{"auth-token", token}, {"Accept", "application/json"}};
}

// ── Where the account runs ──────────────────────────────────────────────────

// The region is part of every address. MetaApi knows it; what was chosen when signing in may be
// another, or one of the names with "-server" that never existed.
class MtaRegions {
  public:
    QString of(const BrokerCredentials& creds) {
        {
            QMutexLocker lock(&mutex_);
            if (const auto it = known_.constFind(creds.access_token); it != known_.cend())
                return *it;
        }
        const auto resp =
            BrokerHttp::instance().get(kMtaAccounts + '/' + creds.access_token, mta_headers(creds.api_key));
        QString region = mta_text(resp.json, "region");
        if (!region.isEmpty()) {
            learn(creds.access_token, region);
            return region;
        }
        region = mta_text(QJsonDocument::fromJson(creds.additional_data.toUtf8()).object(), "region");
        region.remove(QStringLiteral("-server"));
        return region.isEmpty() ? QStringLiteral("new-york") : region;
    }
    void learn(const QString& account_id, const QString& region) {
        QMutexLocker lock(&mutex_);
        known_.insert(account_id, region);
    }

  private:
    QMutex mutex_;
    QHash<QString, QString> known_;
};

MtaRegions& mta_regions() {
    static MtaRegions regions;
    return regions;
}

QString mta_url(const BrokerCredentials& creds, const char* service = "mt-client-api-v1") {
    return QStringLiteral("https://%1.%2.agiliumtrade.ai/users/current/accounts/%3")
        .arg(QLatin1String(service), mta_regions().of(creds), creds.access_token);
}

// Why an account that should answer does not, as far as MetaApi can tell; empty when nothing is
// wrong with it. A terminal that was stopped is started again.
QString mta_asleep(const BrokerCredentials& creds) {
    static QMutex mutex;
    static QHash<QString, QPair<qint64, QString>> looked; // by account: when, and what it was
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    {
        QMutexLocker lock(&mutex);
        const auto it = looked.constFind(creds.access_token);
        if (it != looked.cend() && now - it->first < 30'000)
            return it->second;
    }
    auto& http = BrokerHttp::instance();
    const auto resp = http.get(kMtaAccounts + '/' + creds.access_token, mta_headers(creds.api_key));
    const QString state = mta_text(resp.json, "state");
    QString why;
    if (state.startsWith(QLatin1String("UNDEPLOY"))) {
        http.post_json(kMtaAccounts + '/' + creds.access_token + "/deploy", {}, mta_headers(creds.api_key));
        why = mta_tr("MetaApi had stopped the terminal of this account. It is starting again, which takes a minute or "
                     "two.");
    } else if (state == QLatin1String("DEPLOYING") || state == QLatin1String("CREATED")) {
        why = mta_tr("MetaApi is starting the terminal of this account. Try again in a minute.");
    } else if (mta_text(resp.json, "connectionStatus").startsWith(QLatin1String("DISCONNECTED"))) {
        why = mta_tr("MetaApi's terminal has no connection to your broker at the moment.");
    }
    QMutexLocker lock(&mutex);
    looked.insert(creds.access_token, {now, why});
    return why;
}

QString mta_error(const BrokerCredentials& creds, const BrokerHttpResponse& resp) {
    const QString text = mta_text(resp.json, "message");
    if (resp.status_code == 401)
        return QStringLiteral("[TOKEN_EXPIRED] ") +
               mta_tr("MetaApi does not accept the token any more: get a new one at app.metaapi.cloud.");
    if (resp.status_code == 429) {
        MetaApiRateLimiter::instance().refused(creds.access_token);
        const QDateTime again =
            mta_moment(mta_text(resp.json.value("metadata").toObject(), "recommendedRetryTime")).toLocalTime();
        return again.isValid() ? mta_tr("MetaApi's allowance of requests is used up until %1.")
                                     .arg(again.toString(QStringLiteral("HH:mm:ss")))
                               : mta_tr("MetaApi's allowance of requests is used up for the moment.");
    }
    if (!creds.access_token.isEmpty() && (resp.status_code == 404 || resp.status_code >= 500)) {
        if (const QString why = mta_asleep(creds); !why.isEmpty())
            return why;
    }
    return !text.isEmpty() ? text : !resp.error.isEmpty() ? resp.error : mta_tr("MetaApi's answer could not be read.");
}

// ── What was read lately ────────────────────────────────────────────────────

AnswerMemory& mta_memory() {
    static AnswerMemory memory;
    return memory;
}

// The answer to `what`, from memory when it is younger than `keep_ms`, or than `keep_longer_ms`
// while credits are short (MetaApiRateLimiter.h).
ApiResponse<QJsonDocument> mta_read(const BrokerCredentials& creds, const QString& what, double credits, qint64 keep_ms,
                                    qint64 keep_longer_ms, bool holdings = false) {
    auto& budget = MetaApiRateLimiter::instance();
    const QString& account = creds.access_token;
    if (const auto known = mta_memory().recall(account, what, budget.tight(account) ? keep_longer_ms : keep_ms))
        return {true, *known};
    if (!budget.may_read(account))
        return {
            false, std::nullopt,
            mta_tr("MetaApi's allowance of requests is nearly used up. What is left is kept for orders; it fills up "
                   "again within minutes.")};
    const int sent = mta_memory().orders_sent(account);
    budget.spend(account, credits);
    const auto resp = BrokerHttp::instance().get(mta_url(creds) + what, mta_headers(creds.api_key));
    const QJsonDocument json = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (!resp.success || json.isNull())
        return {false, std::nullopt, mta_error(creds, resp)};
    mta_memory().keep(account, what, json, sent, holdings);
    return {true, json};
}

// What the account holds. An answer that is no list is an error: an empty one would say that
// nothing is held.
ApiResponse<QJsonArray> mta_book(const BrokerCredentials& creds, const QString& what) {
    const auto read = mta_read(creds, what, metaapi_credits::kRead, 2'000, 75'000, true);
    if (!read.data)
        return {false, std::nullopt, read.error};
    if (!read.data->isArray())
        return {false, std::nullopt, mta_tr("MetaApi's answer could not be read.")};
    return {true, read.data->array()};
}

// "history-deals" or "history-orders" since `start`.
ApiResponse<QJsonArray> mta_history(const BrokerCredentials& creds, const QString& what, const QDateTime& start) {
    const QString& account = creds.access_token;
    if (const auto known = mta_memory().recall_past(account, what))
        return {true, known->array()};
    auto& budget = MetaApiRateLimiter::instance();
    const QString range =
        '/' + what + "/time/" + mta_iso(start) + '/' + mta_iso(QDateTime::currentDateTimeUtc().addSecs(3600));
    const int sent = mta_memory().orders_sent(account);
    constexpr int kPage = 1000;
    QJsonArray rows;
    for (int offset = 0;; offset += kPage) {
        if (!budget.may_read(account))
            return {false, std::nullopt, mta_tr("MetaApi's allowance of requests is nearly used up.")};
        const auto resp = BrokerHttp::instance().get(mta_url(creds) + range +
                                                         QStringLiteral("?limit=%1&offset=%2").arg(kPage).arg(offset),
                                                     mta_headers(creds.api_key));
        const QJsonDocument json = QJsonDocument::fromJson(resp.raw_body.toUtf8());
        budget.spend(account, metaapi_credits::kHistory + metaapi_credits::kHistoryRow * double(json.array().size()));
        if (!resp.success || !json.isArray())
            return {false, std::nullopt, mta_error(creds, resp)};
        for (const QJsonValue& row : json.array())
            rows.append(row);
        if (json.array().size() < kPage)
            break;
    }
    mta_memory().keep(account, what, QJsonDocument(rows), sent);
    return {true, rows};
}

// ── Trades ──────────────────────────────────────────────────────────────────

// An order's reference as MetaApi wants it, <strategy>_<position>_<order>, in at most 26 characters.
// It comes back with the order, its position and its deals.
QString mta_client_id(const UnifiedOrder& order) {
    return QStringLiteral("FT_") + client_order_ref_for(order, 20) + QStringLiteral("_1");
}

// Sends one trade command, never twice. `client_id`: the reference of a new order, by which it is
// looked for when the answer does not say what became of it.
OrderPlaceResponse mta_trade(const BrokerCredentials& creds, const QJsonObject& command,
                             const QString& client_id = {}) {
    // MetaTrader 4 reports success as "no error"; the other words are MetaTrader 5's.
    static const QSet<QString> kDone{"ERR_NO_ERROR", "TRADE_RETCODE_PLACED", "TRADE_RETCODE_DONE",
                                     "TRADE_RETCODE_DONE_PARTIAL", "TRADE_RETCODE_NO_CHANGES"};
    static const QSet<QString> kUnknown{"",
                                        "ERR_NO_RESULT",
                                        "ERR_TRADE_TIMEOUT",
                                        "ERR_TRADE_TIMED_OUT",
                                        "TRADE_RETCODE_UNKNOWN",
                                        "TRADE_RETCODE_DISCONNECTED_DURING_TRADE"};
    MetaApiRateLimiter::instance().spend(creds.access_token, metaapi_credits::kTrade);
    const auto resp = BrokerHttp::instance().post_json(mta_url(creds) + "/trade", command, mta_headers(creds.api_key));
    mta_memory().order_sent(creds.access_token);

    const QString code = mta_text(resp.json, "stringCode");
    if (resp.success && kDone.contains(code)) {
        const QString order_id = mta_text(resp.json, "orderId");
        return {true,
                order_id.isEmpty() ? mta_text(resp.json, "positionId") : order_id,
                {},
                code == QLatin1String("TRADE_RETCODE_DONE_PARTIAL") ? mta_tr("Only part of it was done.") : QString()};
    }
    const bool unknown = resp.success ? kUnknown.contains(code) : resp.status_code == 0 || resp.status_code >= 500;
    if (!unknown) {
        const QString text = mta_text(resp.json, "message");
        return {false, {}, !resp.success ? mta_error(creds, resp) : text.isEmpty() ? code : text};
    }
    if (!client_id.isEmpty()) {
        for (const char* what : {"/orders", "/positions"}) {
            const auto rows = mta_book(creds, QLatin1String(what));
            for (const QJsonValue& row : rows.data.value_or(QJsonArray())) {
                if (mta_text(row.toObject(), "clientId") == client_id)
                    return {true, mta_text(row.toObject(), "id")};
            }
        }
    }
    const QString said = resp.success ? mta_text(resp.json, "message") : resp.error;
    return {false,
            {},
            (said + ' ' +
             mta_tr("MetaApi did not say whether it was done, outcome unknown: look at your orders and "
                    "positions before you try again."))
                .trimmed()};
}

// ── Prices ──────────────────────────────────────────────────────────────────

// MetaTrader 4's bars by their minutes.
QString mta_timeframe(int minutes) {
    static const QHash<int, QString> kNames{{1, "1m"},   {5, "5m"},    {15, "15m"},   {30, "30m"},   {60, "1h"},
                                            {240, "4h"}, {1440, "1d"}, {10080, "1w"}, {43200, "1mn"}};
    return kNames.value(minutes);
}

// The newest `limit` bars that began by `until` (invalid = now), oldest first; nothing, with the
// reason, when they cannot be read. They have an allowance of their own, which is hard to use up.
std::optional<QVector<BrokerCandle>> mta_bars(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& timeframe, const QDateTime& until, int limit,
                                              QString& error, int* status = nullptr) {
    const auto resp = BrokerHttp::instance().get(
        mta_url(creds, "mt-market-data-client-api-v1") + "/historical-market-data/symbols/" + mta_escaped(symbol) +
            "/timeframes/" + timeframe + "/candles?limit=" + QString::number(limit) +
            (until.isValid() ? "&startTime=" + mta_iso(until) : QString()),
        mta_headers(creds.api_key));
    if (status)
        *status = resp.status_code;
    const QJsonDocument json = QJsonDocument::fromJson(resp.raw_body.toUtf8());
    if (!resp.success || !json.isArray()) {
        error = mta_error(creds, resp);
        return std::nullopt;
    }
    QVector<BrokerCandle> bars;
    for (const QJsonValue& value : json.array()) {
        const QJsonObject row = value.toObject();
        const QDateTime time = mta_moment(mta_text(row, "time"));
        if (time.isValid())
            bars.append({time.toMSecsSinceEpoch(), mta_number(row, "open"), mta_number(row, "high"),
                         mta_number(row, "low"), mta_number(row, "close"), mta_number(row, "tickVolume")});
    }
    std::sort(bars.begin(), bars.end(),
              [](const BrokerCandle& a, const BrokerCandle& b) { return a.timestamp < b.timestamp; });
    return bars;
}

// ── Orders ──────────────────────────────────────────────────────────────────

BrokerOrderInfo mta_order(const QJsonObject& row) {
    static const QHash<QString, QString> kStates{
        {"STARTED", "pending"},    {"REQUEST_ADD", "pending"}, {"PARTIAL", "partial"}, {"FILLED", "filled"},
        {"CANCELED", "cancelled"}, {"REJECTED", "rejected"},   {"EXPIRED", "expired"}};
    static const QHash<QString, const char*> kReasons{
        {"ORDER_REASON_SL", QT_TRANSLATE_NOOP("MetaApiBroker", "Closed by its stop-loss.")},
        {"ORDER_REASON_TP", QT_TRANSLATE_NOOP("MetaApiBroker", "Closed by its target.")},
        {"ORDER_REASON_SO", QT_TRANSLATE_NOOP("MetaApiBroker", "Closed by your broker for lack of margin.")}};
    const QString type = mta_text(row, "type");
    const double price = mta_number(row, "openPrice");
    BrokerOrderInfo order;
    order.order_id = mta_text(row, "id");
    order.symbol = mta_text(row, "symbol");
    order.side = type.contains(QLatin1String("_BUY")) ? "buy" : "sell";
    OrderType kind = OrderType::Market;
    if (type.endsWith(QLatin1String("STOP_LIMIT"))) {
        kind = OrderType::StopLossLimit;
        order.stop_price = price;
        order.price = mta_number(row, "stopLimitPrice");
    } else if (type.endsWith(QLatin1String("LIMIT"))) {
        kind = OrderType::Limit;
        order.price = price;
    } else if (type.endsWith(QLatin1String("STOP"))) {
        kind = OrderType::StopLoss;
        order.stop_price = price;
    }
    order.order_type = QString::fromLatin1(order_type_str(kind));
    order.trigger_price = order.stop_price;
    if (const QString ticket = mta_text(row, "positionId"); !ticket.isEmpty())
        order.product_type = '#' + ticket;
    order.quantity = mta_number(row, "volume");
    const QString state = mta_text(row, "state").section('_', 2); // "ORDER_STATE_PLACED"
    order.status = kStates.value(state, order.stop_price > 0 ? "trigger_pending" : "open");
    order.filled_qty = order.status == QLatin1String("filled") ? order.quantity
                       : row.contains("currentVolume")
                           ? std::max(0.0, order.quantity - mta_number(row, "currentVolume"))
                           : 0.0;
    if (const char* reason = kReasons.value(mta_text(row, "reason"), nullptr))
        order.message = mta_tr(reason);
    order.timestamp = mta_iso(mta_moment(mta_text(row, row.contains("doneTime") ? "doneTime" : "time")));
    return order;
}

} // namespace

QMap<QString, QString> MetaApiBroker::auth_headers(const BrokerCredentials& creds) const {
    return mta_headers(creds.api_key);
}

// ── Signing in ──────────────────────────────────────────────────────────────

// `auth_code` is JSON {"login", "password", "server", "region"}. The password goes to MetaApi, which
// signs in to the broker with it, and is not kept here.
TokenExchangeResponse MetaApiBroker::exchange_token(const QString& api_key, const QString&, const QString& auth_code) {
    const QJsonObject given = QJsonDocument::fromJson(auth_code.toUtf8()).object();
    const QString login = mta_text(given, "login").trimmed();
    const QString password = mta_text(given, "password");
    const QString server = mta_text(given, "server").trimmed();
    if (api_key.trimmed().isEmpty() || login.isEmpty() || password.isEmpty() || server.isEmpty())
        return {.success = false,
                .error = mta_tr("Signing in needs your MetaApi token and the login, password and server of your "
                                "MetaTrader 4 account.")};
    BrokerCredentials creds;
    creds.api_key = api_key.trimmed();
    auto& http = BrokerHttp::instance();
    const auto headers = mta_headers(creds.api_key);
    const auto failed = [&creds](const BrokerHttpResponse& resp) {
        return TokenExchangeResponse{.success = false,
                                     .error = mta_error(creds, resp).remove(QStringLiteral("[TOKEN_EXPIRED] "))};
    };

    // MetaApi charges for every account it runs, so one that is there already is used again.
    const auto list = http.get(kMtaAccounts + "?limit=1000&query=" + mta_escaped(login), headers);
    const QJsonDocument listed = QJsonDocument::fromJson(list.raw_body.toUtf8());
    if (!list.success || !listed.isArray())
        return failed(list);
    QJsonObject account;
    for (const QJsonValue& value : listed.array()) {
        const QJsonObject row = value.toObject();
        if (mta_text(row, "login") == login && row.value("version").toInt() == 4 &&
            mta_text(row, "server").compare(server, Qt::CaseInsensitive) == 0)
            account = row;
    }
    creds.access_token = mta_text(account, "_id");
    if (creds.access_token.isEmpty()) {
        const QString region = mta_text(given, "region").remove(QStringLiteral("-server"));
        const QJsonObject form{{"login", login},
                               {"password", password},
                               {"name", "Fincept MT4 " + login},
                               {"server", server},
                               {"platform", "mt4"},
                               {"magic", 0},
                               {"region", region.isEmpty() ? QStringLiteral("new-york") : region}};
        auto numbered = headers;
        numbered["transaction-id"] = QUuid::createUuid().toString(QUuid::Id128);
        BrokerHttpResponse made;
        for (int tries = 0; tries < 36; ++tries) {
            made = http.post_json(kMtaAccounts, form, numbered);
            if (made.status_code != 202 && made.status_code != 0)
                break;
            // MetaApi is still finding out about the server. The same request again, with the same
            // number, asks how far it is.
            QThread::msleep(static_cast<unsigned long>(ready_check_ms));
        }
        creds.access_token = mta_text(made.json, "id");
        if (!made.success || creds.access_token.isEmpty())
            return failed(made);
    } else if (mta_text(account, "connectionStatus") != QLatin1String("CONNECTED")) {
        // It was stopped, or its password is not the right one any more.
        const QString url = kMtaAccounts + '/' + creds.access_token;
        const auto updated = http.put_json(
            url, {{"name", mta_text(account, "name")}, {"password", password}, {"server", server}}, headers);
        if (!updated.success)
            return failed(updated);
        const bool runs = mta_text(account, "state") == QLatin1String("DEPLOYED");
        const auto started = http.post_json(url + (runs ? "/redeploy" : "/deploy"), {}, headers);
        if (!started.success)
            return failed(started);
    }

    for (int tries = 0;; ++tries) {
        const auto resp = http.get(kMtaAccounts + '/' + creds.access_token, headers);
        const QString state = mta_text(resp.json, "state");
        const QString link = mta_text(resp.json, "connectionStatus");
        if (state == QLatin1String("DEPLOYED") && link == QLatin1String("CONNECTED")) {
            mta_regions().learn(creds.access_token, mta_text(resp.json, "region"));
            break;
        }
        if (state.endsWith(QLatin1String("FAILED")))
            return {.success = false,
                    .error = mta_tr("MetaApi could not start the terminal of this account (%1).").arg(state)};
        if (tries >= 36)
            return {.success = false,
                    .error = mta_tr("MetaApi has not connected the account to your broker yet. Sign in again in a few "
                                    "minutes: it goes on where it is now.")};
        QThread::msleep(static_cast<unsigned long>(ready_check_ms));
    }

    const auto info = http.get(mta_url(creds) + "/account-information", headers);
    if (!info.success || !info.json.contains("equity"))
        return failed(info);
    const bool demo = mta_text(info.json, "type") == QLatin1String("ACCOUNT_TRADE_MODE_DEMO");
    const QJsonObject extra{{"region", mta_regions().of(creds)},
                            {"server", server},
                            {"platform", "mt4"},
                            {"account_type", demo ? "demo" : "live"},
                            {"demo", demo}};
    return {.success = true,
            .access_token = creds.access_token,
            .user_id = login,
            .additional_data = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact))};
}

// ── What the account holds ──────────────────────────────────────────────────

ApiResponse<QVector<metatrader::Position>> MetaApiBroker::read_positions(const BrokerCredentials& creds) {
    const auto rows = mta_book(creds, QStringLiteral("/positions"));
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    const double unit = money_unit(creds);
    QVector<metatrader::Position> positions;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        // Its "profit" and "swap" count what has been closed of the position as well.
        const double profit = mta_number(row, row.contains("unrealizedProfit") ? "unrealizedProfit" : "profit");
        const double swap = mta_number(row, row.contains("unrealizedSwap") ? "unrealizedSwap" : "swap");
        positions.append(
            {mta_text(row, "id"), mta_text(row, "symbol"),
             mta_text(row, "type") == QLatin1String("POSITION_TYPE_BUY") ? OrderSide::Buy : OrderSide::Sell,
             mta_number(row, "volume"), mta_number(row, "openPrice"), mta_number(row, "currentPrice"),
             mta_number(row, "stopLoss"), mta_number(row, "takeProfit"), profit * unit, swap * unit,
             mta_moment(mta_text(row, "time"))});
    }
    return {true, positions};
}

ApiResponse<QVector<metatrader::Deal>> MetaApiBroker::read_deals(const BrokerCredentials& creds) {
    const auto rows = mta_history(creds, QStringLiteral("history-deals"), history_start());
    if (!rows.data)
        return {false, std::nullopt, rows.error};
    const double unit = money_unit(creds);
    QVector<metatrader::Deal> deals;
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        const QString type = mta_text(row, "type"); // deposits, charges and dividends are deals too
        if (type != QLatin1String("DEAL_TYPE_BUY") && type != QLatin1String("DEAL_TYPE_SELL"))
            continue;
        metatrader::Deal deal;
        deal.ticket = mta_text(row, "positionId");
        deal.closes = mta_text(row, "entryType").startsWith(QLatin1String("DEAL_ENTRY_OUT")) ||
                      mta_text(row, "entryType") == QLatin1String("DEAL_ENTRY_INOUT");
        deal.result = (mta_number(row, "profit") + mta_number(row, "swap") + mta_number(row, "commission")) * unit;
        deal.fill.fill_id = mta_text(row, "id");
        deal.fill.order_id = mta_text(row, "orderId");
        deal.fill.symbol = mta_text(row, "symbol");
        deal.fill.exchange = exchange_of(creds, deal.fill.symbol);
        deal.fill.product_type = '#' + deal.ticket;
        deal.fill.side = type == QLatin1String("DEAL_TYPE_BUY") ? OrderSide::Buy : OrderSide::Sell;
        deal.fill.quantity = mta_number(row, "volume");
        deal.fill.price = mta_number(row, "price");
        deal.fill.timestamp = mta_iso(mta_moment(mta_text(row, "time")));
        deals.append(deal);
    }
    return {true, deals};
}

ApiResponse<QVector<BrokerOrderInfo>> MetaApiBroker::get_orders(const BrokerCredentials& creds) {
    const auto open = mta_book(creds, QStringLiteral("/orders"));
    if (!open.data)
        return {false, std::nullopt, open.error};
    const auto over = mta_history(creds, QStringLiteral("history-orders"), history_start());
    if (!over.data)
        return {false, std::nullopt, over.error};
    // Its history of orders has no prices of execution.
    struct Filled {
        double lots = 0, value = 0;
    };
    QHash<QString, Filled> filled;
    for (const BrokerFill& fill : get_fills(creds).data.value_or(QVector<BrokerFill>())) {
        // On MetaTrader 4 what opened a position and what closed it have one number.
        Filled& sum = filled[fill.order_id + order_side_str(fill.side)];
        sum.lots += fill.quantity;
        sum.value += fill.quantity * fill.price;
    }
    QVector<BrokerOrderInfo> orders;
    QSet<QString> listed;
    for (const QJsonArray& rows : {*open.data, *over.data}) {
        for (const QJsonValue& value : rows) {
            const QJsonObject row = value.toObject();
            BrokerOrderInfo order = mta_order(row);
            const QString key = order.order_id + order.side;
            const QDateTime done = mta_moment(mta_text(row, "doneTime"));
            if (listed.contains(key) || (done.isValid() && done < session(creds, order.symbol).start))
                continue;
            listed.insert(key);
            order.exchange = exchange_of(creds, order.symbol);
            if (const Filled sum = filled.value(key); sum.lots > 0)
                order.avg_price = sum.value / sum.lots;
            orders.append(order);
        }
    }
    return {true, orders};
}

ApiResponse<BrokerFunds> MetaApiBroker::get_funds(const BrokerCredentials& creds) {
    const auto read = mta_read(creds, QStringLiteral("/account-information"), metaapi_credits::kRead, 10'000, 300'000);
    if (!read.data)
        return {false, std::nullopt, read.error};
    const QJsonObject info = read.data->object();
    if (!info.contains("equity"))
        return {false, std::nullopt, mta_tr("MetaApi's answer could not be read.")};
    const double unit = money_unit(creds);
    BrokerFunds funds;
    funds.total_balance = mta_number(info, "equity") * unit;
    funds.available_balance = mta_number(info, "freeMargin") * unit;
    funds.used_margin = mta_number(info, "margin") * unit;
    funds.raw_data = info;
    funds.raw_data["currency"] = account_currency(creds);
    return {true, funds};
}

QString MetaApiBroker::own_currency(const BrokerCredentials& creds) {
    const auto read =
        mta_read(creds, QStringLiteral("/account-information"), metaapi_credits::kRead, kMtaDayMs, kMtaDayMs);
    return read.data ? mta_text(read.data->object(), "currency") : QString();
}

// ── Symbols ─────────────────────────────────────────────────────────────────

QStringList MetaApiBroker::read_symbols(const BrokerCredentials& creds) {
    const QString what = QStringLiteral("/symbols");
    auto& memory = mta_memory();
    auto known = memory.recall(creds.access_token, what, kMtaDayMs);
    if (known && known->array().isEmpty()) // asked for in vain: it is too dear to do so all the time
        known = memory.recall(creds.access_token, what, 600'000);
    if (!known) {
        const auto read = mta_read(creds, what, metaapi_credits::kSymbolList, 0, 0);
        known = read.data.value_or(QJsonDocument(QJsonArray()));
        if (!read.data)
            memory.keep(creds.access_token, what, *known, memory.orders_sent(creds.access_token));
    }
    QStringList symbols;
    for (const QJsonValue& symbol : known->array())
        symbols.append(symbol.toString());
    return symbols;
}

ApiResponse<metatrader::Rules> MetaApiBroker::read_rules(const BrokerCredentials& creds, const QString& symbol) {
    const auto read = mta_read(creds, "/symbols/" + mta_escaped(symbol) + "/specification", metaapi_credits::kRead,
                               kMtaDayMs, kMtaDayMs);
    if (!read.data)
        return {false, std::nullopt, unknown_symbol(creds, symbol, read.error)};
    const QJsonObject row = read.data->object();
    metatrader::Rules rules;
    rules.least = mta_number(row, "minVolume");
    rules.most = mta_number(row, "maxVolume");
    rules.step = mta_number(row, "volumeStep");
    rules.tick = mta_number(row, "tickSize");
    rules.contract = mta_number(row, "contractSize");
    rules.base = mta_text(row, "baseCurrency");
    rules.earns = mta_text(row, "profitCurrency");
    const QJsonArray ends = row.value("allowedExpirationModes").toArray();
    rules.day_orders = ends.isEmpty() || ends.contains(QJsonValue("SYMBOL_EXPIRATION_SPECIFIED"));
    return {true, rules};
}

std::optional<metatrader::Days> MetaApiBroker::read_days(const BrokerCredentials& creds, const QString& symbol) {
    QString error;
    const auto bars = mta_bars(creds, symbol, QStringLiteral("1d"), {}, 2, error);
    if (!bars || bars->isEmpty())
        return std::nullopt;
    return metatrader::Days{bars->last(), bars->size() > 1 ? bars->at(bars->size() - 2) : BrokerCandle()};
}

// ── Orders ──────────────────────────────────────────────────────────────────

OrderPlaceResponse MetaApiBroker::send_order(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const QString client_id = mta_client_id(order);
    QJsonObject command{{"symbol", order.symbol}, {"volume", order.quantity}, {"clientId", client_id}};
    QString action = order.side == OrderSide::Buy ? "ORDER_TYPE_BUY" : "ORDER_TYPE_SELL";
    if (order.order_type != OrderType::Market) {
        const bool stop = order.order_type == OrderType::StopLoss;
        action += stop ? "_STOP" : "_LIMIT";
        command["openPrice"] = stop ? order.stop_price : order.price;
        // MetaTrader 4 has no orders for a day, only until a given time.
        if (order.validity.trimmed().compare(QLatin1String("GTC"), Qt::CaseInsensitive) != 0)
            command["expiration"] =
                QJsonObject{{"type", "ORDER_TIME_SPECIFIED"},
                            {"time", mta_iso(metatrader::day_end(QDateTime::currentDateTimeUtc()))}};
    }
    command["actionType"] = action;
    if (order.stop_loss > 0)
        command["stopLoss"] = order.stop_loss;
    if (order.take_profit > 0)
        command["takeProfit"] = order.take_profit;
    return mta_trade(creds, command, client_id);
}

OrderPlaceResponse MetaApiBroker::move_order(const BrokerCredentials& creds, const BrokerOrderInfo& order,
                                             double price) {
    const auto rows = mta_book(creds, QStringLiteral("/orders"));
    if (!rows.data)
        return {false, {}, rows.error};
    for (const QJsonValue& value : *rows.data) {
        const QJsonObject row = value.toObject();
        if (mta_text(row, "id") != order.order_id)
            continue;
        // What is left out would be taken off.
        const auto moved = mta_trade(creds, {{"actionType", "ORDER_MODIFY"},
                                             {"orderId", order.order_id},
                                             {"openPrice", price},
                                             {"stopLoss", mta_number(row, "stopLoss")},
                                             {"takeProfit", mta_number(row, "takeProfit")}});
        return {moved.success, moved.success ? order.order_id : QString(), moved.error};
    }
    return {false, {}, mta_tr("This order is not open any more.")};
}

ApiResponse<QJsonObject> MetaApiBroker::cancel_order(const BrokerCredentials& creds, const QString& order_id) {
    const auto done = mta_trade(creds, {{"actionType", "ORDER_CANCEL"}, {"orderId", order_id}});
    if (!done.success)
        return {false, std::nullopt, done.error};
    return {true, QJsonObject{{"order_id", order_id}}};
}

OrderPlaceResponse MetaApiBroker::close_ticket(const BrokerCredentials& creds, const metatrader::Position& position,
                                               double lots) {
    if (metatrader::same_size(lots, position.lots))
        return mta_trade(creds, {{"actionType", "POSITION_CLOSE_ID"}, {"positionId", position.ticket}});
    return mta_trade(creds, {{"actionType", "POSITION_PARTIAL"}, {"positionId", position.ticket}, {"volume", lots}});
}

QString MetaApiBroker::set_levels(const BrokerCredentials& creds, const metatrader::Position& position, double stop,
                                  double target) {
    // Both, always: what is left out would be taken off.
    return mta_trade(creds, {{"actionType", "POSITION_MODIFY"},
                             {"positionId", position.ticket},
                             {"stopLoss", stop},
                             {"takeProfit", target}})
        .error;
}

ApiResponse<OrderMargin> MetaApiBroker::get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) {
    const QString symbol = native_symbol(creds, order.symbol);
    double price = order.order_type == OrderType::StopLoss ? order.stop_price : order.price;
    if (price <= 0)
        price = get_quotes(creds, {symbol}).data.value_or(QVector<BrokerQuote>()).value(0).ltp;
    if (price <= 0)
        return {false, std::nullopt, mta_tr("There is no price for %1.").arg(order.symbol)};
    auto& budget = MetaApiRateLimiter::instance();
    if (budget.tight(creds.access_token))
        return {false, std::nullopt, mta_tr("MetaApi's allowance of requests is nearly used up.")};
    budget.spend(creds.access_token, metaapi_credits::kRead);
    const bool buy = order.side == OrderSide::Buy;
    const auto resp = BrokerHttp::instance().post_json(mta_url(creds) + "/calculate-margin",
                                                       {{"symbol", symbol},
                                                        {"type", buy ? "ORDER_TYPE_BUY" : "ORDER_TYPE_SELL"},
                                                        {"volume", order.quantity},
                                                        {"openPrice", price}},
                                                       mta_headers(creds.api_key));
    if (!resp.success || !resp.json.contains("margin"))
        return {false, std::nullopt,
                resp.success ? mta_tr("MetaTrader cannot tell the margin of this order.") : mta_error(creds, resp)};
    OrderMargin margin;
    margin.symbol = order.symbol;
    margin.exchange = order.exchange;
    margin.side = buy ? "BUY" : "SELL";
    margin.quantity = order.quantity;
    margin.price = price;
    margin.total = mta_number(resp.json, "margin") * money_unit(creds);
    return {true, margin};
}

// ── Market data ─────────────────────────────────────────────────────────────

// A price costs 50 credits, a bar next to nothing, and the bar of this minute ends with the price.
ApiResponse<QVector<BrokerQuote>> MetaApiBroker::get_quotes(const BrokerCredentials& creds,
                                                            const QVector<QString>& symbols) {
    QVector<BrokerQuote> quotes;
    QString error;
    for (const QString& symbol : symbols) {
        const QString native = native_symbol(creds, symbol);
        int status = 0;
        const auto bars = mta_bars(creds, native, QStringLiteral("1m"), {}, 1, error, &status);
        if (!bars && status != 400 && status != 404)
            break; // nothing wrong with the symbol: the next one would fare no better
        if (!bars || bars->isEmpty())
            continue;
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QDateTime end = QDateTime::fromMSecsSinceEpoch(bars->last().timestamp, QTimeZone::utc()).addSecs(60);
        BrokerQuote quote = metatrader::quote(bars->last().close, 0, std::min(now, end), days(creds, native));
        if (now > end.addSecs(60))
            quote.bid = 0; // the last price there was, not one to deal at
        quote.symbol = symbol;
        quote.exchange = exchange_of(creds, native);
        quotes.append(quote);
    }
    if (quotes.isEmpty() && !error.isEmpty())
        return {false, std::nullopt, error};
    return {true, quotes};
}

ApiResponse<MarketDepth> MetaApiBroker::get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                                         const QString& exchange) {
    const auto read = mta_read(creds, "/symbols/" + mta_escaped(native_symbol(creds, symbol)) + "/current-price",
                               metaapi_credits::kRead, 5'000, 60'000);
    if (!read.data)
        return {false, std::nullopt, read.error};
    const double bid = mta_number(read.data->object(), "bid");
    const double ask = mta_number(read.data->object(), "ask");
    if (bid <= 0 || ask <= 0)
        return {false, std::nullopt, mta_tr("There is no price for %1.").arg(symbol)};
    MarketDepth depth;
    depth.symbol = symbol;
    depth.exchange = exchange;
    depth.bids = {{bid, 0, 0}};
    depth.asks = {{ask, 0, 0}};
    depth.ltp = bid;
    depth.top_of_book_only = true; // MetaTrader 4 has no more
    return {true, depth};
}

ApiResponse<QVector<BrokerCandle>> MetaApiBroker::get_history(const BrokerCredentials& creds, const QString& symbol,
                                                              const QString& resolution, const QString& from_date,
                                                              const QString& to_date) {
    const int minutes = bar_minutes(resolution);
    const QString timeframe = mta_timeframe(minutes);
    if (timeframe.isEmpty())
        return {false, std::nullopt, mta_tr("MetaTrader 4 has no bars of %1.").arg(resolution)};
    auto [from, end] = metatrader::range(from_date, to_date, minutes);

    // 1,000 bars at a time, from the end backwards.
    constexpr int kPage = 1000;
    const QString native = native_symbol(creds, symbol);
    QMap<qint64, BrokerCandle> bars;
    while (end >= from) {
        QString error;
        const auto page = mta_bars(creds, native, timeframe, end, kPage, error);
        if (!page)
            return {false, std::nullopt, error};
        QDateTime oldest = end;
        for (const BrokerCandle& bar : *page) {
            oldest = std::min(oldest, QDateTime::fromMSecsSinceEpoch(bar.timestamp, QTimeZone::utc()));
            if (bar.timestamp >= from.toMSecsSinceEpoch())
                bars.insert(bar.timestamp, bar);
        }
        if (page->size() < kPage || oldest >= end)
            break;
        end = oldest.addSecs(-1);
    }
    return {true, bars.values()};
}

} // namespace fincept::trading

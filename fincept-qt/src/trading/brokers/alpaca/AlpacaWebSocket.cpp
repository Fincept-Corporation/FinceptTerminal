#include "trading/brokers/alpaca/AlpacaWebSocket.h"

#include "core/logging/Logger.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::trading {
namespace {

constexpr const char* kAlpacaWsTag = "AlpacaWS";
constexpr const char* kAlpacaWsUrl = "wss://stream.data.alpaca.markets/v2/iex";
// A request over the plan's symbol limit (30 on the free one) is refused as a whole, so ask
// for few at a time: the ones that fit then still stream.
constexpr int kAlpacaSymbolsPerRequest = 10;

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down, silent reset once it is up again.
void log_alpaca_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(kAlpacaWsTag, key, 0);
    } else if (Logger::instance().transition(kAlpacaWsTag, key, 1)) {
        LOG_WARN(kAlpacaWsTag, "Alpaca WS disconnected");
    } else {
        LOG_DEBUG(kAlpacaWsTag, "Alpaca WS still disconnected");
    }
}

// "2026-12-28T15:30:00.123456789Z"
qint64 alpaca_time_ms(const QJsonValue& value) {
    const QDateTime time = QDateTime::fromString(value.toString().left(19) + QLatin1Char('Z'), Qt::ISODate);
    return time.isValid() ? time.toMSecsSinceEpoch() : 0;
}

BrokerTrade alpaca_trade(const QJsonObject& m, const QString& symbol) {
    BrokerTrade trade;
    trade.symbol = symbol;
    trade.price = m.value("p").toDouble();
    trade.size = m.value("s").toDouble();
    trade.exchange = m.value("x").toString();
    trade.timestamp = m.value("t").toString();
    trade.tape = m.value("z").toString();
    const QJsonArray conditions = m.value("c").toArray();
    for (const QJsonValue& code : conditions)
        trade.conditions.append(code.toString());
    return trade;
}

} // namespace

AlpacaWebSocket::AlpacaWebSocket(const QString& api_key, const QString& api_secret, QObject* parent)
    : BrokerWebSocketBase(parent), api_key_(api_key), api_secret_(api_secret), ws_(new WebSocketClient(this)) {
    connect(ws_, &WebSocketClient::connected, this,
            [this]() { send_json({{"action", "auth"}, {"key", api_key_}, {"secret", api_secret_}}); });
    connect(ws_, &WebSocketClient::disconnected, this, [this]() {
        signed_in_ = false;
        log_alpaca_stream_state(this, false);
        emit disconnected();
    });
    connect(ws_, &WebSocketClient::message_received, this, &AlpacaWebSocket::on_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &AlpacaWebSocket::error_occurred);
}

void AlpacaWebSocket::open() {
    ws_->connect_to(QString::fromLatin1(kAlpacaWsUrl));
    start_health_check();
}

void AlpacaWebSocket::close() {
    stop_health_check();
    signed_in_ = false;
    ws_->disconnect();
}

bool AlpacaWebSocket::is_connected() const {
    return signed_in_ && ws_->is_connected();
}

void AlpacaWebSocket::on_data_stall() {
    LOG_WARN(kAlpacaWsTag, "Data stall — forcing reconnect");
    ws_->disconnect();
    open();
}

// Crypto pairs ("BTC/USD") and option contracts are on streams of their own.
QString AlpacaWebSocket::feed_key(const Instrument& inst) const {
    const QString symbol = inst.symbol.toUpper();
    return symbol.contains(QLatin1Char('/')) || symbol.size() > 12 ? QString() : symbol;
}

void AlpacaWebSocket::send_json(const QJsonObject& message) {
    ws_->send(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void AlpacaWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    QStringList keys = feed_keys;
    if (keys.removeOne(depth_key()))
        keys.prepend(depth_key()); // the share on screen first, in case not all of them fit
    for (qsizetype at = 0; at < keys.size(); at += kAlpacaSymbolsPerRequest) {
        const QJsonArray symbols = QJsonArray::fromStringList(keys.mid(at, kAlpacaSymbolsPerRequest));
        send_json({{"action", subscribe ? "subscribe" : "unsubscribe"},
                   {"trades", symbols},
                   {"quotes", symbols},
                   {"dailyBars", symbols}});
    }
}

void AlpacaWebSocket::on_message(const QString& text) {
    const QJsonArray messages = QJsonDocument::fromJson(text.toUtf8()).array();
    for (const QJsonValue& value : messages) {
        const QJsonObject m = value.toObject();
        const QString type = m.value("T").toString();
        if (type == QLatin1String("success")) {
            if (m.value("msg").toString() != QLatin1String("authenticated"))
                continue; // "connected" comes first
            signed_in_ = true;
            limit_reported_ = false;
            resubscribe_all();
            log_alpaca_stream_state(this, true);
            emit connected();
            continue;
        }
        if (type == QLatin1String("error")) {
            on_error(m.value("code").toInt(), m.value("msg").toString());
            continue;
        }

        BrokerQuote change;
        if (type == QLatin1String("t")) {
            change.ltp = m.value("p").toDouble();
            change.timestamp = alpaca_time_ms(m.value("t"));
        } else if (type == QLatin1String("q")) {
            change.bid = m.value("bp").toDouble();
            change.ask = m.value("ap").toDouble();
            change.bid_size = m.value("bs").toDouble();
            change.ask_size = m.value("as").toDouble();
        } else if (type == QLatin1String("d")) {
            change.open = m.value("o").toDouble();
            change.high = m.value("h").toDouble();
            change.low = m.value("l").toDouble();
            change.volume = m.value("v").toDouble();
        } else {
            continue; // the list of subscriptions, …
        }
        const QString key = m.value("S").toString();
        const auto wanted = listing(key);
        if (!wanted)
            continue;
        note_tick();
        change.symbol = wanted->symbol;
        change.exchange = wanted->exchange;
        emit tick_received(merge_tick(key, change));
        if (type == QLatin1String("t") && wants_depth(key))
            emit trade_received(alpaca_trade(m, wanted->symbol));
    }
}

void AlpacaWebSocket::on_error(int code, const QString& text) {
    LOG_WARN(kAlpacaWsTag, logf("Alpaca stream error", {{"code", code}, {"error", text}}));
    switch (code) {
        case 402: // the keys are wrong or for the other environment; trying again cannot help
            close();
            emit error_occurred(tr("Alpaca refused the live-data sign-in: %1").arg(text));
            break;
        case 405:
            if (!limit_reported_)
                emit error_occurred(tr("Your Alpaca plan streams no more symbols at once. The others are polled."));
            limit_reported_ = true;
            break;
        case 406:
            emit error_occurred(tr("Alpaca allows one live-data connection, and another program is using it."));
            break;
        default:
            emit error_occurred(tr("Alpaca live data: %1").arg(text));
            break;
    }
}

} // namespace fincept::trading

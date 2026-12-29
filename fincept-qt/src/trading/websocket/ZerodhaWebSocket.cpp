#include "trading/websocket/ZerodhaWebSocket.h"

#include "core/logging/Logger.h"
#include "trading/websocket/KiteFeedFrames.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::trading {
namespace {

constexpr const char* kKiteWsTag = "ZerodhaWS";
constexpr int kKiteTokensPerRequest = 200;

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts, e.g. a 403 handshake), silent
// reset once it is up again.
void log_kite_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(kKiteWsTag, key, 0);
    } else if (Logger::instance().transition(kKiteWsTag, key, 1)) {
        LOG_WARN(kKiteWsTag, "Zerodha WS disconnected");
    } else {
        LOG_DEBUG(kKiteWsTag, "Zerodha WS still disconnected");
    }
}

QJsonArray kite_tokens(const QStringList& feed_keys, qsizetype from) {
    QJsonArray tokens;
    for (const QString& key : feed_keys.mid(from, kKiteTokensPerRequest))
        tokens.append(key.toLongLong());
    return tokens;
}

} // namespace

ZerodhaWebSocket::ZerodhaWebSocket(const QString& api_key, const QString& access_token, QObject* parent)
    : BrokerWebSocketBase(parent), api_key_(api_key), access_token_(access_token), ws_(new WebSocketClient(this)) {
    connect(ws_, &WebSocketClient::connected, this, [this]() {
        resubscribe_all();
        log_kite_stream_state(this, true);
        emit connected();
    });
    connect(ws_, &WebSocketClient::disconnected, this, [this]() {
        log_kite_stream_state(this, false);
        emit disconnected();
    });
    connect(ws_, &WebSocketClient::binary_message_received, this, &ZerodhaWebSocket::on_message);
    connect(ws_, &WebSocketClient::message_received, this, &ZerodhaWebSocket::on_text);
    connect(ws_, &WebSocketClient::error_occurred, this, &ZerodhaWebSocket::error_occurred);
}

void ZerodhaWebSocket::open() {
    ws_->connect_to(QStringLiteral("wss://ws.kite.trade?api_key=%1&access_token=%2").arg(api_key_, access_token_));
    start_health_check();
}

void ZerodhaWebSocket::close() {
    stop_health_check();
    ws_->disconnect();
}

bool ZerodhaWebSocket::is_connected() const {
    return ws_->is_connected();
}

void ZerodhaWebSocket::on_data_stall() {
    LOG_WARN(kKiteWsTag, "Data stall — forcing reconnect");
    ws_->disconnect();
    open();
}

void ZerodhaWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (qsizetype at = 0; at < feed_keys.size(); at += kKiteTokensPerRequest) {
        const QJsonObject request{{"a", subscribe ? "subscribe" : "unsubscribe"}, {"v", kite_tokens(feed_keys, at)}};
        ws_->send(QJsonDocument(request).toJson(QJsonDocument::Compact));
    }
    if (!subscribe)
        return;
    send_mode(all_full() ? "full" : "quote", feed_keys);
    if (!all_full() && feed_keys.contains(depth_key()))
        send_mode("full", {depth_key()});
}

void ZerodhaWebSocket::on_depth_key_changed(const QString& old_key, const QString& new_key) {
    if (!is_connected() || all_full())
        return;
    if (!old_key.isEmpty())
        send_mode("quote", {old_key});
    if (!new_key.isEmpty())
        send_mode("full", {new_key});
}

void ZerodhaWebSocket::send_mode(const char* mode, const QStringList& feed_keys) {
    for (qsizetype at = 0; at < feed_keys.size(); at += kKiteTokensPerRequest) {
        const QJsonObject request{{"a", "mode"},
                                  {"v", QJsonArray{QString::fromLatin1(mode), kite_tokens(feed_keys, at)}}};
        ws_->send(QJsonDocument(request).toJson(QJsonDocument::Compact));
    }
}

void ZerodhaWebSocket::on_message(const QByteArray& message) {
    const QVector<KiteTick> ticks = kite_ticks(message);
    for (const KiteTick& tick : ticks) {
        const QString key = QString::number(tick.token);
        const auto wanted = listing(key);
        if (!wanted)
            continue;
        note_tick();
        BrokerQuote quote = tick.quote;
        quote.symbol = wanted->symbol;
        quote.exchange = wanted->exchange;
        if (quote.ltp > 0.0)
            emit tick_received(quote);
        if (tick.depth && wants_depth(key)) {
            MarketDepth depth = *tick.depth;
            depth.symbol = wanted->symbol;
            depth.exchange = wanted->exchange;
            depth.ltp = quote.ltp;
            emit depth_received(depth);
        }
    }
}

// {"type":"order","data":{…}}, {"type":"error","data":"…"}
void ZerodhaWebSocket::on_text(const QString& text) {
    const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
    const QString type = message.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("order")) {
        emit order_update_received();
    } else if (type == QLatin1String("error")) {
        const QString error = message.value(QStringLiteral("data")).toString();
        LOG_WARN(kKiteWsTag, logf("Kite ticker error", {{"error", error}}));
        emit error_occurred(error);
    }
}

} // namespace fincept::trading

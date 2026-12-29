#include "trading/websocket/AngelOneWebSocket.h"

#include "core/logging/Logger.h"
#include "trading/websocket/AngelFeedFrames.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>

namespace fincept::trading {
namespace {

constexpr const char* kAngelWsTag = "AngelOneWS";
constexpr const char* kAngelWsUrl = "wss://smartapisocket.angelone.in/smart-stream";
constexpr int kAngelPingMs = 10'000;
constexpr int kAngelTokensPerRequest = 500;
constexpr int kAngelSnapQuote = 3;

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is up
// again.
void log_angel_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(kAngelWsTag, key, 0);
    } else if (Logger::instance().transition(kAngelWsTag, key, 1)) {
        LOG_WARN(kAngelWsTag, "Angel One WS disconnected");
    } else {
        LOG_DEBUG(kAngelWsTag, "Angel One WS still disconnected");
    }
}

} // namespace

AngelOneWebSocket::AngelOneWebSocket(const QString& api_key, const QString& client_code, const QString& access_token,
                                     const QString& feed_token, QObject* parent)
    : BrokerWebSocketBase(parent), ws_(new WebSocketClient(this)) {
    ws_->set_handshake_headers({{"Authorization", "Bearer " + access_token.toUtf8()},
                                {"x-api-key", api_key.toUtf8()},
                                {"x-client-code", client_code.toUtf8()},
                                {"x-feed-token", feed_token.toUtf8()}});
    connect(ws_, &WebSocketClient::connected, this, [this]() {
        ping_timer_.start();
        resubscribe_all();
        log_angel_stream_state(this, true);
        emit connected();
    });
    connect(ws_, &WebSocketClient::disconnected, this, [this]() {
        ping_timer_.stop();
        log_angel_stream_state(this, false);
        emit disconnected();
    });
    connect(ws_, &WebSocketClient::binary_message_received, this, &AngelOneWebSocket::on_message);
    connect(ws_, &WebSocketClient::message_received, this, &AngelOneWebSocket::on_text);
    connect(ws_, &WebSocketClient::error_occurred, this, &AngelOneWebSocket::error_occurred);

    // A text of this protocol, not a WebSocket ping: without it Angel One hangs up.
    ping_timer_.setInterval(kAngelPingMs);
    connect(&ping_timer_, &QTimer::timeout, this, [this]() { ws_->send(QStringLiteral("ping")); });
}

void AngelOneWebSocket::open() {
    ws_->connect_to(QString::fromLatin1(kAngelWsUrl));
    start_health_check();
}

void AngelOneWebSocket::close() {
    stop_health_check();
    ping_timer_.stop();
    ws_->disconnect();
}

bool AngelOneWebSocket::is_connected() const {
    return ws_->is_connected();
}

void AngelOneWebSocket::on_data_stall() {
    LOG_WARN(kAngelWsTag, "Data stall — forcing reconnect");
    ws_->disconnect();
    open();
}

QString AngelOneWebSocket::feed_key(const Instrument& inst) const {
    const int type = angel_exchange_type(inst.exchange);
    const QString token = numeric_id(inst);
    return type == 0 || token.isEmpty() ? QString() : QString::number(type) + QLatin1Char('|') + token;
}

void AngelOneWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (qsizetype at = 0; at < feed_keys.size(); at += kAngelTokensPerRequest) {
        QMap<int, QJsonArray> tokens; // by exchange type
        for (const QString& key : feed_keys.mid(at, kAngelTokensPerRequest))
            tokens[key.section(QLatin1Char('|'), 0, 0).toInt()].append(key.section(QLatin1Char('|'), 1));
        QJsonArray lists;
        for (auto it = tokens.cbegin(); it != tokens.cend(); ++it)
            lists.append(QJsonObject{{"exchangeType", it.key()}, {"tokens", it.value()}});
        const QJsonObject request{{"correlationID", "fincept"},
                                  {"action", subscribe ? 1 : 0},
                                  {"params", QJsonObject{{"mode", kAngelSnapQuote}, {"tokenList", lists}}}};
        ws_->send(QJsonDocument(request).toJson(QJsonDocument::Compact));
    }
}

void AngelOneWebSocket::on_message(const QByteArray& message) {
    const auto tick = angel_tick(message);
    const auto wanted = tick ? listing(tick->feed_key) : std::nullopt;
    if (!tick || !wanted)
        return;
    note_tick();
    BrokerQuote quote = tick->quote;
    quote.symbol = wanted->symbol;
    quote.exchange = wanted->exchange;
    if (quote.ltp > 0.0)
        emit tick_received(quote);
    if (tick->depth && wants_depth(tick->feed_key)) {
        MarketDepth depth = *tick->depth;
        depth.symbol = wanted->symbol;
        depth.exchange = wanted->exchange;
        depth.ltp = quote.ltp;
        emit depth_received(depth);
    }
}

// "pong", or a refusal: {"correlationID":…,"errorCode":"E1002","errorMessage":"…"}
void AngelOneWebSocket::on_text(const QString& text) {
    const QString error =
        QJsonDocument::fromJson(text.toUtf8()).object().value(QStringLiteral("errorMessage")).toString();
    if (error.isEmpty())
        return;
    LOG_WARN(kAngelWsTag, logf("SmartStream error", {{"error", error}}));
    emit error_occurred(error);
}

} // namespace fincept::trading

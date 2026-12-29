#include "trading/websocket/FyersWebSocket.h"

#include "core/logging/Logger.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::trading {
namespace {

constexpr const char* kFyersWsTag = "FyersWS";
constexpr const char* kFyersWsUrl = "wss://socket.fyers.in/hsm/v1-5/prod";
constexpr int kFyersPingMs = 10'000;
constexpr int kFyersRetrySignInMs = 5 * 60'000;
constexpr int kFyersTopicsPerRequest = 1500;

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down, silent reset once it is up again.
void log_fyers_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(kFyersWsTag, key, 0);
    } else if (Logger::instance().transition(kFyersWsTag, key, 1)) {
        LOG_WARN(kFyersWsTag, "Fyers WS disconnected");
    } else {
        LOG_DEBUG(kFyersWsTag, "Fyers WS still disconnected");
    }
}

QJsonObject fyers_token_claims(const QString& jwt) {
    const QByteArray payload = jwt.section(QLatin1Char('.'), 1, 1).toLatin1();
    return QJsonDocument::fromJson(QByteArray::fromBase64(payload, QByteArray::Base64UrlEncoding)).object();
}

} // namespace

FyersWebSocket::FyersWebSocket(const QString& app_id, const QString& access_token, QObject* parent)
    : BrokerWebSocketBase(parent), ws_(new WebSocketClient(this)) {
    const QJsonObject claims = fyers_token_claims(access_token);
    login_ends_s_ = claims.value(QStringLiteral("exp")).toInteger();
    if (!access_token.isEmpty())
        session_ids_ << app_id + QLatin1Char(':') + access_token;
    if (const QString key = claims.value(QStringLiteral("hsm_key")).toString(); !key.isEmpty())
        session_ids_ << key;

    connect(ws_, &WebSocketClient::connected, this, &FyersWebSocket::on_transport_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &FyersWebSocket::on_disconnected);
    connect(ws_, &WebSocketClient::binary_message_received, this, &FyersWebSocket::on_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &FyersWebSocket::error_occurred);

    ping_timer_.setInterval(kFyersPingMs);
    connect(&ping_timer_, &QTimer::timeout, this, [this]() { ws_->send_binary(QByteArray("\x00\x01\x0b", 3)); });
    retry_timer_.setSingleShot(true);
    retry_timer_.setInterval(kFyersRetrySignInMs);
    connect(&retry_timer_, &QTimer::timeout, this, &FyersWebSocket::open);
}

void FyersWebSocket::open() {
    if (session_ids_.isEmpty()) {
        emit error_occurred(tr("There is no Fyers login to stream with."));
        return;
    }
    if (login_expired())
        return;
    retry_timer_.stop();
    ws_->connect_to(QString::fromLatin1(kFyersWsUrl));
    start_health_check();
}

void FyersWebSocket::close() {
    stop_health_check();
    retry_timer_.stop();
    ping_timer_.stop();
    signed_in_ = false;
    ws_->disconnect();
}

bool FyersWebSocket::is_connected() const {
    return signed_in_ && ws_->is_connected();
}

void FyersWebSocket::on_data_stall() {
    LOG_WARN(kFyersWsTag, "Data stall — forcing reconnect");
    close();
    open();
}

bool FyersWebSocket::login_expired() {
    if (login_ends_s_ <= 0 || QDateTime::currentSecsSinceEpoch() < login_ends_s_)
        return false;
    ws_->disconnect();
    emit error_occurred(QStringLiteral("[TOKEN_EXPIRED] ") + tr("The Fyers login has expired. Sign in again."));
    return true;
}

void FyersWebSocket::on_transport_connected() {
    signed_in_ = false;
    unacknowledged_ = 0;
    feed_.clear();
    if (login_expired()) // the client reconnects by itself, also overnight
        return;
    ws_->send_binary(fyers_sign_in(session_ids_.at(session_id_)));
}

void FyersWebSocket::on_disconnected() {
    ping_timer_.stop();
    signed_in_ = false;
    log_fyers_stream_state(this, false);
    emit disconnected();
}

// ── Subscriptions ─────────────────────────────────────────────────────────────

void FyersWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (qsizetype at = 0; at < feed_keys.size(); at += kFyersTopicsPerRequest)
        ws_->send_binary(fyers_topic_request(feed_keys.mid(at, kFyersTopicsPerRequest), subscribe));
}

// The order book is a topic of its own.
void FyersWebSocket::on_depth_key_changed(const QString& old_key, const QString& new_key) {
    if (!is_connected())
        return;
    if (const QString topic = fyers_depth_topic(old_key); !topic.isEmpty())
        ws_->send_binary(fyers_topic_request({topic}, false));
    if (const QString topic = fyers_depth_topic(new_key); !topic.isEmpty())
        ws_->send_binary(fyers_topic_request({topic}, true));
}

// ── Messages ──────────────────────────────────────────────────────────────────

void FyersWebSocket::on_message(const QByteArray& message) {
    if (message.size() < 3)
        return;
    const auto type = static_cast<FyersMessage>(static_cast<uchar>(message.at(2)));
    switch (type) {
        case FyersMessage::SignIn:
            on_sign_in_answer(message);
            break;
        case FyersMessage::Data:
            on_data(message);
            break;
        case FyersMessage::Subscribe:
        case FyersMessage::Unsubscribe:
        case FyersMessage::Mode: {
            const QByteArray answer = fyers_fields(message).value(1);
            if (!answer.isEmpty() && !answer.startsWith('K')) {
                LOG_WARN(kFyersWsTag, logf("Fyers refused a live-data request",
                                           {{"type", static_cast<int>(type)}, {"answer", QString::fromUtf8(answer)}}));
                emit error_occurred(tr("Fyers refused a live-data request: %1").arg(QString::fromUtf8(answer)));
            }
            break;
        }
        case FyersMessage::Notice: { // such as more symbols than the plan allows
            const QString text = QString::fromUtf8(fyers_fields(message).value(2));
            LOG_WARN(kFyersWsTag, logf("Notice from Fyers' live feed", {{"text", text}}));
            if (!text.isEmpty())
                emit error_occurred(text);
            break;
        }
        default:
            break;
    }
}

void FyersWebSocket::on_sign_in_answer(const QByteArray& message) {
    const QHash<int, QByteArray> fields = fyers_fields(message);
    if (fields.value(1) != "K") {
        LOG_WARN(kFyersWsTag, logf("Fyers refused the live-data sign-in",
                                   {{"way", session_id_ + 1}, {"of", static_cast<int>(session_ids_.size())}}));
        ws_->disconnect();
        if (++session_id_ < session_ids_.size()) {
            open();
            return;
        }
        session_id_ = 0;
        stop_health_check();
        retry_timer_.start();
        emit error_occurred(tr("Fyers refused the live-data sign-in. The terminal tries again in five minutes."));
        return;
    }
    // Four bytes that no field id is documented for, next to the answer.
    ack_interval_ = 0;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        if (it.key() != 1 && it.value().size() == 4)
            ack_interval_ = qFromBigEndian<quint32>(it.value().constData());
    }
    signed_in_ = true;
    ws_->send_binary(fyers_full_mode());
    ping_timer_.start();
    resubscribe_all();
    on_depth_key_changed({}, depth_key());
    log_fyers_stream_state(this, true);
    emit connected();
}

void FyersWebSocket::on_data(const QByteArray& message) {
    const FyersFeed::Changes changes = feed_.apply(message);
    if (ack_interval_ > 0 && ++unacknowledged_ >= ack_interval_) {
        unacknowledged_ = 0;
        ws_->send_binary(fyers_ack(changes.message_number));
    }
    if (!changes.complete)
        LOG_WARN_RL(kFyersWsTag, QStringLiteral("odd_data"), 60000,
                    logf("Part of a data message was not understood", {{"bytes", message.size()}}));

    for (const FyersFeed::Topic& topic : changes.topics) {
        const bool depth = topic.name.startsWith(QLatin1String("dp|"));
        const QString key = depth ? QStringLiteral("sf") + topic.name.mid(2) : topic.name;
        const auto wanted = listing(key);
        if (!wanted)
            continue;
        note_tick();
        if (depth) {
            if (!wants_depth(key))
                continue;
            MarketDepth book = fyers_depth(topic);
            book.symbol = wanted->symbol;
            book.exchange = wanted->exchange;
            emit depth_received(book);
        } else {
            BrokerQuote quote = fyers_quote(topic);
            quote.symbol = wanted->symbol;
            quote.exchange = wanted->exchange;
            if (quote.ltp > 0.0)
                emit tick_received(quote);
        }
    }
}

} // namespace fincept::trading

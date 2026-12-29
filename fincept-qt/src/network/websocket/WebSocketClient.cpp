#include "network/websocket/WebSocketClient.h"

#include "core/logging/Logger.h"
#include "core/net/NetworkWatch.h"

#include <QDateTime>
#include <QMetaObject>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace fincept {

namespace {
constexpr const char* kTag = "WS";

// Mask credential-bearing query values so they never reach the log file.
// Applied to every URL we log — these are all bearer credentials.
//
// The old pattern was `token=[^&]*` only, which missed the `api_key=` that
// Zerodha's socket URL carries (and `auth=`, `apikey=`, `secret=`, …), so those
// were logged verbatim. The capture group keeps the parameter name — including
// any prefix such as `access_token=` — and replaces only its value.
QString redact_url(const QString& url) {
    QString out = url;
    static const QRegularExpression re(QStringLiteral("(api_?key|auth|token|secret|password|signature)=[^&]*"),
                                       QRegularExpression::CaseInsensitiveOption);
    out.replace(re, QStringLiteral("\\1=REDACTED"));
    return out;
}

QString thread_label() {
    auto* t = QThread::currentThread();
    if (!t)
        return QStringLiteral("?");
    const QString name = t->objectName();
    return name.isEmpty() ? QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(t), 0, 16) : name;
}

// Run `fn` on `target`'s own thread. If we're already there, runs immediately;
// otherwise posts via QMetaObject::invokeMethod with QueuedConnection.
//
// Why: QWebSocket / QSslSocket internally bind QSocketNotifier and QTimer to
// the thread that called open()/close()/sendXxx(). Calling those methods from
// another thread corrupts the notifier table — Qt logs "QSocketNotifier:
// Socket notifiers cannot be enabled or disabled from another thread" and then
// the socket eventually crashes with a use-after-free in SSL_CTX_free during
// teardown. Marshalling fixes this for every public WebSocketClient method.
template <typename Fn>
void run_on_owning_thread(QObject* target, Fn&& fn) {
    if (!target)
        return;
    if (QThread::currentThread() == target->thread()) {
        fn();
    } else {
        QMetaObject::invokeMethod(target, std::forward<Fn>(fn), Qt::QueuedConnection);
    }
}
} // namespace

#ifdef HAS_QT_WEBSOCKETS

WebSocketClient::WebSocketClient(QObject* parent)
    : QObject(parent), reconnect_timer_(this), handshake_timer_(this), ping_timer_(this) {
    // Parent the QWebSocket to `this` so moveToThread on WebSocketClient
    // also relocates the socket (and the QSocketNotifier / QTimer children
    // that QWebSocket creates internally). Otherwise the socket stays on
    // the construction thread while the wrapper has worker-thread affinity,
    // and every connect/close/send call is a cross-thread access — Qt logs
    // "QSocketNotifier: Socket notifiers cannot be enabled or disabled from
    // another thread" and the SSL context eventually use-after-frees on
    // teardown.
    socket_ = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(socket_, &QWebSocket::connected, this, &WebSocketClient::on_connected);
    connect(socket_, &QWebSocket::disconnected, this, &WebSocketClient::on_disconnected);
    connect(socket_, &QWebSocket::textMessageReceived, this, &WebSocketClient::on_text_received);
    connect(socket_, &QWebSocket::binaryMessageReceived, this, &WebSocketClient::on_binary_received);
    connect(socket_, &QWebSocket::errorOccurred, this, &WebSocketClient::on_error);
    connect(socket_, &QWebSocket::pong, this, &WebSocketClient::on_pong);
    connect(&reconnect_timer_, &QTimer::timeout, this, &WebSocketClient::attempt_reconnect);
    reconnect_timer_.setSingleShot(true);
    connect(&handshake_timer_, &QTimer::timeout, this, &WebSocketClient::on_handshake_timeout);
    handshake_timer_.setSingleShot(true);
    connect(&ping_timer_, &QTimer::timeout, this, &WebSocketClient::check_link);
    connect(&net::NetworkWatch::instance(), &net::NetworkWatch::back, this, &WebSocketClient::on_network_back);
}

void WebSocketClient::connect_to(const QString& url) {
    QPointer<WebSocketClient> self(this);
    const QString u = url;
    run_on_owning_thread(this, [self, u]() {
        if (!self)
            return;
        self->url_ = u;
        self->retries_ = 0;
        self->refusals_ = 0;
        self->reconnect_stopped_ = false; // a fresh connect re-enables auto-reconnect
        LOG_DEBUG(kTag, QString("[%1] Connecting to %2").arg(thread_label(), redact_url(u)));
        self->open_socket();
    });
}

void WebSocketClient::set_handshake_headers(const QList<QPair<QByteArray, QByteArray>>& headers) {
    QPointer<WebSocketClient> self(this);
    run_on_owning_thread(this, [self, headers]() {
        if (self)
            self->handshake_headers_ = headers;
    });
}

// One attempt, first or repeated. It ends in on_connected() or on_disconnected();
// an address Qt cannot use ends it here.
void WebSocketClient::open_socket() {
    ++attempt_;
    // The owner may re-open while a retry is scheduled: that timer must not fire
    // into the connection being made now.
    reconnect_timer_.stop();
    ping_timer_.stop();
    refusal_status_ = 0;
    state_ = State::Connecting;
    // Qt gives up on an unreachable address by itself, but waits for ever when the
    // link dies during the TLS or HTTP part of the handshake.
    handshake_timer_.start(timing_.handshake_timeout_ms);
    QPointer<WebSocketClient> self(this);
    const quint64 attempt = attempt_;
    QNetworkRequest request{QUrl(url_)};
    for (const auto& header : std::as_const(handshake_headers_))
        request.setRawHeader(header.first, header.second);
    socket_->open(request);
    // A bad URL or an unknown scheme is reported with an error alone, without a
    // `disconnected`, and trying again cannot change it.
    if (self && attempt == attempt_ && state() == State::Connecting &&
        socket_->state() == QAbstractSocket::UnconnectedState)
        end_connection(tr("The address of this connection cannot be opened: %1").arg(socket_->errorString()));
}

void WebSocketClient::disconnect() {
    QPointer<WebSocketClient> self(this);
    run_on_owning_thread(this, [self]() {
        if (!self)
            return;
        LOG_DEBUG(kTag, QString("[%1] Disconnect requested for %2").arg(thread_label(), redact_url(self->url_)));
        // An explicit close is not a dropped connection: without this, the
        // `disconnected` signal that close() produces below scheduled an automatic
        // reconnect and the owner's "disconnect" re-opened the socket behind its back.
        // The next connect_to() re-enables auto-reconnect; unexpected drops still retry.
        self->reconnect_stopped_ = true;
        self->reconnect_timer_.stop();
        self->ping_timer_.stop();
        self->state_ = State::Idle;
        self->socket_->close();
    });
}

void WebSocketClient::stop_reconnect() {
    QPointer<WebSocketClient> self(this);
    run_on_owning_thread(this, [self]() {
        if (!self)
            return;
        self->reconnect_stopped_ = true;
        self->reconnect_timer_.stop();
        // An open connection stays open (its own end is not retried, on_disconnected).
        if (self->state() == State::Waiting || self->state() == State::GaveUp)
            self->state_ = State::Idle;
        LOG_INFO(kTag, QString("[%1] Auto-reconnect halted for %2 (fatal error or explicit stop)")
                           .arg(thread_label(), redact_url(self->url_)));
    });
}

void WebSocketClient::send(const QString& message) {
    QPointer<WebSocketClient> self(this);
    const QString m = message;
    run_on_owning_thread(this, [self, m]() {
        if (!self)
            return;
        self->socket_->sendTextMessage(m);
    });
}

void WebSocketClient::send_binary(const QByteArray& data) {
    QPointer<WebSocketClient> self(this);
    const QByteArray d = data;
    run_on_owning_thread(this, [self, d]() {
        if (!self)
            return;
        self->socket_->sendBinaryMessage(d);
    });
}

bool WebSocketClient::is_connected() const {
    // Read of QAbstractSocket::state is documented as thread-safe.
    return socket_ && socket_->state() == QAbstractSocket::ConnectedState;
}

// Outage state of one client for the log: the first failure of an outage is a WARN,
// later failed attempts are DEBUG, and the reconnect says how long it was down.
static QString ws_outage_key(const void* client) {
    return QStringLiteral("ws|") + QString::number(reinterpret_cast<quintptr>(client), 16);
}

void WebSocketClient::on_connected() {
    fincept::LogTransition was;
    auto& logger = fincept::Logger::instance();
    if (logger.transition_possible(0) && logger.transition(kTag, ws_outage_key(this), 0, &was))
        LOG_INFO(kTag, fincept::logf("WebSocket reconnected", {{"url", redact_url(url_)},
                                                               {"failed_attempts", was.observations_in_previous},
                                                               {"outage_s", was.ms_in_previous / 1000}}));
    else
        LOG_INFO(kTag, QString("[%1] Connected to %2").arg(thread_label(), redact_url(url_)));
    // A reconnect timer armed by an earlier drop (e.g. a stale `disconnected` that
    // arrived after the owner had already re-opened the socket) must not fire into
    // a live connection.
    reconnect_timer_.stop();
    handshake_timer_.stop();
    // retries_ starts over only when the connection lasts (on_disconnected): a server
    // that accepts and then hangs up — how many refuse a login — must meet the same
    // growing delays as one that does not answer.
    connected_since_.start();
    refusals_ = 0;
    unanswered_pings_ = 0;
    heard_ = false;
    answers_pings_ = false; // learnt per connection: another server may answer the same address
    state_ = State::Connected;
    ping_timer_.start(timing_.ping_interval_ms);
    emit connected();
}

void WebSocketClient::on_disconnected() {
    const State was = state();
    if (was == State::Waiting || was == State::GaveUp)
        return; // drop_connection() has already ended this connection
    if (fincept::Logger::instance().transition(kTag, ws_outage_key(this), 1))
        LOG_WARN(kTag, QString("[%1] Disconnected from %2 (state=%3)")
                           .arg(thread_label(), redact_url(url_))
                           .arg(static_cast<int>(socket_ ? socket_->state() : QAbstractSocket::UnconnectedState)));
    else
        LOG_DEBUG(kTag, QString("[%1] Still disconnected from %2").arg(thread_label(), redact_url(url_)));
    if (was == State::Connected && connected_since_.elapsed() >= timing_.stable_after_ms)
        retries_ = 0;
    if (was == State::Connecting && ws_policy::is_permanent_refusal(refusal_status_))
        ++refusals_;
    end_connection(refusals_ >= ws_policy::kMaxRefusals
                       ? tr("The server refused the connection %1 times (HTTP %2)").arg(refusals_).arg(refusal_status_)
                       : QString());
}

// The connection or attempt is over. What follows is settled before the owner hears
// of it, so state() is right inside its handlers and what it does there (connect_to,
// stop_reconnect) is not undone afterwards.
void WebSocketClient::end_connection(const QString& give_up_reason) {
    handshake_timer_.stop();
    ping_timer_.stop();
    if (reconnect_stopped_) {
        // Explicit disconnect() or stop_reconnect(): expected, not an error.
        state_ = State::Idle;
        LOG_INFO(kTag, QString("[%1] Auto-reconnect disabled — not reconnecting %2")
                           .arg(thread_label(), redact_url(url_)));
    } else if (!give_up_reason.isEmpty()) {
        state_ = State::GaveUp;
        LOG_ERROR(kTag, QString("[%1] Not reconnecting %2: %3").arg(thread_label(), redact_url(url_), give_up_reason));
    } else {
        state_ = State::Waiting;
        const int delay =
            static_cast<int>(ws_policy::reconnect_delay_ms(retries_, QRandomGenerator::global()->generateDouble()) *
                             timing_.retry_scale);
        reconnect_timer_.start(delay);
        if (retries_ == ws_policy::kFastAttempts)
            LOG_WARN(kTag, QString("[%1] Still no connection to %2 after %3 attempts, trying every 30-60 s from now on")
                               .arg(thread_label(), redact_url(url_))
                               .arg(retries_));
        else
            LOG_DEBUG(kTag, QString("[%1] Scheduling reconnect attempt %2 in %3ms")
                                .arg(thread_label())
                                .arg(retries_ + 1)
                                .arg(delay));
    }
    QPointer<WebSocketClient> self(this);
    const quint64 attempt = attempt_;
    emit disconnected();
    if (self && attempt == attempt_ && state() == State::GaveUp)
        emit gave_up(give_up_reason);
}

void WebSocketClient::on_text_received(const QString& msg) {
    heard_ = true;
    emit message_received(msg);
}

void WebSocketClient::on_binary_received(const QByteArray& data) {
    heard_ = true;
    emit binary_message_received(data);
}

void WebSocketClient::on_pong() {
    heard_ = true;
    answers_pings_ = true;
}

// Every ping_interval_ms while connected. Whatever arrives proves the link, silence is
// answered with a ping, and a second ping without an answer means the link is gone.
// It takes two so that a GUI thread that was blocked for a while (this timer runs
// before the waiting pong is read) does not condemn a live link.
void WebSocketClient::check_link() {
    const bool heard = std::exchange(heard_, false);
    if (heard) {
        unanswered_pings_ = 0;
        net::NetworkWatch::instance().heard();
        if (ping_timer_.interval() != timing_.ping_interval_ms) // it was a quick check (on_network_back)
            ping_timer_.start(timing_.ping_interval_ms);
    }
    // A busy server is pinged too until it has answered once: only then does its
    // silence mean anything later. One that never answers is left alone; the pings
    // still make the system notice a dead link, only later.
    if (heard && answers_pings_)
        return;
    if (answers_pings_ && unanswered_pings_ >= ws_policy::kMaxUnansweredPings) {
        drop_connection(tr("The server stopped responding"));
        return;
    }
    ++unanswered_pings_;
    socket_->ping();
}

// The network was gone, or the computer slept: a retry need not wait any longer, and an open
// connection may be dead without this side having noticed.
void WebSocketClient::on_network_back(bool after_sleep) {
    if (reconnect_stopped_)
        return;
    switch (state()) {
        case State::Waiting:
            retries_ = 0;
            // Not all sockets in the same instant.
            reconnect_timer_.start(static_cast<int>(QRandomGenerator::global()->bounded(1000) * timing_.retry_scale));
            break;
        case State::Connecting: // into the void, perhaps
            retries_ = 0;
            open_socket();
            break;
        case State::Connected:
            if (after_sleep && !answers_pings_) { // it would never tell
                drop_connection(tr("The connection did not survive the sleep"));
                break;
            }
            heard_ = false;
            unanswered_pings_ = 1;
            socket_->ping();
            ping_timer_.start(std::min(timing_.quick_ping_ms, timing_.ping_interval_ms));
            break;
        case State::Idle:
        case State::GaveUp:
            break;
    }
}

void WebSocketClient::on_handshake_timeout() {
    drop_connection(
        tr("The server did not complete the connection within %1 seconds").arg(timing_.handshake_timeout_ms / 1000));
}

// Ends a connection that will not end by itself.
void WebSocketClient::drop_connection(const QString& reason) {
    QPointer<WebSocketClient> self(this);
    const quint64 attempt = attempt_;
    if (state() != State::Idle) // Idle: the owner is closing it, there is nothing to report
        report_error(reason, static_cast<int>(QAbstractSocket::SocketTimeoutError));
    if (!self || attempt != attempt_)
        return; // the owner re-opened the socket from its error handler
    socket_->abort();
    // abort() reports `disconnected` before it returns; should it not, the attempt
    // must end all the same.
    if (self && attempt == attempt_ && (state() == State::Connecting || state() == State::Connected))
        on_disconnected();
}

void WebSocketClient::on_error(QAbstractSocket::SocketError err) {
    const QString es = socket_ ? socket_->errorString() : QStringLiteral("(no socket)");
    // Kept for on_disconnected(): the refusal comes first, and an error about the
    // connection closing may follow it.
    if (const int status = ws_policy::handshake_refusal_status(es); status != 0 && state() == State::Connecting)
        refusal_status_ = status;
    report_error(es, static_cast<int>(err));
}

void WebSocketClient::report_error(const QString& es, int code) {
    // A reconnect follows (on_disconnected): the first error of an outage is a WARN
    // with its reason, the repeats of the retry loop are DEBUG. Giving up is the ERROR.
    if (fincept::Logger::instance().transition(kTag, ws_outage_key(this), 1))
        LOG_WARN(kTag, QString("[%1] Error on %2: %3 (code=%4)").arg(thread_label(), redact_url(url_), es).arg(code));
    else
        LOG_DEBUG(kTag, QString("[%1] Error on %2: %3 (code=%4)").arg(thread_label(), redact_url(url_), es).arg(code));
    emit error_occurred(es);
}

void WebSocketClient::attempt_reconnect() {
    if (reconnect_stopped_) {
        LOG_DEBUG(
            kTag,
            QString("[%1] attempt_reconnect skipped for %2 (stop_reconnect)").arg(thread_label(), redact_url(url_)));
        return;
    }
    ++retries_;
    LOG_DEBUG(kTag, QString("[%1] Reconnect attempt %2 to %3").arg(thread_label()).arg(retries_).arg(redact_url(url_)));
    open_socket();
}

#else // No Qt WebSockets — stub implementations

WebSocketClient::WebSocketClient(QObject* parent) : QObject(parent) {}
void WebSocketClient::connect_to(const QString& /*url*/) {
    LOG_WARN(kTag, "WebSocket not available — Qt6::WebSockets not installed");
    state_ = State::GaveUp;
    emit gave_up(tr("This build has no support for live streams"));
}
void WebSocketClient::set_handshake_headers(const QList<QPair<QByteArray, QByteArray>>& /*headers*/) {}
void WebSocketClient::disconnect() {}
void WebSocketClient::stop_reconnect() {}
void WebSocketClient::send(const QString& /*message*/) {}
void WebSocketClient::send_binary(const QByteArray& /*data*/) {}
bool WebSocketClient::is_connected() const {
    return false;
}

#endif

} // namespace fincept

#pragma once
#include "network/websocket/WsReconnectPolicy.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPair>
#include <QTimer>

#ifdef HAS_QT_WEBSOCKETS
#    include <QWebSocket>
#endif

#include <atomic>
#include <functional>

namespace fincept {

/// WebSocket client with auto-reconnect for real-time market data.
///
/// A connection that drops or cannot be made is tried again for as long as the
/// owner wants it: after 1, 2, 4 ... 30 s for the first ten attempts, then every
/// 30-60 s without end (WsReconnectPolicy.h). Only two things end that: the owner
/// (disconnect(), stop_reconnect()) and a server that keeps refusing the handshake
/// for a permanent reason such as HTTP 401 / 403 — after ten refusals state() is
/// GaveUp and gave_up() is emitted. connect_to() starts afresh in every case.
///
/// A link that died without a close (router restart, sleep) is found by pinging the
/// server after 15 s of silence. Two unanswered pings end the connection, 45-60 s
/// after the last sign of life, and the reconnect follows. Only a connection that has
/// answered a ping before is judged that way; a feed with nothing to send still
/// answers, so a closed market never looks like a dead link.
///
/// When the internet connection returns or the computer wakes (net::NetworkWatch), a
/// waiting retry is made at once and an open connection has ten seconds to answer.
///
/// All work happens on the thread the object lives on. Every public method may be
/// called from any thread.
class WebSocketClient : public QObject {
    Q_OBJECT
  public:
    enum class State {
        Idle,       ///< never opened, or the owner stopped it
        Connecting, ///< an attempt is under way
        Connected,
        Waiting, ///< dropped or failed; the next attempt is scheduled
        GaveUp,  ///< the server keeps refusing (or the address is unusable): only connect_to() tries again
    };

    explicit WebSocketClient(QObject* parent = nullptr);

    void connect_to(const QString& url);
    void disconnect();
    void send(const QString& message);
    void send_binary(const QByteArray& data);
    bool is_connected() const;
    State state() const { return state_.load(); }

    // Halt auto-reconnect until the next connect_to(). Use on a fatal,
    // non-retryable failure (e.g. expired/invalid token, Data API not
    // subscribed) so we stop the reconnect storm immediately. Thread-safe.
    void stop_reconnect();

    /// Name / value pairs sent with the handshake of every connection from the next
    /// connect_to() on, for servers that sign a client in by its request headers.
    /// Values are credentials: they are never logged.
    void set_handshake_headers(const QList<QPair<QByteArray, QByteArray>>& headers);

    /// Shorter waits, for tests. Call before connect_to().
    void set_timing(const ws_policy::Timing& timing) { timing_ = timing; }

  signals:
    void connected();
    /// A connection dropped or an attempt failed. state() already says what follows:
    /// Waiting (it will be tried again), GaveUp or Idle.
    void disconnected();
    void message_received(const QString& message);
    void binary_message_received(const QByteArray& data);
    void error_occurred(const QString& error);
    /// No further attempts will be made until connect_to(); follows disconnected().
    void gave_up(const QString& reason);

  private slots:
#ifdef HAS_QT_WEBSOCKETS
    void on_connected();
    void on_disconnected();
    void on_text_received(const QString& msg);
    void on_binary_received(const QByteArray& data);
    void on_error(QAbstractSocket::SocketError err);
    void on_pong();
    void on_handshake_timeout();
    void attempt_reconnect();
    void check_link();
    void on_network_back(bool after_sleep);
#endif

  private:
#ifdef HAS_QT_WEBSOCKETS
    void open_socket();
    void end_connection(const QString& give_up_reason);
    void drop_connection(const QString& reason);
    void report_error(const QString& es, int code);

    // Heap-allocated and parented to `this` so moveToThread on
    // WebSocketClient also relocates the socket (and its internal
    // QSocketNotifier / QTimer children). A value member would have no
    // parent and therefore would not be carried by Qt's child-move
    // machinery — leading to cross-thread socket access on every method.
    // The timers are value members with `this` as parent for the same reason.
    QWebSocket* socket_ = nullptr;
    QTimer reconnect_timer_;
    QTimer handshake_timer_;
    QTimer ping_timer_;
    QElapsedTimer connected_since_;
    QString url_;
    QList<QPair<QByteArray, QByteArray>> handshake_headers_;
    quint64 attempt_ = 0;            ///< counts open_socket(): tells whether a handler re-opened the socket
    int retries_ = 0;                ///< attempts since the last connection that lasted
    int refusals_ = 0;               ///< permanent refusals since the last accepted handshake
    int refusal_status_ = 0;         ///< HTTP status this attempt was refused with, 0 = none
    int unanswered_pings_ = 0;       ///< pings sent since the last sign of life
    bool heard_ = false;             ///< a message or pong arrived since the last link check
    bool answers_pings_ = false;     ///< this connection has answered a ping
    bool reconnect_stopped_ = false; ///< set by disconnect() / stop_reconnect(); cleared by connect_to()
#endif
    ws_policy::Timing timing_;
    std::atomic<State> state_{State::Idle};
};

} // namespace fincept

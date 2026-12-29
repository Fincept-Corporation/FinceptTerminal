#pragma once
#include "network/websocket/WebSocketClient.h"
#include "trading/websocket/BrokerWebSocketBase.h"
#include "trading/websocket/FyersFeedFrames.h"
#include "trading/websocket/FyersFeedTopic.h"

#include <QStringList>
#include <QTimer>

namespace fincept::trading {

/// Fyers' HSM live feed. Topics: FyersFeedTopic.h; messages: FyersFeedFrames.h.
///
/// Fyers changed what a client signs in with: since November 2026 its own library sends the
/// whole access token, before that the `hsm_key` inside it. The new way goes first; when the
/// socket refuses it, the old one is tried.
class FyersWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    FyersWebSocket(const QString& app_id, const QString& access_token, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const Instrument& inst) const override { return fyers_feed_topic(inst); }
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_depth_key_changed(const QString& old_key, const QString& new_key) override;
    void on_data_stall() override;

  private:
    void on_transport_connected();
    void on_disconnected();
    void on_message(const QByteArray& message);
    void on_sign_in_answer(const QByteArray& message);
    void on_data(const QByteArray& message);
    /// True, after saying so, when the login is past its end: no use in connecting.
    bool login_expired();

    QStringList session_ids_; // ways to sign in, best first
    int session_id_ = 0;
    qint64 login_ends_s_ = 0; // epoch seconds, 0 = unknown

    WebSocketClient* ws_;
    FyersFeed feed_;
    QTimer ping_timer_;
    QTimer retry_timer_;
    bool signed_in_ = false;
    quint32 ack_interval_ = 0; // Fyers wants every n-th data message acknowledged
    quint32 unacknowledged_ = 0;
};

} // namespace fincept::trading

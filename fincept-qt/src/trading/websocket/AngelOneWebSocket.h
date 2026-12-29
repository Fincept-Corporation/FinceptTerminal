#pragma once
#include "network/websocket/WebSocketClient.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QTimer>

namespace fincept::trading {

/// Angel One's SmartStream 2.0. Messages: AngelFeedFrames.h.
///
/// The login travels in the headers of the WebSocket handshake, so the session is up as soon
/// as the connection is. Every listing streams as a snap quote, which has the order book.
class AngelOneWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    AngelOneWebSocket(const QString& api_key, const QString& client_code, const QString& access_token,
                      const QString& feed_token, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const Instrument& inst) const override;
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_data_stall() override;

  private:
    void on_message(const QByteArray& message);
    void on_text(const QString& text);

    WebSocketClient* ws_;
    QTimer ping_timer_;
};

} // namespace fincept::trading

#pragma once
#include "network/websocket/WebSocketClient.h"
#include "trading/websocket/BrokerWebSocketBase.h"

namespace fincept::trading {

/// Alpaca's live US share prices (Data API v2, IEX feed; the free plan has no other).
///
/// JSON messages, several to a frame. A share streams on three channels: trades (last price),
/// quotes (best bid and ask) and dailyBars (the day's range and volume so far, once a minute).
/// None of them has the previous close; that comes with the REST quotes.
///
/// Shares trade before and after the regular session too, so the connection stays up around
/// the clock. Alpaca allows one per user.
class AlpacaWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    AlpacaWebSocket(const QString& api_key, const QString& api_secret, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const Instrument& inst) const override;
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_data_stall() override;

  private:
    void on_message(const QString& text);
    void on_error(int code, const QString& text);
    void send_json(const QJsonObject& message);

    QString api_key_;
    QString api_secret_;
    WebSocketClient* ws_;
    bool signed_in_ = false;
    bool limit_reported_ = false; // more symbols than the plan has: said once per session
};

} // namespace fincept::trading

#pragma once
#include "network/websocket/WebSocketClient.h"
#include "trading/websocket/BrokerWebSocketBase.h"

namespace fincept::trading {

/// Zerodha's Kite ticker. Packets: KiteFeedFrames.h.
///
/// Every listing streams in "full" mode, with best bid and ask, open interest and last trade
/// time. With a very long list only the one whose order book is on screen does: a full packet
/// is four times the size of a quote.
class ZerodhaWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    ZerodhaWebSocket(const QString& api_key, const QString& access_token, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const Instrument& inst) const override { return numeric_id(inst); }
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_depth_key_changed(const QString& old_key, const QString& new_key) override;
    void on_data_stall() override;

  private:
    void on_message(const QByteArray& message);
    void on_text(const QString& text);
    bool all_full() const { return instrument_count() <= kFullModeListings; }
    void send_mode(const char* mode, const QStringList& feed_keys);

    static constexpr int kFullModeListings = 500;

    QString api_key_;
    QString access_token_;
    WebSocketClient* ws_;
};

} // namespace fincept::trading

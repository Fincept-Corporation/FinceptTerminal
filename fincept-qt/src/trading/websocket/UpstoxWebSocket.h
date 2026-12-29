#pragma once
// UpstoxWebSocket — Upstox V3 market-data streaming adapter (Protobuf3 over WS).
//
// Port of OpenAlgo's upstox_websocket.py + upstox_adapter.py to the Fincept
// BrokerWebSocketBase contract. Unlike the JSON/binary-struct adapters, Upstox
// delivers ticks as binary Protobuf3 (MarketDataFeedV3.FeedResponse) frames.
//
// Protocol summary:
//   1. The WS URL is dynamic. open() does a REST authorize call:
//        GET https://api.upstox.com/v3/feed/market-data-feed/authorize
//        Authorization: Bearer <access_token>
//      The response carries data.authorized_redirect_uri — the pre-authenticated
//      wss:// endpoint. We do this blocking REST call on a worker thread
//      (QtConcurrent + QPointer guard) and connect on the UI thread.
//   2. Subscribe by sending a *binary* frame whose payload is the JSON bytes:
//        {"guid":"<20 hex chars>","method":"sub",
//         "data":{"instrumentKeys":["NSE_EQ|INE002A01018"],"mode":"ltpc"|"full"}}
//      Upstox expects the JSON as a binary WS frame (not a text frame).
//   3. Ticks arrive as binary Protobuf FeedResponse. `feeds` is a
//        map<string instrumentKey, Feed>. Each Feed carries either an LTPC
//        (mode=ltpc) or a fullFeed.marketFF (mode=full) with OHLC, volume,
//        avg/atp, OI and a 5-level bid/ask depth ladder.
//
// A listing's feed key is its Upstox instrument key ("NSE_EQ|INE002A01018"), kept in
// Instrument::broker_token. instrument_token is only a hash of that key: a key rebuilt
// from it is not an instrument, and a feed asked for that way never sends a tick.
//
// Protobuf parsing is hand-rolled (no protobuf library is linked into the
// project) — see the anonymous-namespace ProtoReader in the .cpp. Field numbers
// are taken from MarketDataFeedV3.proto.

#include "trading/websocket/BrokerWebSocketBase.h"

#include <QString>
#include <QStringList>
#include <QTimer>

namespace fincept {

class WebSocketClient;

namespace trading {

class UpstoxWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    /// @param access_token  Upstox V3 OAuth access token (Bearer).
    explicit UpstoxWebSocket(const QString& access_token, QObject* parent = nullptr);
    ~UpstoxWebSocket() override;

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const fincept::trading::Instrument& inst) const override { return inst.broker_token; }
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_data_stall() override;

  private slots:
    void on_connected();
    void on_binary_message(const QByteArray& data);
    void on_text_message(const QString& msg);
    void on_disconnected();

  private:
    // Answer of the REST authorize endpoint: the wss:// address, or why there is none.
    struct FeedAddress {
        QString url;
        QString error;
    };
    // Blocking — worker thread only.
    static FeedAddress fetch_feed_address(const QString& access_token);
    // The address opens once, so a dropped feed needs a new one.
    void schedule_reopen();

    // Protobuf FeedResponse → tick/depth signals.
    void parse_feed_response(const QByteArray& data);

    QString access_token_;

    WebSocketClient* ws_ = nullptr;
    bool wanted_ = false;     // open() was called, close() was not
    bool connecting_ = false; // an authorize request is under way
    QTimer reopen_timer_;
    int reopen_attempts_ = 0; // since the feed last sent something

    static constexpr const char* kAuthEndpoint = "https://api.upstox.com/v3/feed/market-data-feed/authorize";
    static constexpr int kSubscribeBatch = 100; // instrument keys per sub frame
};

} // namespace trading
} // namespace fincept

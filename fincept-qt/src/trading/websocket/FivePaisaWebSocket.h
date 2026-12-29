#pragma once
// FivePaisaWebSocket — 5Paisa market-data streaming adapter (JSON protocol).
//
// Port of OpenAlgo's fivepaisa_websocket.py + fivepaisa_adapter.py to the
// Fincept BrokerWebSocketBase contract. Unlike Zerodha/Angel One (binary), the
// 5Paisa feed is plain JSON over a standard WebSocket.
//
// Protocol summary:
//   1. WS URL is selected from the "RedirectServer" claim in the JWT access
//      token (A/B/C/default → distinct host). Connection URL:
//        wss://<host>/feeds/api/chat?Value1=<access_token>|<client_code>
//   2. Subscribe by sending a JSON envelope:
//        { "Method":"MarketFeedV3", "Operation":"Subscribe",
//          "ClientCode":"<code>", "MarketFeedData":[ {Exch,ExchType,ScripCode} ] }
//      and once more with "Method":"MarketDepthService" for the order book.
//   3. Ticks arrive as a JSON object (or array of objects) carrying Exch, ExchType,
//      Token, LastRate (ltp), OpenRate, High, Low, PClose, TotalQty (volume), BidRate,
//      OffRate (ask), AvgRate. A depth frame has the 5 levels under "Details" and no
//      price at all.
//   4. OHLC carryforward: 5Paisa often sends 0 for unchanged fields, so we
//      route every tick through merge_tick() to preserve last non-zero values.
//
// A listing's feed key is "Exch|ExchType|ScripCode" ("N|D|45450"): the code alone is
// not unique across exchanges and segments.

#include "trading/websocket/BrokerWebSocketBase.h"

#include <QString>
#include <QStringList>

namespace fincept {

class WebSocketClient;

namespace trading {

class FivePaisaWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    /// access_token: JWT login token (also encodes the redirect server).
    /// client_code:  demat client code (the third ":::"-delimited part of the
    ///               packed ApiKey, falling back to user_id when absent).
    explicit FivePaisaWebSocket(const QString& access_token, const QString& client_code, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    QString feed_key(const fincept::trading::Instrument& inst) const override;
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_data_stall() override;

  private slots:
    void on_connected();
    void on_text_message(const QString& msg);
    void on_disconnected();

  private:
    // Resolve the host from the JWT "RedirectServer" claim, then build the full
    // connection URL with the Value1 auth query parameter.
    static QString feed_url_for_token(const QString& access_token);
    static QString decode_redirect_server(const QString& access_token);

    // Parse the Microsoft "/Date(1690000000000)/" format → epoch ms (0 on failure).
    static int64_t parse_fp_time(const QString& s);

    void handle_frame(const QJsonObject& obj);

    QString access_token_;
    QString client_code_;

    WebSocketClient* ws_;

    static constexpr int kSubscribeBatch = 100; // scrips per frame
    static constexpr const char* kMethodMarketFeed = "MarketFeedV3";
    static constexpr const char* kMethodMarketDepth = "MarketDepthService";
};

} // namespace trading
} // namespace fincept

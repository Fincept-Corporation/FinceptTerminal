#pragma once
// DhanWebSocket — Dhan market-data streaming adapter (BINARY protocol).
//
// Port of OpenAlgo's dhan_websocket.py + dhan_adapter.py to the Fincept
// BrokerWebSocketBase contract. Dhan pushes little-endian binary frames over a
// standard WebSocket (unlike the JSON-based 5Paisa / Noren feeds).
//
// Reference (authoritative for byte offsets):
//   broker/dhan/streaming/dhan_websocket.py   (struct.unpack format strings)
//   broker/dhan/streaming/dhan_adapter.py     (subscribe / normalize logic)
//   broker/dhan/streaming/dhan_mapping.py     (segment ↔ exchange mapping)
//
// ── Protocol summary ─────────────────────────────────────────────────────────
//
// Two endpoints exist:
//   5-depth  : wss://api-feed.dhan.co?version=2&token=TOKEN&clientId=CID&authType=2
//   20-depth : wss://depth-api-feed.dhan.co/twentydepth?token=TOKEN&clientId=CID&authType=2
// Only the 5-depth connection is implemented here; the 20-depth surface is
// stubbed (lazy-init left for a future change) since most consumers want the
// 5-level book that already arrives in the FULL packet.
//
// Subscribe is JSON over the binary socket:
//   {"RequestCode":15,"InstrumentCount":n,
//    "InstrumentList":[{"ExchangeSegment":"NSE_EQ","SecurityId":"11536"}]}
//   RequestCode: 15=TICKER, 17=QUOTE, 21=FULL, 23=20_DEPTH, 12=DISCONNECT; a feed is
//   dropped with its subscribe code + 1 (16, 18, 22).
//   We subscribe in FULL (21) mode so a single feed carries LTP + OHLC + depth.
//
// Responses are little-endian binary. 8-byte header per packet:
//   byte 0    : response_code (uint8)
//   bytes 1-2 : message_length (uint16 LE)  — total incl. the 8-byte header
//   byte 3    : exchange_segment (uint8)
//   bytes 4-7 : security_id (uint32 LE)
// Response codes: 2=TICKER, 4=QUOTE, 5=OI, 6=PREV_CLOSE, 8=FULL, 50=DISCONNECT,
//                 0=heartbeat (ignored). Multiple packets may share one frame.

#include "trading/websocket/BrokerWebSocketBase.h"

#include <QString>
#include <QStringList>

namespace fincept {

class WebSocketClient;

namespace trading {

class DhanWebSocket : public BrokerWebSocketBase {
    Q_OBJECT
  public:
    /// @param access_token  Dhan OAuth access token (query "token=")
    /// @param client_id     Dhan client id (query "clientId=")
    explicit DhanWebSocket(const QString& access_token, const QString& client_id, QObject* parent = nullptr);

    void open() override;
    void close() override;
    bool is_connected() const override;

  protected:
    // "NSE_FNO|45450": Dhan numbers instruments per segment, the id alone is ambiguous.
    QString feed_key(const fincept::trading::Instrument& inst) const override;
    void send_feed_request(const QStringList& feed_keys, bool subscribe) override;
    void on_data_stall() override;

  private slots:
    void on_connected();
    void on_binary_message(const QByteArray& data);
    void on_disconnected();

  private:
    // The segment of a packet header (0=IDX_I, 1=NSE_EQ, 2=NSE_FNO, 3=NSE_CURRENCY,
    // 4=BSE_EQ, 5=MCX_COMM, 7=BSE_CURRENCY, 8=BSE_FNO); empty for any other code.
    static QString segment_name(int code);
    // The segment an exchange's listings stream on; empty when Dhan has no feed for it.
    static QString segment_for_exchange(const QString& exchange);

    // Binary packet parsing. `payload` excludes the 8-byte header. Each fills only what its
    // packet carries (callers run the result through merge_tick()).
    BrokerQuote parse_ticker(const uchar* payload, int len);
    BrokerQuote parse_quote(const uchar* payload, int len);
    BrokerQuote parse_full(const uchar* payload, int len, MarketDepth& depth_out, bool& has_depth);
    void handle_disconnect(const uchar* payload, int len);

    // A packet's trade time in epoch ms (0 = none sent).
    qint64 trade_time_ms(quint32 ltt);

    // little-endian readers
    static quint16 read_u16(const uchar* p);
    static quint32 read_u32(const uchar* p);
    static float read_f32(const uchar* p);

    QString access_token_;
    QString client_id_;

    WebSocketClient* ws_ = nullptr;
    bool ist_stamps_ = false; // trade times are the Indian wall clock, not UTC

    // Request codes. Always FULL: last price, OHLC and the 5-level book in one feed.
    static constexpr int kReqDisconnect = 12;
    static constexpr int kReqSubscribeFull = 21;
    static constexpr int kReqUnsubscribeFull = 22;

    // Dhan limits: max 100 instruments per subscribe message.
    static constexpr int kBatchSize = 100;
};

} // namespace trading
} // namespace fincept

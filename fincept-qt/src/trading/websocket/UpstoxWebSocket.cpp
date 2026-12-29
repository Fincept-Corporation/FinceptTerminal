// UpstoxWebSocket — Upstox V3 Protobuf3 market-data streaming adapter.
//
// See the header for the protocol summary. OpenAlgo reference:
//   broker/upstox/streaming/upstox_websocket.py
//   broker/upstox/streaming/upstox_adapter.py
//   broker/upstox/streaming/MarketDataFeedV3.proto
//
// Protobuf is NOT linked into the Fincept build, so the FeedResponse message is
// decoded with a minimal hand-rolled wire-format reader (anonymous namespace
// below). All field numbers come straight from MarketDataFeedV3.proto.

#include "trading/websocket/UpstoxWebSocket.h"

#include "core/logging/Logger.h"
#include "network/websocket/WebSocketClient.h"
#include "trading/brokers/BrokerHttp.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMetaObject>
#include <QPointer>
#include <QRandomGenerator>
#include <QUuid>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fincept::trading {

static constexpr const char* TAG_UPSTOX_WS = "UpstoxWS";

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected").
static void log_upstox_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(TAG_UPSTOX_WS, key, 0);
    } else if (Logger::instance().transition(TAG_UPSTOX_WS, key, 1)) {
        LOG_WARN(TAG_UPSTOX_WS, "Upstox WS disconnected");
    } else {
        LOG_DEBUG(TAG_UPSTOX_WS, "Upstox WS still disconnected");
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Minimal Protobuf wire-format reader
//
// Protobuf encodes each field as a varint tag (field_number << 3 | wire_type)
// followed by the value. Wire types:
//   0 = varint            (int32/int64/bool/enum)
//   1 = 64-bit            (double / fixed64)
//   2 = length-delimited  (string / bytes / embedded message / packed)
//   5 = 32-bit            (float / fixed32)
//
// We only decode the fields needed to populate BrokerQuote + MarketDepth from
// MarketDataFeedV3.FeedResponse. Submessages are decoded recursively by handing
// each handler the raw byte slice of the embedded message.
// ─────────────────────────────────────────────────────────────────────────────
namespace {

// Decoded LTPC (last traded price + close).
struct PbLtpc {
    double ltp = 0.0; // field 1
    int64_t ltt = 0;  // field 2 (epoch ms)
    int64_t ltq = 0;  // field 3
    double cp = 0.0;  // field 4 (previous close)
    bool present = false;
};

// One level of the bid/ask ladder (MarketDataFeedV3.Quote).
struct PbQuote {
    int64_t bidQ = 0;  // field 1
    double bidP = 0.0; // field 2
    int64_t askQ = 0;  // field 3
    double askP = 0.0; // field 4
};

// One OHLC bucket (MarketDataFeedV3.OHLC).
struct PbOhlc {
    QString interval;   // field 1
    double open = 0.0;  // field 2
    double high = 0.0;  // field 3
    double low = 0.0;   // field 4
    double close = 0.0; // field 5
    int64_t vol = 0;    // field 6
    int64_t ts = 0;     // field 7
};

// Aggregated decode of a single Feed for one instrument key.
struct PbFeed {
    PbLtpc ltpc;
    double atp = 0.0;            // MarketFullFeed.atp     (field 5)
    int64_t vtt = 0;             // MarketFullFeed.vtt     (field 6, volume traded today)
    double oi = 0.0;             // MarketFullFeed.oi      (field 7)
    double tbq = 0.0;            // MarketFullFeed.tbq     (field 9)
    double tsq = 0.0;            // MarketFullFeed.tsq     (field 10)
    std::vector<PbOhlc> ohlc;    // MarketOHLC.ohlc        (repeated)
    std::vector<PbQuote> bidAsk; // MarketLevel.bidAskQuote (repeated, up to 5)
    bool hasFullFeed = false;
};

class ProtoReader {
  public:
    ProtoReader(const uint8_t* data, size_t len) : p_(data), end_(data + len) {}

    bool at_end() const { return p_ >= end_; }

    // Read the next field tag. Returns false at end / on corruption.
    bool next_tag(uint32_t& field_number, uint32_t& wire_type) {
        if (p_ >= end_)
            return false;
        uint64_t tag = 0;
        if (!read_varint(tag))
            return false;
        field_number = static_cast<uint32_t>(tag >> 3);
        wire_type = static_cast<uint32_t>(tag & 0x7);
        return true;
    }

    bool read_varint(uint64_t& out) {
        out = 0;
        int shift = 0;
        while (p_ < end_ && shift < 64) {
            uint8_t b = *p_++;
            out |= static_cast<uint64_t>(b & 0x7F) << shift;
            if (!(b & 0x80))
                return true;
            shift += 7;
        }
        return false;
    }

    // Bytes still unread. Every bounds check below compares against THIS value
    // rather than doing `p_ + n > end_`: with an attacker-controlled 64-bit
    // varint length, `p_ + len` wraps modulo 2^64 and silently lands *below*
    // end_, letting the guard pass with p_ far out of bounds.
    uint64_t remaining() const { return static_cast<uint64_t>(end_ - p_); }

    bool read_double(double& out) {
        if (remaining() < 8)
            return false;
        uint64_t bits = 0;
        std::memcpy(&bits, p_, 8); // little-endian on all supported platforms
        std::memcpy(&out, &bits, 8);
        p_ += 8;
        return true;
    }

    bool read_float(float& out) {
        if (remaining() < 4)
            return false;
        uint32_t bits = 0;
        std::memcpy(&bits, p_, 4);
        std::memcpy(&out, &bits, 4);
        p_ += 4;
        return true;
    }

    // Read a length-delimited slice (string / bytes / submessage) without copy.
    bool read_bytes(const uint8_t*& begin, size_t& length) {
        uint64_t len = 0;
        if (!read_varint(len))
            return false;
        // NEVER `p_ + len > end_` here — len is a full 64-bit varint straight
        // off the wire and the pointer add wraps modulo 2^64, landing below
        // end_ and passing the guard. Compare against the byte count instead;
        // that also bounds len by the buffer size, so the size_t cast is safe.
        if (len > remaining())
            return false;
        begin = p_;
        length = static_cast<size_t>(len);
        p_ += len;
        return true;
    }

    // Skip a field whose value we do not care about, given its wire type.
    bool skip(uint32_t wire_type) {
        switch (wire_type) {
            case 0: { // varint
                uint64_t v;
                return read_varint(v);
            }
            case 1: // 64-bit
                if (remaining() < 8)
                    return false;
                p_ += 8;
                return true;
            case 2: { // length-delimited
                const uint8_t* b;
                size_t l;
                return read_bytes(b, l);
            }
            case 5: // 32-bit
                if (remaining() < 4)
                    return false;
                p_ += 4;
                return true;
            default:
                return false; // groups (3/4) are not used by this schema
        }
    }

  private:
    const uint8_t* p_;
    const uint8_t* end_;
};

// LTPC { ltp=1 double, ltt=2 int64, ltq=3 int64, cp=4 double }
PbLtpc decode_ltpc(const uint8_t* data, size_t len) {
    PbLtpc out;
    out.present = true;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        if (fn == 1 && wt == 1) {
            r.read_double(out.ltp);
        } else if (fn == 2 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.ltt = static_cast<int64_t>(v);
        } else if (fn == 3 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.ltq = static_cast<int64_t>(v);
        } else if (fn == 4 && wt == 1) {
            r.read_double(out.cp);
        } else if (!r.skip(wt)) {
            break;
        }
    }
    return out;
}

// Quote { bidQ=1 int64, bidP=2 double, askQ=3 int64, askP=4 double }
PbQuote decode_quote(const uint8_t* data, size_t len) {
    PbQuote out;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        if (fn == 1 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.bidQ = static_cast<int64_t>(v);
        } else if (fn == 2 && wt == 1) {
            r.read_double(out.bidP);
        } else if (fn == 3 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.askQ = static_cast<int64_t>(v);
        } else if (fn == 4 && wt == 1) {
            r.read_double(out.askP);
        } else if (!r.skip(wt)) {
            break;
        }
    }
    return out;
}

// OHLC { interval=1 string, open=2, high=3, low=4, close=5 double, vol=6 int64, ts=7 int64 }
PbOhlc decode_ohlc(const uint8_t* data, size_t len) {
    PbOhlc out;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        if (fn == 1 && wt == 2) {
            const uint8_t* b;
            size_t l;
            if (r.read_bytes(b, l))
                out.interval = QString::fromUtf8(reinterpret_cast<const char*>(b), static_cast<qsizetype>(l));
        } else if (fn == 2 && wt == 1) {
            r.read_double(out.open);
        } else if (fn == 3 && wt == 1) {
            r.read_double(out.high);
        } else if (fn == 4 && wt == 1) {
            r.read_double(out.low);
        } else if (fn == 5 && wt == 1) {
            r.read_double(out.close);
        } else if (fn == 6 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.vol = static_cast<int64_t>(v);
        } else if (fn == 7 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            out.ts = static_cast<int64_t>(v);
        } else if (!r.skip(wt)) {
            break;
        }
    }
    return out;
}

// MarketLevel { bidAskQuote=1 repeated Quote }
void decode_market_level(const uint8_t* data, size_t len, PbFeed& feed) {
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        if (fn == 1 && wt == 2) {
            const uint8_t* b;
            size_t l;
            if (r.read_bytes(b, l))
                feed.bidAsk.push_back(decode_quote(b, l));
        } else if (!r.skip(wt)) {
            break;
        }
    }
}

// MarketOHLC { ohlc=1 repeated OHLC }
void decode_market_ohlc(const uint8_t* data, size_t len, PbFeed& feed) {
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        if (fn == 1 && wt == 2) {
            const uint8_t* b;
            size_t l;
            if (r.read_bytes(b, l))
                feed.ohlc.push_back(decode_ohlc(b, l));
        } else if (!r.skip(wt)) {
            break;
        }
    }
}

// MarketFullFeed {
//   ltpc=1, marketLevel=2, optionGreeks=3, marketOHLC=4,
//   atp=5 double, vtt=6 int64, oi=7 double, iv=8, tbq=9 double, tsq=10 double }
// IndexFullFeed { ltpc=1, marketOHLC=2 } — handled by the same reader because
// the overlapping field numbers (1=ltpc) decode identically and the
// non-overlapping ones (index marketOHLC=2 vs market marketLevel=2) are
// distinguished by their submessage content; for indices we only need ltpc+ohlc.
void decode_full_feed_inner(const uint8_t* data, size_t len, PbFeed& feed, bool is_index) {
    feed.hasFullFeed = true;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        const uint8_t* b;
        size_t l;
        if (fn == 1 && wt == 2) { // ltpc (both market + index)
            if (r.read_bytes(b, l))
                feed.ltpc = decode_ltpc(b, l);
        } else if (!is_index && fn == 2 && wt == 2) { // MarketFullFeed.marketLevel
            if (r.read_bytes(b, l))
                decode_market_level(b, l, feed);
        } else if (is_index && fn == 2 && wt == 2) { // IndexFullFeed.marketOHLC
            if (r.read_bytes(b, l))
                decode_market_ohlc(b, l, feed);
        } else if (!is_index && fn == 4 && wt == 2) { // MarketFullFeed.marketOHLC
            if (r.read_bytes(b, l))
                decode_market_ohlc(b, l, feed);
        } else if (!is_index && fn == 5 && wt == 1) {
            r.read_double(feed.atp);
        } else if (!is_index && fn == 6 && wt == 0) {
            uint64_t v;
            r.read_varint(v);
            feed.vtt = static_cast<int64_t>(v);
        } else if (!is_index && fn == 7 && wt == 1) {
            r.read_double(feed.oi);
        } else if (!is_index && fn == 9 && wt == 1) {
            r.read_double(feed.tbq);
        } else if (!is_index && fn == 10 && wt == 1) {
            r.read_double(feed.tsq);
        } else if (!r.skip(wt)) {
            break;
        }
    }
}

// FullFeed { oneof { marketFF=1, indexFF=2 } }
void decode_full_feed(const uint8_t* data, size_t len, PbFeed& feed) {
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        const uint8_t* b;
        size_t l;
        if (fn == 1 && wt == 2) { // marketFF
            if (r.read_bytes(b, l))
                decode_full_feed_inner(b, l, feed, /*is_index=*/false);
        } else if (fn == 2 && wt == 2) { // indexFF
            if (r.read_bytes(b, l))
                decode_full_feed_inner(b, l, feed, /*is_index=*/true);
        } else if (!r.skip(wt)) {
            break;
        }
    }
}

// FirstLevelWithGreeks { ltpc=1, firstDepth=2 Quote, optionGreeks=3, vtt=4, oi=5, iv=6 }
void decode_first_level(const uint8_t* data, size_t len, PbFeed& feed) {
    feed.hasFullFeed = true;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        const uint8_t* b;
        size_t l;
        if (fn == 1 && wt == 2) { // ltpc
            if (r.read_bytes(b, l))
                feed.ltpc = decode_ltpc(b, l);
        } else if (fn == 2 && wt == 2) { // firstDepth (single Quote → one ladder level)
            if (r.read_bytes(b, l))
                feed.bidAsk.push_back(decode_quote(b, l));
        } else if (fn == 4 && wt == 0) { // vtt
            uint64_t v;
            r.read_varint(v);
            feed.vtt = static_cast<int64_t>(v);
        } else if (fn == 5 && wt == 1) { // oi
            r.read_double(feed.oi);
        } else if (!r.skip(wt)) {
            break;
        }
    }
}

// Feed { oneof { ltpc=1, fullFeed=2, firstLevelWithGreeks=3 } requestMode=4 }
PbFeed decode_feed(const uint8_t* data, size_t len) {
    PbFeed feed;
    ProtoReader r(data, len);
    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        const uint8_t* b;
        size_t l;
        if (fn == 1 && wt == 2) { // ltpc (mode=ltpc)
            if (r.read_bytes(b, l))
                feed.ltpc = decode_ltpc(b, l);
        } else if (fn == 2 && wt == 2) { // fullFeed (mode=full)
            if (r.read_bytes(b, l))
                decode_full_feed(b, l, feed);
        } else if (fn == 3 && wt == 2) { // firstLevelWithGreeks (mode=option_greeks)
            if (r.read_bytes(b, l))
                decode_first_level(b, l, feed);
        } else if (!r.skip(wt)) {
            break;
        }
    }
    return feed;
}

} // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

UpstoxWebSocket::UpstoxWebSocket(const QString& access_token, QObject* parent)
    : BrokerWebSocketBase(parent), access_token_(access_token) {
    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &UpstoxWebSocket::on_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &UpstoxWebSocket::on_disconnected);
    connect(ws_, &WebSocketClient::binary_message_received, this, &UpstoxWebSocket::on_binary_message);
    connect(ws_, &WebSocketClient::message_received, this, &UpstoxWebSocket::on_text_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &UpstoxWebSocket::error_occurred);
    reopen_timer_.setSingleShot(true);
    connect(&reopen_timer_, &QTimer::timeout, this, &UpstoxWebSocket::open);
}

UpstoxWebSocket::~UpstoxWebSocket() = default;

// ─────────────────────────────────────────────────────────────────────────────
// Public API
// ─────────────────────────────────────────────────────────────────────────────

void UpstoxWebSocket::open() {
    wanted_ = true;
    reopen_timer_.stop();
    if (connecting_) {
        LOG_DEBUG(TAG_UPSTOX_WS, "open() ignored — authorize already in flight");
        return;
    }
    connecting_ = true;
    LOG_DEBUG(TAG_UPSTOX_WS, "Authorizing market-data feed");

    // The authorize REST call (BrokerHttp) is synchronous, so run it on a worker
    // thread and connect on the UI thread (P1 / P8: never block UI, QPointer guard).
    QPointer<UpstoxWebSocket> self = this;
    (void)QtConcurrent::run([self, token = access_token_]() {
        const FeedAddress address = fetch_feed_address(token);
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self,
            [self, address]() {
                if (!self)
                    return;
                self->connecting_ = false;
                if (!self->wanted_)
                    return; // closed in the meantime
                if (address.url.isEmpty()) {
                    // An expired login stays expired; anything else is worth another try.
                    if (!address.error.startsWith(QLatin1String("[TOKEN_EXPIRED]")))
                        self->schedule_reopen();
                    emit self->error_occurred(address.error);
                    return;
                }
                LOG_DEBUG(TAG_UPSTOX_WS, "Connecting to authorized feed URI");
                self->ws_->connect_to(address.url);
                self->start_health_check();
            },
            Qt::QueuedConnection);
    });
}

void UpstoxWebSocket::schedule_reopen() {
    if (!wanted_ || connecting_ || reopen_timer_.isActive())
        return;
    reopen_timer_.start(ws_policy::reconnect_delay_ms(reopen_attempts_, QRandomGenerator::global()->generateDouble()));
    ++reopen_attempts_;
}

void UpstoxWebSocket::close() {
    wanted_ = false;
    reopen_timer_.stop();
    stop_health_check();
    ws_->disconnect();
}

bool UpstoxWebSocket::is_connected() const {
    return ws_->is_connected();
}

// ─────────────────────────────────────────────────────────────────────────────
// Base-class hooks
// ─────────────────────────────────────────────────────────────────────────────

void UpstoxWebSocket::on_data_stall() {
    LOG_WARN(TAG_UPSTOX_WS, "Data stall — forcing reconnect");
    ws_->disconnect();
    open(); // re-authorize: the WS URL is single-use / time-limited
}

// ─────────────────────────────────────────────────────────────────────────────
// Slots
// ─────────────────────────────────────────────────────────────────────────────

void UpstoxWebSocket::on_connected() {
    LOG_DEBUG(TAG_UPSTOX_WS, "Connected — replaying subscriptions");
    resubscribe_all();
    log_upstox_stream_state(this, true);
    emit connected();
}

void UpstoxWebSocket::on_disconnected() {
    log_upstox_stream_state(this, false);
    // The socket client would keep trying an address that has been used up, until the
    // server's refusals made it give up for the day.
    ws_->stop_reconnect();
    schedule_reopen();
    emit disconnected();
}

void UpstoxWebSocket::on_binary_message(const QByteArray& data) {
    reopen_attempts_ = 0;
    parse_feed_response(data);
}

void UpstoxWebSocket::on_text_message(const QString& msg) {
    // Upstox normally streams binary protobuf. The only text frames are control
    // / error envelopes: {"status":"failed","error":"...","method":"sub"}.
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(msg.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return;
    QJsonObject obj = doc.object();
    if (obj.value("status").toString() == QLatin1String("failed")) {
        const QString method = obj.value("method").toString();
        const QString error = obj.value("error").toString();
        LOG_ERROR(TAG_UPSTOX_WS, logf("Upstox feed request failed", {{"method", method}, {"error", error}}));
        emit error_occurred(QString("Upstox %1 failed: %2").arg(method, error));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// REST authorize
// ─────────────────────────────────────────────────────────────────────────────

UpstoxWebSocket::FeedAddress UpstoxWebSocket::fetch_feed_address(const QString& access_token) {
    QMap<QString, QString> headers;
    headers["Accept"] = "application/json";
    headers["Authorization"] = "Bearer " + access_token;

    FeedAddress out;
    BrokerHttpResponse resp = BrokerHttp::instance().get(kAuthEndpoint, headers);
    // { "status":"success", "data": { "authorized_redirect_uri": "wss://..." } }
    if (resp.success)
        out.url = resp.json.value("data").toObject().value("authorized_redirect_uri").toString();
    if (!out.url.isEmpty())
        return out;

    out.error = resp.status_code == 401 ? QStringLiteral("[TOKEN_EXPIRED] Upstox refused the login for the live feed")
                                        : QStringLiteral("Upstox feed authorize failed");
    const QString reason = resp.success ? QStringLiteral("authorized_redirect_uri missing") : resp.error;
    LOG_WARN_RL(TAG_UPSTOX_WS, QStringLiteral("authorize|") + QString::number(resp.status_code), 300000,
                logf("Upstox feed authorize failed", {{"status", resp.status_code}, {"reason", reason}}));
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Wire senders
// ─────────────────────────────────────────────────────────────────────────────

void UpstoxWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    const int total = static_cast<int>(feed_keys.size());
    for (int start = 0; start < total; start += kSubscribeBatch) {
        QJsonArray keys;
        const int stop = std::min(start + kSubscribeBatch, total);
        for (int i = start; i < stop; ++i)
            keys.append(feed_keys[i]);

        QJsonObject data;
        data["instrumentKeys"] = keys;
        if (subscribe)
            data["mode"] = QStringLiteral("full"); // last price, OHLC and the 5-level book

        QJsonObject envelope;
        // guid: first 20 hex chars of a UUID (matches the python client).
        envelope["guid"] = QUuid::createUuid().toString(QUuid::Id128).left(20);
        envelope["method"] = subscribe ? QStringLiteral("sub") : QStringLiteral("unsub");
        envelope["data"] = data;

        // Upstox expects the JSON sent as a BINARY frame.
        ws_->send_binary(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
    }
    LOG_DEBUG(TAG_UPSTOX_WS, QString("%1 %2 instrument(s)").arg(subscribe ? "Subscribed" : "Unsubscribed").arg(total));
}

// ─────────────────────────────────────────────────────────────────────────────
// Protobuf → tick / depth
// ─────────────────────────────────────────────────────────────────────────────

void UpstoxWebSocket::parse_feed_response(const QByteArray& data) {
    // FeedResponse { type=1 enum, feeds=2 map<string,Feed>, currentTs=3 int64,
    //                marketInfo=4 }. The feeds map is encoded as a repeated
    //   length-delimited entry message { key=1 string, value=2 Feed }.
    const uint8_t* buf = reinterpret_cast<const uint8_t*>(data.constData());
    ProtoReader r(buf, static_cast<size_t>(data.size()));

    int64_t current_ts = 0;
    int feed_count = 0;

    uint32_t fn, wt;
    while (r.next_tag(fn, wt)) {
        const uint8_t* b;
        size_t l;
        if (fn == 2 && wt == 2) { // feeds map entry
            if (!r.read_bytes(b, l))
                break;
            // Decode one map entry: field 1 = key (string), field 2 = Feed.
            ProtoReader entry(b, l);
            QString instrument_key;
            PbFeed feed;
            bool have_feed = false;
            uint32_t efn, ewt;
            while (entry.next_tag(efn, ewt)) {
                const uint8_t* eb;
                size_t el;
                if (efn == 1 && ewt == 2) {
                    if (entry.read_bytes(eb, el))
                        instrument_key =
                            QString::fromUtf8(reinterpret_cast<const char*>(eb), static_cast<qsizetype>(el));
                } else if (efn == 2 && ewt == 2) {
                    if (entry.read_bytes(eb, el)) {
                        feed = decode_feed(eb, el);
                        have_feed = true;
                    }
                } else if (!entry.skip(ewt)) {
                    break;
                }
            }
            const auto inst = listing(instrument_key);
            if (have_feed && inst) {
                ++feed_count;
                // current_ts may not have been parsed yet (field order in the
                // wire is type → feeds → currentTs), so we defer the emit until
                // after the full pass. To keep things simple we emit inline and
                // fall back to "now" when currentTs is still 0; the merge cache
                // preserves a sensible timestamp regardless.
                note_tick();

                BrokerQuote partial;
                partial.symbol = inst->symbol;
                partial.exchange = inst->exchange;
                partial.ltp = feed.ltpc.ltp;
                partial.close = feed.ltpc.cp;
                partial.oi = static_cast<qint64>(feed.oi);
                partial.volume = static_cast<double>(feed.vtt);
                partial.timestamp = feed.ltpc.ltt != 0 ? feed.ltpc.ltt : current_ts;

                if (feed.hasFullFeed) {
                    // Only the day's bucket: the others are single minutes, and a bucket's
                    // close is today's price, not the previous close (that is ltpc.cp).
                    for (const auto& o : feed.ohlc) {
                        if (o.interval != QLatin1String("1d"))
                            continue;
                        partial.open = o.open;
                        partial.high = o.high;
                        partial.low = o.low;
                        if (partial.volume == 0)
                            partial.volume = static_cast<double>(o.vol);
                        break;
                    }
                    // Top-of-book bid/ask from the first ladder level.
                    if (!feed.bidAsk.empty()) {
                        const PbQuote& top = feed.bidAsk.front();
                        partial.bid = top.bidP;
                        partial.ask = top.askP;
                        partial.bid_size = static_cast<double>(top.bidQ);
                        partial.ask_size = static_cast<double>(top.askQ);
                    }
                }

                BrokerQuote merged = merge_tick(instrument_key, partial);
                if (merged.timestamp == 0)
                    merged.timestamp = QDateTime::currentMSecsSinceEpoch();
                emit tick_received(merged);

                // Emit depth when a ladder is present (full mode).
                if (!feed.bidAsk.empty()) {
                    MarketDepth depth;
                    depth.symbol = inst->symbol;
                    depth.exchange = inst->exchange;
                    depth.ltp = merged.ltp;
                    depth.volume = merged.volume;
                    depth.oi = static_cast<double>(merged.oi);
                    for (const PbQuote& q : feed.bidAsk) {
                        if (q.bidP > 0) {
                            DepthLevel lvl;
                            lvl.price = q.bidP;
                            lvl.quantity = static_cast<int>(q.bidQ);
                            lvl.orders = 0; // Upstox V3 ladder does not carry order count
                            depth.bids.append(lvl);
                        }
                        if (q.askP > 0) {
                            DepthLevel lvl;
                            lvl.price = q.askP;
                            lvl.quantity = static_cast<int>(q.askQ);
                            lvl.orders = 0;
                            depth.asks.append(lvl);
                        }
                    }
                    emit depth_received(depth);
                }
            }
        } else if (fn == 3 && wt == 0) { // currentTs
            uint64_t v;
            if (!r.read_varint(v))
                break;
            current_ts = static_cast<int64_t>(v);
        } else if (!r.skip(wt)) {
            break;
        }
    }

    if (feed_count == 0)
        LOG_DEBUG(TAG_UPSTOX_WS, "FeedResponse with no decodable feeds (control/market-info frame)");
}

} // namespace fincept::trading

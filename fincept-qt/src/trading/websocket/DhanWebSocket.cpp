// DhanWebSocket — Dhan binary market-data streaming adapter.
//
// See the header for the protocol summary. Byte offsets below are transcribed
// directly from the authoritative struct.unpack format strings in
//   broker/dhan/streaming/dhan_websocket.py
// All multi-byte fields are little-endian.

#include "trading/websocket/DhanWebSocket.h"

#include "core/logging/Logger.h"
#include "network/websocket/WebSocketClient.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <algorithm>
#include <cstring>

namespace fincept::trading {

static constexpr const char* TAG_DHAN_WS = "DhanWS";

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected").
static void log_dhan_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(TAG_DHAN_WS, key, 0);
    } else if (Logger::instance().transition(TAG_DHAN_WS, key, 1)) {
        LOG_WARN(TAG_DHAN_WS, "Dhan WS disconnected");
    } else {
        LOG_DEBUG(TAG_DHAN_WS, "Dhan WS still disconnected");
    }
}

static constexpr const char* kFiveDepthUrl = "wss://api-feed.dhan.co";

// ─────────────────────────────────────────────────────────────────────────────
// Little-endian read helpers (qFromLittleEndian handles unaligned access).
// ─────────────────────────────────────────────────────────────────────────────

quint16 DhanWebSocket::read_u16(const uchar* p) {
    return qFromLittleEndian<quint16>(p);
}

quint32 DhanWebSocket::read_u32(const uchar* p) {
    return qFromLittleEndian<quint32>(p);
}

float DhanWebSocket::read_f32(const uchar* p) {
    // IEEE-754 float is transmitted little-endian; read the raw u32 then bit-cast.
    quint32 bits = qFromLittleEndian<quint32>(p);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// ─────────────────────────────────────────────────────────────────────────────
// Segments (dhan_mapping.py SEGMENT_TO_EXCHANGE / EXCHANGE_MAP)
// ─────────────────────────────────────────────────────────────────────────────

QString DhanWebSocket::segment_name(int code) {
    switch (code) {
        case 0:
            return QStringLiteral("IDX_I");
        case 1:
            return QStringLiteral("NSE_EQ");
        case 2:
            return QStringLiteral("NSE_FNO");
        case 3:
            return QStringLiteral("NSE_CURRENCY");
        case 4:
            return QStringLiteral("BSE_EQ");
        case 5:
            return QStringLiteral("MCX_COMM");
        case 7:
            return QStringLiteral("BSE_CURRENCY");
        case 8:
            return QStringLiteral("BSE_FNO");
        default:
            return QString();
    }
}

QString DhanWebSocket::segment_for_exchange(const QString& exchange) {
    static const QHash<QString, QString> kSegments{{QStringLiteral("NSE"), QStringLiteral("NSE_EQ")},
                                                   {QStringLiteral("BSE"), QStringLiteral("BSE_EQ")},
                                                   {QStringLiteral("NFO"), QStringLiteral("NSE_FNO")},
                                                   {QStringLiteral("BFO"), QStringLiteral("BSE_FNO")},
                                                   {QStringLiteral("MCX"), QStringLiteral("MCX_COMM")},
                                                   {QStringLiteral("CDS"), QStringLiteral("NSE_CURRENCY")},
                                                   {QStringLiteral("BCD"), QStringLiteral("BSE_CURRENCY")},
                                                   {QStringLiteral("NSE_INDEX"), QStringLiteral("IDX_I")},
                                                   {QStringLiteral("BSE_INDEX"), QStringLiteral("IDX_I")}};
    return kSegments.value(exchange.toUpper());
}

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

DhanWebSocket::DhanWebSocket(const QString& access_token, const QString& client_id, QObject* parent)
    : BrokerWebSocketBase(parent), access_token_(access_token), client_id_(client_id) {
    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &DhanWebSocket::on_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &DhanWebSocket::on_disconnected);
    connect(ws_, &WebSocketClient::binary_message_received, this, &DhanWebSocket::on_binary_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &DhanWebSocket::error_occurred);
}

// ─────────────────────────────────────────────────────────────────────────────
// Lifecycle
// ─────────────────────────────────────────────────────────────────────────────

void DhanWebSocket::open() {
    // 5-depth endpoint. authType=2 + token + clientId in the query string.
    QString url =
        QString("%1?version=2&token=%2&clientId=%3&authType=2").arg(QString(kFiveDepthUrl), access_token_, client_id_);
    // Never log the token (no part of it, not its length) or the client id.
    LOG_DEBUG(TAG_DHAN_WS, "Connecting to the Dhan 5-depth feed");
    ws_->connect_to(url);
    start_health_check();
}

void DhanWebSocket::close() {
    stop_health_check();
    // Dhan honours a JSON disconnect request before the socket teardown.
    if (ws_->is_connected()) {
        QJsonObject msg;
        msg["RequestCode"] = kReqDisconnect;
        ws_->send(QJsonDocument(msg).toJson(QJsonDocument::Compact));
    }
    ws_->disconnect();
}

bool DhanWebSocket::is_connected() const {
    return ws_->is_connected();
}

void DhanWebSocket::on_data_stall() {
    LOG_WARN(TAG_DHAN_WS, "Data stall — forcing reconnect");
    ws_->disconnect();
    open();
}

// ─────────────────────────────────────────────────────────────────────────────
// Subscriptions
// ─────────────────────────────────────────────────────────────────────────────

QString DhanWebSocket::feed_key(const Instrument& inst) const {
    const QString segment = segment_for_exchange(inst.exchange);
    if (segment.isEmpty() || inst.instrument_token <= 0)
        return QString();
    return segment + QLatin1Char('|') + QString::number(inst.instrument_token);
}

void DhanWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    const int total = static_cast<int>(feed_keys.size());
    for (int start = 0; start < total; start += kBatchSize) {
        const int end = std::min(start + kBatchSize, total);
        QJsonArray list;
        for (int j = start; j < end; ++j) {
            QJsonObject entry;
            entry["ExchangeSegment"] = feed_keys[j].section(QLatin1Char('|'), 0, 0);
            entry["SecurityId"] = feed_keys[j].section(QLatin1Char('|'), 1);
            list.append(entry);
        }
        QJsonObject msg;
        msg["RequestCode"] = subscribe ? kReqSubscribeFull : kReqUnsubscribeFull;
        msg["InstrumentCount"] = end - start;
        msg["InstrumentList"] = list;
        ws_->send(QJsonDocument(msg).toJson(QJsonDocument::Compact));
    }
    LOG_DEBUG(TAG_DHAN_WS,
              QString("%1 %2 instruments (FULL)").arg(subscribe ? "Subscribed" : "Unsubscribed").arg(total));
}

// ─────────────────────────────────────────────────────────────────────────────
// Slots
// ─────────────────────────────────────────────────────────────────────────────

void DhanWebSocket::on_connected() {
    LOG_DEBUG(TAG_DHAN_WS, "Connected — resubscribing all instruments");
    resubscribe_all();
    log_dhan_stream_state(this, true);
    emit connected();
}

void DhanWebSocket::on_disconnected() {
    log_dhan_stream_state(this, false);
    emit disconnected();
}

void DhanWebSocket::on_binary_message(const QByteArray& data) {
    note_tick(); // any inbound frame (even a heartbeat) keeps the watchdog happy

    const uchar* buf = reinterpret_cast<const uchar*>(data.constData());
    const int total = static_cast<int>(data.size());
    int offset = 0;

    // A single frame may pack multiple response packets back-to-back.
    while (offset + 8 <= total) {
        const uchar* hdr = buf + offset;
        const int response_code = int(hdr[0]);
        const int message_length = int(read_u16(hdr + 1)); // total incl. 8-byte header

        if (message_length < 8 || offset + message_length > total) {
            // Truncated / malformed packet — stop to avoid reading past the buffer.
            LOG_DEBUG(TAG_DHAN_WS, QString("Incomplete packet (code=%1 len=%2 have=%3)")
                                       .arg(response_code)
                                       .arg(message_length)
                                       .arg(total - offset));
            break;
        }

        const uchar* payload = hdr + 8;
        const int payload_len = message_length - 8;
        offset += message_length;

        if (response_code == 50) { // DISCONNECT
            handle_disconnect(payload, payload_len);
            continue;
        }

        BrokerQuote q;
        MarketDepth depth;
        bool has_depth = false;
        switch (response_code) {
            case 2: // TICKER (8B payload: ltp f32, ltt u32)
                q = parse_ticker(payload, payload_len);
                break;
            case 4: // QUOTE (42B payload)
                q = parse_quote(payload, payload_len);
                break;
            case 5: // OI (4B payload: oi u32)
                if (payload_len >= 4)
                    q.oi = qint64(read_u32(payload));
                break;
            case 6: // PREV_CLOSE (8B payload: prev_close f32, prev_oi u32), sent once per subscription
                if (payload_len >= 4)
                    q.close = read_f32(payload);
                break;
            case 8: // FULL (154B payload: quote + 5-level depth)
                q = parse_full(payload, payload_len, depth, has_depth);
                break;
            case 0: // heartbeat / ack
                continue;
            default:
                LOG_DEBUG(TAG_DHAN_WS, QString("Unknown response code: %1").arg(response_code));
                continue;
        }

        const QString key = segment_name(int(hdr[3])) + QLatin1Char('|') + QString::number(read_u32(hdr + 4));
        const auto inst = listing(key);
        if (!inst)
            continue; // dropped a moment ago
        q.symbol = inst->symbol;
        q.exchange = inst->exchange;
        const BrokerQuote merged = merge_tick(key, q);
        if (merged.ltp <= 0.0)
            continue; // the previous close arrives before the first price
        emit tick_received(merged);
        if (has_depth) {
            depth.symbol = inst->symbol;
            depth.exchange = inst->exchange;
            emit depth_received(depth);
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Binary packet parsers — offsets per dhan_websocket.py
//
// The "close" of a quote / full packet is the day's own close, sent only after the
// market has closed. The previous close comes in its own packet (code 6); reading this
// one in its place made every day change drop to zero at 15:30.
// ─────────────────────────────────────────────────────────────────────────────

qint64 DhanWebSocket::trade_time_ms(quint32 ltt) {
    if (ltt == 0)
        return 0;
    // Documented as "EPOCH", but counted in the Indian wall clock: Dhan's own SDK prints
    // it as UTC to show market time. A stamp from the future is the proof; from then on
    // take the 5:30 h off, so that an older trade is not mistaken for a recent one.
    constexpr qint64 kIstOffsetMs = (5 * 60 + 30) * 60'000LL;
    const qint64 ms = qint64(ltt) * 1000;
    if (!ist_stamps_ && ms > QDateTime::currentMSecsSinceEpoch() + 120'000)
        ist_stamps_ = true;
    return ist_stamps_ ? ms - kIstOffsetMs : ms;
}

BrokerQuote DhanWebSocket::parse_ticker(const uchar* payload, int len) {
    // _parse_ticker_packet: ltp f32 @0, ltt u32 @4 (epoch seconds).
    BrokerQuote q;
    if (len < 8)
        return q;
    q.ltp = read_f32(payload + 0);
    q.timestamp = trade_time_ms(read_u32(payload + 4));
    return q;
}

BrokerQuote DhanWebSocket::parse_quote(const uchar* payload, int len) {
    // _parse_quote_packet (42 bytes):
    //   ltp f32 @0, ltq u16 @4, ltt u32 @6, atp f32 @10, volume u32 @14,
    //   total_sell_qty u32 @18, total_buy_qty u32 @22,
    //   open f32 @26, close f32 @30, high f32 @34, low f32 @38.
    BrokerQuote q;
    if (len < 42)
        return q;
    q.ltp = read_f32(payload + 0);
    q.timestamp = trade_time_ms(read_u32(payload + 6));
    q.volume = read_u32(payload + 14);
    q.open = read_f32(payload + 26);
    q.high = read_f32(payload + 34);
    q.low = read_f32(payload + 38);
    return q;
}

BrokerQuote DhanWebSocket::parse_full(const uchar* payload, int len, MarketDepth& depth_out, bool& has_depth) {
    // _parse_full_packet (154 bytes):
    //   ltp f32 @0, ltq u16 @4, ltt u32 @6, atp f32 @10, volume u32 @14,
    //   total_sell_qty u32 @18, total_buy_qty u32 @22, oi u32 @26,
    //   oi_high u32 @30, oi_low u32 @34, open f32 @38, close f32 @42,
    //   high f32 @46, low f32 @50, then 5×20-byte depth @54.
    //   Each depth level: bid_qty u32, ask_qty u32, bid_orders u16,
    //   ask_orders u16, bid_price f32, ask_price f32.
    has_depth = false;
    BrokerQuote q;
    if (len < 154)
        return q;

    q.ltp = read_f32(payload + 0);
    q.timestamp = trade_time_ms(read_u32(payload + 6));
    q.volume = read_u32(payload + 14);
    q.oi = qint64(read_u32(payload + 26));
    q.open = read_f32(payload + 38);
    q.high = read_f32(payload + 46);
    q.low = read_f32(payload + 50);

    depth_out.ltp = q.ltp;
    depth_out.volume = q.volume;
    depth_out.oi = double(q.oi);
    for (int i = 0; i < 5; ++i) {
        const uchar* lvl = payload + 54 + i * 20;
        DepthLevel bid;
        bid.quantity = int(read_u32(lvl + 0));
        bid.orders = int(read_u16(lvl + 8));
        bid.price = read_f32(lvl + 12);
        if (bid.price > 0.0)
            depth_out.bids.append(bid);

        DepthLevel ask;
        ask.quantity = int(read_u32(lvl + 4));
        ask.orders = int(read_u16(lvl + 10));
        ask.price = read_f32(lvl + 16);
        if (ask.price > 0.0)
            depth_out.asks.append(ask);
    }
    has_depth = true;

    // Best bid / ask on the quote too (level 0 of the book).
    if (!depth_out.bids.isEmpty()) {
        q.bid = depth_out.bids.first().price;
        q.bid_size = depth_out.bids.first().quantity;
    }
    if (!depth_out.asks.isEmpty()) {
        q.ask = depth_out.asks.first().price;
        q.ask_size = depth_out.asks.first().quantity;
    }
    return q;
}

void DhanWebSocket::handle_disconnect(const uchar* payload, int len) {
    if (len < 2) {
        LOG_WARN(TAG_DHAN_WS, "Received disconnect packet (no code)");
        return;
    }
    const quint16 code = read_u16(payload);

    // Disconnect codes per DhanHQ v2 live-market-feed docs.
    QString reason;
    bool fatal = false;         // retrying won't help → stop the reconnect timer
    bool token_problem = false; // genuine token/auth failure → surface as TOKEN_EXPIRED
    switch (code) {
        case 805:
            reason = QStringLiteral("Connection limit exceeded (max 5 connections per Client ID)");
            break;
        case 806:
            // Entitlement gap, NOT a token problem: the account is valid for
            // trading but the market-data (Data API) feed isn't subscribed.
            // Reconnecting won't help, but the account must stay Connected and
            // must NOT be reported as an expired token.
            reason = QStringLiteral("Market data feed not subscribed (Dhan Data API) — quotes unavailable; "
                                    "trading is unaffected. Enable the Data API subscription on dhan.co.");
            fatal = true;
            break;
        case 807:
            reason = QStringLiteral("Access token expired");
            fatal = true;
            token_problem = true;
            break;
        case 808:
            reason = QStringLiteral("Authentication failed — invalid Client ID or token");
            fatal = true;
            token_problem = true;
            break;
        case 809:
            reason = QStringLiteral("Access token invalid");
            fatal = true;
            token_problem = true;
            break;
        default:
            reason = QStringLiteral("Unknown reason");
            break;
    }
    LOG_WARN(TAG_DHAN_WS, QString("Disconnect packet code=%1 (%2)").arg(code).arg(reason));

    if (fatal)
        ws_->stop_reconnect(); // no point storming reconnects on any fatal code

    if (token_problem) {
        // The [TOKEN_EXPIRED] sentinel routes through AccountDataStream's
        // check_token_expiry() to mark the account TokenExpired and prompt re-auth.
        emit error_occurred(QString("[TOKEN_EXPIRED] Dhan feed disconnect %1: %2").arg(code).arg(reason));
    } else if (fatal) {
        // Surfaced as a plain (non-expiry) error so the account stays Connected.
        emit error_occurred(QString("Dhan feed disconnect %1: %2").arg(code).arg(reason));
    }
}

} // namespace fincept::trading

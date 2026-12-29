// IciciDirectWebSocket — ICICI Direct (Breeze) Socket.IO market-data adapter.
//
// Breeze SDK references (python-socketio): the live feed connects to
//   wss://livestream.icicidirect.com/socket.io/?EIO=4&transport=websocket
// with auth={"user":user_id,"token":session_key} sent in the Socket.IO CONNECT
// packet, subscribes via emit('join', "<exch>.1!<token>"), and receives ticks on
// the 'stock' event as a positional list (parse_data field order replicated below).

#include "trading/websocket/IciciDirectWebSocket.h"

#include "core/logging/Logger.h"
#include "network/websocket/WebSocketClient.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace fincept::trading {

static constexpr const char* TAG_ICICI_WS = "IciciWS";

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected").
static void log_icici_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(TAG_ICICI_WS, key, 0);
    } else if (Logger::instance().transition(TAG_ICICI_WS, key, 1)) {
        LOG_WARN(TAG_ICICI_WS, "ICICI WS disconnected");
    } else {
        LOG_DEBUG(TAG_ICICI_WS, "ICICI WS still disconnected");
    }
}

namespace {

// Breeze tick list values arrive as JSON numbers OR numeric strings.
double jval(const QJsonValue& v) {
    if (v.isDouble())
        return v.toDouble();
    return v.toString().toDouble();
}

} // namespace

IciciDirectWebSocket::IciciDirectWebSocket(const QString& session_token_b64, const QString& user_id, QObject* parent)
    : BrokerWebSocketBase(parent), user_(user_id) {
    // The stored access_token is base64("user_id:session_key"); recover the raw
    // session_key (and user id, if not supplied) for the Socket.IO auth payload.
    const QString decoded = QString::fromUtf8(QByteArray::fromBase64(session_token_b64.toUtf8()));
    if (decoded.contains(':')) {
        if (user_.isEmpty())
            user_ = decoded.section(':', 0, 0);
        session_key_ = decoded.section(':', 1);
    } else {
        session_key_ = session_token_b64; // fallback: already a raw key
    }

    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &IciciDirectWebSocket::on_ws_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &IciciDirectWebSocket::on_ws_disconnected);
    connect(ws_, &WebSocketClient::message_received, this, &IciciDirectWebSocket::on_ws_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &IciciDirectWebSocket::error_occurred);
}

IciciDirectWebSocket::~IciciDirectWebSocket() = default;

// ─────────────────────────────────────────────────────────────────────────────
// Lifecycle
// ─────────────────────────────────────────────────────────────────────────────

void IciciDirectWebSocket::open() {
    sio_connected_ = false;
    // Engine.IO v4 over WebSocket; auth is sent later in the SIO CONNECT packet.
    const QString url = QStringLiteral("wss://livestream.icicidirect.com/socket.io/?EIO=4&transport=websocket");
    LOG_DEBUG(TAG_ICICI_WS, "Connecting to ICICI Breeze Socket.IO");
    ws_->connect_to(url);
    start_health_check();
}

void IciciDirectWebSocket::close() {
    stop_health_check();
    sio_connected_ = false;
    if (ws_->is_connected())
        ws_->send(QStringLiteral("41")); // Socket.IO disconnect
    ws_->disconnect();
}

bool IciciDirectWebSocket::is_connected() const {
    return ws_->is_connected() && sio_connected_;
}

// ─────────────────────────────────────────────────────────────────────────────
// Subscription
// ─────────────────────────────────────────────────────────────────────────────

QString IciciDirectWebSocket::feed_key(const Instrument& inst) const {
    // Breeze exchange codes, as in the official client. NSE shares and derivatives share one.
    static const QHash<QString, int> kExchanges{{QStringLiteral("NSE"), 4},       {QStringLiteral("NSE_INDEX"), 4},
                                                {QStringLiteral("NFO"), 4},       {QStringLiteral("BSE"), 1},
                                                {QStringLiteral("BSE_INDEX"), 1}, {QStringLiteral("BFO"), 8},
                                                {QStringLiteral("MCX"), 6},       {QStringLiteral("CDS"), 13}};
    const int code = kExchanges.value(inst.exchange.toUpper(), 0);
    // An index goes by its name ("4.1!NIFTY 50"), which the list has as its token.
    const QString id = inst.broker_token.isEmpty() ? numeric_id(inst) : inst.broker_token;
    return code == 0 || id.isEmpty() ? QString() : QStringLiteral("%1.1!%2").arg(code).arg(id);
}

void IciciDirectWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    QJsonArray tokens;
    for (const QString& key : feed_keys) {
        tokens.append(key);
        tokens.append(QString(key).replace(QLatin1String(".1!"), QLatin1String(".2!"))); // its order book
    }
    const QJsonArray event{subscribe ? QStringLiteral("join") : QStringLiteral("leave"), tokens};
    ws_->send(QStringLiteral("42") + QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
    LOG_DEBUG(TAG_ICICI_WS,
              QString("%1 %2 tokens").arg(subscribe ? "Subscribed" : "Unsubscribed").arg(feed_keys.size()));
}

void IciciDirectWebSocket::on_data_stall() {
    LOG_WARN(TAG_ICICI_WS, "Data stall — forcing reconnect");
    sio_connected_ = false;
    ws_->disconnect();
    open();
}

// ─────────────────────────────────────────────────────────────────────────────
// Engine.IO / Socket.IO framing
// ─────────────────────────────────────────────────────────────────────────────

void IciciDirectWebSocket::on_ws_connected() {
    LOG_DEBUG(TAG_ICICI_WS, "WebSocket transport open — awaiting Engine.IO handshake");
}

void IciciDirectWebSocket::on_ws_disconnected() {
    log_icici_stream_state(this, false);
    sio_connected_ = false;
    emit disconnected();
}

void IciciDirectWebSocket::on_ws_message(const QString& message) {
    if (!message.isEmpty())
        handle_engineio(message);
}

void IciciDirectWebSocket::handle_engineio(const QString& packet) {
    const QChar type = packet.at(0);
    const QString rest = packet.mid(1);

    switch (type.toLatin1()) {
        case '0': { // Engine.IO open → Socket.IO CONNECT with auth payload.
            QJsonObject auth{{"user", user_}, {"token", session_key_}};
            ws_->send(QStringLiteral("40") + QString::fromUtf8(QJsonDocument(auth).toJson(QJsonDocument::Compact)));
            break;
        }
        case '2': // ping → pong
            ws_->send(QStringLiteral("3"));
            break;
        case '3': // pong — ignore
            break;
        case '4': { // Socket.IO message; second char is the SIO packet type.
            if (rest.isEmpty())
                break;
            const QChar sio_type = rest.at(0);
            const QString sio_rest = rest.mid(1);
            switch (sio_type.toLatin1()) {
                case '0': // CONNECT ack — namespace joined.
                    LOG_DEBUG(TAG_ICICI_WS, "Socket.IO connected");
                    sio_connected_ = true;
                    log_icici_stream_state(this, true);
                    resubscribe_all();
                    emit connected();
                    break;
                case '1': // DISCONNECT
                    LOG_WARN(TAG_ICICI_WS, "Socket.IO disconnected");
                    sio_connected_ = false;
                    break;
                case '2': // EVENT — ["event", data]
                    handle_socketio_event(sio_rest);
                    break;
                case '4': // CONNECT_ERROR
                    LOG_ERROR(TAG_ICICI_WS, QString("Socket.IO connect error: %1").arg(sio_rest.left(200)));
                    emit error_occurred(QStringLiteral("ICICI Socket.IO connect error"));
                    break;
                default:
                    break;
            }
            break;
        }
        default:
            break;
    }
}

void IciciDirectWebSocket::handle_socketio_event(const QString& payload) {
    // Optional leading ack-id digits before the JSON array — skip them.
    int start = 0;
    while (start < payload.size() && payload.at(start).isDigit())
        ++start;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(payload.mid(start).toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray())
        return;

    const QJsonArray arr = doc.array();
    if (arr.isEmpty())
        return;

    const QString event = arr.at(0).toString();
    if (event == QStringLiteral("stock")) // tick feed; "order" notifications ignored for now
        handle_tick(arr.size() > 1 ? arr.at(1).toArray() : QJsonArray());
}

// ─────────────────────────────────────────────────────────────────────────────
// Tick parsing — Breeze 'stock' positional list (parse_data field order)
// ─────────────────────────────────────────────────────────────────────────────

void IciciDirectWebSocket::handle_tick(const QJsonArray& data) {
    if (data.isEmpty())
        return;
    note_tick();

    // data[0] = "<exch>.<1 = quotes, 2 = order book>!<token>"
    QString key = data.at(0).toString();
    const bool is_book = key.contains(QLatin1String(".2!"));
    if (is_book)
        key.replace(QLatin1String(".2!"), QLatin1String(".1!"));
    const auto inst = listing(key);
    if (!inst)
        return;
    if (is_book) { // [token, time, levels]
        handle_book(key, *inst, data.at(2).toArray());
        return;
    }

    const int n = data.size();
    BrokerQuote q;
    q.symbol = inst->symbol;
    q.exchange = inst->exchange;
    double trade_time_s = 0.0;
    if (n > 22 && data.at(22).isArray()) {
        // Commodity layout: the levels follow in the same list, quantity before price.
        q.volume = jval(data.at(4));
        q.ltp = jval(data.at(5));
        trade_time_s = jval(data.at(7));
        q.close = jval(data.at(12));
        q.open = jval(data.at(13));
        q.high = jval(data.at(14));
        q.low = jval(data.at(15));
        q.oi = static_cast<qint64>(jval(data.at(17)));
        const QJsonArray best = data.at(22).toArray();
        q.bid_size = jval(best.at(0));
        q.bid = jval(best.at(1));
        q.ask_size = jval(best.at(4));
        q.ask = jval(best.at(5));
        QJsonArray rows;
        for (int i = 22; i < n; ++i) {
            const QJsonArray r = data.at(i).toArray();
            rows.append(QJsonArray{r.at(1), r.at(0), r.at(2), r.at(3), r.at(5), r.at(4), r.at(6), r.at(7)});
        }
        handle_book(key, *inst, rows);
    } else {
        q.open = jval(data.at(1));
        q.ltp = jval(data.at(2));
        q.high = jval(data.at(3));
        q.low = jval(data.at(4));
        q.bid = jval(data.at(6));
        q.bid_size = jval(data.at(7));
        q.ask = jval(data.at(8));
        q.ask_size = jval(data.at(9));
        // Shares have 21 fields (volume@12, time@19, close@20), contracts 23 (OI@12,
        // its change@13, volume@14, time@21, close@22).
        if (n >= 23) {
            q.oi = static_cast<qint64>(jval(data.at(12)));
            q.volume = jval(data.at(14));
            trade_time_s = jval(data.at(21));
            q.close = jval(data.at(22));
        } else if (n >= 21) {
            q.volume = jval(data.at(12));
            trade_time_s = jval(data.at(19));
            q.close = jval(data.at(20));
        }
    }
    q.timestamp = trade_time_s > 0.0 ? static_cast<qint64>(trade_time_s) * 1000 : QDateTime::currentMSecsSinceEpoch();

    // Partial frames omit unchanged fields → preserve via merge_tick.
    const BrokerQuote merged = merge_tick(key, q);
    if (merged.ltp > 0.0)
        emit tick_received(merged);
}

void IciciDirectWebSocket::handle_book(const QString& key, const Listing& inst, const QJsonArray& rows) {
    // One row per level: buy price and quantity, then the sell side. BSE shares leave out
    // the order counts, NSE and MCX add a flag after them.
    const QString exch = key.section(QLatin1Char('.'), 0, 0);
    const bool has_orders = exch != QLatin1String("1");
    const int sell = exch == QLatin1String("1") ? 2 : exch == QLatin1String("8") ? 3 : 4;

    MarketDepth depth;
    depth.symbol = inst.symbol;
    depth.exchange = inst.exchange;
    for (const QJsonValue& v : rows) {
        const QJsonArray row = v.toArray();
        const auto level = [&row, has_orders](int at) {
            DepthLevel lvl;
            lvl.price = jval(row.at(at));
            lvl.quantity = static_cast<int>(jval(row.at(at + 1)));
            lvl.orders = has_orders ? static_cast<int>(jval(row.at(at + 2))) : 0;
            return lvl;
        };
        if (const DepthLevel bid = level(0); bid.price > 0.0 && depth.bids.size() < 5)
            depth.bids.append(bid);
        if (const DepthLevel ask = level(sell); ask.price > 0.0 && depth.asks.size() < 5)
            depth.asks.append(ask);
    }
    if (!depth.bids.isEmpty() || !depth.asks.isEmpty())
        emit depth_received(depth);
}

} // namespace fincept::trading

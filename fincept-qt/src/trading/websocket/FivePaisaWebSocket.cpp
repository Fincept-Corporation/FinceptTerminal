// FivePaisaWebSocket — 5Paisa JSON market-data streaming adapter.
//
// See the header for the protocol summary. The OpenAlgo reference is
//   broker/fivepaisa/streaming/fivepaisa_websocket.py
//   broker/fivepaisa/streaming/fivepaisa_adapter.py

#include "trading/websocket/FivePaisaWebSocket.h"

#include "core/logging/Logger.h"
#include "network/websocket/WebSocketClient.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>

namespace fincept::trading {

static constexpr const char* TAG_FP_WS = "FivePaisaWS";

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected").
static void log_fp_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(TAG_FP_WS, key, 0);
    } else if (Logger::instance().transition(TAG_FP_WS, key, 1)) {
        LOG_WARN(TAG_FP_WS, "5Paisa WS disconnected");
    } else {
        LOG_DEBUG(TAG_FP_WS, "5Paisa WS still disconnected");
    }
}

// 5Paisa redirect-server → feed host. Mirrors WEBSOCKET_URLS in the py source.
static QString host_for_server(const QString& server) {
    if (server == "A")
        return "wss://aopenfeed.5paisa.com/feeds/api/chat";
    if (server == "B")
        return "wss://bopenfeed.5paisa.com/feeds/api/chat";
    if (server == "C")
        return "wss://openfeed.5paisa.com/feeds/api/chat";
    return "wss://openfeed.5paisa.com/Feeds/api/chat"; // default
}

// ─────────────────────────────────────────────────────────────────────────────
// Static helpers
// ─────────────────────────────────────────────────────────────────────────────

QString FivePaisaWebSocket::decode_redirect_server(const QString& access_token) {
    // JWT = header.payload.signature — decode the base64url payload and read
    // the "RedirectServer" claim. Fall back to "default" on any failure.
    QStringList parts = access_token.split('.');
    if (parts.size() != 3)
        return QStringLiteral("default");

    QByteArray payload = parts[1].toUtf8();
    // base64url → base64 + padding
    payload.replace('-', '+').replace('_', '/');
    int pad = payload.size() % 4;
    if (pad)
        payload.append(4 - pad, '=');

    QByteArray decoded = QByteArray::fromBase64(payload);
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(decoded, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return QStringLiteral("default");

    QString server = doc.object().value("RedirectServer").toString();
    return server.isEmpty() ? QStringLiteral("default") : server;
}

QString FivePaisaWebSocket::feed_url_for_token(const QString& access_token) {
    return host_for_server(decode_redirect_server(access_token));
}

int64_t FivePaisaWebSocket::parse_fp_time(const QString& s) {
    if (s.isEmpty())
        return 0;
    // Format: "/Date(1690000000000)/" or "/Date(1690000000000+0530)/"
    static const QRegularExpression re(QStringLiteral("/Date\\((\\d+)"));
    auto m = re.match(s);
    if (m.hasMatch())
        return m.captured(1).toLongLong();
    return 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

FivePaisaWebSocket::FivePaisaWebSocket(const QString& access_token, const QString& client_code, QObject* parent)
    : BrokerWebSocketBase(parent), access_token_(access_token), client_code_(client_code) {
    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &FivePaisaWebSocket::on_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &FivePaisaWebSocket::on_disconnected);
    connect(ws_, &WebSocketClient::message_received, this, &FivePaisaWebSocket::on_text_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &FivePaisaWebSocket::error_occurred);
}

// ─────────────────────────────────────────────────────────────────────────────
// Public API
// ─────────────────────────────────────────────────────────────────────────────

void FivePaisaWebSocket::open() {
    QString url = QString("%1?Value1=%2|%3").arg(feed_url_for_token(access_token_), access_token_, client_code_);
    LOG_DEBUG(TAG_FP_WS, "Connecting to 5Paisa feed");
    ws_->connect_to(url);
    start_health_check();
}

void FivePaisaWebSocket::close() {
    stop_health_check();
    ws_->disconnect();
}

bool FivePaisaWebSocket::is_connected() const {
    return ws_->is_connected();
}

QString FivePaisaWebSocket::feed_key(const Instrument& inst) const {
    // "Exch|ExchType": N / B / M, and C(ash) / D(erivatives) / U (currency).
    static const QHash<QString, QString> kSegments{
        {QStringLiteral("NSE"), QStringLiteral("N|C")}, {QStringLiteral("NSE_INDEX"), QStringLiteral("N|C")},
        {QStringLiteral("BSE"), QStringLiteral("B|C")}, {QStringLiteral("BSE_INDEX"), QStringLiteral("B|C")},
        {QStringLiteral("NFO"), QStringLiteral("N|D")}, {QStringLiteral("BFO"), QStringLiteral("B|D")},
        {QStringLiteral("CDS"), QStringLiteral("N|U")}, {QStringLiteral("BCD"), QStringLiteral("B|U")},
        {QStringLiteral("MCX"), QStringLiteral("M|D")}};
    const QString segment = kSegments.value(inst.exchange.toUpper());
    const QString id = numeric_id(inst);
    return segment.isEmpty() || id.isEmpty() ? QString() : segment + QLatin1Char('|') + id;
}

void FivePaisaWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (int start = 0; start < feed_keys.size(); start += kSubscribeBatch) {
        QJsonArray scrips;
        for (const QString& key : feed_keys.mid(start, kSubscribeBatch))
            scrips.append(QJsonObject{{"Exch", key.section(QLatin1Char('|'), 0, 0)},
                                      {"ExchType", key.section(QLatin1Char('|'), 1, 1)},
                                      {"ScripCode", key.section(QLatin1Char('|'), 2).toLongLong()}});
        // Quotes and the order book are separate feeds.
        for (const char* method : {kMethodMarketFeed, kMethodMarketDepth}) {
            const QJsonObject req{{"Method", QString::fromLatin1(method)},
                                  {"Operation", subscribe ? "Subscribe" : "Unsubscribe"},
                                  {"ClientCode", client_code_},
                                  {"MarketFeedData", scrips}};
            ws_->send(QString::fromUtf8(QJsonDocument(req).toJson(QJsonDocument::Compact)));
        }
    }
    LOG_DEBUG(TAG_FP_WS, QString("%1 %2 scrips").arg(subscribe ? "Subscribed" : "Unsubscribed").arg(feed_keys.size()));
}

void FivePaisaWebSocket::on_data_stall() {
    LOG_WARN(TAG_FP_WS, "Data stall — forcing reconnect");
    ws_->disconnect();
    open();
}

// ─────────────────────────────────────────────────────────────────────────────
// Slots
// ─────────────────────────────────────────────────────────────────────────────

void FivePaisaWebSocket::on_connected() {
    LOG_DEBUG(TAG_FP_WS, "Connected — resubscribing all scrips");
    resubscribe_all();
    log_fp_stream_state(this, true);
    emit connected();
}

void FivePaisaWebSocket::on_disconnected() {
    log_fp_stream_state(this, false);
    emit disconnected();
}

void FivePaisaWebSocket::on_text_message(const QString& msg) {
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(msg.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError) {
        LOG_DEBUG(TAG_FP_WS, QString("Non-JSON message: %1").arg(msg.left(120)));
        return;
    }

    // 5Paisa pushes either a single tick object or an array of tick objects.
    if (doc.isArray()) {
        for (const QJsonValue& v : doc.array()) {
            if (v.isObject())
                handle_frame(v.toObject());
        }
    } else if (doc.isObject()) {
        handle_frame(doc.object());
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Frame handling
// ─────────────────────────────────────────────────────────────────────────────

void FivePaisaWebSocket::handle_frame(const QJsonObject& obj) {
    if (!obj.contains("Token"))
        return; // not market data (could be an ack/control message)

    note_tick();

    const QString key = obj.value("Exch").toString().toUpper() + QLatin1Char('|') +
                        obj.value("ExchType").toString().toUpper() + QLatin1Char('|') +
                        QString::number(obj.value("Token").toVariant().toLongLong());
    const auto inst = listing(key);
    if (!inst)
        return;

    if (obj.value("Details").isArray()) {
        MarketDepth depth;
        depth.symbol = inst->symbol;
        depth.exchange = inst->exchange;
        for (const QJsonValue& v : obj.value("Details").toArray()) {
            const QJsonObject row = v.toObject();
            DepthLevel lvl;
            lvl.price = row.value("Price").toDouble();
            lvl.quantity = row.value("Quantity").toInt();
            lvl.orders = row.value("NumberOfOrders").toInt();
            if (lvl.price <= 0.0)
                continue;
            // BbBuySellFlag: 66 ('B') = buy, 83 ('S') = sell.
            const int flag = row.value("BbBuySellFlag").toInt();
            if (flag == 66 && depth.bids.size() < 5)
                depth.bids.append(lvl);
            else if (flag == 83 && depth.asks.size() < 5)
                depth.asks.append(lvl);
        }
        emit depth_received(depth);
        return;
    }

    // Build a partial BrokerQuote from this tick. Fields that are 0 will be
    // back-filled from the cached last-known-good values in merge_tick().
    BrokerQuote partial;
    partial.symbol = inst->symbol;
    partial.exchange = inst->exchange;
    partial.ltp = obj.value("LastRate").toDouble();
    partial.open = obj.value("OpenRate").toDouble();
    partial.high = obj.value("High").toDouble();
    partial.low = obj.value("Low").toDouble();
    partial.close = obj.value("PClose").toDouble();
    partial.volume = obj.value("TotalQty").toDouble();
    partial.bid = obj.value("BidRate").toDouble();
    partial.ask = obj.value("OffRate").toDouble();
    partial.bid_size = obj.value("BidQty").toDouble();
    partial.ask_size = obj.value("OffQty").toDouble();
    partial.timestamp = parse_fp_time(obj.value("TickDt").toString());

    BrokerQuote merged = merge_tick(key, partial);
    if (merged.timestamp == 0)
        merged.timestamp = QDateTime::currentMSecsSinceEpoch();
    if (merged.ltp > 0.0)
        emit tick_received(merged);
}

} // namespace fincept::trading

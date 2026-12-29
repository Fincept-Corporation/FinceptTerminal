// IIFLWebSocket — IIFL XTS Socket.IO market-data adapter.
//
// See the header for the protocol summary. OpenAlgo references:
//   broker/iifl/streaming/iifl_websocket.py
//   broker/iifl/streaming/iifl_adapter.py
//   broker/iifl/streaming/iifl_mapping.py  (exchange segment codes)

#include "trading/websocket/IIFLWebSocket.h"

#include "core/logging/Logger.h"
#include "network/websocket/WebSocketClient.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace fincept::trading {

static constexpr const char* TAG_IIFL_WS = "IIFLWS";

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected").
static void log_iifl_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(TAG_IIFL_WS, key, 0);
    } else if (Logger::instance().transition(TAG_IIFL_WS, key, 1)) {
        LOG_WARN(TAG_IIFL_WS, "IIFL WS disconnected");
    } else {
        LOG_DEBUG(TAG_IIFL_WS, "IIFL WS still disconnected");
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

IIFLWebSocket::IIFLWebSocket(const QString& market_token, const QString& user_id, QObject* parent)
    : BrokerWebSocketBase(parent), market_token_(market_token), user_id_(user_id) {
    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &IIFLWebSocket::on_ws_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &IIFLWebSocket::on_ws_disconnected);
    connect(ws_, &WebSocketClient::message_received, this, &IIFLWebSocket::on_ws_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &IIFLWebSocket::error_occurred);

    // Dedicated NAM so each subscription request can carry its own
    // Authorization header without mutating the shared HttpClient singleton.
    nam_ = new QNetworkAccessManager(this);
}

IIFLWebSocket::~IIFLWebSocket() = default;

// ─────────────────────────────────────────────────────────────────────────────
// Lifecycle
// ─────────────────────────────────────────────────────────────────────────────

void IIFLWebSocket::open() {
    sio_connected_ = false;
    // Engine.IO v4 over WebSocket. token + userID authenticate the feed; XTS
    // publishes JSON in FULL broadcast mode.
    const QString url = QString("wss://ttblaze.iifl.com/apimarketdata/socket.io/"
                                "?EIO=4&transport=websocket&token=%1&userID=%2&publishFormat=JSON&broadcastMode=Full")
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(market_token_)),
                                 QString::fromUtf8(QUrl::toPercentEncoding(user_id_)));
    LOG_DEBUG(TAG_IIFL_WS, "Connecting to IIFL XTS Socket.IO");
    ws_->connect_to(url);
    start_health_check();
}

void IIFLWebSocket::close() {
    stop_health_check();
    sio_connected_ = false;
    // Polite Socket.IO disconnect ("41"), then drop the transport.
    if (ws_->is_connected())
        ws_->send(QStringLiteral("41"));
    ws_->disconnect();
}

bool IIFLWebSocket::is_connected() const {
    return ws_->is_connected() && sio_connected_;
}

// ─────────────────────────────────────────────────────────────────────────────
// Subscription
// ─────────────────────────────────────────────────────────────────────────────

QString IIFLWebSocket::feed_key(const Instrument& inst) const {
    static const QHash<QString, QString> kSegments{
        {QStringLiteral("NSE"), QStringLiteral("1")},  {QStringLiteral("NSE_INDEX"), QStringLiteral("1")},
        {QStringLiteral("NFO"), QStringLiteral("2")},  {QStringLiteral("CDS"), QStringLiteral("3")},
        {QStringLiteral("BSE"), QStringLiteral("11")}, {QStringLiteral("BSE_INDEX"), QStringLiteral("11")},
        {QStringLiteral("BFO"), QStringLiteral("12")}, {QStringLiteral("MCX"), QStringLiteral("51")}};
    const QString segment = kSegments.value(inst.exchange.toUpper());
    const QString id = numeric_id(inst);
    return segment.isEmpty() || id.isEmpty() ? QString() : segment + QLatin1Char('|') + id;
}

void IIFLWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    for (int start = 0; start < feed_keys.size(); start += kSubscribeBatch) {
        QJsonArray instruments;
        QJsonArray contracts; // everything but shares and indices: these have open interest
        for (const QString& key : feed_keys.mid(start, kSubscribeBatch)) {
            const int segment = key.section(QLatin1Char('|'), 0, 0).toInt();
            const QJsonObject inst{{"exchangeSegment", segment},
                                   {"exchangeInstrumentID", key.section(QLatin1Char('|'), 1)}}; // XTS wants a string
            instruments.append(inst);
            if (segment != 1 && segment != 11)
                contracts.append(inst);
        }
        http_subscription(instruments, kCodeQuote, subscribe);
        http_subscription(instruments, kCodeDepth, subscribe);
        if (!contracts.isEmpty())
            http_subscription(contracts, kCodeOi, subscribe);
    }
}

void IIFLWebSocket::on_data_stall() {
    LOG_WARN(TAG_IIFL_WS, "Data stall — forcing reconnect");
    sio_connected_ = false;
    ws_->disconnect();
    open();
}

void IIFLWebSocket::http_subscription(const QJsonArray& instruments, int xts_code, bool subscribe) {
    const QJsonObject body{{"instruments", instruments}, {"xtsMessageCode", xts_code}};

    QNetworkRequest req{QUrl(QString::fromUtf8(kSubscriptionUrl))};
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", market_token_.toUtf8());

    const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QNetworkReply* reply = subscribe ? nam_->post(req, payload) : nam_->sendCustomRequest(req, "PUT", payload);

    // `this` as context: Qt auto-disconnects on destruction (safe — see P8).
    connect(reply, &QNetworkReply::finished, this, [reply, subscribe, xts_code]() {
        reply->deleteLater();
        const char* what = subscribe ? "Subscribe" : "Unsubscribe";
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError && status == 200) {
            LOG_DEBUG(TAG_IIFL_WS, QString("%1 ok (xtsCode %2)").arg(what).arg(xts_code));
            return;
        }
        // Subscriptions belong to the login, not to the socket: after a reconnect XTS
        // answers that they are still there.
        const QByteArray answer = reply->readAll();
        const QString line = QString("%1 (code %2) failed: HTTP %3 %4 %5")
                                 .arg(what)
                                 .arg(xts_code)
                                 .arg(status)
                                 .arg(reply->errorString(), QString::fromUtf8(answer.left(200)));
        if (answer.toLower().contains("already subscribed"))
            LOG_DEBUG(TAG_IIFL_WS, line);
        else
            LOG_WARN(TAG_IIFL_WS, line);
    });
}

// ─────────────────────────────────────────────────────────────────────────────
// Engine.IO / Socket.IO framing
// ─────────────────────────────────────────────────────────────────────────────

void IIFLWebSocket::on_ws_connected() {
    // Transport is up; the Engine.IO handshake ("0{...}") drives the rest. We
    // emit BrokerWebSocketBase::connected() only after the SIO namespace
    // connect ("40") is acknowledged.
    LOG_DEBUG(TAG_IIFL_WS, "WebSocket transport open — awaiting Engine.IO handshake");
}

void IIFLWebSocket::on_ws_disconnected() {
    log_iifl_stream_state(this, false);
    sio_connected_ = false;
    emit disconnected();
}

void IIFLWebSocket::on_ws_message(const QString& message) {
    if (message.isEmpty())
        return;
    handle_engineio(message);
}

void IIFLWebSocket::handle_engineio(const QString& packet) {
    // Engine.IO packet type is the first character.
    const QChar type = packet.at(0);
    const QString rest = packet.mid(1);

    switch (type.toLatin1()) {
        case '0': // open — server announced sid/ping config; join the namespace.
            LOG_DEBUG(TAG_IIFL_WS, "Engine.IO open — sending Socket.IO connect (40)");
            ws_->send(QStringLiteral("40"));
            break;
        case '2': // ping → reply pong.
            ws_->send(QStringLiteral("3"));
            break;
        case '3': // pong (we don't initiate pings) — ignore.
            break;
        case '4': { // Socket.IO message; second char is the SIO packet type.
            if (rest.isEmpty())
                break;
            const QChar sio_type = rest.at(0);
            const QString sio_rest = rest.mid(1);
            switch (sio_type.toLatin1()) {
                case '0': // CONNECT ack — namespace joined.
                    LOG_DEBUG(TAG_IIFL_WS, "Socket.IO namespace connected");
                    sio_connected_ = true;
                    log_iifl_stream_state(this, true);
                    resubscribe_all();
                    emit connected();
                    break;
                case '1': // DISCONNECT
                    LOG_WARN(TAG_IIFL_WS, "Socket.IO namespace disconnected");
                    sio_connected_ = false;
                    break;
                case '2': // EVENT — payload is a JSON array ["event", data].
                    handle_socketio_event(sio_rest);
                    break;
                case '4': // CONNECT_ERROR
                    LOG_ERROR(TAG_IIFL_WS, QString("Socket.IO connect error: %1").arg(sio_rest.left(200)));
                    emit error_occurred(QStringLiteral("IIFL Socket.IO connect error"));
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

void IIFLWebSocket::handle_socketio_event(const QString& payload) {
    // payload is the JSON array immediately following "42", optionally prefixed
    // by an ack id (digits) which we don't use.
    int start = 0;
    while (start < payload.size() && payload.at(start).isDigit())
        ++start;
    const QString json_str = payload.mid(start);

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(json_str.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        LOG_DEBUG(TAG_IIFL_WS, QString("Unparseable SIO event: %1").arg(json_str.left(120)));
        return;
    }

    const QJsonArray arr = doc.array();
    if (arr.isEmpty())
        return;

    const QString event = arr.at(0).toString();
    const QJsonValue data = arr.size() > 1 ? arr.at(1) : QJsonValue();

    // XTS market-data events are named "<code>-json-full" / "<code>-json-partial".
    if (event.contains(QStringLiteral("-json-")))
        handle_market_data(data);
}

// ─────────────────────────────────────────────────────────────────────────────
// Market-data parsing
// ─────────────────────────────────────────────────────────────────────────────

void IIFLWebSocket::handle_market_data(const QJsonValue& data) {
    // The data value may be a JSON object or a JSON string holding an object.
    QJsonObject obj;
    if (data.isObject()) {
        obj = data.toObject();
    } else if (data.isString()) {
        QJsonParseError err;
        QJsonDocument d = QJsonDocument::fromJson(data.toString().toUtf8(), &err);
        if (err.error != QJsonParseError::NoError || !d.isObject())
            return;
        obj = d.object();
    } else {
        return;
    }

    note_tick();

    const QString key = QString::number(obj.value("ExchangeSegment").toVariant().toInt()) + QLatin1Char('|') +
                        QString::number(obj.value("ExchangeInstrumentID").toVariant().toLongLong());
    const auto inst = listing(key);
    if (!inst)
        return;

    // The price fields sit in a "Touchline" object or, depending on the message version, at
    // the root. An open-interest frame has none of them: merge_tick keeps the last ones.
    const QJsonObject tl = obj.value("Touchline").isObject() ? obj.value("Touchline").toObject() : obj;

    BrokerQuote partial;
    partial.symbol = inst->symbol;
    partial.exchange = inst->exchange;
    partial.ltp = tl.value("LastTradedPrice").toDouble();
    partial.open = tl.value("Open").toDouble();
    partial.high = tl.value("High").toDouble();
    partial.low = tl.value("Low").toDouble();
    partial.close = tl.value("Close").toDouble();
    partial.volume = tl.value("TotalTradedQuantity").toDouble();
    partial.oi = qint64(obj.value("OpenInterest").toDouble());
    const QJsonObject best_bid = tl.value("BidInfo").toObject();
    const QJsonObject best_ask = tl.value("AskInfo").toObject();
    partial.bid = best_bid.value("Price").toDouble();
    partial.bid_size = best_bid.value("Size").toDouble();
    partial.ask = best_ask.value("Price").toDouble();
    partial.ask_size = best_ask.value("Size").toDouble();
    partial.timestamp = QDateTime::currentMSecsSinceEpoch();

    // XTS partial frames omit unchanged fields → preserve via merge_tick.
    const BrokerQuote merged = merge_tick(key, partial);
    if (merged.ltp > 0.0)
        emit tick_received(merged);

    // Depth (1502): "Bids"/"Asks" arrays with Price/Size/TotalOrders entries.
    if (obj.value("Bids").isArray() && obj.value("Asks").isArray()) {
        const auto levels = [](const QJsonArray& rows) {
            QVector<DepthLevel> out;
            for (const QJsonValue& v : rows) {
                const QJsonObject row = v.toObject();
                DepthLevel lvl;
                lvl.price = row.value("Price").toDouble();
                lvl.quantity = row.value("Size").toInt();
                lvl.orders = row.value("TotalOrders").toInt();
                if (lvl.price > 0.0 && out.size() < 5)
                    out.append(lvl);
            }
            return out;
        };
        MarketDepth depth;
        depth.symbol = inst->symbol;
        depth.exchange = inst->exchange;
        depth.ltp = merged.ltp;
        depth.volume = merged.volume;
        depth.oi = double(merged.oi);
        depth.bids = levels(obj.value("Bids").toArray());
        depth.asks = levels(obj.value("Asks").toArray());
        emit depth_received(depth);
    }
}

} // namespace fincept::trading

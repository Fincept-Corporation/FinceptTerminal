#include "trading/websocket/NorenWebSocket.h"

#include "core/logging/Logger.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace fincept::trading {

// ────────────────────────────────────────────────────────────────────────────
// Field helpers — Noren sends numeric fields as JSON strings ("1234.50"). These
// coerce string-or-number-or-missing into the target type, treating absent /
// blank / "NA" as 0 so partial frames don't clobber cached values via merge_tick.
// ────────────────────────────────────────────────────────────────────────────

namespace {

double field_double(const QJsonObject& o, const char* key) {
    if (!o.contains(QLatin1String(key)))
        return 0.0;
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return v.toDouble();
    if (v.isString()) {
        bool ok = false;
        double d = v.toString().toDouble(&ok);
        return ok ? d : 0.0;
    }
    return 0.0;
}

qint64 field_i64(const QJsonObject& o, const char* key) {
    if (!o.contains(QLatin1String(key)))
        return 0;
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return static_cast<qint64>(v.toDouble());
    if (v.isString()) {
        bool ok = false;
        // Volumes / OI can arrive as "1234" or "1234.0" — parse as double then truncate.
        double d = v.toString().toDouble(&ok);
        return ok ? static_cast<qint64>(d) : 0;
    }
    return 0;
}

int field_int(const QJsonObject& o, const char* key) {
    return static_cast<int>(field_i64(o, key));
}

QString field_str(const QJsonObject& o, const char* key) {
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isString() ? v.toString() : QString();
}

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down (failed reconnect attempts), silent reset once it is
// connected again (AccountDataStream writes "<broker> WS connected"). The host names the
// broker (Shoonya, AliceBlue, … share this class).
void log_noren_stream_state(const void* stream, bool up, const QString& ws_url) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition("NorenWS", key, 0);
    } else if (Logger::instance().transition("NorenWS", key, 1)) {
        LOG_WARN("NorenWS", logf("Noren WS disconnected", {{"url", log_url(ws_url)}}));
    } else {
        LOG_DEBUG("NorenWS", "Noren WS still disconnected");
    }
}

} // namespace

// ────────────────────────────────────────────────────────────────────────────
// Construction
// ────────────────────────────────────────────────────────────────────────────

NorenWebSocket::NorenWebSocket(const QString& ws_url, const QString& user_id, const QString& account_id,
                               const QString& susertoken, QObject* parent)
    : BrokerWebSocketBase(parent),
      ws_url_(ws_url),
      user_id_(user_id),
      account_id_(account_id),
      susertoken_raw_(susertoken) {
    ws_ = new WebSocketClient(this);
    connect(ws_, &WebSocketClient::connected, this, &NorenWebSocket::on_ws_connected);
    connect(ws_, &WebSocketClient::disconnected, this, &NorenWebSocket::on_ws_disconnected);
    connect(ws_, &WebSocketClient::message_received, this, &NorenWebSocket::on_ws_message);
    connect(ws_, &WebSocketClient::error_occurred, this, &NorenWebSocket::error_occurred);

    heartbeat_timer_.setInterval(kHeartbeatMs);
    connect(&heartbeat_timer_, &QTimer::timeout, this, &NorenWebSocket::send_heartbeat);
}

// ────────────────────────────────────────────────────────────────────────────
// Public API
// ────────────────────────────────────────────────────────────────────────────

void NorenWebSocket::open() {
    LOG_DEBUG("NorenWS", QString("Connecting to %1").arg(log_url(ws_url_)));
    auth_ok_ = false;
    ws_->connect_to(ws_url_);
}

void NorenWebSocket::close() {
    heartbeat_timer_.stop();
    stop_health_check();
    auth_ok_ = false;
    ws_->disconnect();
}

bool NorenWebSocket::is_connected() const {
    // Usable only once the broker has acked our connect frame.
    return ws_ && ws_->is_connected() && auth_ok_;
}

QString NorenWebSocket::feed_key(const Instrument& inst) const {
    const QString id = numeric_id(inst);
    if (id.isEmpty() || inst.brexchange.isEmpty())
        return QString();
    return inst.brexchange.toUpper() + QLatin1Char('|') + id;
}

void NorenWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    // Touchline (quotes) and depth (order book) are separate feeds.
    const int count = static_cast<int>(feed_keys.size());
    for (int start = 0; start < count; start += kSubscribeBatch) {
        const QString scrips = QStringList(feed_keys.mid(start, kSubscribeBatch)).join('#');
        send_json(QJsonObject{{"t", subscribe ? "t" : "u"}, {"k", scrips}});
        send_json(QJsonObject{{"t", subscribe ? "d" : "ud"}, {"k", scrips}});
    }
    if (!subscribe) {
        for (const QString& key : feed_keys)
            books_.remove(key);
    }
    LOG_DEBUG("NorenWS", QString("%1 %2 scrips").arg(subscribe ? "Subscribed" : "Unsubscribed").arg(count));
}

// ────────────────────────────────────────────────────────────────────────────
// Slots
// ────────────────────────────────────────────────────────────────────────────

void NorenWebSocket::on_ws_connected() {
    LOG_DEBUG("NorenWS", "Socket open — sending connect frame");
    auth_ok_ = false;
    send_connect_frame();
    // Heartbeat + health check are armed on auth ack so we don't ping a socket
    // the broker hasn't accepted yet.
}

void NorenWebSocket::on_ws_disconnected() {
    log_noren_stream_state(this, false, ws_url_);
    auth_ok_ = false;
    heartbeat_timer_.stop();
    stop_health_check();
    emit disconnected();
}

void NorenWebSocket::on_ws_message(const QString& message) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        LOG_WARN("NorenWS", QString("Non-JSON / parse error: %1").arg(err.errorString()));
        return;
    }
    const QJsonObject obj = doc.object();
    const QString type = obj.value("t").toString();

    if (type == "ck" || type == "cf" || type == "ak") {
        // Connect acknowledgment. Status lives in "s" (AliceBlue/Shoonya) or
        // "k" (some Noren docs). Treat "OK" (any case) as success.
        const QString status = obj.contains("s") ? field_str(obj, "s") : field_str(obj, "k");
        if (status.compare("OK", Qt::CaseInsensitive) == 0) {
            LOG_DEBUG("NorenWS", "Authenticated");
            auth_ok_ = true;
            heartbeat_timer_.start();
            start_health_check(kHeartbeatMs, /*timeout_ms=*/90000);
            books_.clear();
            if (asks_for_order_updates())
                send_json(QJsonObject{{"t", "o"}, {"actid", connect_actid()}});
            resubscribe_all();
            log_noren_stream_state(this, true, ws_url_);
            emit connected();
        } else {
            // Status and server message only — the ack frame echoes the user / account id.
            LOG_ERROR("NorenWS", logf("Feed authentication failed",
                                      {{"url", log_url(ws_url_)}, {"status", status}, {"error", field_str(obj, "emsg")}}));
            emit error_occurred(QStringLiteral("Authentication failed"));
        }
        return;
    }

    if (type == "tk" || type == "tf") {
        handle_touchline(obj);
    } else if (type == "dk") {
        handle_depth(obj, /*full=*/true);
    } else if (type == "df") {
        handle_depth(obj, /*full=*/false);
    } else if (type == "om") {
        emit order_update_received();
    } else if (type == "h" || type == "hk") {
        // Heartbeat echo — ignore.
    } else {
        LOG_DEBUG("NorenWS", QString("Unhandled message type '%1'").arg(type));
    }
}

// ────────────────────────────────────────────────────────────────────────────
// Send helpers
// ────────────────────────────────────────────────────────────────────────────

void NorenWebSocket::send_connect_frame() {
    QJsonObject msg;
    const bool access = signs_in_with_access_token();
    msg["t"] = access ? "a" : "c";
    msg["uid"] = connect_uid();
    msg["actid"] = connect_actid();
    msg[access ? "accesstoken" : "susertoken"] = derive_susertoken(susertoken_raw_);
    msg["source"] = "API";
    send_json(msg);
}

void NorenWebSocket::send_heartbeat() {
    if (!ws_ || !ws_->is_connected())
        return;
    send_json(QJsonObject{{"t", "h"}});
    LOG_DEBUG("NorenWS", "Heartbeat sent");
}

void NorenWebSocket::send_json(const QJsonObject& msg) {
    ws_->send(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
}

void NorenWebSocket::on_data_stall() {
    LOG_WARN("NorenWS", "Data stall detected — forcing reconnect");
    // Drop and re-open; WebSocketClient handles backoff, and resubscribe_all
    // fires again on the next auth ack.
    auth_ok_ = false;
    heartbeat_timer_.stop();
    ws_->disconnect();
    ws_->connect_to(ws_url_);
}

// ────────────────────────────────────────────────────────────────────────────
// Tick / depth parsing
// ────────────────────────────────────────────────────────────────────────────

void NorenWebSocket::handle_touchline(const QJsonObject& obj) {
    note_tick();
    const QString key = field_str(obj, "e") + QLatin1Char('|') + field_str(obj, "tk");
    const auto inst = listing(key);
    if (!inst)
        return;

    // A tk frame is the whole quote, a tf frame only what changed: absent fields read as
    // zero and merge_tick keeps the last value for those.
    BrokerQuote q;
    q.symbol = inst->symbol;
    q.exchange = inst->exchange;
    q.ltp = field_double(obj, "lp");
    q.open = field_double(obj, "o");
    q.high = field_double(obj, "h");
    q.low = field_double(obj, "l");
    q.close = field_double(obj, "c");
    q.volume = static_cast<double>(field_i64(obj, "v"));
    q.change_pct = field_double(obj, "pc");
    q.oi = field_i64(obj, obj.contains("oi") ? "oi" : "toi"); // the latter is of all contracts of the share
    // A depth frame carries the best level too, a touchline frame has it on some brokers.
    q.bid = field_double(obj, "bp1");
    q.ask = field_double(obj, "sp1");
    q.bid_size = static_cast<double>(field_i64(obj, "bq1"));
    q.ask_size = static_cast<double>(field_i64(obj, "sq1"));
    // Feed time (ft) is an epoch-seconds string when present.
    const qint64 ft = field_i64(obj, "ft");
    q.timestamp = ft > 0 ? ft * 1000 : QDateTime::currentMSecsSinceEpoch();

    const BrokerQuote merged = merge_tick(key, q);
    if (merged.ltp > 0.0)
        emit tick_received(merged);
}

void NorenWebSocket::handle_depth(const QJsonObject& obj, bool full) {
    const QString key = field_str(obj, "e") + QLatin1Char('|') + field_str(obj, "tk");
    const auto inst = listing(key);
    if (!inst)
        return;

    // A df frame names only the levels that changed: lay it over the last dk frame, else
    // the book shrinks to those levels on every update.
    QJsonObject& kept = books_[key];
    if (full) {
        kept = obj;
    } else {
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
            kept.insert(it.key(), it.value());
    }
    const QJsonObject book = kept;

    // The frame carries the quote fields as well (lp / o / h / l / c / v / pc / toi).
    handle_touchline(obj);

    MarketDepth depth;
    depth.symbol = inst->symbol;
    depth.exchange = inst->exchange;
    depth.ltp = field_double(book, "lp");
    depth.volume = static_cast<double>(field_i64(book, "v"));
    depth.oi = static_cast<double>(field_i64(book, book.contains("oi") ? "oi" : "toi"));
    for (int i = 1; i <= 5; ++i) {
        const QByteArray level = QByteArray::number(i);
        DepthLevel bid;
        bid.price = field_double(book, ("bp" + level).constData());
        bid.quantity = field_int(book, ("bq" + level).constData());
        bid.orders = field_int(book, ("bo" + level).constData());
        if (bid.price > 0.0)
            depth.bids.append(bid);

        DepthLevel ask;
        ask.price = field_double(book, ("sp" + level).constData());
        ask.quantity = field_int(book, ("sq" + level).constData());
        ask.orders = field_int(book, ("so" + level).constData());
        if (ask.price > 0.0)
            depth.asks.append(ask);
    }
    if (!depth.bids.isEmpty() || !depth.asks.isEmpty())
        emit depth_received(depth);
}

} // namespace fincept::trading

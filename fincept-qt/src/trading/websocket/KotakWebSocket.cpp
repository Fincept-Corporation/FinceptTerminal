#include "trading/websocket/KotakWebSocket.h"

#include "core/logging/Logger.h"
#include "trading/QuoteTime.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::trading {
namespace {

constexpr const char* kKotakWsTag = "KotakWS";
constexpr int kKotakKeysPerRequest = 500;
constexpr int kKotakAnswerMs = 15'000;
constexpr int kKotakRefusalMs = 3'000; // how soon after the first message it comes
constexpr int kKotakRetrySignInMs = 5 * 60'000;
constexpr int kKotakOrderRefusals = 4; // both ways to sign in, twice

// Stream state in the log, once per change: WARN when the stream drops, DEBUG for every
// further drop while it stays down, silent reset once it is up again.
void log_kotak_stream_state(const void* stream, bool up) {
    const QString key = QStringLiteral("stream@") + QString::number(reinterpret_cast<quintptr>(stream), 16);
    if (up) {
        if (Logger::instance().transition_possible(0))
            Logger::instance().transition(kKotakWsTag, key, 0);
    } else if (Logger::instance().transition(kKotakWsTag, key, 1)) {
        LOG_WARN(kKotakWsTag, "Kotak WS disconnected");
    } else {
        LOG_DEBUG(kKotakWsTag, "Kotak WS still disconnected");
    }
}

// "https://e21.kotaksecurities.com" + "/realtime"
QString kotak_socket_url(const QString& address, const QString& path = {}) {
    return QStringLiteral("wss://") + address.section(QStringLiteral("://"), -1) + path;
}

bool kotak_is_index_key(const QString& key) {
    bool number = false;
    key.section(QLatin1Char('|'), 1).toLongLong(&number);
    return !number;
}

} // namespace

KotakWebSocket::KotakWebSocket(const Session& session, QObject* parent)
    : BrokerWebSocketBase(parent),
      session_(session),
      prices_(new WebSocketClient(this)),
      orders_(new WebSocketClient(this)) {
    if (session_.feed_url.isEmpty())
        session_.feed_url = QStringLiteral("wss://sfeed.kotaksecurities.com/apifeed");

    connect(prices_, &WebSocketClient::connected, this, [this]() {
        offered_.clear();
        exchanges_.clear();
        prices_->send(
            kotak_feed_sign_in(session_.client_code, session_.id, session_.token, QDateTime::currentMSecsSinceEpoch()));
        answer_timer_.start(kKotakAnswerMs);
    });
    connect(prices_, &WebSocketClient::disconnected, this, [this]() {
        answer_timer_.stop();
        exchanges_.clear();
        log_kotak_stream_state(this, false);
        emit disconnected();
    });
    connect(prices_, &WebSocketClient::message_received, this, &KotakWebSocket::on_text);
    connect(prices_, &WebSocketClient::binary_message_received, this, &KotakWebSocket::on_prices);
    connect(prices_, &WebSocketClient::error_occurred, this, &KotakWebSocket::error_occurred);
    answer_timer_.setSingleShot(true);
    connect(&answer_timer_, &QTimer::timeout, this, [this]() {
        if (offered_.isEmpty())
            on_refused(QStringLiteral("no answer"));
        else
            on_signed_in();
    });
    retry_timer_.setSingleShot(true);
    retry_timer_.setInterval(kKotakRetrySignInMs);
    connect(&retry_timer_, &QTimer::timeout, this, &KotakWebSocket::open_prices);

    connect(orders_, &WebSocketClient::connected, this, [this]() {
        orders_->send(kotak_orders_sign_in(session_.token, session_.id, orders_as_json_));
        orders_timer_.start();
    });
    connect(orders_, &WebSocketClient::disconnected, this, [this]() {
        if (orders_timer_.isActive())
            on_orders_silent();
    });
    connect(orders_, &WebSocketClient::message_received, this, &KotakWebSocket::on_order_text);
    orders_timer_.setSingleShot(true);
    orders_timer_.setInterval(kKotakAnswerMs);
    connect(&orders_timer_, &QTimer::timeout, this, &KotakWebSocket::on_orders_silent);
}

void KotakWebSocket::open() {
    open_prices();
    orders_refusals_ = 0;
    orders_->connect_to(kotak_socket_url(session_.server, QStringLiteral("/realtime")));
}

void KotakWebSocket::open_prices() {
    retry_timer_.stop();
    prices_->connect_to(kotak_socket_url(session_.feed_url));
    start_health_check();
}

void KotakWebSocket::close() {
    stop_health_check();
    retry_timer_.stop();
    answer_timer_.stop();
    orders_timer_.stop();
    exchanges_.clear();
    prices_->disconnect();
    orders_->disconnect();
}

bool KotakWebSocket::is_connected() const {
    return !exchanges_.isEmpty() && prices_->is_connected();
}

void KotakWebSocket::on_data_stall() {
    LOG_WARN(kKotakWsTag, "Data stall — forcing reconnect");
    prices_->disconnect();
    open_prices();
}

// ── Subscriptions ─────────────────────────────────────────────────────────────

QString KotakWebSocket::feed_key(const Instrument& inst) const {
    // The ticks of an index have its name and a number that need not be the one of Kotak's list.
    if (inst.instrument_type == InstrumentType::INDEX && kotak_index_name(inst).isEmpty())
        return {};
    return kotak_key(inst);
}

void KotakWebSocket::send_feed_request(const QStringList& feed_keys, bool subscribe) {
    QStringList listings;
    QStringList indices;
    for (const QString& key : feed_keys) {
        const bool index = kotak_is_index_key(key);
        (index ? indices : listings).append(key);
        if (index)
            index_keys_.insert(key.toLower(), key);
    }
    const auto send = [this](const QString& event, const QStringList& keys) {
        for (qsizetype at = 0; at < keys.size(); at += kKotakKeysPerRequest)
            prices_->send(kotak_feed_request(event, keys.mid(at, kKotakKeysPerRequest)));
    };
    send(subscribe ? QStringLiteral("subscribeScrips") : QStringLiteral("unsubscribeScrips"), listings);
    send(subscribe ? QStringLiteral("subscribeIndices") : QStringLiteral("unsubscribeIndices"), indices);
}

// The order book is a subscription of its own; an index has none.
void KotakWebSocket::on_depth_key_changed(const QString& old_key, const QString& new_key) {
    if (!is_connected())
        return;
    if (!old_key.isEmpty() && !kotak_is_index_key(old_key))
        prices_->send(kotak_feed_request(QStringLiteral("unsubscribeDepth"), {old_key}));
    if (!new_key.isEmpty() && !kotak_is_index_key(new_key))
        prices_->send(kotak_feed_request(QStringLiteral("subscribeDepth"), {new_key}));
}

// ── Prices ────────────────────────────────────────────────────────────────────

// The answer to the sign-in is {"message_code":1117,"format":"native_batch","exchanges":{…}} or
// {"message_code":1120,"message":"Auth failed …"}. Before it, or instead of 1117, comes 1119 with the
// exchanges in it, which says nothing about the sign-in: it has worked if no refusal follows.
void KotakWebSocket::on_text(const QString& text) {
    const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
    const int code = message.value("message_code").toInt();
    if (code == 1120) {
        on_refused(message.value("message").toString());
        return;
    }
    if (code != 1117 && code != 1119)
        return;
    // Prices in another format could not be read.
    const QString format = message.value("format").toString();
    if (!format.isEmpty() && format != QLatin1String("native_batch")) {
        on_refused(QStringLiteral("format ") + format);
        return;
    }
    offered_ = kotak_feed_exchanges(message);
    if (code == 1117)
        on_signed_in();
    else if (!is_connected())
        answer_timer_.start(kKotakRefusalMs);
}

void KotakWebSocket::on_signed_in() {
    const bool again = is_connected(); // 1117 came later than we waited for it
    answer_timer_.stop();
    exchanges_ = offered_;
    resubscribe_all();
    on_depth_key_changed({}, depth_key());
    if (again)
        return;
    log_kotak_stream_state(this, true);
    emit connected();
}

void KotakWebSocket::on_refused(const QString& error) {
    LOG_WARN(kKotakWsTag, logf("Kotak refused the sign-in for live prices", {{"error", error}}));
    answer_timer_.stop();
    stop_health_check();
    prices_->disconnect();
    retry_timer_.start();
    emit error_occurred(
        tr("Kotak Neo did not accept the sign-in for live prices. The terminal tries again in five minutes."));
}

void KotakWebSocket::on_prices(const QByteArray& message) {
    const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
    const QVector<KotakTick> ticks = kotak_ticks(message, exchanges_);
    for (const KotakTick& tick : ticks) {
        const QString key = index_keys_.value(tick.key.toLower(), tick.key);
        const auto wanted = listing(key);
        if (!wanted)
            continue;
        note_tick();
        BrokerQuote quote = tick.quote;
        quote.symbol = wanted->symbol;
        quote.exchange = wanted->exchange;
        quote.timestamp = normalize_quote_timestamp_ms(kotak_tick_time(quote.timestamp, now_ms / 1000), now_ms);
        if (quote.ltp > 0.0)
            emit tick_received(quote);
        if (tick.depth && wants_depth(key)) {
            MarketDepth depth = *tick.depth;
            depth.symbol = wanted->symbol;
            depth.exchange = wanted->exchange;
            emit depth_received(depth);
        }
    }
}

// ── Orders ────────────────────────────────────────────────────────────────────

// {"ak":"ok","type":"cn",…}, then {"type":"order","data":{…}} and {"type":"position","data":{…}}
void KotakWebSocket::on_order_text(const QString& text) {
    const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
    if (message.value("ak").toString() == QLatin1String("ok")) {
        orders_timer_.stop();
        orders_refusals_ = 0;
    } else if (message.value("type").toString() == QLatin1String("order")) {
        emit order_update_received();
    }
}

// Hung up on, or not answered: the next attempt signs in the other way. When neither is taken, the
// terminal learns of orders by looking them up, as with other brokers.
void KotakWebSocket::on_orders_silent() {
    orders_timer_.stop();
    orders_->disconnect();
    orders_as_json_ = !orders_as_json_;
    if (++orders_refusals_ < kKotakOrderRefusals)
        orders_->connect_to(kotak_socket_url(session_.server, QStringLiteral("/realtime")));
    else
        LOG_INFO(kKotakWsTag, "Kotak does not answer the sign-in for order updates; orders are looked up instead");
}

} // namespace fincept::trading

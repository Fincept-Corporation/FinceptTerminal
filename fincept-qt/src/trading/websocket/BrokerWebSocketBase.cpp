#include "trading/websocket/BrokerWebSocketBase.h"

#include "core/market/MarketSessions.h"

#include <QTimeZone>

#include <algorithm>
#include <optional>
#include <utility>

namespace fincept::trading {

namespace {

namespace mk = fincept::core::market;
constexpr int kFeedIstOffsetSecs = 5 * 3600 + 30 * 60;

// Segments of an exchange keep its clock (options and indices print with the shares).
const mk::Venue* feed_venue(const QString& exchange) {
    static const QHash<QString, QString> kParent{{QStringLiteral("NSE_INDEX"), QStringLiteral("NSE")},
                                                 {QStringLiteral("BSE_INDEX"), QStringLiteral("BSE")}};
    return mk::venue_by_code(kParent.value(exchange, exchange));
}

// Indian commodity and currency segments are not in the venue table. They open at 09:00;
// commodities close at 23:30 (23:55 while the US is on winter time), currency at 17:00.
// Weekends are shut. Nullopt for any other name.
std::optional<bool> feed_indian_segment_open(const QString& exchange, const QDateTime& now_utc) {
    static const QHash<QString, QTime> kCloses{
        {QStringLiteral("MCX"), QTime(23, 55)},   {QStringLiteral("MCX_INDEX"), QTime(23, 55)},
        {QStringLiteral("NCDEX"), QTime(23, 55)}, {QStringLiteral("NCO"), QTime(23, 55)},
        {QStringLiteral("CDS"), QTime(17, 0)},    {QStringLiteral("BCD"), QTime(17, 0)}};
    const auto close = kCloses.constFind(exchange);
    if (close == kCloses.cend())
        return std::nullopt;
    const QDateTime ist = now_utc.toUTC().addSecs(kFeedIstOffsetSecs);
    return ist.date().dayOfWeek() <= 5 && ist.time() >= QTime(9, 0) && ist.time() < *close;
}

} // namespace

bool broker_feed_market_open(const QString& exchange, const QDateTime& now_utc) {
    const QString ex = exchange.trimmed().toUpper();
    if (const mk::Venue* venue = feed_venue(ex))
        return mk::session_status(*venue, now_utc).state == mk::SessionState::Open;
    return feed_indian_segment_open(ex, now_utc).value_or(true);
}

bool broker_prices_move(const QString& exchange, const QDateTime& now_utc) {
    const QString ex = exchange.trimmed().toUpper();
    if (const mk::Venue* venue = feed_venue(ex)) {
        const mk::SessionState state = mk::session_status(*venue, now_utc).state;
        return state != mk::SessionState::Closed && state != mk::SessionState::Holiday;
    }
    return feed_indian_segment_open(ex, now_utc).value_or(true);
}

QDateTime broker_day_start(const QString& exchange, const QDateTime& now_utc) {
    const QString ex = exchange.trimmed().toUpper();
    QTimeZone zone = QTimeZone::utc();
    if (const mk::Venue* venue = feed_venue(ex))
        zone = venue->tz;
    else if (feed_indian_segment_open(ex, now_utc))
        zone = QTimeZone::fromSecondsAheadOfUtc(kFeedIstOffsetSecs);
    return now_utc.toTimeZone(zone).date().startOfDay(zone).toUTC();
}

BrokerWebSocketBase::BrokerWebSocketBase(QObject* parent) : QObject(parent) {
    sync_timer_.setSingleShot(true);
    sync_timer_.setInterval(kSyncDelayMs);
    connect(&sync_timer_, &QTimer::timeout, this, &BrokerWebSocketBase::sync_feeds);
    connect(&health_timer_, &QTimer::timeout, this, &BrokerWebSocketBase::check_health);
}

// ── Subscriptions ───────────────────────────────────────────────────────────

void BrokerWebSocketBase::set_instruments(const QVector<fincept::trading::Instrument>& instruments) {
    QHash<QString, Instrument> wanted;
    wanted.reserve(instruments.size());
    for (const Instrument& inst : instruments) {
        const QString key = feed_key(inst);
        if (!key.isEmpty())
            wanted.insert(key, inst);
    }
    listings_ = std::move(wanted);
    if (!sync_timer_.isActive())
        sync_timer_.start();
}

void BrokerWebSocketBase::set_depth_instrument(const std::optional<fincept::trading::Instrument>& instrument) {
    const QString key = instrument ? feed_key(*instrument) : QString();
    if (key == depth_key_)
        return;
    const QString old = std::exchange(depth_key_, key);
    on_depth_key_changed(old, key);
}

void BrokerWebSocketBase::resubscribe_all() {
    requested_.clear();
    sync_feeds();
}

void BrokerWebSocketBase::sync_feeds() {
    if (!is_connected())
        return; // resubscribe_all() replays the set once the session is up

    QStringList dropped;
    for (const QString& key : std::as_const(requested_)) {
        if (!listings_.contains(key))
            dropped.append(key);
    }
    QStringList fresh;
    for (auto it = listings_.cbegin(); it != listings_.cend(); ++it) {
        if (!requested_.contains(it.key()))
            fresh.append(it.key());
    }

    if (!dropped.isEmpty()) {
        std::sort(dropped.begin(), dropped.end());
        for (const QString& key : std::as_const(dropped)) {
            requested_.remove(key);
            tick_cache_.remove(key);
        }
        send_feed_request(dropped, /*subscribe=*/false);
    }
    if (!fresh.isEmpty()) {
        std::sort(fresh.begin(), fresh.end());
        for (const QString& key : std::as_const(fresh))
            requested_.insert(key);
        send_feed_request(fresh, /*subscribe=*/true);
        last_tick_ms_ = QDateTime::currentMSecsSinceEpoch(); // ticks are due from here on
    }
}

std::optional<BrokerWebSocketBase::Listing> BrokerWebSocketBase::listing(const QString& feed_key) const {
    const auto it = listings_.constFind(feed_key);
    if (it == listings_.constEnd())
        return std::nullopt;
    return Listing{it->symbol, it->exchange};
}

// ── Partial tick merging ────────────────────────────────────────────────────

BrokerQuote BrokerWebSocketBase::merge_tick(const QString& key, const BrokerQuote& partial) {
    auto it = tick_cache_.find(key);
    if (it == tick_cache_.end()) {
        tick_cache_.insert(key, partial);
        return partial;
    }
    BrokerQuote& cached = it.value();
    if (partial.ltp != 0)
        cached.ltp = partial.ltp;
    if (partial.open != 0)
        cached.open = partial.open;
    if (partial.high != 0)
        cached.high = partial.high;
    if (partial.low != 0)
        cached.low = partial.low;
    if (partial.close != 0)
        cached.close = partial.close;
    if (partial.volume != 0)
        cached.volume = partial.volume;
    if (partial.change != 0)
        cached.change = partial.change;
    if (partial.change_pct != 0)
        cached.change_pct = partial.change_pct;
    if (partial.bid != 0)
        cached.bid = partial.bid;
    if (partial.ask != 0)
        cached.ask = partial.ask;
    if (partial.bid_size != 0)
        cached.bid_size = partial.bid_size;
    if (partial.ask_size != 0)
        cached.ask_size = partial.ask_size;
    if (partial.oi != 0)
        cached.oi = partial.oi;
    if (!partial.symbol.isEmpty())
        cached.symbol = partial.symbol;
    if (!partial.exchange.isEmpty())
        cached.exchange = partial.exchange;
    if (partial.timestamp != 0)
        cached.timestamp = partial.timestamp;
    return cached;
}

// ── Health check ────────────────────────────────────────────────────────────

void BrokerWebSocketBase::note_tick() {
    last_tick_ms_ = QDateTime::currentMSecsSinceEpoch();
    stall_limit_ms_ = health_timeout_ms_;
}

void BrokerWebSocketBase::start_health_check(int interval_ms, int timeout_ms) {
    health_timeout_ms_ = timeout_ms;
    stall_limit_ms_ = std::max(stall_limit_ms_, timeout_ms);
    last_tick_ms_ = 0;
    health_timer_.start(interval_ms);
}

void BrokerWebSocketBase::stop_health_check() {
    health_timer_.stop();
}

bool BrokerWebSocketBase::ticks_due(const QDateTime& now_utc) const {
    return std::any_of(listings_.cbegin(), listings_.cend(),
                       [&now_utc](const Instrument& inst) { return broker_feed_market_open(inst.exchange, now_utc); });
}

void BrokerWebSocketBase::check_health() {
    if (last_tick_ms_ == 0 || listings_.isEmpty())
        return; // nothing asked for yet: silence is normal

    const QDateTime now = QDateTime::currentDateTimeUtc();
    // With every subscribed market shut no tick is due. Reconnecting then used to run all
    // night, every couple of minutes. Move the baseline so the open starts a fresh count.
    if (!ticks_due(now)) {
        last_tick_ms_ = now.toMSecsSinceEpoch();
        return;
    }

    const qint64 silent_ms = now.toMSecsSinceEpoch() - last_tick_ms_;
    if (silent_ms > stall_limit_ms_) {
        stall_limit_ms_ = std::min(stall_limit_ms_ * 2, kMaxStallLimitMs);
        emit error_occurred(QStringLiteral("Data stall: no ticks for %1ms").arg(silent_ms));
        on_data_stall();
    }
}

} // namespace fincept::trading

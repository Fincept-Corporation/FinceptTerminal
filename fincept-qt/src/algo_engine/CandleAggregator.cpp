// src/algo_engine/CandleAggregator.cpp
#include "algo_engine/CandleAggregator.h"

#include "algo_engine/AlgoMarket.h"
#include "core/market/MarketSessions.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace fincept::algo {

namespace {
// How long after a bar's end the timer waits for a late tick before closing it.
constexpr int64_t kAggCloseGraceMs = 3000;
} // namespace

CandleAggregator::CandleAggregator(const QString& symbol, Timeframe tf, int buffer_size, QObject* parent,
                                   const fincept::core::market::Venue* venue)
    : QObject(parent),
      symbol_(symbol),
      timeframe_(tf),
      period_ms_(static_cast<int64_t>(timeframe_seconds(tf)) * 1000),
      max_buffer_(buffer_size),
      venue_(venue) {}

int64_t CandleAggregator::bar_start(int64_t timestamp_ms) const {
    return session_bar_start_ms(venue_, timestamp_ms, static_cast<int>(period_ms_ / 1000));
}

int64_t CandleAggregator::bar_end(int64_t start_ms) const {
    int64_t end = start_ms + period_ms_;
    // The last bar of a session ends at the close (NSE 1h: 15:15-15:30), not a
    // full period later — otherwise it would stay open overnight.
    if (venue_ && !venue_->is_24x7() && period_ms_ < 86400000LL) {
        const QDate day = fincept::core::market::trading_date(
            *venue_, QDateTime::fromMSecsSinceEpoch(start_ms, QTimeZone::UTC));
        const QDateTime close = fincept::core::market::session_close_utc(*venue_, day);
        if (close.isValid()) {
            const int64_t close_ms = close.toMSecsSinceEpoch();
            if (close_ms > start_ms && close_ms < end)
                end = close_ms;
        }
    }
    return end;
}

double CandleAggregator::volume_delta_locked(double volume, int64_t timestamp_ms) {
    if (!(volume > 0))
        return 0.0;
    if (per_trade_volume_)
        return volume;
    const int day = trading_day_key(venue_, timestamp_ms);
    if (!have_cum_) {
        // First quote: the cumulative figure covers the day so far, not this bar.
        have_cum_ = true;
        last_cum_ = volume;
        last_cum_day_ = day;
        return 0.0;
    }
    if (day != last_cum_day_) {
        // New trading day: the cumulative counter restarted. It belongs to this bar only when
        // this is the day's first one (the feed may have been silent since the open).
        last_cum_ = volume;
        last_cum_day_ = day;
        return bar_start(timestamp_ms) == session_bar_start_ms(venue_, timestamp_ms, 86400) ? volume : 0.0;
    }
    if (volume >= last_cum_) {
        const double d = volume - last_cum_;
        last_cum_ = volume;
        return d;
    }
    // Volume went DOWN within the same day: this feed reports per-trade volume.
    per_trade_volume_ = true;
    return volume;
}

void CandleAggregator::open_bar_locked(int64_t start_ms, double price, double volume_delta) {
    current_ = OhlcvCandle{};
    current_.open_time = start_ms;
    current_.close_time = bar_end(start_ms);
    current_.open = price;
    current_.high = price;
    current_.low = price;
    current_.close = price;
    current_.volume = volume_delta;
    current_.is_closed = false;
    current_.session_date = trading_day_key(venue_, start_ms);
    current_until_ms_ = current_.close_time;
    if (venue_ && !venue_->is_24x7()) {
        const QDateTime close = fincept::core::market::session_close_utc(
            *venue_,
            fincept::core::market::trading_date(*venue_, QDateTime::fromMSecsSinceEpoch(start_ms, QTimeZone::UTC)));
        if (close.isValid())
            current_until_ms_ = std::min<int64_t>(current_until_ms_, close.toMSecsSinceEpoch());
    }
    has_current_ = true;
    complete_from_provider_locked();
}

// The live bar only knows what happened since the first quote; the provider's in-progress
// bar has the part before it.
void CandleAggregator::complete_from_provider_locked() {
    if (!has_provider_bar_ || !has_current_ || provider_bar_.open_time > current_.open_time)
        return;
    if (provider_bar_.open_time == current_.open_time) {
        if (provider_bar_.open > 0)
            current_.open = provider_bar_.open;
        current_.high = std::max(current_.high, provider_bar_.high);
        if (provider_bar_.low > 0)
            current_.low = std::min(current_.low, provider_bar_.low);
        // Both cover the time since the first quote: the larger one, never the sum.
        current_.volume = std::max(current_.volume, provider_bar_.volume);
    }
    has_provider_bar_ = false;
}

OhlcvCandle CandleAggregator::close_current_locked() {
    current_.is_closed = true;
    const OhlcvCandle closed = current_;
    buffer_.append(closed);
    if (buffer_.size() > max_buffer_)
        buffer_.removeFirst();
    has_current_ = false;
    return closed;
}

void CandleAggregator::on_tick(double price, double volume, int64_t timestamp_ms, int64_t now_ms) {
    QMutexLocker lock(&mutex_);
    const int64_t now = now_ms > 0 ? now_ms : QDateTime::currentMSecsSinceEpoch();
    const int64_t lag = std::max<int64_t>(0, now - timestamp_ms);
    feed_lag_ms_ = feed_lag_ms_ < 0 ? lag : std::min(feed_lag_ms_, lag);
    // Counted for every quote, so the cumulative day volume never falls behind.
    const double dv = volume_delta_locked(volume, timestamp_ms);

    if (has_current_ && timestamp_ms >= current_.open_time && timestamp_ms < current_until_ms_) {
        current_.close = price;
        if (price > current_.high)
            current_.high = price;
        if (price < current_.low)
            current_.low = price;
        current_.volume += dv;
        return;
    }
    if (has_current_ && timestamp_ms < current_.open_time)
        return; // late quote of an earlier period that had no bar
    if (!regular_session_open(venue_, timestamp_ms))
        return;
    const int64_t start = bar_start(timestamp_ms);
    // A quote of a bar that is already closed: a poll repeating the last trade, or a late
    // one. Reopening the bar would close it - and evaluate the strategy - a second time.
    if (!buffer_.isEmpty() && start <= bar_start(buffer_.last().open_time))
        return;
    if (!has_current_) {
        open_bar_locked(start, price, dv);
        return;
    }
    const OhlcvCandle closed = close_current_locked();
    open_bar_locked(start, price, dv);
    // unlock before emitting — receivers may call closed_candles()
    lock.unlock();
    emit candle_closed(closed);
}

void CandleAggregator::start_close_timer() {
    if (!close_timer_) {
        close_timer_ = new QTimer(this);
        close_timer_->setInterval(1000);
        connect(close_timer_, &QTimer::timeout, this, [this]() { close_if_due(QDateTime::currentMSecsSinceEpoch()); });
    }
    close_timer_->start();
}

void CandleAggregator::stop_close_timer() {
    if (close_timer_)
        close_timer_->stop();
}

void CandleAggregator::close_if_due(int64_t now) {
    QMutexLocker lock(&mutex_);
    if (!has_current_)
        return;
    // The feed's own time: a delayed feed is still delivering this bar's trades when the
    // clock says it is over.
    if (now - std::max<int64_t>(0, feed_lag_ms_) < current_.close_time + kAggCloseGraceMs)
        return;
    // Only while the venue's regular session is open. The last bar of a session
    // keeps closing on the next tick (the next session's first trade) as before, so
    // a bar-close signal can never send an order after the market has closed.
    // Without a known venue the session hours are unknown: keep the old tick-only close.
    if (!venue_ || !regular_session_open(venue_, now))
        return;
    // The bar has ended and no tick of the next bar arrived: close it now so the
    // strategy is evaluated on time. The next tick opens a fresh bar.
    const OhlcvCandle closed = close_current_locked();
    lock.unlock();
    emit candle_closed(closed);
}

QVector<OhlcvCandle> CandleAggregator::closed_candles() const {
    QMutexLocker lock(&mutex_);
    return buffer_;
}

int CandleAggregator::last_closed_date() const {
    QMutexLocker lock(&mutex_);
    return buffer_.isEmpty() ? 0 : buffer_.last().session_date;
}

std::optional<OhlcvCandle> CandleAggregator::forming_candle() const {
    QMutexLocker lock(&mutex_);
    if (!has_current_)
        return std::nullopt;
    return current_;
}

void CandleAggregator::warm_from(const QVector<OhlcvCandle>& historical, int64_t now_ms) {
    QMutexLocker lock(&mutex_);
    seed_locked(historical, now_ms);
}

void CandleAggregator::refine_from(const QVector<OhlcvCandle>& recent, int64_t now_ms) {
    if (recent.isEmpty())
        return;
    QMutexLocker lock(&mutex_);
    QVector<OhlcvCandle> merged;
    merged.reserve(buffer_.size() + recent.size());
    const int64_t from = bar_start(recent.first().open_time);
    for (const OhlcvCandle& c : std::as_const(buffer_)) {
        if (bar_start(c.open_time) >= from)
            break;
        merged.append(c);
    }
    merged += recent;
    seed_locked(merged, now_ms);
}

void CandleAggregator::seed_locked(const QVector<OhlcvCandle>& historical, int64_t now_ms) {
    const QVector<OhlcvCandle> live = buffer_;
    buffer_.clear();
    const int64_t now = now_ms > 0 ? now_ms : QDateTime::currentMSecsSinceEpoch();
    int n = historical.size();
    // Providers return the bar that is still forming as the last one; the live
    // aggregator builds that bar itself.
    auto still_forming = [&](const OhlcvCandle& c) {
        if (c.close_time <= now)
            return false;
        if (!venue_ || venue_->is_24x7())
            return true;
        // A daily bar is stamped a full day long and a session's last bar a full period
        // (NSE 1h: 15:15-16:15): both are complete once the session of that date has closed.
        const QDate day =
            fincept::core::market::trading_date(*venue_, QDateTime::fromMSecsSinceEpoch(c.open_time, QTimeZone::UTC));
        const QDateTime close = fincept::core::market::session_close_utc(*venue_, day);
        return !close.isValid() || close.toMSecsSinceEpoch() > now;
    };
    while (n > 0 && still_forming(historical[n - 1]))
        --n;
    for (int i = 0; i < n; ++i) {
        OhlcvCandle c = historical[i];
        if (c.session_date == 0)
            c.session_date = trading_day_key(venue_, c.open_time);
        buffer_.append(c);
        if (buffer_.size() > max_buffer_)
            buffer_.removeFirst();
    }
    // Quotes flow while the history is being read: a bar that closed live meanwhile stays,
    // unless the history has it (complete, where the live one may have started late).
    const auto history_covers = [&](int64_t start) {
        return !buffer_.isEmpty() && start <= bar_start(buffer_.last().open_time);
    };
    for (const OhlcvCandle& c : live) {
        if (history_covers(c.open_time))
            continue;
        buffer_.append(c);
        if (buffer_.size() > max_buffer_)
            buffer_.removeFirst();
    }
    if (has_current_ && history_covers(current_.open_time))
        has_current_ = false;
    if (n < historical.size()) {
        provider_bar_ = historical[n];
        provider_bar_.open_time = bar_start(provider_bar_.open_time);
        has_provider_bar_ = !history_covers(provider_bar_.open_time);
        complete_from_provider_locked();
    }
}

} // namespace fincept::algo

// src/algo_engine/CandleAggregator.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"

#include <QMutex>
#include <QObject>
#include <QVector>

#include <optional>

class QTimer;

namespace fincept::core::market {
struct Venue;
}

namespace fincept::algo {

/// Builds bars from live quotes.
///
///  * Bars are aligned to the venue's SESSION (NSE 1h: 09:15, 10:15, …; HKEX
///    restarts at the afternoon open) via MarketSessions — the same grid the
///    warm-up history uses — not to the UTC epoch. Without a venue (or for
///    24x7 markets) they are epoch-aligned.
///  * A bar closes when a tick of the next bar arrives OR, once
///    start_close_timer() runs, a few seconds after its end time even if no
///    further tick comes (a quiet market used to keep the last bar open — and
///    the strategy unevaluated — until the next trade). The timer acts only for a
///    known venue while its regular session is open (24x7 venues: always), so a
///    session's last bar still closes on the next session's first tick.
///  * Time is the quotes' own: a feed that runs 15 minutes behind closes its bars 15
///    minutes later. A quote of a bar that is already closed (a quiet symbol whose last
///    trade is delivered again on every poll) never reopens it.
///  * Only the venue's regular session makes bars, as in the history and the backtest:
///    quotes before the open and after the close (some brokers repeat the last price all
///    night) leave them alone.
///  * Quote volume is the broker's CUMULATIVE day volume on every supported
///    broker; it is converted to per-bar deltas (summing it inflated bar volume
///    by orders of magnitude). A feed that reports per-trade volume (it goes
///    down without a new trading day) is detected and summed instead.
///  * Every bar carries its exchange trading date (session_date).
class CandleAggregator : public QObject {
    Q_OBJECT
  public:
    explicit CandleAggregator(const QString& symbol, Timeframe tf, int buffer_size = 200, QObject* parent = nullptr,
                              const fincept::core::market::Venue* venue = nullptr);

    /// `timestamp_ms` = time of the quote, `now_ms` = when it arrived (0 = now).
    void on_tick(double price, double volume, int64_t timestamp_ms, int64_t now_ms = 0);

    /// Start the 1 s timer that closes a bar after its end time without waiting
    /// for the next tick. Call on the thread the aggregator lives on.
    void start_close_timer();
    void stop_close_timer();
    /// What the timer does: close the forming bar if its end has passed at `now_ms`.
    void close_if_due(int64_t now_ms);

    QVector<OhlcvCandle> closed_candles() const;
    /// Exchange trading date (yyyymmdd) of the newest closed bar; 0 without one.
    int last_closed_date() const;
    /// The bar still being built; nothing before its first quote.
    std::optional<OhlcvCandle> forming_candle() const;
    int buffer_size() const { return max_buffer_; }

    /// Seed with history; bars closed live since the history was read are kept. A
    /// provider's in-progress bar is not appended: it completes the open, high, low and
    /// volume of the live bar of the same period, which starts with its first quote.
    void warm_from(const QVector<OhlcvCandle>& historical, int64_t now_ms = 0);
    /// The same for a short, recent piece of history: the bars before it stay. A bar built
    /// from a price every 30 seconds misses the extremes in between and most of the volume;
    /// this puts the provider's own bar in its place.
    void refine_from(const QVector<OhlcvCandle>& recent, int64_t now_ms = 0);

  signals:
    void candle_closed(const fincept::algo::OhlcvCandle& candle);

  private:
    void open_bar_locked(int64_t start_ms, double price, double volume_delta);
    void complete_from_provider_locked();
    void seed_locked(const QVector<OhlcvCandle>& historical, int64_t now_ms);
    OhlcvCandle close_current_locked();
    int64_t bar_start(int64_t timestamp_ms) const;
    int64_t bar_end(int64_t start_ms) const;
    double volume_delta_locked(double volume, int64_t timestamp_ms);

    QString symbol_;
    Timeframe timeframe_;
    int64_t period_ms_;
    int max_buffer_;
    const fincept::core::market::Venue* venue_ = nullptr;

    mutable QMutex mutex_;
    QVector<OhlcvCandle> buffer_;
    OhlcvCandle current_;
    int64_t current_until_ms_ = 0; // end of current_'s trading: a daily bar's is the session close
    bool has_current_ = false;
    OhlcvCandle provider_bar_; // history's in-progress bar, waiting for the live bar of its period
    bool has_provider_bar_ = false;
    // Smallest delay between a quote's time and its arrival: how far the feed runs behind
    // the clock. -1 = no quote yet.
    int64_t feed_lag_ms_ = -1;

    // Volume delta state
    bool have_cum_ = false;
    double last_cum_ = 0;
    int last_cum_day_ = 0;
    bool per_trade_volume_ = false;

    QTimer* close_timer_ = nullptr;
};

} // namespace fincept::algo

// Unit tests for src/algo_engine/CandleAggregator.{h,cpp}: live bars must be the bars the
// history and the backtest have. That means
//   * session-aligned bars made of regular-session quotes only,
//   * each bar closed (and the strategy evaluated) exactly once, however often a poll repeats
//     the last trade and however far the feed runs behind the clock,
//   * a warm-up that neither loses bars closed meanwhile nor leaves the forming bar without
//     the part before the first quote.
// NSE: 09:15-15:30 IST, no lunch break. 2025-06-16 is a Monday without holidays around it.

#include "algo_engine/AlgoMarket.h"
#include "algo_engine/CandleAggregator.h"
#include "core/market/MarketSessions.h"

#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>

using fincept::algo::CandleAggregator;
using fincept::algo::OhlcvCandle;
using fincept::algo::quote_time_usable;
using fincept::algo::Timeframe;

namespace {

const fincept::core::market::Venue* ca_nse() {
    return fincept::core::market::venue_by_code(QStringLiteral("NSE"));
}

// Exchange-local time of 2025-06-<day> as epoch milliseconds.
int64_t ca_ist(int day, int h, int m, int s = 0) {
    return QDateTime(QDate(2025, 6, day), QTime(h, m, s), QTimeZone("Asia/Kolkata")).toMSecsSinceEpoch();
}

OhlcvCandle ca_bar(int64_t open_ms, int seconds, double o, double h, double l, double c, double v = 0) {
    OhlcvCandle b;
    b.open_time = open_ms;
    b.close_time = open_ms + int64_t(seconds) * 1000;
    b.open = o;
    b.high = h;
    b.low = l;
    b.close = c;
    b.volume = v;
    b.is_closed = true;
    return b;
}

// A quote that arrives the moment it is stamped.
void ca_tick(CandleAggregator& agg, double price, double volume, int64_t ts) {
    agg.on_tick(price, volume, ts, ts);
}

} // namespace

class TstAlgoCandleAggregator : public QObject {
    Q_OBJECT

  private slots:
    void bars_follow_the_session() {
        CandleAggregator agg(QStringLiteral("RELIANCE"), Timeframe::H1, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 9, 15, 10));
        ca_tick(agg, 104, 0, ca_ist(16, 9, 40));
        ca_tick(agg, 98, 0, ca_ist(16, 10, 14, 59));
        QCOMPARE(closed.count(), 0);
        ca_tick(agg, 101, 0, ca_ist(16, 10, 15));
        QCOMPARE(closed.count(), 1);
        const auto bars = agg.closed_candles();
        QCOMPARE(bars.size(), 1);
        QCOMPARE(bars[0].open_time, ca_ist(16, 9, 15));
        QCOMPARE(bars[0].close_time, ca_ist(16, 10, 15));
        QCOMPARE(bars[0].open, 100.0);
        QCOMPARE(bars[0].high, 104.0);
        QCOMPARE(bars[0].low, 98.0);
        QCOMPARE(bars[0].close, 98.0);
        QCOMPARE(bars[0].session_date, 20250616);
        QVERIFY(agg.forming_candle().has_value());
        QCOMPARE(agg.forming_candle()->open_time, ca_ist(16, 10, 15));
    }

    // A quiet symbol: every poll repeats the last trade, whose bar is long closed.
    void a_repeated_last_trade_does_not_reopen_its_bar() {
        CandleAggregator agg(QStringLiteral("QUIET"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        const int64_t trade = ca_ist(16, 10, 4, 50);
        for (int64_t now = trade; now < ca_ist(16, 10, 30); now += 1000) {
            if ((now - trade) % 3000 == 0)
                agg.on_tick(100, 5000, trade, now);
            agg.close_if_due(now);
        }
        QCOMPARE(closed.count(), 1);
        QCOMPARE(agg.closed_candles().size(), 1);
        QVERIFY(!agg.forming_candle().has_value());
        // The next real trade opens its own bar.
        ca_tick(agg, 103, 5100, ca_ist(16, 10, 31));
        QVERIFY(agg.forming_candle().has_value());
        QCOMPARE(agg.forming_candle()->open_time, ca_ist(16, 10, 30));
        QCOMPARE(agg.forming_candle()->volume, 100.0);
    }

    void the_timer_closes_a_bar_on_time() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 10, 4, 59));
        agg.close_if_due(ca_ist(16, 10, 5, 2));
        QCOMPARE(closed.count(), 0); // a late tick may still come
        agg.close_if_due(ca_ist(16, 10, 5, 3));
        QCOMPARE(closed.count(), 1);
        agg.close_if_due(ca_ist(16, 10, 5, 4));
        QCOMPARE(closed.count(), 1);
    }

    // Quotes 15 minutes behind the clock: the same bars, 15 minutes later.
    void a_delayed_feed_closes_each_bar_once() {
        CandleAggregator agg(QStringLiteral("DELAYED"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        const int64_t delay = 15 * 60000;
        for (int64_t now = ca_ist(16, 10, 0); now < ca_ist(16, 10, 30); now += 1000) {
            if (now % 3000 == 0)
                agg.on_tick(100 + double((now / 60000) % 7), 0, now - delay, now);
            agg.close_if_due(now);
        }
        // Feed time ran from 09:45 to 10:15: six bars, the last one still forming.
        const auto bars = agg.closed_candles();
        QCOMPARE(closed.count(), 5);
        QCOMPARE(bars.size(), 5);
        for (int i = 0; i < bars.size(); ++i)
            QCOMPARE(bars[i].open_time, ca_ist(16, 9, 45) + i * int64_t(300000));
        QCOMPARE(agg.forming_candle()->open_time, ca_ist(16, 10, 10));
    }

    void quotes_outside_the_session_make_no_bars() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 90, 0, ca_ist(16, 9, 7)); // pre-open auction
        QVERIFY(!agg.forming_candle().has_value());
        ca_tick(agg, 100, 0, ca_ist(16, 15, 29));
        // The last price, repeated with the current time all evening and night.
        for (int64_t now = ca_ist(16, 15, 30); now < ca_ist(17, 9, 15); now += 60000) {
            ca_tick(agg, 101, 0, now);
            agg.close_if_due(now);
        }
        QCOMPARE(closed.count(), 0); // nothing is evaluated while the market is closed
        QCOMPARE(agg.forming_candle()->close, 100.0);
        // The session's last bar closes with the next session's first quote, once.
        ca_tick(agg, 102, 0, ca_ist(17, 9, 15, 1));
        QCOMPARE(closed.count(), 1);
        QCOMPARE(agg.closed_candles().last().open_time, ca_ist(16, 15, 25));
        QCOMPARE(agg.forming_candle()->open_time, ca_ist(17, 9, 15));
        QCOMPARE(agg.forming_candle()->open, 102.0);
    }

    void a_daily_bar_ends_with_its_session() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::D1, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 9, 15, 1));
        ca_tick(agg, 105, 0, ca_ist(16, 15, 29, 59));
        ca_tick(agg, 300, 0, ca_ist(16, 18, 0)); // not part of the day
        QCOMPARE(agg.forming_candle()->high, 105.0);
        QCOMPARE(agg.forming_candle()->close, 105.0);
        ca_tick(agg, 106, 0, ca_ist(17, 9, 15, 1));
        QCOMPARE(closed.count(), 1);
        QCOMPARE(agg.closed_candles().last().session_date, 20250616);
        QCOMPARE(agg.closed_candles().last().close, 105.0);
    }

    void a_late_quote_of_an_earlier_period_is_ignored() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 10, 1));
        ca_tick(agg, 110, 0, ca_ist(16, 10, 11)); // no trade in 10:05-10:10
        QCOMPARE(closed.count(), 1);
        agg.on_tick(55, 0, ca_ist(16, 10, 7), ca_ist(16, 10, 11, 5));    // a period without a bar
        agg.on_tick(66, 0, ca_ist(16, 10, 1, 5), ca_ist(16, 10, 11, 6)); // the closed bar
        QCOMPARE(closed.count(), 1);
        QCOMPARE(agg.forming_candle()->close, 110.0);
        QCOMPARE(agg.forming_candle()->low, 110.0);
    }

    // ── Warm-up ─────────────────────────────────────────────────────────────

    void warm_up_keeps_bars_closed_meanwhile() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        ca_tick(agg, 100, 0, ca_ist(16, 10, 3)); // the runner started inside 10:00-10:05
        ca_tick(agg, 101, 0, ca_ist(16, 10, 6));
        ca_tick(agg, 102, 0, ca_ist(16, 10, 11));
        QCOMPARE(agg.closed_candles().size(), 2);
        // The history, read at 10:05:30, arrives now: it has 10:00-10:05 complete.
        QVector<OhlcvCandle> history{ca_bar(ca_ist(16, 9, 55), 300, 95, 99, 94, 98, 10),
                                     ca_bar(ca_ist(16, 10, 0), 300, 98, 109, 97, 100, 20),
                                     ca_bar(ca_ist(16, 10, 5), 300, 101, 101, 101, 101, 1)};
        history.removeLast(); // it was not there yet when the history was read
        agg.warm_from(history, ca_ist(16, 10, 11, 1));
        const auto bars = agg.closed_candles();
        QCOMPARE(bars.size(), 3);
        QCOMPARE(bars[1].open_time, ca_ist(16, 10, 0));
        QCOMPARE(bars[1].high, 109.0);                  // the complete bar, not the one started at 10:03
        QCOMPARE(bars[2].open_time, ca_ist(16, 10, 5)); // closed live, unknown to the history
        QCOMPARE(bars[2].close, 101.0);
        QCOMPARE(agg.forming_candle()->open_time, ca_ist(16, 10, 10));
    }

    void warm_up_replaces_a_live_bar_the_history_has() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 10, 4, 58));
        agg.warm_from({ca_bar(ca_ist(16, 10, 0), 300, 98, 109, 97, 100)}, ca_ist(16, 10, 5, 1));
        QVERIFY(!agg.forming_candle().has_value());
        agg.close_if_due(ca_ist(16, 10, 5, 10));
        QCOMPARE(closed.count(), 0);
        QCOMPARE(agg.closed_candles().size(), 1);
    }

    // Public prices: 30 seconds apart, so the bar made of them is a sketch. The provider's own
    // bar takes its place, older bars stay, and the bar being built goes on.
    void the_providers_bar_replaces_a_sketchy_one() {
        CandleAggregator agg(QStringLiteral("RELIANCE"), Timeframe::M5, 100, nullptr, ca_nse());
        agg.warm_from({ca_bar(ca_ist(13, 15, 25), 300, 90, 91, 89, 90, 500)}, ca_ist(16, 9, 0));
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 9, 15, 20));
        ca_tick(agg, 101, 0, ca_ist(16, 9, 19));
        ca_tick(agg, 102, 0, ca_ist(16, 9, 20, 10));
        QCOMPARE(closed.count(), 1);
        agg.refine_from({ca_bar(ca_ist(16, 9, 15), 300, 99, 105, 98, 101, 9000),
                         ca_bar(ca_ist(16, 9, 20), 300, 101, 103, 100, 102, 300)},
                        ca_ist(16, 9, 20, 40));
        const auto bars = agg.closed_candles();
        QCOMPARE(bars.size(), 2);
        QCOMPARE(bars[0].close, 90.0);
        QCOMPARE(bars[1].high, 105.0);
        QCOMPARE(bars[1].low, 98.0);
        QCOMPARE(bars[1].volume, 9000.0);
        QVERIFY(agg.forming_candle().has_value()); // the second one is still being traded
        QCOMPARE(agg.forming_candle()->high, 103.0);
        ca_tick(agg, 104, 0, ca_ist(16, 9, 25, 5));
        QCOMPARE(closed.count(), 2); // and it is evaluated like any other
        agg.refine_from({}, ca_ist(16, 9, 25, 40));
        QCOMPARE(agg.closed_candles().size(), 3);
    }

    // The same when the provider runs 15 minutes behind: by the clock its newest bar is over, by
    // its own last trade it is not. Taken for complete, every second bar would go unseen.
    void a_late_providers_newest_bar_is_not_complete() {
        CandleAggregator agg(QStringLiteral("RELIANCE"), Timeframe::M5, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        agg.on_tick(100, 0, ca_ist(16, 9, 16), ca_ist(16, 9, 31));
        agg.on_tick(101, 0, ca_ist(16, 9, 20, 10), ca_ist(16, 9, 35, 10));
        QCOMPARE(closed.count(), 1);
        const int64_t as_of = ca_ist(16, 9, 20, 40);
        agg.refine_from({ca_bar(ca_ist(16, 9, 15), 300, 99, 105, 98, 101), ca_bar(ca_ist(16, 9, 20), 300, 101, 101, 101, 101)},
                        as_of);
        QCOMPARE(agg.closed_candles().size(), 1);
        QVERIFY(agg.forming_candle().has_value());
        agg.on_tick(102, 0, ca_ist(16, 9, 25, 10), ca_ist(16, 9, 40, 10));
        QCOMPARE(closed.count(), 2);
    }

    void the_providers_unfinished_bar_completes_the_live_one() {
        // Quotes first, history second.
        CandleAggregator agg(QStringLiteral("X"), Timeframe::H1, 100, nullptr, ca_nse());
        ca_tick(agg, 100, 70000, ca_ist(16, 10, 0));
        ca_tick(agg, 101, 70500, ca_ist(16, 10, 1));
        const QVector<OhlcvCandle> history{ca_bar(ca_ist(13, 15, 15), 3600, 90, 92, 89, 91, 1000),
                                           ca_bar(ca_ist(16, 9, 15), 3600, 95, 110, 94, 100, 70400)};
        agg.warm_from(history, ca_ist(16, 10, 1, 5));
        QCOMPARE(agg.closed_candles().size(), 1); // Friday 15:15-15:30, complete
        auto live = agg.forming_candle();
        QVERIFY(live.has_value());
        QCOMPARE(live->open, 95.0);
        QCOMPARE(live->high, 110.0);
        QCOMPARE(live->low, 94.0);
        QCOMPARE(live->close, 101.0); // the newest price stays
        QCOMPARE(live->volume, 70400.0);
        ca_tick(agg, 112, 70900, ca_ist(16, 10, 2));
        QCOMPARE(agg.forming_candle()->high, 112.0);
        QCOMPARE(agg.forming_candle()->volume, 70800.0);

        // History first, quotes second.
        CandleAggregator later(QStringLiteral("X"), Timeframe::H1, 100, nullptr, ca_nse());
        later.warm_from(history, ca_ist(16, 10, 1, 5));
        QVERIFY(!later.forming_candle().has_value()); // no bar without a live quote
        ca_tick(later, 101, 70500, ca_ist(16, 10, 1, 6));
        QCOMPARE(later.forming_candle()->open, 95.0);
        QCOMPARE(later.forming_candle()->low, 94.0);

        // A quote of the next period: the unfinished bar is of no use any more.
        CandleAggregator gone(QStringLiteral("X"), Timeframe::H1, 100, nullptr, ca_nse());
        gone.warm_from(history, ca_ist(16, 10, 1, 5));
        ca_tick(gone, 101, 0, ca_ist(16, 10, 20));
        QCOMPARE(gone.forming_candle()->open, 101.0);
        QCOMPARE(gone.forming_candle()->low, 101.0);
    }

    // The provider stamps the 15:15 bar as an hour long; the session ended at 15:30.
    void a_sessions_last_bar_is_complete_after_the_close() {
        const QVector<OhlcvCandle> history{ca_bar(ca_ist(16, 14, 15), 3600, 1, 1, 1, 1),
                                           ca_bar(ca_ist(16, 15, 15), 3600, 2, 2, 2, 2)};
        CandleAggregator before(QStringLiteral("X"), Timeframe::H1, 100, nullptr, ca_nse());
        before.warm_from(history, ca_ist(16, 15, 20));
        QCOMPARE(before.closed_candles().size(), 1);
        CandleAggregator after(QStringLiteral("X"), Timeframe::H1, 100, nullptr, ca_nse());
        after.warm_from(history, ca_ist(16, 15, 45));
        QCOMPARE(after.closed_candles().size(), 2);
        // Daily: today's bar counts once today's session is over.
        const QVector<OhlcvCandle> daily{ca_bar(ca_ist(13, 9, 15), 86400, 1, 1, 1, 1),
                                         ca_bar(ca_ist(16, 9, 15), 86400, 2, 2, 2, 2)};
        CandleAggregator noon(QStringLiteral("X"), Timeframe::D1, 100, nullptr, ca_nse());
        noon.warm_from(daily, ca_ist(16, 12, 0));
        QCOMPARE(noon.closed_candles().size(), 1);
        CandleAggregator evening(QStringLiteral("X"), Timeframe::D1, 100, nullptr, ca_nse());
        evening.warm_from(daily, ca_ist(16, 18, 0));
        QCOMPARE(evening.closed_candles().size(), 2);
        QCOMPARE(evening.closed_candles().last().session_date, 20250616);
    }

    // Many brokers stamp a daily bar at local midnight, not at the open.
    void midnight_stamps_are_the_same_day() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::D1, 100, nullptr, ca_nse());
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        ca_tick(agg, 100, 0, ca_ist(16, 11, 0));
        agg.warm_from(
            {ca_bar(ca_ist(13, 0, 0), 86400, 90, 91, 89, 90), ca_bar(ca_ist(16, 0, 0), 86400, 95, 120, 93, 99)},
            ca_ist(16, 11, 0, 2));
        QCOMPARE(agg.closed_candles().size(), 1);
        QCOMPARE(agg.forming_candle()->open, 95.0);
        QCOMPARE(agg.forming_candle()->high, 120.0);
        ca_tick(agg, 101, 0, ca_ist(17, 9, 15, 5));
        QCOMPARE(closed.count(), 1);
        QCOMPARE(agg.closed_candles().size(), 2);
    }

    // ── Volume ──────────────────────────────────────────────────────────────

    void day_volume_becomes_bar_volume() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        ca_tick(agg, 100, 900000, ca_ist(16, 15, 20)); // the whole day so far: not this bar's
        ca_tick(agg, 100, 901000, ca_ist(16, 15, 21));
        QCOMPARE(agg.forming_candle()->volume, 1000.0);
        ca_tick(agg, 100, 4000, ca_ist(17, 9, 7)); // pre-open auction: no bar, but counted
        ca_tick(agg, 100, 4600, ca_ist(17, 9, 15, 1));
        QCOMPARE(agg.forming_candle()->volume, 600.0);
        ca_tick(agg, 100, 5000, ca_ist(17, 9, 16));
        QCOMPARE(agg.forming_candle()->volume, 1000.0);
    }

    void a_new_days_first_quote() {
        // At the open the whole day volume is the first bar's.
        CandleAggregator at_open(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        ca_tick(at_open, 100, 900000, ca_ist(16, 15, 20));
        ca_tick(at_open, 100, 700, ca_ist(17, 9, 16));
        QCOMPARE(at_open.forming_candle()->volume, 700.0);
        // After a silent morning it is the morning's, not one bar's.
        CandleAggregator at_noon(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        ca_tick(at_noon, 100, 900000, ca_ist(16, 15, 20));
        ca_tick(at_noon, 100, 400000, ca_ist(17, 12, 1));
        QCOMPARE(at_noon.forming_candle()->volume, 0.0);
        ca_tick(at_noon, 100, 400300, ca_ist(17, 12, 2));
        QCOMPARE(at_noon.forming_candle()->volume, 300.0);
        // Also when today is already busier than all of yesterday.
        CandleAggregator busy(QStringLiteral("X"), Timeframe::M5, 100, nullptr, ca_nse());
        ca_tick(busy, 100, 5000, ca_ist(16, 15, 20));
        ca_tick(busy, 100, 400000, ca_ist(17, 12, 1));
        QCOMPARE(busy.forming_candle()->volume, 0.0);
    }

    // ── Markets without session hours ───────────────────────────────────────

    void around_the_clock_markets() {
        const auto* crypto = fincept::core::market::venue_for_symbol(QStringLiteral("BTC-USD"), QString());
        QVERIFY(crypto && crypto->is_24x7());
        CandleAggregator agg(QStringLiteral("BTC-USD"), Timeframe::M5, 100, nullptr, crypto);
        QSignalSpy closed(&agg, &CandleAggregator::candle_closed);
        const int64_t sunday = QDateTime(QDate(2025, 6, 15), QTime(3, 1), QTimeZone::UTC).toMSecsSinceEpoch();
        ca_tick(agg, 100, 0, sunday);
        agg.close_if_due(sunday + 4 * 60000 + 3000);
        QCOMPARE(closed.count(), 1);

        // An exchange whose hours are not known: a quote closes bars, the timer does not.
        CandleAggregator unknown(QStringLiteral("CRUDEOIL"), Timeframe::M5, 100, nullptr, nullptr);
        QSignalSpy unknown_closed(&unknown, &CandleAggregator::candle_closed);
        ca_tick(unknown, 100, 0, ca_ist(16, 21, 1));
        unknown.close_if_due(ca_ist(16, 21, 30));
        QCOMPARE(unknown_closed.count(), 0);
        ca_tick(unknown, 101, 0, ca_ist(16, 21, 31));
        QCOMPARE(unknown_closed.count(), 1);
    }

    void the_buffer_keeps_its_size() {
        CandleAggregator agg(QStringLiteral("X"), Timeframe::M1, 5, nullptr, ca_nse());
        QVector<OhlcvCandle> history;
        for (int i = 0; i < 9; ++i)
            history.append(ca_bar(ca_ist(16, 10, i), 60, i, i, i, i));
        agg.warm_from(history, ca_ist(16, 10, 9, 1));
        QCOMPARE(agg.closed_candles().size(), 5);
        QCOMPARE(agg.closed_candles().first().open, 4.0);
        ca_tick(agg, 50, 0, ca_ist(16, 10, 9, 5));
        ca_tick(agg, 51, 0, ca_ist(16, 10, 10, 5));
        QCOMPARE(agg.closed_candles().size(), 5);
        QCOMPARE(agg.closed_candles().last().close, 50.0);
    }

    void quote_times_far_from_the_clock() {
        const int64_t now = ca_ist(16, 10, 0);
        QVERIFY(quote_time_usable(now, now));
        QVERIFY(quote_time_usable(now - 3 * 3600000LL, now)); // a quiet symbol's last trade
        QVERIFY(quote_time_usable(now + 2000, now));          // clocks differ a little
        QVERIFY(!quote_time_usable(ca_ist(13, 15, 29), now)); // Friday's last trade on Monday
        QVERIFY(!quote_time_usable(now / 1000, now));         // seconds read as milliseconds: 1970
        QVERIFY(!quote_time_usable(now * 1000, now));         // microseconds
        QVERIFY(!quote_time_usable(0, now));
        QVERIFY(!quote_time_usable(-5, now));
    }
};

QTEST_GUILESS_MAIN(TstAlgoCandleAggregator)
#include "tst_algo_candle_aggregator.moc"

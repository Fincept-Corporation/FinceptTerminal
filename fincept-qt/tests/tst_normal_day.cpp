// NormalDay: which day a bar belongs to, what counts as normal, and what is not said.

#include "insights_lists_sample.h"
#include "services/analytics/NormalDay.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services;
using namespace fincept::services::analytics;
using lists_sample::recipe;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs(double(actual) - double(expected)) <= (eps),                                                     \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

/// CCC of the sample with a dividend on 3 August.
QVector<HistoryPoint> ccc() {
    lists_sample::Recipe r = recipe(QStringLiteral("CCC"));
    r.dividend = QDate(2026, 8, 3);
    return lists_sample::bars(r);
}

QVector<HistoryPoint> flat(int n, double price) {
    QVector<HistoryPoint> out;
    for (int i = 0; i < n; ++i) {
        HistoryPoint p;
        p.timestamp = QDateTime(QDate(2026, 1, 5).addDays(i), QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
        p.close = p.high = p.low = price;
        out.append(p);
    }
    return out;
}

QDateTime utc(int y, int mo, int d, int h, int mi) {
    return QDateTime(QDate(y, mo, d), QTime(h, mi), QTimeZone::UTC);
}

} // namespace

class TstNormalDay : public QObject {
    Q_OBJECT
  private slots:
    void a_bar_belongs_to_its_exchange_day() {
        // Midnight of 24 June 2026 at the exchange, whatever UTC says.
        const auto at = [](const char* zone, QDate d) {
            return QDateTime(d, QTime(0, 0), QTimeZone(zone)).toSecsSinceEpoch();
        };
        const QDate summer(2026, 6, 24);
        const QDate winter(2026, 12, 23);
        for (const char* zone : {"America/New_York", "Europe/London", "Europe/Berlin", "Asia/Kolkata", "Asia/Tokyo",
                                 "Australia/Sydney", "Pacific/Auckland", "Pacific/Honolulu", "UTC"}) {
            QCOMPARE(bar_session(at(zone, summer)), summer);
            QCOMPARE(bar_session(at(zone, winter)), winter);
        }
        QCOMPARE(bar_session(-86'400 * 3), QDate(1969, 12, 29));
    }

    void series_are_sorted_and_one_per_day() {
        QVector<HistoryPoint> in = flat(3, 50);
        in.append(in.at(0)); // out of order and a second bar of the first day: the later one counts
        in.last().close = 51;
        in[1].close = 0; // no price
        HistoryPoint bad;
        bad.timestamp = in.at(2).timestamp + 86'400;
        bad.close = qQNaN();
        in.append(bad);
        const DailySeries s = daily_series(in);
        QCOMPARE(s.size(), 2);
        QCOMPARE(s.day.first(), QDate(2026, 1, 5));
        QCOMPARE(s.close.first(), 51.0);
        QCOMPARE(s.day.last(), QDate(2026, 1, 7));
        QCOMPARE(daily_series({}).size(), 0);
    }

    void levels_are_as_traded_changes_are_not() {
        const DailySeries s = daily_series(ccc());
        const int i = static_cast<int>(s.day.indexOf(QDate(2026, 7, 31)));
        QVERIFY(i > 0);
        NEAR(s.price.at(i), s.close.at(i) / 0.98, 1e-9);
        NEAR(s.high.at(i), s.close.at(i) / 0.98 * 1.01, 1e-9);
        QCOMPARE(s.price.last(), s.close.last());
    }

    void normal_day_against_reference() {
        const DailySeries s = daily_series(ccc());
        QCOMPARE(s.size(), 257);
        const UsualMoves u = usual_moves(s, s.size());
        QCOMPARE(u.days, 256);
        QCOMPARE(u.recent, 60);
        NEAR(u.normal, 0.6937826599781463, 1e-9);
        NEAR(u.p05, -1.2998760870518156, 1e-9);
        NEAR(u.p25, -0.4569966839253897, 1e-9);
        NEAR(u.p50, 0.05299378003925659, 1e-9);
        NEAR(u.p75, 0.6093822876596933, 1e-9);
        NEAR(u.p95, 1.2836531446455024, 1e-9);
        NEAR(u.busy, 3.061224489795918, 1e-9);
    }

    void moves_against_reference() {
        const DailySeries s = daily_series(ccc());
        const UsualMoves u = usual_moves(s, s.size());
        MoveReading m = read_move(u, lists_sample::quote(QStringLiteral("CCC"), s.close.last(), -4.0));
        NEAR(m.times, -5.765494341017399, 1e-9);
        QCOMPARE(m.rank, 0.0);
        QCOMPARE(m.place, 1); // the largest fall of the year
        QCOMPARE(m.side, 119);
        m = read_move(u, lists_sample::quote(QStringLiteral("CCC"), s.close.last(), 1.5));
        NEAR(m.times, 2.162060377881524, 1e-9);
        NEAR(m.rank, 98.046875, 1e-9);
        QCOMPARE(m.place, 6);
        QCOMPARE(m.side, 139);
        m = read_move(u, lists_sample::quote(QStringLiteral("CCC"), s.close.last(), 0));
        QCOMPARE(m.times, 0.0); // unchanged is a move of nothing, and no fall or rise
        QCOMPARE(m.place, 0);
    }

    void the_running_session_is_not_its_own_yardstick() {
        QVector<HistoryPoint> in = ccc();
        const UsualMoves before = usual_moves(daily_series(in), 257);
        HistoryPoint today = in.last();
        today.timestamp += 86'400; // 24 December, half way through a crash
        today.close *= 0.5;
        in.append(today);
        const DailySeries s = daily_series(in);
        const QuoteData q = lists_sample::quote(QStringLiteral("CCC"), in.at(256).close, -50);
        QCOMPARE(sessions_before(s, q), 257);
        const UsualMoves u = usual_moves(s, sessions_before(s, q));
        QCOMPARE(u.normal, before.normal);
        QCOMPARE(u.p05, before.p05);
        QCOMPARE(read_move(u, q).place, 1);
    }

    void which_session_a_quote_is_of() {
        const DailySeries s = daily_series(ccc());
        QuoteData q = lists_sample::quote(QStringLiteral("CCC"), 100, 1, lists_sample::kLast);
        QCOMPARE(sessions_before(s, q), 256); // its own bar is the last one
        // Without a date: the time of its last trade, on the exchange's calendar.
        q.market_date.clear();
        q.market_time = utc(2026, 12, 23, 2, 0).toSecsSinceEpoch(); // still the 22nd in New York
        q.exchange_timezone = QStringLiteral("America/New_York");
        QCOMPARE(quote_session(q), QDate(2026, 12, 22));
        QCOMPARE(sessions_before(s, q), 255);
        // Neither: the change starts from the session before.
        q.market_time = 0;
        QVERIFY(!quote_session(q).isValid());
        q.previous_close = s.price.last();
        QCOMPARE(sessions_before(s, q), 257);
        q.previous_close = s.price.at(255);
        QCOMPARE(sessions_before(s, q), 256);
        QCOMPARE(sessions_before(DailySeries{}, q), 0);
    }

    void too_little_says_nothing() {
        const DailySeries full = daily_series(ccc());
        const UsualMoves few = usual_moves(full, 30); // 29 moves
        QCOMPARE(few.days, 29);
        QVERIFY(std::isnan(few.normal) && few.moves.isEmpty());
        QVERIFY(!read_move(few, lists_sample::quote(QStringLiteral("CCC"), 100, 3)).known());
        const UsualMoves enough = usual_moves(full, 31);
        QCOMPARE(enough.recent, 30);
        QVERIFY(std::isfinite(enough.normal) && std::isnan(enough.busy));
        QCOMPARE(usual_moves(DailySeries{}, 5).days, 0);
        QCOMPARE(usual_moves(full, -1).days, 0);

        // A price that never moves has no normal day; a missing change is not an unchanged price.
        const UsualMoves still = usual_moves(daily_series(flat(100, 1)), 100);
        QVERIFY(std::isnan(still.normal));
        QVERIFY(!read_move(still, lists_sample::quote(QStringLiteral("X"), 1, 0.01)).known());
        QuoteData none;
        none.price = 10;
        QVERIFY(!read_move(enough, none).known());
        none.change_pct = qQNaN();
        QVERIFY(!read_move(enough, none).known());
    }

    void volume_of_a_running_session() {
        // Thursday 17 December 2026, New York: open 14:30 to 21:00 UTC.
        QuoteData q = lists_sample::quote(QStringLiteral("AAPL"), 100, 1, QDate(2026, 12, 17));
        q.volume = 30e6;
        q.average_volume = 40e6;
        q.market_time = utc(2026, 12, 17, 17, 45).toSecsSinceEpoch(); // half of 390 minutes
        VolumeReading v = read_volume({}, 0, q, utc(2026, 12, 17, 18, 0));
        QCOMPARE(v.times, 0.75);
        QVERIFY(v.running);
        NEAR(v.elapsed, 50, 1e-9);
        QCOMPARE(v.minutes_left, 180);
        // After the close, and for a quote of the day before, the session is over.
        QVERIFY(!read_volume({}, 0, q, utc(2026, 12, 17, 22, 0)).running);
        QVERIFY(!read_volume({}, 0, q, utc(2026, 12, 18, 16, 0)).running);
        // Hong Kong rests from 12:00 to 13:00: at 13:30 local 180 of 330 minutes are done.
        q.symbol = QStringLiteral("0700.HK");
        q.market_date = QStringLiteral("2026-12-17");
        q.market_time = 0;
        v = read_volume({}, 0, q, utc(2026, 12, 17, 5, 30));
        QVERIFY(v.running);
        NEAR(v.elapsed, 100.0 * 180 / 330, 1e-9);
        QCOMPARE(v.minutes_left, 150);
        // A coin's figure is always that of 24 hours.
        q.symbol = QStringLiteral("BTC-USD");
        QVERIFY(!read_volume({}, 0, q, utc(2026, 12, 17, 5, 30)).running);
    }

    void volume_average_from_the_bars() {
        const DailySeries s = daily_series(ccc()); // 1000 a day
        QuoteData q = lists_sample::quote(QStringLiteral("CCC"), 100, 1);
        q.volume = 2500;
        const QDateTime later = utc(2026, 12, 28, 3, 0);
        QCOMPARE(read_volume(s, s.size(), q, later).times, 2.5);
        QVERIFY(std::isnan(read_volume(s, 20, q, later).average)); // 20 days are no average
        q.volume = 0;                                              // not reported
        QVERIFY(std::isnan(read_volume(s, s.size(), q, later).times));
    }

    void the_year_against_reference() {
        const DailySeries s = daily_series(ccc());
        const QuoteData q = lists_sample::quote(QStringLiteral("CCC"), s.close.last(), -4);
        YearReading y = read_year(s, q);
        NEAR(y.high, 118.3240002422681, 1e-9);
        QCOMPARE(y.high_day, QDate(2026, 12, 21));
        NEAR(y.from_high, -5.005747428545271, 1e-9);
        NEAR(y.worst, -6.606434371952852, 1e-9);
        QCOMPARE(y.worst_from, QDate(2025, 12, 26));
        QCOMPARE(y.worst_to, QDate(2026, 2, 17));
        QCOMPARE(y.regained, QDate(2026, 6, 17));
        // Today's crash is part of the year, and not yet made good.
        y = read_year(s, lists_sample::quote(QStringLiteral("CCC"), s.close.last(), -50));
        NEAR(y.from_high, -50.52382678570066, 1e-9);
        NEAR(y.worst, -50.029065053557666, 1e-9);
        QCOMPARE(y.worst_to, QDate(2026, 12, 24));
        QVERIFY(!y.regained.isValid());
        // A new high is no distance at all.
        y = read_year(s, lists_sample::quote(QStringLiteral("CCC"), s.close.last(), 20));
        QVERIFY(y.new_high());
        QCOMPARE(y.high_day, QDate(2026, 12, 24));
    }

    void the_year_without_much() {
        YearReading y = read_year({}, {});
        QVERIFY(std::isnan(y.high) && std::isnan(y.from_high) && std::isnan(y.worst));
        // Only the quote's own yearly high.
        QuoteData q = lists_sample::quote(QStringLiteral("Q"), 80, 0);
        q.fifty_two_week_high = 100;
        y = read_year({}, q);
        NEAR(y.from_high, -20, 1e-9);
        QVERIFY(!y.high_day.isValid() && std::isnan(y.worst));
        // A price that only rises has a worst fall of nothing.
        QVector<HistoryPoint> up = flat(40, 10);
        for (int i = 0; i < up.size(); ++i)
            up[i].close = up[i].high = 10 + i;
        y = read_year(daily_series(up), {});
        QCOMPARE(y.worst, 0.0);
        QVERIFY(!y.worst_to.isValid());
    }
};

QTEST_APPLESS_MAIN(TstNormalDay)
#include "tst_normal_day.moc"

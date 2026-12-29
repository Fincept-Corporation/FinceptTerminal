// HeadlineReaction: where a move starts and ends, what is left out, and when chance explains it.
// The expected figures come from a numpy script that looks prices up by the time they were known,
// not by bar index; the two simplest are checked by hand in the comments.

#include "core/market/MarketSessions.h"
#include "services/news/HeadlineReaction.h"

#include <QDateTime>
#include <QTimeZone>
#include <QtTest>

#include <cmath>

using namespace fincept::services;
using namespace fincept::services::news_analytics;
namespace market = fincept::core::market;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr int kQuarter = 900;
constexpr int kHour = 3600;
constexpr int kDay = 86400;

qint64 utc(int y, int m, int d, int hh, int mm) {
    return QDateTime(QDate(y, m, d), QTime(hh, mm), QTimeZone::UTC).toSecsSinceEpoch();
}

HistoryPoint point(qint64 ts, double open, double close) {
    HistoryPoint p;
    p.timestamp = ts;
    p.open = open;
    p.close = close;
    return p;
}

HeadlineInput headline(qint64 ts, double tone, const QString& event = {}) {
    HeadlineInput h;
    h.ts = ts;
    h.tone = tone;
    h.event_type = event;
    return h;
}

/// Three New York sessions of 15-minute bars: up from 100 by 0.1 a bar, a gap to 104 and down by 0.1
/// a bar, then up from 101 by 0.2 a bar.
QVector<HistoryPoint> three_sessions() {
    QVector<HistoryPoint> out;
    const double open[] = {100, 104, 101};
    const double step[] = {0.1, -0.1, 0.2};
    for (int d = 0; d < 3; ++d) {
        for (int i = 0; i < 26; ++i)
            out.append(
                point(utc(2026, 3, 3 + d, 14, 30) + i * kQuarter, open[d] + step[d] * i, open[d] + step[d] * (i + 1)));
    }
    return out;
}

const market::Venue* nyse() {
    return market::venue_by_code(QStringLiteral("NYSE"));
}

/// Thirty days of hourly bars of a market that never closes.
QVector<ReactionBar> continuous_bars() {
    const QByteArray bits = "110100110010110101001011";
    QVector<HistoryPoint> pts;
    double price = 100;
    const qint64 start = utc(2026, 1, 1, 0, 0);
    for (int i = 0; i < 720; ++i) {
        const double next = price * (1 + (bits.at(i % 24) == '1' ? 1 : -1) * (i % 5 == 0 ? 0.006 : 0.003));
        pts.append(point(start + i * qint64(kHour), price, next));
        price = next;
    }
    return reaction_bars(pts, kHour, market::venue_by_code(QStringLiteral("CRYPTO")), start + 720 * qint64(kHour));
}

} // namespace

class TstHeadlineReaction : public QObject {
    Q_OBJECT
  private slots:
    // ── Bars ─────────────────────────────────────────────────────────────────
    void an_hourly_bar_ends_with_the_session() {
        QVector<HistoryPoint> pts;
        for (int i = 0; i < 7; ++i)
            pts.append(point(utc(2026, 3, 3, 14, 30) + i * kHour, 10, 11));
        const auto bars = reaction_bars(pts, kHour, nyse(), utc(2026, 3, 3, 23, 0));
        QCOMPARE(bars.size(), 7);
        QCOMPARE(bars.first().end, utc(2026, 3, 3, 15, 30));
        QCOMPARE(bars.last().start, utc(2026, 3, 3, 20, 30));
        QCOMPARE(bars.last().end, utc(2026, 3, 3, 21, 0)); // 16:00 in New York, not 16:30
        QCOMPARE(bars.last().session_end, utc(2026, 3, 3, 21, 0));
        // Without a venue nothing is known about the close.
        QCOMPARE(reaction_bars(pts, kHour, nullptr, utc(2026, 3, 3, 23, 0)).last().end, utc(2026, 3, 3, 21, 30));
    }

    void the_midday_break_ends_a_bar_too() {
        // Hong Kong, 11:30 to 12:00, then 13:00.
        const auto bars = reaction_bars({point(utc(2026, 3, 3, 3, 30), 10, 11), point(utc(2026, 3, 3, 5, 0), 11, 12)},
                                        kHour, market::venue_by_code(QStringLiteral("HKEX")), utc(2026, 3, 3, 23, 0));
        QCOMPARE(bars.size(), 2);
        QCOMPARE(bars[0].end, utc(2026, 3, 3, 4, 0));
        QCOMPARE(bars[0].day, bars[1].day);
    }

    void a_daily_bar_covers_the_session() {
        // Stamped at midnight in New York (05:00 UTC).
        const auto bars = reaction_bars({point(utc(2026, 3, 3, 5, 0), 10, 11), point(utc(2026, 3, 4, 5, 0), 11, 12)},
                                        kDay, nyse(), utc(2026, 3, 4, 20, 0));
        QCOMPARE(bars.size(), 1); // the second session is still running at 15:00
        QCOMPARE(bars[0].start, utc(2026, 3, 3, 14, 30));
        QCOMPARE(bars[0].end, utc(2026, 3, 3, 21, 0));
        // Tokyo: midnight there is the day before in UTC.
        const auto tokyo = reaction_bars({point(utc(2026, 3, 2, 15, 0), 10, 11)}, kDay,
                                         market::venue_by_code(QStringLiteral("TSE")), utc(2026, 3, 5, 0, 0));
        QCOMPARE(tokyo.size(), 1);
        QCOMPARE(tokyo[0].start, utc(2026, 3, 3, 0, 0));
    }

    void bad_points_are_dropped_and_the_order_restored() {
        const qint64 t = utc(2026, 3, 3, 14, 30);
        const auto bars = reaction_bars({point(t + 2 * kQuarter, 12, 13), point(t, 10, 11),
                                         point(t + kQuarter, 11, qQNaN()), point(t + 3 * kQuarter, 13, 0),
                                         point(t + 4 * kQuarter, 13, -5), point(t + 2 * kQuarter, 12, 13.5)},
                                        kQuarter, nyse(), t + kDay);
        QCOMPARE(bars.size(), 2);
        QCOMPARE(bars[0].start, t);
        NEAR(bars[1].close, 13.5, 0); // the later copy of a bar wins
        QVERIFY(reaction_bars({}, kQuarter, nyse(), t).isEmpty());
        QVERIFY(reaction_bars({point(t, 1, 1)}, 0, nyse(), t + kDay).isEmpty());
        QVERIFY(reaction_bars({point(t, 1, 1)}, 7 * kDay, nyse(), t + 30 * qint64(kDay)).isEmpty());
    }

    // ── Moves ────────────────────────────────────────────────────────────────
    void measures_from_the_last_price_before_the_headline() {
        const qint64 now = utc(2026, 3, 5, 23, 0);
        const auto bars = reaction_bars(three_sessions(), kQuarter, nyse(), now);
        QCOMPARE(bars.size(), 78);
        QVector<HeadlineInput> news{
            headline(utc(2026, 3, 3, 15, 14), 0.5, QStringLiteral("EARNINGS")), // 0: 10:14 in New York
            headline(utc(2026, 3, 3, 21, 5), -0.4, QStringLiteral("RATING")),   // 1: after the close
            headline(utc(2026, 3, 4, 20, 20), 0.3),                             // 2: 15:20, no full hour left
            headline(utc(2026, 3, 5, 19, 0), -0.2),                             // 3: 14:00 on the last day
            headline(utc(2026, 3, 4, 13, 0), 0.6, QStringLiteral("RATING")),    // 4: before the open
            headline(utc(2026, 3, 3, 14, 31), 0.1),                             // 5: a minute after the open, neutral
            headline(utc(2026, 3, 3, 13, 0), 0.9),                              // 6: before the first bar
            headline(utc(2026, 3, 5, 22, 0), 0.9),                              // 7: after the last close
            headline(utc(2026, 3, 4, 16, 0), qQNaN()),                          // 8: not scored
            headline(utc(2026, 3, 4, 16, 0), 0.9),                              // 9: undated
        };
        news[9].undated = true;
        const HeadlineReaction r = headline_reaction(news, bars, kQuarter, now);
        QCOMPARE(r.headlines, 10);
        QCOMPARE(r.undated, 1);
        QCOMPARE(r.unscored, 1);
        QCOMPARE(r.without_price, 1);
        QCOMPARE(r.coarse, 0);
        QCOMPARE(r.moves.size(), 7);

        const auto move_of = [&r](int index) {
            for (const HeadlineMove& m : r.moves) {
                if (m.index == index)
                    return m;
            }
            return HeadlineMove();
        };
        NEAR(move_of(0).base, 100.2, 1e-9);
        NEAR(move_of(0).hour, 0.4990019960079861, 1e-9); // 100.7 / 100.2: 10:00 to 11:15
        NEAR(move_of(0).day, 3.4930139720558806, 1e-9);
        QVERIFY(!move_of(0).closed);
        QVERIFY(move_of(1).closed);
        NEAR(move_of(1).hour, 0.974658869395717, 1e-9); // 103.6 / 102.6: last close to 10:30
        NEAR(move_of(1).day, -1.1695906432748426, 1e-9);
        QVERIFY(std::isnan(move_of(2).hour));
        NEAR(move_of(2).day, 4.03146509341199, 1e-9);
        NEAR(move_of(3).hour, 0.7648183556405508, 1e-9);
        QVERIFY(std::isnan(move_of(3).day));
        QVERIFY(move_of(4).closed);
        NEAR(move_of(4).hour, move_of(1).hour, 0);
        NEAR(move_of(5).base, 100, 0); // the open, not yesterday's close
        NEAR(move_of(5).hour, 0.5, 1e-9);
        NEAR(move_of(5).day, 3.9, 1e-9);
        QCOMPARE(move_of(5).tone_sign, 0);
        QVERIFY(std::isnan(move_of(7).hour));

        // One hour: 0, 1, 3 and 4 have a clear tone; 0 and 4 went its way.
        QVERIFY(r.hour.possible);
        QCOMPARE(r.hour.ordinary, 68);
        NEAR(r.hour.usual, 0.49480467334567235, 1e-9);
        QCOMPARE(r.hour.pending, 1);
        QCOMPARE(r.hour.cut_short, 1);
        const ReactionRecord& a = r.hour.all;
        QCOMPARE(a.headlines, 5);
        QCOMPARE(a.directed, 4);
        QCOMPARE(a.with_tone, 2);
        QCOMPARE(a.episodes, 3); // 1 and 4 share the night
        NEAR(a.effective, 16.0 / 6, 1e-12);
        NEAR(a.share, 50, 1e-12);
        NEAR(a.chance, 50, 1e-9);
        NEAR(a.chance_low, 0, 0); // three stretches of time prove nothing
        NEAR(a.chance_high, 100, 0);
        QCOMPARE(a.direction, ReactionVerdict::TooFew);
        // Only two ordinary nights to compare with: those headlines are left out of the size.
        QCOMPARE(a.sized, 3);
        QCOMPARE(a.size_episodes, 2);
        NEAR(a.size, 1.0104997525977033, 1e-9);
        NEAR(a.size_low, 0.971634377497809, 1e-6);
        NEAR(a.size_high, 2.0009896091044075, 1e-6);

        // One day.
        QCOMPARE(r.day.ordinary, 54);
        NEAR(r.day.usual, 1.6700200236423712, 1e-9);
        QCOMPARE(r.day.pending, 2);
        QCOMPARE(r.day.all.directed, 4);
        QCOMPARE(r.day.all.with_tone, 3);
        QCOMPARE(r.day.all.episodes, 2);
        NEAR(r.day.all.effective, 1.6, 1e-12);
        NEAR(r.day.all.chance, 59.25925925925927, 1e-9);
        NEAR(r.day.all.size, 2.091600054254138, 1e-9);

        // By event type, the larger group first; no type is a group of its own.
        QCOMPARE(r.hour.by_event.size(), 3);
        QCOMPARE(r.hour.by_event[2].event_type, QStringLiteral("EARNINGS"));
        QCOMPARE(r.hour.by_event[2].headlines, 1);
        QCOMPARE(r.hour.by_event[0].headlines, 2);
        QCOMPARE(r.hour.by_event[1].headlines, 2);
    }

    void daily_bars_only_tell_about_closed_markets() {
        QVector<HistoryPoint> pts;
        for (int d = 2; d <= 6; ++d) // Monday to Friday, stamped at midnight in New York
            pts.append(point(utc(2026, 3, d, 5, 0), 100, 100 + d));
        const qint64 now = utc(2026, 3, 6, 22, 0);
        const auto bars = reaction_bars(pts, kDay, nyse(), now);
        QCOMPARE(bars.size(), 5);
        const HeadlineReaction r = headline_reaction(
            {headline(utc(2026, 3, 3, 16, 0), 0.5), headline(utc(2026, 3, 3, 22, 0), 0.5)}, bars, kDay, now);
        QVERIFY(!r.hour.possible);
        QCOMPARE(r.coarse, 1); // what moved before 11:00 cannot be told from what moved after
        QCOMPARE(r.moves.size(), 1);
        QVERIFY(std::isnan(r.moves[0].hour));
        NEAR(r.moves[0].day, 100 * (104.0 / 103 - 1), 1e-9);
        QCOMPARE(r.day.ordinary, 4);
        QVERIFY(std::isnan(r.day.all.size)); // four ordinary days are no measure
    }

    // ── Chance ───────────────────────────────────────────────────────────────
    void calls_a_pattern_only_when_chance_does_not_explain_it() {
        const auto bars = continuous_bars();
        QCOMPARE(bars.size(), 720);
        const qint64 start = bars.first().start;
        const qint64 now = bars.last().end;
        // One headline a day, half past the hour.
        QVector<HeadlineInput> news;
        for (int k = 0; k < 24; ++k)
            news.append(headline(start + (24 * k + 7 + k % 7) * qint64(kHour) + 1800, 0.5));
        const HeadlineReaction plain = headline_reaction(news, bars, kHour, now);
        QCOMPARE(plain.moves.size(), 24);
        QCOMPARE(plain.hour.ordinary, 719);
        NEAR(plain.hour.usual, 0.2982, 1e-9);
        for (const HeadlineMove& m : plain.moves)
            QVERIFY(!m.closed); // the day changes at midnight, the market does not close

        const auto with_tones = [&](int kind) {
            for (int k = 0; k < 24; ++k) {
                const double way = plain.moves[k].hour > 0 ? 0.5 : -0.5;
                news[k].tone = kind == 0 ? way : kind == 1 ? -way : k % 2 == 0 ? 0.5 : -0.5;
            }
            return headline_reaction(news, bars, kHour, now).hour.all;
        };
        const ReactionRecord follows = with_tones(0);
        QCOMPARE(follows.episodes, 24);
        NEAR(follows.effective, 24, 1e-12);
        NEAR(follows.share, 100, 1e-12);
        NEAR(follows.chance, 57.96244784422809, 1e-9);
        NEAR(follows.chance_low, 38.213928542051256, 1e-6);
        NEAR(follows.chance_high, 77.71096714640493, 1e-6);
        QCOMPARE(follows.direction, ReactionVerdict::Above);
        const ReactionRecord against = with_tones(1);
        NEAR(against.share, 0, 1e-12);
        NEAR(against.chance, 42.037552155771905, 1e-9);
        QCOMPARE(against.direction, ReactionVerdict::Below);
        const ReactionRecord neither = with_tones(2);
        NEAR(neither.share, 41.66666666666667, 1e-9);
        NEAR(neither.chance_low, 29.99620134851954, 1e-6);
        QCOMPARE(neither.direction, ReactionVerdict::Chance);
        NEAR(neither.size, 0.5015090543259618, 1e-6);
        QCOMPARE(neither.extent, ReactionVerdict::Chance);
    }

    void types_judged_side_by_side_need_more() {
        // One headline every twelve hours, three types in turn, then five of a fourth.
        const auto bars = continuous_bars();
        const QByteArray tones = "-++--++++----+-+---+-----++----+---++----";
        const char types[] = "ABC";
        QVector<HeadlineInput> news;
        for (int k = 0; k < 41; ++k)
            news.append(headline(bars.first().start + (12 * k + 5 + k % 5) * qint64(kHour) + 1800,
                                 tones.at(k) == '+' ? 0.5 : -0.5, QString(QLatin1Char(k < 36 ? types[k % 3] : 'D'))));
        const HorizonReading r = headline_reaction(news, bars, kHour, bars.last().end).hour;
        QCOMPARE(r.judged_types, 3); // the fourth has five separate hours: it is not judged at all
        QCOMPARE(r.by_event.size(), 4);
        const ReactionRecord& a = r.by_event[0];
        const ReactionRecord& c = r.by_event[2];
        QCOMPARE(a.event_type, QStringLiteral("A"));
        NEAR(a.chance_low, 26.8503920493, 1e-6); // 2.394 standard deviations, not 1.960
        NEAR(a.chance_high, 94.3828022020, 1e-6);
        NEAR(a.by_luck, 0.015703753583, 1e-9);         // in one of the three; 0.0052 for this type alone
        QCOMPARE(a.direction, ReactionVerdict::Above); // all twelve went along
        QCOMPARE(c.event_type, QStringLiteral("C"));
        NEAR(c.share, 83.3333333333, 1e-6);
        NEAR(c.chance, 52.6541492814, 1e-6);
        NEAR(c.chance_high, 87.1595536238, 1e-6);
        QCOMPARE(c.direction, ReactionVerdict::Chance); // tested alone (80.9) it would have looked like a pattern
        NEAR(c.by_luck, 0.099882674399, 1e-9);
        NEAR(r.by_event[1].by_luck, 1, 1e-9); // half of them: as ordinary as can be
        QVERIFY(std::isnan(r.by_event[3].by_luck));
        QCOMPARE(r.by_event[3].direction, ReactionVerdict::TooFew);
        NEAR(r.all.chance_high, 70.27586261198854, 1e-6); // all headlines together are one test
        NEAR(r.all.by_luck, 0.001058676121, 1e-9);
        QCOMPARE(r.all.direction, ReactionVerdict::Above);
    }

    void how_often_luck_gives_as_large_a_move() {
        // The same market with every bar of another size, one headline a day.
        const QByteArray bits = "110100110010110101001011";
        const qint64 start = utc(2026, 1, 1, 0, 0);
        QVector<HistoryPoint> pts;
        double price = 100;
        for (int i = 0; i < 720; ++i) {
            const double size = 0.1 + 0.9 * std::fmod((i + 1) * 0.6180339887498949, 1.0);
            const double next = price * (1 + (bits.at(i % 24) == '1' ? 1 : -1) * size / 100);
            pts.append(point(start + i * qint64(kHour), price, next));
            price = next;
        }
        const qint64 now = start + 720 * qint64(kHour);
        const auto bars = reaction_bars(pts, kHour, market::venue_by_code(QStringLiteral("CRYPTO")), now);
        const auto at_hours = [&](const QVector<int>& hours) {
            QVector<HeadlineInput> news;
            for (int h : hours)
                news.append(headline(start + h * qint64(kHour) + 1800, 0.5));
            return headline_reaction(news, bars, kHour, now).hour.all;
        };
        const ReactionRecord usual = at_hours({1, 27, 61, 82, 116, 137, 145, 171, 205, 226, 260, 281});
        NEAR(usual.size, 1.009794925901, 1e-9);
        NEAR(usual.size_low, 0.619453524249, 1e-7);
        NEAR(usual.size_high, 1.715917543127, 1e-7);
        QCOMPARE(usual.extent, ReactionVerdict::Chance);
        NEAR(usual.size_by_luck, 0.291366010735, 1e-9);
        const ReactionRecord lively = at_hours({18, 36, 48, 90, 104, 120, 162, 180, 192, 234, 248, 264});
        NEAR(lively.size, 2.284442740759, 1e-9);
        QCOMPARE(lively.extent, ReactionVerdict::Above);
        NEAR(lively.size_by_luck, 0.005436666753, 1e-9);
    }

    void a_burst_is_one_event() {
        const auto bars = continuous_bars();
        const qint64 start = bars.first().start;
        QVector<HeadlineInput> news;
        for (int k = 0; k < 30; ++k)
            news.append(headline(start + 72 * qint64(kHour) + 60 * k, 0.5)); // thirty reports in half an hour
        news.append(headline(start + 216 * qint64(kHour) + 60, 0.5));
        const ReactionRecord a = headline_reaction(news, bars, kHour, bars.last().end).hour.all;
        QCOMPARE(a.directed, 31);
        QCOMPARE(a.episodes, 2);
        NEAR(a.effective, 961.0 / 901, 1e-12);
        QCOMPARE(a.direction, ReactionVerdict::TooFew);
    }

    // ── Awkward input ────────────────────────────────────────────────────────
    void nothing_in_nothing_out() {
        const HeadlineReaction none = headline_reaction({}, {}, kQuarter, 0);
        QCOMPARE(none.headlines, 0);
        QVERIFY(none.moves.isEmpty());
        QVERIFY(std::isnan(none.hour.all.share));
        QVERIFY(none.hour.by_event.isEmpty());
        const HeadlineReaction no_prices = headline_reaction({headline(100, 0.5)}, {}, kQuarter, 1000);
        QCOMPARE(no_prices.without_price, 1);
        const auto one =
            reaction_bars({point(utc(2026, 3, 3, 14, 30), 1e9, 1e9)}, kQuarter, nyse(), utc(2026, 3, 3, 15, 0));
        const HeadlineReaction lonely =
            headline_reaction({headline(utc(2026, 3, 3, 14, 40), 0.5)}, one, kQuarter, utc(2026, 3, 3, 15, 0));
        QCOMPARE(lonely.moves.size(), 1);
        QCOMPARE(lonely.hour.pending, 1);
        QCOMPARE(lonely.hour.ordinary, 0);
        QCOMPARE(lonely.hour.all.headlines, 0);
    }

    void a_price_that_never_moves_proves_nothing() {
        QVector<HistoryPoint> pts;
        for (int i = 0; i < 200; ++i)
            pts.append(point(utc(2026, 1, 1, 0, 0) + i * qint64(kHour), 5, 5));
        const auto bars =
            reaction_bars(pts, kHour, market::venue_by_code(QStringLiteral("CRYPTO")), utc(2026, 2, 1, 0, 0));
        QVector<HeadlineInput> news;
        for (int k = 0; k < 15; ++k)
            news.append(headline(bars.first().start + 10 * k * qint64(kHour) + 60, k % 2 ? 1 : -1));
        const ReactionRecord a = headline_reaction(news, bars, kHour, bars.last().end).hour.all;
        QCOMPARE(a.directed, 15);
        NEAR(a.share, 0, 0);
        NEAR(a.chance, 0, 0);
        QCOMPARE(a.direction, ReactionVerdict::Chance);
        QCOMPARE(a.sized, 0);
        QVERIFY(std::isnan(a.size));
    }

    void tone_against_todays_price() {
        QCOMPARE(tone_match(0.4, 5, -2.0), ToneMatch::Disagree);
        QCOMPARE(tone_match(-0.2, 3, 0.5), ToneMatch::Disagree);
        QCOMPARE(tone_match(0.4, 5, 2.0), ToneMatch::Agree);
        QCOMPARE(tone_match(-0.4, 5, -2.0), ToneMatch::Agree);
        QCOMPARE(tone_match(0.4, 2, -2.0), ToneMatch::Unclear);  // two headlines are no mood
        QCOMPARE(tone_match(0.1, 9, -2.0), ToneMatch::Unclear);  // neutral
        QCOMPARE(tone_match(0.4, 9, -0.49), ToneMatch::Unclear); // hardly a move
        QCOMPARE(tone_match(qQNaN(), 9, -2.0), ToneMatch::Unclear);
        QCOMPARE(tone_match(0.4, 9, qQNaN()), ToneMatch::Unclear);
    }
};

QTEST_APPLESS_MAIN(TstHeadlineReaction)
#include "tst_headline_reaction.moc"

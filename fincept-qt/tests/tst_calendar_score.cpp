// CalendarScore: what counts as a beat, what a tiny estimate does to a percentage, and which
// releases came in away from the consensus. The figures are worked out by hand.

#include "services/equity/CalendarScore.h"

#include <QTimeZone>
#include <QtTest>

#include <cmath>

using namespace fincept::services::equity;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

ReportRow report(const QString& symbol, const QDate& day, double estimate, double actual, double surprise = qQNaN()) {
    ReportRow r;
    r.symbol = symbol;
    r.day = day;
    r.estimate = estimate;
    r.actual = actual;
    r.surprise = surprise;
    return r;
}

ReleaseRow release(const QDateTime& at, double actual, double consensus, double prior, double revised_from = qQNaN()) {
    ReleaseRow r;
    r.at = at;
    r.actual = actual;
    r.consensus = consensus;
    r.prior = prior;
    r.revised_from = revised_from;
    return r;
}

QDateTime at(int day, int hour) {
    return QDateTime(QDate(2026, 1, day), QTime(hour, 30), QTimeZone::UTC);
}

} // namespace

class TstCalendarScore : public QObject {
    Q_OBJECT
  private slots:
    void beats_misses_and_what_is_left_out() {
        const QDate d26(2026, 1, 26);
        const QDate d27(2026, 1, 27);
        const QDate d28(2026, 1, 28);
        const EarningsScore s = earnings_score({
            report("AAA", d28.addDays(-2), 1.00, 1.10, 10.0), report("BBB", d26, 2.00, 1.80, -10.0),
            report("CCC", d27, 0.50, 0.50, 0.0), report("DDD", d27, 0.01, 0.04, 300.0), // three cents, not 300 %
            report("EEE", d27, -0.50, -0.40),                                           // a smaller loss: 0.10 / 0.50
            report("FFF", d28, qQNaN(), 0.30),                                          // nothing to compare with
            report("GGG", d28, 0.70, qQNaN()),                                          // to come
            report("aaa ", d27, 1.00, 1.10, 10.0),  // the call to AAA's announcement
            report("HHH", d28, 1.20, 1.26),         // 0.06 / 1.20
            report("III", QDate(), 3.00, 2.97),     // exactly one percent short
            report("JJJ", d28, -0.30, -0.36, 20.0), // a larger loss reported as a gain
        });
        QCOMPARE(s.companies, 10);
        QCOMPARE(s.waiting, 1);
        QCOMPARE(s.no_estimate, 1);
        QCOMPARE(s.beat, 4);
        QCOMPARE(s.in_line, 2);
        QCOMPARE(s.missed, 2);
        QCOMPARE(s.judged(), 8);
        NEAR(s.beat_share(), 50, 1e-12);
        QCOMPARE(s.small_estimates, 1);
        QVERIFY(std::isnan(s.rows[3].surprise));
        QCOMPARE(s.rows[3].outcome, ReportOutcome::Beat);
        NEAR(s.rows[4].surprise, 20, 1e-9);
        NEAR(s.rows[7].surprise, 5, 1e-9);
        QCOMPARE(s.rows[7].index, 8); // the call was skipped
        QCOMPARE(s.rows[8].outcome, ReportOutcome::InLine);
        NEAR(s.rows[9].surprise, -20, 1e-9);

        // -20, -10, -1, 0, 5, 10, 20
        QCOMPARE(s.measured, 7);
        NEAR(s.median, 0, 1e-12);
        NEAR(s.q1, -5.5, 1e-9);
        NEAR(s.q3, 7.5, 1e-9);
        QCOMPARE(s.by_surprise, (QVector<int>{4, 0, 7, 2, 8, 1, 9}));

        QCOMPARE(s.days.size(), 3);
        QCOMPARE(s.days[0].day, d26);
        QCOMPARE(s.days[0].beat, 1);
        QCOMPARE(s.days[0].missed, 1);
        QCOMPARE(s.days[1].beat, 2);
        QCOMPARE(s.days[1].in_line, 1);
        QCOMPARE(s.days[2].waiting, 1);
        QCOMPARE(s.days[2].no_estimate, 1);
        QCOMPARE(s.days[2].beat, 1);
        QCOMPARE(s.days[2].missed, 1);
    }

    void tiny_estimates_never_make_a_percentage() {
        const EarningsScore s = earnings_score({
            report("A", QDate(), 0.0, 0.10),          // no percentage of zero
            report("B", QDate(), 0.049, 0.02, -59.2), // a miss all the same
            report("C", QDate(), -0.01, -0.012),      // a fifth of a cent
            report("D", QDate(), 0.05, 0.06, 20.0),   // just large enough
        });
        QCOMPARE(s.beat, 2);
        QCOMPARE(s.missed, 1);
        QCOMPARE(s.in_line, 1);
        QCOMPARE(s.small_estimates, 3);
        QCOMPARE(s.measured, 1);
        NEAR(s.median, 20, 1e-12);
        QVERIFY(std::isnan(s.q1)); // one value has no middle half
    }

    void large_figures_and_only_a_percentage() {
        // Won and yen: hundreds per share. And a source that gives only the percentage.
        const EarningsScore s =
            earnings_score({report("005930.KS", QDate(), 1500, 1800), report("X", QDate(), qQNaN(), 3, 4.5)});
        NEAR(s.rows[0].surprise, 20, 1e-9);
        NEAR(s.rows[1].surprise, 4.5, 0);
        QCOMPARE(s.beat, 2);
        QCOMPARE(s.no_estimate, 0);
    }

    void nothing_reported_yet() {
        const QDate day(2026, 2, 2);
        const EarningsScore s =
            earnings_score({report("A", day, 1, qQNaN()), report("A", day, 1, qQNaN()),
                            report("A", day.addDays(90), 1, qQNaN()), report("B", day, qQNaN(), qQNaN())});
        QCOMPARE(s.companies, 3); // the same day twice is one report, the next quarter another
        QCOMPARE(s.waiting, 3);
        QVERIFY(std::isnan(s.beat_share()));
        QVERIFY(std::isnan(s.median));
        QCOMPARE(s.days.size(), 2);
        QCOMPARE(earnings_score({}).companies, 0);
        QVERIFY(earnings_score({}).days.isEmpty());
    }

    void releases_against_the_consensus() {
        const ReleaseScore s = release_score({
            release(at(13, 13), 2.7, 2.6, 2.6),
            release(at(14, 13), 0.3, 0.5, 0.4, 0.2),
            release(at(15, 9), qQNaN(), qQNaN(), qQNaN()), // a speech
            release(at(12, 7), 0.1 + 0.2, 0.3, 0.1),       // rounding is no surprise
            release(at(16, 0), qQNaN(), 0.1, 0.2, 0.25),   // to come, its prior value already changed
            release(at(13, 8), 5, qQNaN(), 4),
            release(QDateTime(), 10, 9, 8),
        });
        QCOMPARE(s.releases, 6);
        QCOMPARE(s.released, 5);
        QCOMPARE(s.compared, 4);
        QCOMPARE(s.above, 2);
        QCOMPARE(s.as_expected, 1);
        QCOMPARE(s.below, 1);
        QCOMPARE(s.revised_up, 1);
        QCOMPARE(s.revised_down, 1);
        QCOMPARE(s.gaps.size(), 4);
        QCOMPARE(s.gaps[0].index, 1); // the latest first, the undated one last
        NEAR(s.gaps[0].gap, -0.2, 1e-12);
        QCOMPARE(s.gaps[1].index, 0);
        QCOMPARE(s.gaps[2].index, 3);
        NEAR(s.gaps[2].gap, 0, 0);
        QCOMPARE(s.gaps[3].index, 6);
        QCOMPARE(s.revisions.size(), 2);
        QCOMPARE(s.revisions[0].index, 4);
        NEAR(s.revisions[0].revision, -0.05, 1e-12);
        NEAR(s.revisions[1].revision, 0.2, 1e-12);
        QCOMPARE(release_score({}).releases, 0);
    }

    void large_values_keep_their_small_differences() {
        // 228 000 against 228 001 claims is a difference, 1e-7 of rounding is not.
        const ReleaseScore s =
            release_score({release(at(1, 1), 228001, 228000, 1), release(at(1, 2), 1e12 + 1e-4, 1e12, 1)});
        QCOMPARE(s.above, 1);
        QCOMPARE(s.as_expected, 1);
    }
};

QTEST_APPLESS_MAIN(TstCalendarScore)
#include "tst_calendar_score.moc"

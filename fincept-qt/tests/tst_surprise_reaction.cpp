// SurpriseReaction: which reports count, the window of a move, the test against chance, and what is said
// about it. Expected figures are worked out by hand; the probability with exact binomials in Python.

#include "services/equity/SurpriseReaction.h"

#include <QDateTime>
#include <QMap>
#include <QTimeZone>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <optional>

using namespace fincept::services::equity;
using fincept::services::equity::tmath::Bars;
using Kind = SurpriseFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr double kUp = 1.05;
constexpr double kDown = 0.93;

QDate day_at(int index) { // weekdays from Monday, 3 January 2022
    return QDate(2022, 1, 3).addDays(index / 5 * 7 + index % 5);
}

/// `growth` a day, and an extra factor on some days.
Bars bars(double growth, const QMap<int, double>& jumps = {}, int days = 420) {
    Bars b;
    double close = 100;
    for (int i = 0; i < days; ++i) {
        close *= (1 + growth) * jumps.value(i, 1.0);
        b.time.append(QDateTime(day_at(i), QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch());
        b.open.append(close);
        b.high.append(close);
        b.low.append(close);
        b.close.append(close);
        b.volume.append(1);
    }
    return b;
}

EarningsEvent report(int index, double surprise) {
    EarningsEvent e;
    e.report_date = day_at(index);
    e.surprise_pct = surprise;
    return e;
}

/// Eighteen reports, twenty days apart: twelve beats (nine followed by a rise), six misses (one).
struct Sample {
    QMap<int, double> jumps{};
    QVector<EarningsEvent> reports{};
};
Sample sample() {
    Sample s;
    for (int i = 0; i < 18; ++i) {
        const bool beat = i < 12;
        const bool up = beat ? i < 9 : i == 12;
        s.jumps.insert(20 * (i + 1), up ? kUp : kDown);
        s.reports.append(report(20 * (i + 1), beat ? 4 : -2));
    }
    return s;
}

/// A copy: the list is often a temporary.
std::optional<SurpriseFact> find(const QVector<SurpriseFact>& facts, Kind kind) {
    for (const SurpriseFact& f : facts) {
        if (f.kind == kind)
            return f;
    }
    return std::nullopt;
}

} // namespace

class TstSurpriseReaction : public QObject {
    Q_OBJECT
  private slots:
    void moves_and_sides() {
        const Sample s = sample();
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), {}, s.reports);
        QCOMPARE(r.points.size(), 18);
        QVERIFY(!r.against_index);
        QCOMPARE(r.points.first().day, day_at(20));
        // Close of day 19 to close of day 21: two days of 0.5 % and the jump.
        NEAR(r.points.first().move, kUp * 1.005 * 1.005 - 1, 1e-12);
        NEAR(r.points.last().move, kDown * 1.005 * 1.005 - 1, 1e-12);
        QCOMPARE(r.beats, 12);
        QCOMPARE(r.misses, 6);
        QCOMPARE(r.beats_up, 9);
        QCOMPARE(r.misses_down, 5);
        QCOMPARE(r.same(), 14);
        NEAR(r.expected, 28.0 / 3, 1e-12);
        NEAR(r.chance, 0.03167420814, 1e-9);
        NEAR(r.after_beat, kUp * 1.010025 - 1, 1e-12);
        NEAR(r.after_miss, kDown * 1.010025 - 1, 1e-12);
        NEAR(r.typical, kUp * 1.010025 - 1, 1e-12);
        NEAR(r.ordinary, 0.010025, 1e-12);
    }

    void less_the_index_when_it_covers_all() {
        const Sample s = sample();
        const double two_days = 1.002 * 1.002 - 1;
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), bars(0.002), s.reports);
        QVERIFY(r.against_index);
        NEAR(r.points.first().move, kUp * 1.010025 - 1 - two_days, 1e-12);
        NEAR(r.ordinary, 0.010025 - two_days, 1e-12);
        // An index that ends early: no mixture of two measures, the plain moves for all.
        const SurpriseReaction part = surprise_reaction(bars(0.005, s.jumps), bars(0.002, {}, 200), s.reports);
        QVERIFY(!part.against_index);
        NEAR(part.points.first().move, kUp * 1.010025 - 1, 1e-12);
    }

    void only_days_on_file_count() {
        Sample s = sample();
        s.reports[0].date_estimated = true;
        s.reports[1].report_date = QDate();
        s.reports[2].surprise_pct = std::nan(""); // and no figures to work it out from
        s.reports[3].surprise_pct = std::nan("");
        s.reports[3].eps_actual = 1.1;
        s.reports[3].eps_estimate = 1.0;
        s.reports[4].surprise_pct = std::nan("");
        s.reports[4].eps_actual = 0.1;
        s.reports[4].eps_estimate = 0;    // no percentage of nothing
        s.reports.append(report(419, 5)); // the prices end with this day
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), {}, s.reports);
        QCOMPARE(r.left_out, 1);
        QCOMPARE(r.points.size(), 14);
        NEAR(r.points.first().surprise, 10, 1e-9);
    }

    void zero_is_neither_side() {
        Sample s = sample();
        s.reports[0].surprise_pct = 0;
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), {}, s.reports);
        QCOMPARE(r.points.size(), 18);
        QCOMPARE(r.counted(), 17);
        QCOMPARE(r.beats, 11);
    }

    void a_huge_surprise_does_not_set_the_axis() {
        Sample s = sample();
        s.reports[0].surprise_pct = 900; // over an estimate of nearly nothing
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), {}, s.reports);
        NEAR(r.surprise_limit, 8 * 1.05, 1e-9);
        NEAR(r.points.first().surprise, 900, 0); // the figure stays what it is
    }

    void a_link_and_none() {
        const Sample s = sample();
        const QVector<SurpriseFact> facts = surprise_facts(surprise_reaction(bars(0.005, s.jumps), {}, s.reports));
        QCOMPARE(facts.size(), 3);
        QCOMPARE(facts.at(0).kind, Kind::Follows);
        QCOMPARE(facts.at(0).n, 14);
        QCOMPARE(facts.at(0).m, 18);
        QVERIFY(find(facts, Kind::AfterBoth));
        QVERIFY(find(facts, Kind::Size));
        // Eight beats, four followed by a rise; four misses, two by a fall: 6 of 12 agree, 6 without a link.
        Sample even;
        for (int i = 0; i < 12; ++i) {
            even.jumps.insert(20 * (i + 1), i % 2 ? kUp : kDown);
            even.reports.append(report(20 * (i + 1), i < 8 ? 3 : -3));
        }
        const SurpriseReaction r = surprise_reaction(bars(0.005, even.jumps), {}, even.reports);
        NEAR(r.expected, 6, 1e-12);
        NEAR(r.chance, 0.7272727273, 1e-9);
        QCOMPARE(surprise_facts(r).at(0).kind, Kind::NoLink);
    }

    void always_a_beat() {
        Sample s;
        for (int i = 0; i < 10; ++i) {
            s.jumps.insert(20 * (i + 1), i < 6 ? kUp : kDown);
            s.reports.append(report(20 * (i + 1), 2));
        }
        const SurpriseReaction r = surprise_reaction(bars(0.005, s.jumps), {}, s.reports);
        QVERIFY(std::isnan(r.chance));
        QVERIFY(std::isnan(r.after_miss));
        const QVector<SurpriseFact> facts = surprise_facts(r);
        QCOMPARE(facts.at(0).kind, Kind::OneWay);
        QCOMPARE(facts.at(0).n, 6);
        QCOMPARE(facts.at(0).m, 10);
        NEAR(facts.at(0).a, 1, 0);
        QVERIFY(find(facts, Kind::AfterBeat));
        for (EarningsEvent& e : s.reports)
            e.surprise_pct = -2;
        const SurpriseFact worst = surprise_facts(surprise_reaction(bars(0.005, s.jumps), {}, s.reports)).at(0);
        NEAR(worst.a, -1, 0);
        QCOMPARE(worst.n, 6); // moves up, whatever the surprise was
    }

    void too_little_to_say_anything() {
        const Sample s = sample();
        QVERIFY(surprise_reaction({}, {}, s.reports).points.isEmpty());
        QVERIFY(surprise_reaction(bars(0.005), {}, {}).points.isEmpty());
        QVERIFY(surprise_facts(SurpriseReaction()).isEmpty());
        QVERIFY(surprise_facts(surprise_reaction(bars(0.005, s.jumps), {}, s.reports.mid(0, 7))).isEmpty());
        // A price that never moves has no direction.
        const SurpriseReaction flat = surprise_reaction(bars(0), {}, s.reports);
        QCOMPARE(flat.counted(), 0);
        QVERIFY(surprise_facts(flat).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstSurpriseReaction)
#include "tst_surprise_reaction.moc"

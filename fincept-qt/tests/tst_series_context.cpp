// SeriesContext: one series against its own past. The expected figures of the made-up series below come
// from pandas and scipy on the same numbers (percentileofscore, kruskal, chi2.sf, spearmanr); the short
// ones are worked out by hand.

#include "services/analytics/SeriesContext.h"

#include <QElapsedTimer>
#include <QtTest>

#include <cmath>
#include <limits>
#include <numbers>

using namespace fincept::services::analytics;
using Kind = ContextFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

double ms(int y, int m, int d) {
    return series_ms(QDate(y, m, d));
}

/// Pseudo-random numbers in −0.5..0.5, the same in every language.
struct Noise {
    quint64 s;
    double next() {
        s = (1103515245ULL * s + 12345ULL) % 2147483648ULL;
        return double(s) / 2147483648.0 - 0.5;
    }
};

QVector<QPointF> spaced(const QVector<double>& values, const QDate& start, int months) {
    QVector<QPointF> out;
    for (int i = 0; i < values.size(); ++i)
        out.append({series_ms(start.addMonths(i * months)), values[i]});
    return out;
}

/// An adjusted price index, January 2000 to October 2026.
QVector<QPointF> prices(int n = 322) {
    Noise noise{42};
    QVector<double> v;
    double level = 100;
    for (int i = 0; i < n; ++i)
        v.append(level *= 1 + 0.002 + 0.004 * noise.next());
    return spaced(v, QDate(2000, 1, 1), 1);
}

/// Unadjusted sales with a strong December.
QVector<QPointF> sales(int n = 322) {
    constexpr double kSeason[12] = {-.10, -.12, 0, 0, .02, .01, 0, .01, -.02, 0, .05, .20};
    Noise noise{7};
    QVector<double> v;
    for (int i = 0; i < n; ++i)
        v.append(1000 * std::pow(1.003, i) * (1 + kSeason[i % 12]) * (1 + 0.02 * noise.next()));
    return spaced(v, QDate(2000, 1, 1), 1);
}

/// A yield in percent on 4,000 business days from 4 January 2010.
QVector<QPointF> yields(int n = 4000) {
    Noise noise{99};
    QVector<QPointF> out;
    QDate d(2010, 1, 4);
    for (int i = 0; i < n; ++i) {
        out.append({series_ms(d), 4 + 1.5 * std::sin(2 * std::numbers::pi * i / 1500) + 0.1 * noise.next()});
        d = d.addDays(d.dayOfWeek() == 5 ? 3 : 1);
    }
    return out;
}

ContextSeries series(const QVector<QPointF>& points, SeriesKind kind = SeriesKind::Level,
                     SeasonAdjustment adjustment = SeasonAdjustment::Unknown) {
    ContextSeries s;
    s.points = points;
    s.kind = kind;
    s.adjustment = adjustment;
    return s;
}

const ContextFact* find(const QVector<ContextFact>& facts, Kind kind) {
    for (const ContextFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

void compare_standing(const SeriesStanding* s, int n, double rank, double z, double sd, const QVector<double>& quantiles,
                      double low, const QDate& low_on, double high, const QDate& high_on) {
    QVERIFY(s);
    QCOMPARE(s->n, n);
    NEAR(s->rank, rank, 1e-8);
    NEAR(s->z, z, 1e-8);
    NEAR(s->sd, sd, 1e-8);
    NEAR(s->q05, quantiles[0], 1e-8);
    NEAR(s->q25, quantiles[1], 1e-8);
    NEAR(s->q50, quantiles[2], 1e-8);
    NEAR(s->q75, quantiles[3], 1e-8);
    NEAR(s->q95, quantiles[4], 1e-8);
    NEAR(s->low, low, 1e-8);
    NEAR(s->high, high, 1e-8);
    QCOMPARE(series_date(s->low_x), low_on);
    QCOMPARE(series_date(s->high_x), high_on);
}

} // namespace

class TstSeriesContext : public QObject {
    Q_OBJECT
  private slots:
    void dates_go_both_ways() {
        QCOMPARE(ms(1970, 1, 1), 0.0);
        QCOMPARE(ms(2026, 10, 1), 1790812800000.0);
        QCOMPARE(series_date(1790812800000.0 + 3600000), QDate(2026, 10, 1)); // an hour into the day
        QCOMPARE(series_date(ms(1947, 1, 1)), QDate(1947, 1, 1));             // before the epoch
        QCOMPARE(series_date(-1), QDate(1969, 12, 31));
    }

    void cleans_and_orders() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const auto c = clean_series({{3, 30}, {1, 10}, {2, nan}, {nan, 5}, {1, 11}, {4, inf}, {3, 31}});
        QCOMPARE(c.size(), 2);
        QCOMPARE(c[0], QPointF(1, 11)); // the later of two values for one date
        QCOMPARE(c[1], QPointF(3, 31));
        QVERIFY(clean_series({}).isEmpty());
    }

    void reads_the_spacing() {
        QCOMPARE(pace_of_gap(usual_gap_days(yields(50))), SeriesPace::Daily);
        QCOMPARE(pace_of_gap(usual_gap_days(prices(30))), SeriesPace::Monthly);
        QCOMPARE(pace_of_gap(usual_gap_days(spaced({1, 2, 3, 4, 5}, QDate(2020, 1, 1), 3))), SeriesPace::Quarterly);
        QCOMPARE(pace_of_gap(usual_gap_days(spaced({1, 2, 3}, QDate(2020, 1, 1), 6))), SeriesPace::HalfYearly);
        QCOMPARE(pace_of_gap(usual_gap_days(spaced({1, 2, 3}, QDate(2020, 12, 31), 12))), SeriesPace::Yearly);
        QCOMPARE(pace_of_gap(7), SeriesPace::Weekly);
        QCOMPARE(pace_of_gap(45), SeriesPace::Unknown); // rate decisions
        QCOMPARE(pace_of_gap(1826), SeriesPace::Unknown);
        QVERIFY(std::isnan(usual_gap_days({{0, 1}})));
        QCOMPARE(pace_of_gap(usual_gap_days({})), SeriesPace::Unknown);
    }

    void finds_the_period_a_year_before() {
        // February to April 2024 against 2023, where March is missing.
        const QVector<QPointF> months{{ms(2023, 2, 1), 1}, {ms(2023, 4, 1), 2}, {ms(2024, 2, 1), 3},
                                      {ms(2024, 3, 1), 4}, {ms(2024, 4, 1), 5}};
        QCOMPARE(earlier_index(months, 12, 30), (QVector<int>{-1, -1, 0, -1, 1}));
        // Month ends: 28 February against 29 February, 31 May against 28 February three months before.
        const QVector<QPointF> ends{{ms(2024, 2, 29), 1}, {ms(2025, 2, 28), 2}, {ms(2025, 5, 31), 3}};
        QCOMPARE(earlier_index(ends, 12, 30), (QVector<int>{-1, 0, -1}));
        QCOMPARE(earlier_index(ends, 3, 30), (QVector<int>{-1, -1, 1}));
        // Daily: the last day before a holiday week, but nothing across a gap of three weeks.
        const QVector<QPointF> days{{ms(2023, 9, 28), 1}, {ms(2023, 10, 9), 2}, {ms(2024, 10, 7), 3}, {ms(2024, 10, 8), 4}};
        QCOMPARE(earlier_index(days, 12, 1), (QVector<int>{-1, -1, 0, 0}));
        const QVector<QPointF> hole{{ms(2023, 9, 10), 1}, {ms(2024, 10, 7), 2}};
        QCOMPARE(earlier_index(hole, 12, 1), (QVector<int>{-1, -1}));
        // Yearly data with a missing year has no year before it.
        const QVector<QPointF> years{{ms(2019, 1, 1), 1}, {ms(2021, 1, 1), 2}, {ms(2022, 1, 1), 3}};
        QCOMPARE(earlier_index(years, 12, 365), (QVector<int>{-1, -1, 1}));
        // Bars stamped at the close find the same day, not the day before.
        const double close = 14.5 * 3600000;
        const QVector<QPointF> bars{{ms(2024, 5, 2) + close, 1}, {ms(2024, 5, 3) + close, 2}, {ms(2025, 5, 3) + close, 3}};
        QCOMPARE(earlier_index(bars, 12, 1).last(), 1);
        QVERIFY(earlier_index({}, 12, 30).isEmpty());
        QCOMPARE(earlier_index(years, 12, kNoStat), (QVector<int>{-1, -1, -1}));
    }

    void reads_what_the_source_says_about_the_season() {
        for (const char* s : {"Seasonally Adjusted", "Seasonally Adjusted Annual Rate", "SA", "SAAR", "Calendar and seasonally adjusted",
                              "Seasonally adjusted data, not calendar adjusted data", "Trend-cycle data", "(Seas) Unemployment Rate"})
            QVERIFY2(adjustment_from_text(QString::fromLatin1(s)) == SeasonAdjustment::Adjusted, s);
        for (const char* s : {"Not Seasonally Adjusted", "NSA", "not  seasonally adjusted", "Unadjusted data", "Non-adjusted",
                              "Neither seasonally nor working day adjusted", "Calendar adjusted data", "(Unadj) Employment Level",
                              "Calendar adjusted data, not seasonally adjusted data"})
            QVERIFY2(adjustment_from_text(QString::fromLatin1(s)) == SeasonAdjustment::NotAdjusted, s);
        for (const char* s : {"", "  ", "Adjusted for inflation", "Saudi Arabia", "Index"})
            QVERIFY2(adjustment_from_text(QString::fromLatin1(s)) == SeasonAdjustment::Unknown, s);
    }

    void changes_fit_the_kind() {
        const QVector<QPointF> up = spaced({1, 2, 3}, QDate(2020, 1, 1), 12);
        QCOMPARE(change_unit(up, SeriesKind::Level), ChangeIn::Percent);
        QCOMPARE(change_unit(up, SeriesKind::Percent), ChangeIn::Points);
        QCOMPARE(change_unit(up, SeriesKind::BasisPoints), ChangeIn::BasisPoints);
        QCOMPARE(change_unit(up, SeriesKind::Points), ChangeIn::OwnUnit);
        // A balance crosses zero; a start from zero long ago does not matter.
        QCOMPARE(change_unit(spaced({3, -1, 2}, QDate(2020, 1, 1), 12), SeriesKind::Level), ChangeIn::OwnUnit);
        QCOMPARE(change_unit(spaced({0, 1, 2}, QDate(1990, 1, 1), 120), SeriesKind::Level), ChangeIn::Percent);
        NEAR(change_between(80, 100, ChangeIn::Percent), 25, 1e-12);
        NEAR(change_between(4.5, 4.25, ChangeIn::Points), -0.25, 1e-12);
        NEAR(change_between(-3, 2, ChangeIn::OwnUnit), 5, 1e-12);
        QVERIFY(std::isnan(change_between(0, 5, ChangeIn::Percent)));
        QVERIFY(std::isnan(change_between(-1, 5, ChangeIn::Percent)));
        QVERIFY(std::isnan(change_between(kNoStat, 5, ChangeIn::Points)));
    }

    void turning_points_by_hand() {
        const auto at = [](const QVector<double>& v) {
            QVector<QPointF> p;
            for (int i = 0; i < v.size(); ++i)
                p.append({double(i), v[i]});
            return p;
        };
        const auto path = at({0, 3, 1, 4, 10, 8.5, 9.5, 5, 2, 4, 3, 7, 7, 6, 4.5});
        TurningPoint open;
        auto t = turning_points(path, 3, &open);
        QCOMPARE(t.size(), 2);
        QCOMPARE(t[0].x, 4.0);
        QCOMPARE(t[0].value, 10.0);
        QVERIFY(t[0].high);
        QCOMPARE(t[1].x, 8.0);
        QVERIFY(!t[1].high);
        QCOMPARE(open.x, 12.0); // the last day of the plateau
        QVERIFY(open.high);
        t = turning_points(path, 2.5, &open); // now 7 → 4.5 is a turn as well
        QCOMPARE(t.size(), 3);
        QCOMPARE(t[2].x, 12.0);
        QCOMPARE(open.value, 4.5);
        QVERIFY(!open.high);
        // The first value is no peak: nobody knows what came before it.
        t = turning_points(at({10, 5, 1, 6}), 3);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].value, 1.0);
        // Nor is a dip on the way from the start: nothing had fallen to it.
        t = turning_points(at({4, 3.9, 6, 9, 5}), 3);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].value, 9.0);
        QVERIFY(turning_points(at({1, 2, 3, 4, 5}), 1).isEmpty());
        QVERIFY(turning_points(at({2, 2, 2, 2}), 0).isEmpty());
        QVERIFY(turning_points(at({1, 9, 1}), kNoStat).isEmpty());
        QVERIFY(turning_points(at({1, 9}), 1).isEmpty());
        QVERIFY(turning_points({}, 1, &open).isEmpty());
        QVERIFY(std::isnan(open.x));
    }

    void standing_against_windows() {
        const SeriesContext c = series_context(series(prices(), SeriesKind::Level, SeasonAdjustment::Adjusted), ms(2026, 12, 28));
        QCOMPARE(c.observations, 322);
        QCOMPARE(c.pace, SeriesPace::Monthly);
        QCOMPARE(c.change_in, ChangeIn::Percent);
        NEAR(c.latest, 194.237601445852, 1e-9);
        QCOMPARE(c.level.windows.size(), 5);
        compare_standing(c.level.window(1), 12, 95.8333333333, 1.1860680635, 1.0147464545,
                         {191.6771563311, 192.1203486315, 193.0150042513, 194.0407771189, 194.2084808304}, 191.5626564025,
                         QDate(2025, 11, 1), 194.2376014459, QDate(2026, 10, 1));
        compare_standing(c.level.window(10), 120, 99.5833333333, 1.6823576387, 12.6891207651,
                         {155.0093015301, 161.6231518410, 172.8654584320, 184.0799932396, 192.9795753431}, 152.6477669956,
                         QDate(2016, 11, 1), 194.2376014459, QDate(2026, 10, 1));
        NEAR(c.year.latest, 1.707825168651, 1e-9);
        QCOMPARE(c.year.points.size(), 310);
        compare_standing(c.year.window(3), 36, 1.3888888889, -2.8073124792, 0.2874308145,
                         {2.1156198048, 2.3208678303, 2.5155470522, 2.6909592706, 2.9885459818}, 1.7078251687,
                         QDate(2026, 10, 1), 3.0337640802, QDate(2025, 1, 1));
        compare_standing(c.year.window(0), 310, 1.4516129032, -1.8344170763, 0.4463731436,
                         {1.8594258070, 2.2033867936, 2.4803593583, 2.8307485426, 3.2969385739}, 1.5834006632,
                         QDate(2007, 12, 1), 3.5352771206, QDate(2009, 2, 1));
        // The index has risen in every month: its level says nothing, its change does.
        NEAR(c.drift, 1, 1e-12);
        QVERIFY(c.lead_with_change);
        QVERIFY(std::isnan(c.level.last_as_high));
        QCOMPARE(series_date(c.level.last_as_low), QDate(2026, 9, 1));
        QCOMPARE(series_date(c.year.last_as_low), QDate(2018, 2, 1));
    }

    void standing_of_a_daily_rate() {
        const SeriesContext c = series_context(series(yields(), SeriesKind::Percent), ms(2025, 5, 3));
        QCOMPARE(c.pace, SeriesPace::Daily);
        QCOMPARE(c.change_in, ChangeIn::Points);
        QVERIFY(!c.lead_with_change); // a rate is read as it stands
        compare_standing(c.level.window(1), 261, 1.7241379310, -1.4924691883, 0.4095393052,
                         {2.7399050585, 2.9658622850, 3.2809108306, 3.6706170941, 4.0047692268}, 2.6605444170,
                         QDate(2025, 4, 30), 4.0814929797, QDate(2024, 5, 8));
        compare_standing(c.level.window(0), 4000, 12.6625, -1.3747951616, 1.0387402190,
                         {2.5395824408, 3.1248555085, 4.2669551915, 5.1456102289, 5.4820253433}, 2.4564634490,
                         QDate(2020, 1, 15), 5.5493701932, QDate(2011, 6, 3));
        NEAR(c.year.latest, -1.418307087553, 1e-9);
        QCOMPARE(c.year.points.size(), 3741);
        NEAR(c.year.window(10)->rank, 15.6513409962, 1e-8);
        // The rate has turned at every crest and trough of its cycle, and nowhere else.
        const QVector<TurningPoint>& turns = c.level.window(0)->turns;
        QCOMPARE(turns.size(), 5);
        for (int i = 0; i < turns.size(); ++i) {
            QCOMPARE(turns[i].high, i % 2 == 0);
            QVERIFY(turns[i].high ? turns[i].value > 5.4 : turns[i].value < 2.6);
        }
    }

    void windows_need_enough_observations() {
        const auto windows = [](int n, int months) {
            QVector<double> v;
            for (int i = 0; i < n; ++i)
                v.append(10 + i % 3);
            QVector<int> years;
            for (const SeriesStanding& s : series_context(series(spaced(v, QDate(1990, 1, 1), months)), kNoStat).level.windows)
                years.append(s.years);
            return years;
        };
        QCOMPARE(windows(7, 12), QVector<int>{});
        QCOMPARE(windows(8, 12), QVector<int>{0});
        QCOMPARE(windows(30, 12), (QVector<int>{10, 0})); // ten yearly values, five are too few
        QCOMPARE(windows(48, 3), (QVector<int>{3, 5, 10, 0}));
        QCOMPARE(windows(120, 1), (QVector<int>{1, 3, 5, 0})); // the ten years are all there is
        QCOMPARE(windows(20, 1), (QVector<int>{1, 0}));
    }

    void the_last_time_it_was_there() {
        const SeriesContext c = series_context(series(spaced({5, 9, 7, 3, 4, 6, 8}, QDate(2026, 1, 1), 1)), kNoStat);
        QCOMPARE(series_date(c.level.last_as_high), QDate(2026, 2, 1));
        QCOMPARE(series_date(c.level.last_as_low), QDate(2026, 6, 1));
        QVERIFY(c.level.headline() == nullptr); // seven values are no history
        QVERIFY(std::isnan(c.year.latest));
    }

    void heading_of_an_adjusted_index() {
        const SeriesContext c = series_context(series(prices(), SeriesKind::Level, SeasonAdjustment::Adjusted), kNoStat);
        QCOMPARE(c.heading.basis, SeriesHeading::Basis::ShortPace);
        QVERIFY(c.heading.annualised);
        NEAR(c.heading.recent, 0.117325887927, 1e-9);
        NEAR(c.heading.recent_yearly, 0.470130119752, 1e-9);
        NEAR(c.heading.year, 1.707825168651, 1e-9);
        NEAR(c.heading.gap, -1.237695048900, 1e-9);
        NEAR(c.heading.usual_gap, 0.471854402701, 1e-9);
        QCOMPARE(c.heading.samples, 309);
        QVERIFY(c.heading.notable());
        QCOMPARE(c.season.verdict, SeriesSeason::Verdict::NotTested);
    }

    void heading_of_data_with_a_season() {
        const SeriesContext c = series_context(series(sales()), kNoStat);
        QCOMPARE(c.heading.basis, SeriesHeading::Basis::YearlyShift); // three months would tell the calendar
        QVERIFY(!c.heading.annualised);
        NEAR(c.heading.year, 3.653661623378, 1e-8);
        NEAR(c.heading.year_earlier, 2.796904885904, 1e-8);
        NEAR(c.heading.gap, 0.856756737474, 1e-8);
        NEAR(c.heading.usual_gap, 0.886319237343, 1e-8);
        QCOMPARE(c.heading.samples, 306);
        QVERIFY(!c.heading.notable());
        // Three years are too few to test for a season: unlabelled monthly data is treated as if it had one.
        QCOMPARE(series_context(series(sales(36)), kNoStat).heading.basis, SeriesHeading::Basis::YearlyShift);
        QCOMPARE(series_context(series(prices()), kNoStat).heading.basis, SeriesHeading::Basis::ShortPace); // tested: none
    }

    void heading_of_a_rate_and_of_yearly_values() {
        const SeriesContext r = series_context(series(yields(), SeriesKind::Percent, SeasonAdjustment::NotAdjusted), kNoStat);
        QCOMPARE(r.heading.basis, SeriesHeading::Basis::ShortPace); // the label alone makes no season
        QVERIFY(!r.heading.annualised);
        NEAR(r.heading.recent, -0.259115880462, 1e-9);
        NEAR(r.heading.recent_yearly, 4 * -0.259115880462, 1e-9);
        NEAR(r.heading.gap, 0.381843565704, 1e-9);
        NEAR(r.heading.usual_gap, 0.435265491036, 1e-9);
        QCOMPARE(r.heading.samples, 3740);
        // 100, 110, 121, 127.05: growth of 10, 10 and 5 percent.
        const SeriesContext y = series_context(series(spaced({100, 110, 121, 127.05}, QDate(2020, 1, 1), 12)), kNoStat);
        QCOMPARE(y.heading.basis, SeriesHeading::Basis::YearlyShift);
        QCOMPARE(y.heading.months, 12);
        NEAR(y.heading.year, 5, 1e-9);
        NEAR(y.heading.year_earlier, 10, 1e-9);
        NEAR(y.heading.gap, -5, 1e-9);
        QVERIFY(!y.heading.notable()); // one earlier gap is no yardstick
    }

    void chi_square_tail_matches_scipy() {
        NEAR(chi_square_tail(0.5, 1), 0.479500122186953, 1e-13);
        NEAR(chi_square_tail(3.84145882069412, 1), 0.05, 1e-13);
        NEAR(chi_square_tail(5.99146454710798, 2), 0.05, 1e-13);
        NEAR(chi_square_tail(7.8, 3), 0.0503310978598533, 1e-13);
        NEAR(chi_square_tail(9.2, 4), 0.0562902801699481, 1e-13);
        NEAR(chi_square_tail(19.6751375726825, 11), 0.05, 1e-13);
        NEAR(chi_square_tail(30, 7), 9.49597250813418e-05, 1e-16);
        NEAR(chi_square_tail(60, 11) / 9.27216150283645e-09, 1, 1e-10);
        NEAR(chi_square_tail(250, 11) / 2.79395048649137e-47, 1, 1e-9);
        NEAR(chi_square_tail(0.001, 3), 0.999991592080942, 1e-13);
        QCOMPARE(chi_square_tail(0, 5), 1.0);
        QCOMPARE(chi_square_tail(-3, 5), 1.0);
        QVERIFY(std::isnan(chi_square_tail(1, 0)));
        QVERIFY(std::isnan(chi_square_tail(kNoStat, 3)));
    }

    void season_is_found_where_there_is_one() {
        const SeriesSeason s = find_season(sales(), 30.4, ChangeIn::Percent, SeasonAdjustment::Unknown);
        QCOMPARE(s.verdict, SeriesSeason::Verdict::Present);
        QCOMPARE(s.parts, 12);
        QCOMPARE(s.changes, 240); // the last twenty years
        QCOMPARE(s.years, 20);
        NEAR(s.chance / 3.620733e-42, 1, 1e-6);
        NEAR(s.explained, 0.9409512630, 1e-9);
        QCOMPARE(s.latest_slot, 9); // October, so November is next
        QCOMPARE(s.next_slot, 10);
        const Effect& january = s.by_slot[0];
        QCOMPARE(january.n, 20);
        QCOMPARE(january.up, 0);
        NEAR(january.median, -24.5632359849, 1e-8);
        NEAR(january.mean, -24.7981147860, 1e-8);
        NEAR(january.t, -173.04324335, 1e-6);
        QCOMPARE(s.by_slot[3].up, 8);
        NEAR(s.by_slot[3].t, -0.36877860, 1e-7);
        NEAR(s.by_slot[11].median, 14.3617379267, 1e-8);
    }

    void season_of_quarters() {
        // The last month of each quarter; the running quarter ends in October.
        QVector<QPointF> q;
        const QVector<QPointF> m = sales();
        for (int i = 0; i < m.size(); ++i) {
            const QDate d = series_date(m[i].x());
            if (d.month() % 3 == 0 || i == m.size() - 1)
                q.append({series_ms(QDate(d.year(), (d.month() - 1) / 3 * 3 + 1, 1)), m[i].y()});
        }
        QCOMPARE(q.size(), 108);
        const SeriesSeason s = find_season(q, 92, ChangeIn::Percent, SeasonAdjustment::NotAdjusted);
        QCOMPARE(s.verdict, SeriesSeason::Verdict::Present);
        QCOMPARE(s.parts, 4);
        QCOMPARE(s.changes, 80);
        NEAR(s.chance / 6.379745e-16, 1, 1e-6);
        NEAR(s.explained, 0.9322831384, 1e-9);
        NEAR(s.by_slot[3].median, 23.6805977797, 1e-8);
        NEAR(s.by_slot[3].t, 20.97167810, 1e-6);
        QCOMPARE(s.next_slot, 0);
    }

    void no_season_where_there_is_none() {
        const SeriesSeason s = find_season(prices(), 30.4, ChangeIn::Percent, SeasonAdjustment::Unknown);
        QCOMPARE(s.verdict, SeriesSeason::Verdict::None);
        NEAR(s.chance, 0.6371616, 1e-6);
        QCOMPARE(s.explained, 0.0);
        QCOMPARE(find_season(sales(), 30.4, ChangeIn::Percent, SeasonAdjustment::Adjusted).verdict,
                 SeriesSeason::Verdict::NotTested);
        // Daily data is folded into months; 2 May 2025 is no month's last value.
        const SeriesSeason d = find_season(yields(), 1, ChangeIn::Points, SeasonAdjustment::Unknown);
        QCOMPARE(d.verdict, SeriesSeason::Verdict::None);
        QCOMPARE(d.changes, 183);
        NEAR(d.chance, 0.9999216583, 1e-9);
        QCOMPARE(d.latest_slot, 3);
        QCOMPARE(d.next_slot, 4);
        // Quarter-point steps: many changes are equal, which the test corrects for.
        Noise noise{5};
        QVector<double> policy;
        double level = 5;
        for (int i = 0; i < 120; ++i)
            policy.append(level += std::nearbyint(noise.next() * 2) / 4);
        NEAR(find_season(spaced(policy, QDate(2015, 1, 1), 1), 30.4, ChangeIn::Points, SeasonAdjustment::Unknown).chance,
             0.5111340178, 1e-9);
    }

    void season_needs_five_years_and_movement() {
        QCOMPARE(find_season(sales(60), 30.4, ChangeIn::Percent, SeasonAdjustment::Unknown).verdict, SeriesSeason::Verdict::Present);
        const SeriesSeason s = find_season(sales(36), 30.4, ChangeIn::Percent, SeasonAdjustment::Unknown);
        QCOMPARE(s.verdict, SeriesSeason::Verdict::TooShort);
        QCOMPARE(s.years, 3);
        QCOMPARE(find_season(spaced(QVector<double>(200, 4.0), QDate(2005, 1, 1), 1), 30.4, ChangeIn::Points,
                             SeasonAdjustment::Unknown)
                     .verdict,
                 SeriesSeason::Verdict::None);
        QCOMPARE(find_season(spaced({1, 2, 3, 4, 5, 6}, QDate(2000, 1, 1), 12), 365, ChangeIn::Percent,
                             SeasonAdjustment::Unknown)
                     .verdict,
                 SeriesSeason::Verdict::NotTested);
        QCOMPARE(find_season({}, 30, ChangeIn::Percent, SeasonAdjustment::Unknown).verdict, SeriesSeason::Verdict::NotTested);
        QCOMPARE(find_season({{0, 1}}, kNoStat, ChangeIn::Percent, SeasonAdjustment::Unknown).verdict,
                 SeriesSeason::Verdict::NotTested);
    }

    void the_last_step() {
        const SeriesStep s = series_context(series(sales()), kNoStat).step;
        QVERIFY(s.same_slot); // October against other Octobers
        NEAR(s.change, 2.558021239771, 1e-8);
        NEAR(s.usual, 2.237962520720, 1e-8);
        NEAR(s.surprise, 0.320058719051, 1e-8);
        NEAR(s.rank, 28.3333333333, 1e-8);
        QCOMPARE(s.samples, 240);
        QCOMPARE(s.unusual_from, 95.0);
        QVERIFY(!s.unusual());

        const SeriesStep r = series_context(series(yields(), SeriesKind::Percent), kNoStat).step;
        QVERIFY(!r.same_slot);
        NEAR(r.change, -0.028711726285, 1e-9);
        NEAR(r.usual, 0.000406054793, 1e-9);
        NEAR(r.rank, 48.5626676888, 1e-8);
        QCOMPARE(r.samples, 2609);
        NEAR(r.unusual_from, 99.6, 1e-9); // of 260 steps a year one in twenty is nothing special

        // September is missing, so October has no step of one month.
        QVector<QPointF> hole = prices();
        hole.remove(hole.size() - 2);
        QVERIFY(std::isnan(series_context(series(hole), kNoStat).step.change));
        // A jump of a third after twenty years of steps below half a percent.
        QVector<QPointF> jump = prices();
        jump.last().ry() *= 1.33;
        const SeriesContext j = series_context(series(jump, SeriesKind::Level, SeasonAdjustment::Adjusted), kNoStat);
        QCOMPARE(j.step.rank, 100.0);
        QVERIFY(j.step.unusual());
        QVERIFY(find(context_facts(j), Kind::UnusualStep));
    }

    void projections_are_kept_apart() {
        ContextSeries s = series(spaced({100, 102, 104, 106, 108, 110}, QDate(2023, 1, 1), 12), SeriesKind::Level);
        s.projected_from = ms(2027, 1, 1);
        SeriesContext c = series_context(s, ms(2026, 12, 28));
        QCOMPARE(c.observations, 4);
        QCOMPARE(c.latest, 106.0);
        QCOMPARE(c.ahead.size(), 2);
        // Without that note, what is dated after today is still not the latest value; tomorrow's date is,
        // because it is already tomorrow in Tokyo.
        s.projected_from = kNoStat;
        c = series_context(s, ms(2026, 12, 28));
        QCOMPARE(c.observations, 4);
        QCOMPARE(series_context(series({{ms(2026, 12, 28), 1}, {ms(2026, 12, 29), 2}, {ms(2026, 12, 31), 3}}),
                                ms(2026, 12, 28) + 20 * 3600000)
                     .latest,
                 2.0);
        // Nothing but projections.
        s.projected_from = ms(2000, 1, 1);
        c = series_context(s, ms(2026, 12, 28));
        QVERIFY(!c.usable());
        QCOMPARE(c.ahead.size(), 6);
        QVERIFY(context_facts(c).isEmpty());
    }

    void knows_when_a_series_has_stopped() {
        const double now = ms(2026, 12, 28);
        SeriesContext c = series_context(series(prices()), now);
        QCOMPARE(c.days_old, 57.0); // October ended on 1 November
        QVERIFY(!c.overdue);
        QVERIFY(series_context(series(prices(315)), now).overdue); // March 2026
        // A month given by its last day ends with it.
        QVector<QPointF> ends;
        for (int i = 0; i < 24; ++i) {
            const QDate first = QDate(2024, 11, 1).addMonths(i);
            ends.append({series_ms(first.addDays(first.daysInMonth() - 1)), 1.0 + i});
        }
        QCOMPARE(series_context(series(ends), now).days_old, 57.0);
        // Yearly figures of 2024 are two years old and still normal, those of 2022 are not.
        QVERIFY(!series_context(series(spaced({1, 2, 3}, QDate(2022, 1, 1), 12)), now).overdue);
        QVERIFY(series_context(series(spaced({1, 2, 3}, QDate(2020, 1, 1), 12)), now).overdue);
        // Rate decisions come when they come.
        c = series_context(series({{ms(2020, 1, 1), 1}, {ms(2020, 2, 20), 2}, {ms(2020, 5, 30), 3}}), now);
        QCOMPARE(c.pace, SeriesPace::Unknown);
        QVERIFY(!c.overdue);
        QVERIFY(std::isnan(series_context(series(prices()), kNoStat).days_old));
    }

    void says_what_stands_out() {
        // Consumer prices at their slowest since 2018.
        auto facts = context_facts(
            series_context(series(prices(), SeriesKind::Level, SeasonAdjustment::Adjusted), ms(2026, 12, 28)));
        const ContextFact* low = find(facts, Kind::Low);
        QVERIFY(low);
        QCOMPARE(facts.first().kind, Kind::Low);
        NEAR(low->a, 1.25, 1e-9);
        QCOMPARE(low->years, 10);
        QCOMPARE(low->n, 120);
        QCOMPARE(series_date(low->x), QDate(2018, 2, 1));
        NEAR(low->value, 1.707825168651, 1e-9); // the change on the year, not the level
        const ContextFact* pace = find(facts, Kind::Speeding);
        QVERIFY(pace);
        QVERIFY(pace->value < 0);
        QVERIFY(!find(facts, Kind::High));
        QVERIFY(!find(facts, Kind::Middle));
        QVERIFY(!find(facts, Kind::NoSeason)); // adjusted data is not tested
        for (int i = 1; i < facts.size(); ++i)
            QVERIFY(facts[i - 1].weight >= facts[i].weight);

        facts = context_facts(series_context(series(sales()), ms(2026, 12, 28)));
        QVERIFY(find(facts, Kind::Middle));
        const ContextFact* season = find(facts, Kind::SeasonAhead);
        QVERIFY(season);
        QCOMPARE(season->n, 10);
        NEAR(season->value, 5.5864476110, 1e-8);
        QVERIFY(!find(facts, Kind::Speeding));

        // High for a year, low for a decade: said once, in one sentence.
        QVector<double> v;
        for (int i = 0; i < 132; ++i)
            v.append(i < 116 ? 5 + 0.01 * (i % 7) : 1 + 0.1 * (i - 116));
        facts = context_facts(series_context(series(spaced(v, QDate(2016, 1, 1), 1), SeriesKind::Percent), kNoStat));
        const ContextFact* both = find(facts, Kind::HighNowLowLong);
        QVERIFY(both);
        QVERIFY(both->a >= 80);
        QVERIFY(both->b <= 20);
        QVERIFY(!find(facts, Kind::Low));
    }

    void says_so_when_there_is_too_little() {
        const auto facts = context_facts(series_context(series(spaced({1, 2, 3}, QDate(2024, 1, 1), 12)), ms(2026, 12, 28)));
        QCOMPARE(facts.size(), 1);
        QCOMPARE(facts.first().kind, Kind::TooFew);
        QCOMPARE(facts.first().n, 3);
        QVERIFY(context_facts(series_context(series({}), ms(2026, 12, 28))).isEmpty());
        const SeriesContext one = series_context(series({{ms(2026, 1, 1), 5}}), ms(2026, 12, 28));
        QCOMPARE(one.latest, 5.0);
        QVERIFY(one.usable());
        QVERIFY(std::isnan(one.gap_days));
        QVERIFY(std::isnan(one.step.change));
    }

    void odd_series_do_no_harm() {
        // Constant: no spread, no rank worth a word, no turn, no season.
        const SeriesContext flat = series_context(series(spaced(QVector<double>(150, 5.33), QDate(2014, 1, 1), 1),
                                                         SeriesKind::Percent), ms(2026, 7, 1));
        QVERIFY(std::isnan(flat.level.headline()->z));
        NEAR(flat.level.headline()->rank, 50, 1e-9);
        QVERIFY(flat.level.headline()->turns.isEmpty());
        QVERIFY(!flat.heading.notable());
        QVERIFY(!flat.step.unusual());
        // Huge, tiny and negative values.
        for (const double scale : {1e15, 1e-9, -1e6}) {
            QVector<QPointF> p = prices();
            for (QPointF& q : p)
                q.ry() *= scale;
            const SeriesContext c = series_context(series(p), ms(2026, 12, 28));
            QVERIFY(std::isfinite(c.level.headline()->rank));
            QVERIFY(std::isfinite(c.year.latest));
            if (scale > 0)
                NEAR(c.year.latest, 1.707825168651, 1e-8);
            else
                QCOMPARE(c.change_in, ChangeIn::OwnUnit);
        }
        // Backwards order gives the same answer.
        QVector<QPointF> back = prices();
        std::reverse(back.begin(), back.end());
        NEAR(series_context(series(back), kNoStat).level.window(3)->rank, 98.6111111111, 1e-8);
    }

    void twenty_thousand_days_are_quick() {
        const QVector<QPointF> long_series = yields(20000);
        QElapsedTimer timer;
        timer.start();
        const SeriesContext c = series_context(series(long_series, SeriesKind::Percent), kNoStat);
        const qint64 took = timer.elapsed();
        QCOMPARE(c.observations, 20000);
        QCOMPARE(c.level.windows.size(), 5);
        QVERIFY2(took < 400, qPrintable(QStringLiteral("%1 ms").arg(took)));
    }
};

QTEST_APPLESS_MAIN(TstSeriesContext)
#include "tst_series_context.moc"

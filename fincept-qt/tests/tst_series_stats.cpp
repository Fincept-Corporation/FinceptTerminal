// SeriesStats: every statistic against a value worked out independently (by hand, or with numpy /
// scipy where noted), plus the edges: empty, too short, missing values, a series that does not move.

#include "services/analytics/SeriesStats.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;

namespace {
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
}

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

class TstSeriesStats : public QObject {
    Q_OBJECT
  private slots:
    void log_gamma_against_known_values() {
        // From Python's math.lgamma.
        NEAR(log_gamma(0.1), 2.2527126517342055, 1e-13);
        NEAR(log_gamma(0.5), 0.5723649429247004, 1e-13); // ln of the root of pi
        NEAR(log_gamma(1), 0, 1e-13);
        NEAR(log_gamma(2), 0, 1e-13);
        NEAR(log_gamma(3.7), 1.4280723266653883, 1e-13);
        NEAR(log_gamma(100.5), 361.4355404677776, 1e-10);
        NEAR(log_gamma(1e6), 12815504.569147611, 1e-6);
    }

    void sample_basics() {
        const QVector<double> v{4, kNan, 1, 3, 2};
        NEAR(mean(v), 2.5, 1e-15);
        NEAR(stdev(v), 1.2909944487358056, 1e-14);
        NEAR(median(v), 2.5, 1e-15);
        NEAR(quantile(v, 0.0), 1, 0);
        NEAR(quantile(v, 1.0), 4, 0);
        NEAR(quantile(v, 0.1), 1.3, 1e-14); // numpy.quantile([1,2,3,4], 0.1)
        QVERIFY(std::isnan(mean({})));
        QVERIFY(std::isnan(mean({kNan})));
        QVERIFY(std::isnan(stdev({5})));
        QVERIFY(std::isnan(quantile({}, 0.5)));
    }

    void rank_counts_ties_half() {
        NEAR(percentile_rank({1, 2, 3, 4}, 2.5), 50, 1e-12);
        NEAR(percentile_rank({1, 2, 2, 3}, 2), 50, 1e-12);
        NEAR(percentile_rank({1, 2, 3}, 9), 100, 1e-12);
        NEAR(percentile_rank({1, 2, 3}, 0), 0, 1e-12);
        QVERIFY(std::isnan(percentile_rank({}, 1)));
        QVERIFY(std::isnan(percentile_rank({1, 2}, kNan)));
        QVERIFY(std::isnan(zscore({3, 3, 3}, 3)));
        NEAR(zscore({1, 2, 3}, 4), 2, 1e-12);
    }

    void moments_match_excel() {
        // Excel's documented example for SKEW and KURT: 3,4,5,2,3,4,5,6,4,7.
        const Moments m = moments({3, 4, 5, 2, 3, 4, 5, 6, 4, 7});
        QCOMPARE(m.n, 10);
        NEAR(m.skew, 0.3595430714067974, 1e-12);
        NEAR(m.excess_kurt, -0.15179963720841627, 1e-12);
        QVERIFY(std::isnan(moments({1, 1, 1, 1}).skew));
        QVERIFY(std::isnan(moments({1, 2}).skew));
    }

    void returns_keep_the_index() {
        const QVector<double> r = simple_returns({100, 110, kNan, 99, 0, 50});
        QCOMPARE(r.size(), 6);
        QVERIFY(std::isnan(r[0]));
        NEAR(r[1], 0.10, 1e-15);
        QVERIFY(std::isnan(r[2]));
        QVERIFY(std::isnan(r[3])); // the day before is missing: no return is made up across the gap
        QVERIFY(std::isnan(r[4]));
        QVERIFY(std::isnan(r[5]));
        NEAR(log_returns({100, 110})[1], std::log(1.1), 1e-15);
    }

    void tail_risk_reads_the_sample() {
        QVector<double> r;
        for (int i = 1; i <= 100; ++i)
            r << (i - 50) / 1000.0; // −0.049 … 0.050
        const TailRisk t = tail_risk(r);
        QCOMPARE(t.n, 100);
        NEAR(t.q05, -0.04405, 1e-12); // numpy.quantile(…, 0.05)
        NEAR(t.es05, -0.047, 1e-12);  // mean of −0.049 … −0.045
        NEAR(t.q01, -0.04801, 1e-12);
        NEAR(t.es01, -0.049, 1e-12);
        NEAR(t.worst, -0.049, 0);
        NEAR(t.best, 0.050, 0);
        QCOMPARE(t.beyond_3sd, 0);
        NEAR(t.tail_ratio, 0.048 / 0.047, 1e-12);
        QCOMPARE(tail_risk(QVector<double>(19, 0.01)).n, 0);
        QVERIFY(std::isnan(tail_risk(r.mid(0, 50)).q01)); // one in 100 cannot be read off 50 days
    }

    void drawdowns_have_dates() {
        //                       0    1    2   3   4    5    6    7   8
        const QVector<double> v{100, 120, 90, 96, 120, 130, 117, kNan, 125};
        const auto e = drawdown_episodes(v);
        QCOMPARE(e.size(), 2);
        QCOMPARE(e[0].peak, 1);
        QCOMPARE(e[0].trough, 2);
        QCOMPARE(e[0].recovery, 4); // back AT the high counts
        NEAR(e[0].depth, -0.25, 1e-15);
        QCOMPARE(e[1].peak, 5);
        QCOMPARE(e[1].trough, 6);
        QVERIFY(e[1].open());
        NEAR(e[1].depth, -0.1, 1e-15);
        QCOMPARE(drawdown_episodes(v, 0.2).size(), 1);
        QVERIFY(drawdown_episodes({1, 2, 3}).isEmpty());
        QVERIFY(drawdown_episodes({}).isEmpty());
        // A flat stretch at the high: the fall starts on its last day.
        QCOMPARE(drawdown_episodes({10, 10, 10, 9})[0].peak, 2);
        const QVector<double> u = underwater(v);
        NEAR(u[3], -0.2, 1e-15);
        QVERIFY(std::isnan(u[7]));
        NEAR(u[8], 125.0 / 130 - 1, 1e-15);
    }

    void rolling_waits_for_a_full_window() {
        const QVector<double> v{1, 2, 3, 4, 5};
        const QVector<double> m = rolling_mean(v, 3);
        QVERIFY(std::isnan(m[1]));
        NEAR(m[2], 2, 1e-15);
        NEAR(m[4], 4, 1e-15);
        NEAR(rolling_stdev(v, 3)[4], 1, 1e-15);
        // One of five missing is tolerated, two are not.
        QVERIFY(std::isfinite(rolling_mean({1, kNan, 3, 4, 5}, 5)[4]));
        QVERIFY(std::isnan(rolling_mean({1, kNan, 3, kNan, 5}, 5)[4]));
        NEAR(rolling_rank({5, 1, 2, 3, 4}, 5)[4], 70, 1e-12); // three below, itself counted half
        const QVector<double> b{2, 4, 6, 8, 10};
        NEAR(rolling_beta(b, v, 4)[4], 2, 1e-12);
        NEAR(rolling_correlation(b, v, 4)[4], 1, 1e-12);
        QVERIFY(std::isnan(rolling_beta(v, {1, 1, 1, 1, 1}, 4)[4]));
    }

    void correlation_structure() {
        const QVector<double> a{1, 2, 3, 4, 5, 6};
        const QVector<double> b{2, 1, 4, 3, 6, 5};
        NEAR(correlation(a, b, 3), 0.8285714285714286, 1e-12); // numpy.corrcoef
        QVERIFY(std::isnan(correlation(a, b)));                // fewer than 20 pairs
        NEAR(correlation({1, kNan, 3, 4}, {1, 5, 3, 4}, 3), 1, 1e-12);
        const QVector<QVector<double>> one{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const QVector<QVector<double>> none{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        NEAR(effective_count(one), 1, 1e-9);
        NEAR(effective_count(none), 3, 1e-9);
        NEAR(first_factor_share(one), 1, 1e-9);
        NEAR(first_factor_share(none), 1.0 / 3, 1e-9);
        // Eigenvalues of [[1,.5],[.5,1]] are 1.5 and 0.5.
        const QVector<QVector<double>> half{{1, 0.5}, {0.5, 1}};
        NEAR(first_factor_share(half), 0.75, 1e-12);
        NEAR(effective_count(half), std::exp(-(0.75 * std::log(0.75) + 0.25 * std::log(0.25))), 1e-12);
        NEAR(average_correlation(half), 0.5, 1e-15);
        QVERIFY(std::isnan(effective_count({{1, kNan}, {kNan, 1}})));
        // What chance alone shows is evened out, a pair that is nearly the same stays one (numpy).
        const QVector<QVector<double>> pair{{1, 0.97, 0, 0}, {0.97, 1, 0, 0}, {0, 0, 1, 0.1}, {0, 0, 0.1, 1}};
        NEAR(effective_count(pair), 2.933387334462021, 1e-9);
        NEAR(effective_count(pair, 700), 2.933387334462020, 1e-9);
        NEAR(effective_count(pair, 30), 2.940742279621083, 1e-9);
        NEAR(effective_count(pair, 3), 4, 1e-9); // three values each: no likeness can be told from chance
        QVERIFY(std::isnan(average_correlation({{1}})));
        const auto m = correlation_matrix({a, b, {7, 7, 7, 7, 7, 7}}, 3);
        NEAR(m[0][1], m[1][0], 0);
        NEAR(m[0][0], 1, 0);
        QVERIFY(std::isnan(m[2][2])); // it never moves: related to nothing, itself included
        QVERIFY(std::isnan(m[0][2]));
    }

    void line_through_points() {
        // scipy.stats.linregress([1,2,3,4,5],[2,4,5,4,5]): 0.6, 2.2, r² 0.6, t = 0.6 / 0.28284
        const LineFit f = line_fit({1, 2, 3, 4, 5}, {2, 4, 5, 4, 5});
        QCOMPARE(f.n, 5);
        NEAR(f.slope, 0.6, 1e-12);
        NEAR(f.intercept, 2.2, 1e-12);
        NEAR(f.r2, 0.6, 1e-12);
        NEAR(f.t, 2.1213203435596424, 1e-10);
        QVERIFY(std::isnan(line_fit({1, 1, 1}, {1, 2, 3}).slope));
        QVERIFY(std::isnan(line_fit({1, 2}, {1, 2}).slope));
    }

    void lead_lag_names_who_moves_first() {
        QVector<double> b;
        QVector<double> a;
        for (int i = 0; i < 80; ++i)
            b << std::sin(i * 0.7) + 0.3 * std::cos(i * 2.3);
        for (int i = 0; i < 80; ++i)
            a << (i >= 3 ? b[i - 3] : 0.0); // a repeats b three steps later
        const LeadLag l = lead_lag(a, b, 6);
        QCOMPARE(l.lag.size(), 13);
        QCOMPARE(l.best_lag, 3);
        NEAR(l.best, 1, 1e-9);
        QCOMPARE(l.pairs, 80);
        NEAR(l.noise, 2 / std::sqrt(80.0), 1e-12);
        QCOMPARE(lead_lag(b, a, 6).best_lag, -3);
        QVERIFY(std::isnan(lead_lag({1, 2, 3}, {1, 2, 3}, 2).best));
    }

    void cone_and_weighted_volatility() {
        QVector<double> r;
        for (int i = 0; i < 300; ++i)
            r << (i % 2 ? 0.01 : -0.01) * (i < 280 ? 1.0 : 3.0); // calm, then three times as wild
        const auto cone = volatility_cone(r, {10, 20, 290}, 252);
        QCOMPARE(cone.size(), 2); // 290 has too few windows
        QCOMPARE(cone[0].horizon, 10);
        QCOMPARE(cone[0].windows, 291);
        NEAR(cone[0].p50, std::sqrt(10.0 / 9) * 0.01 * std::sqrt(252.0), 1e-9);
        NEAR(cone[0].current, 3 * cone[0].p50, 1e-9);
        QVERIFY(cone[0].rank > 95);
        QVERIFY(volatility_cone({}, {10}, 252).isEmpty());
        NEAR(weighted_volatility(QVector<double>(50, 0.01), 20, 252), 0.01 * std::sqrt(252.0), 1e-12);
        QVERIFY(weighted_volatility(r, 5, 252) > 2 * weighted_volatility(r, 1000, 252));
        QVERIFY(std::isnan(weighted_volatility({0.01}, 5, 252)));
    }

    void sharpe_comes_with_its_error() {
        NEAR(normal_cdf(0), 0.5, 1e-15);
        NEAR(normal_cdf(1.6448536269514722), 0.95, 1e-12);
        // +2 % / −1 % in turn: mean 0.5 %, plain sd 1.5 %, no skew, kurtosis 1.
        QVector<double> r;
        for (int i = 0; i < 252; ++i)
            r << (i % 2 ? 0.02 : -0.01);
        const SharpeEvidence e = sharpe_evidence(r, 252);
        QCOMPARE(e.n, 252);
        NEAR(e.years, 1, 1e-12);
        const double s = 0.005 / (0.015 * std::sqrt(252.0 / 251));
        NEAR(e.sharpe, s * std::sqrt(252.0), 1e-9);
        NEAR(e.error, std::sqrt(252.0 / 251), 1e-9); // with kurtosis 1 and no skew the spread is 1
        NEAR(e.above_zero, normal_cdf(s * std::sqrt(251.0)), 1e-12);
        NEAR(e.years_needed, (1 + std::pow(1.6448536269514722 / s, 2)) / 252, 1e-12);
        for (double& x : r)
            x = -x;
        QVERIFY(std::isnan(sharpe_evidence(r, 252).years_needed));       // a losing record never gets there
        QCOMPARE(sharpe_evidence(QVector<double>(100, 0.01), 252).n, 0); // no variation, no ratio
        QCOMPARE(sharpe_evidence({0.01, 0.02}, 252).n, 0);
    }

    void effects_need_evidence() {
        QVector<double> r;
        for (int i = 0; i < 30; ++i)
            r << 0.004 + (i % 2 ? 0.005 : -0.005);
        const Effect e = effect_of(r);
        QCOMPARE(e.n, 30);
        QCOMPARE(e.up, 15);
        NEAR(e.mean, 0.004, 1e-15);
        NEAR(e.t, 0.004 / (e.sd / std::sqrt(30.0)), 1e-12);
        QVERIFY(e.stands_out());
        QVERIFY(!effect_of(r.mid(0, 10)).stands_out());               // ten days prove nothing
        QVERIFY(!effect_of(QVector<double>(100, 0.01)).stands_out()); // no spread is not proof, it is no sample
        QVERIFY(std::isnan(correlation(QVector<double>(50, 0.1), r + r.mid(0, 20))));
        QCOMPARE(effect_of({}).n, 0);
        QVERIFY(!effect_of({}).stands_out());
    }
};

QTEST_APPLESS_MAIN(TstSeriesStats)
#include "tst_series_stats.moc"

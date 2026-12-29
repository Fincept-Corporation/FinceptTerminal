// RunEvidence: what luck alone does to a backtest, and how different several runs are, against figures
// worked out with numpy / scipy (the best of several worthless strategies also against a simulation:
// 1.55 for ten and 2.50 for a hundred tries over a year of days).

#include "services/backtesting/RunEvidence.h"

#include <QDateTime>
#include <QSet>
#include <QTimeZone>
#include <QtTest>

#include <cmath>
#include <random>

using namespace fincept::services::backtest;
using fincept::services::analytics::normal_cdf;
using Kind = RunFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kDay = 86'400'000;

double ms(const char* iso) {
    return static_cast<double>(
        QDateTime(QDate::fromString(QString::fromLatin1(iso), Qt::ISODate), QTime(0, 0), QTimeZone::UTC)
            .toMSecsSinceEpoch());
}

/// An equity curve of 100 that earns `returns` on the days after 1 January 2026.
ComparedRun curve(const QVector<double>& returns) {
    ComparedRun run;
    const double start = ms("2026-01-01");
    double level = 100;
    run.t.append(start);
    run.equity.append(level);
    for (int i = 0; i < returns.size(); ++i) {
        level *= 1 + returns.at(i);
        run.t.append(start + (i + 1) * kDay);
        run.equity.append(level);
    }
    return run;
}

template <class F>
QVector<double> series(int n, F f) {
    QVector<double> out;
    for (int i = 0; i < n; ++i)
        out.append(f(i));
    return out;
}

const RunFact* find(const QVector<RunFact>& facts, Kind kind) {
    for (const RunFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

fincept::services::analytics::SharpeEvidence evidence(double sharpe, double above_zero) {
    fincept::services::analytics::SharpeEvidence e;
    e.n = 500;
    e.years = 2;
    e.sharpe = sharpe;
    e.error = 0.7;
    e.above_zero = above_zero;
    e.years_needed = sharpe > 0 ? 5 : kNan;
    return e;
}

} // namespace

class TstRunEvidence : public QObject {
    Q_OBJECT
  private slots:
    // ── One run ──────────────────────────────────────────────────────────────

    void the_best_of_many_worthless_ones() {
        NEAR(lucky_best(10, 253, 252), 1.57459830134575, 1e-9);
        NEAR(lucky_best(100, 253, 252), 2.5306028932016846, 1e-9);
        NEAR(lucky_best(10, 1'009, 252), 1.57459830134575 / 2, 1e-9); // four times the record, half the luck
        for (double none :
             {lucky_best(1, 253, 252), lucky_best(10, 1, 252), lucky_best(10, 253, 0), lucky_best(0, 0, 252)})
            QVERIFY(std::isnan(none));
    }

    void the_best_of_many_does_as_well() {
        // 1 - 0.995^n. A simulation of worthless strategies (806 days, a ratio of 1.45) gave 0.049 and 0.40.
        NEAR(lucky_best_chance(evidence(1.45, 0.995), 1), 0.005, 1e-12);
        NEAR(lucky_best_chance(evidence(1.45, 0.995), 10), 0.04888986953422012, 1e-12);
        NEAR(lucky_best_chance(evidence(1.45, 0.995), 100), 0.3942295635092721, 1e-12);
        NEAR(lucky_best_chance(evidence(9, 1), 100), 0, 0);
        QVERIFY(std::isnan(lucky_best_chance({}, 10)) && std::isnan(lucky_best_chance(evidence(1, 0.9), 0)));
    }

    void returns_that_follow_each_other_prove_less() {
        const QVector<double> r =
            series(300, [](int i) { return 0.0012 + 0.009 * std::sin(0.9 * i) + 0.004 * std::cos(2.6 * i); });
        const RunEvidence e = run_evidence(r, {}, 0.03, 252);
        QCOMPARE(e.returns, 299); // the first bar has none
        QVERIFY(e.repeats && e.judged());
        NEAR(e.repeat, 0.38038722124300045, 1e-9);
        NEAR(e.over_cash.sharpe, 2.4468176429430053, 1e-9);
        NEAR(e.over_cash.error, 1.376662352178302, 1e-9);
        NEAR(e.over_cash.above_zero, 0.9622450708385758, 1e-9);
        NEAR(e.over_cash.years_needed, 1.0167640777656777, 1e-9);
        NEAR(e.lucky_10, 2.161236030051966, 1e-9);
        QCOMPARE(e.over_benchmark.n, 0);
    }

    void against_the_benchmark() {
        // The run earns what the benchmark does and a little more, in growth.
        std::mt19937 rng(4);
        std::normal_distribution<double> nd(0, 1);
        QVector<double> level{100};
        QVector<double> r{0};
        QVector<double> lead;
        for (int i = 1; i < 400; ++i) {
            const double market = 0.0004 + 0.01 * nd(rng);
            const double own = 0.0006 + 0.004 * nd(rng);
            level.append(level.last() * (1 + market));
            r.append((1 + market) * (1 + own) - 1);
            lead.append(std::log1p(own));
        }
        const RunEvidence e = run_evidence(r, level, 0, 252);
        const auto direct = fincept::services::analytics::sharpe_evidence(lead, 252);
        QCOMPARE(e.over_benchmark.n, 399);
        NEAR(e.over_benchmark.sharpe, direct.sharpe, 1e-9);
        // Holes in the benchmark only cost the returns beside them.
        level[50] = kNan;
        level[90] = 0;
        QCOMPARE(run_evidence(r, level, 0, 252).over_benchmark.n, 395);
        QCOMPARE(run_evidence(r, level, 0, 252).returns, 399);
    }

    void too_little_for_a_judgement() {
        const RunEvidence none = run_evidence({}, {}, 0, 252);
        QVERIFY(!none.judged() && none.returns == 0 && std::isnan(none.lucky_10));
        const RunEvidence few = run_evidence(series(40, [](int i) { return 0.01 * std::sin(i); }), {}, 0, 252);
        QVERIFY(few.over_cash.n > 0 && !few.judged());
        QVERIFY(!run_evidence(QVector<double>(300, 0.001), {}, 0, 252).judged()); // never moves
        QVERIFY(!run_evidence(series(300, [](int i) { return std::sin(i); }), {}, 0, 0).judged());
        QVector<double> holes = series(200, [](int i) { return i % 2 ? kNan : 0.01 * std::sin(i); });
        QCOMPARE(run_evidence(holes, {}, kNan, 252).returns, 99);
    }

    // ── Several runs ─────────────────────────────────────────────────────────

    void runs_on_the_days_they_share() {
        const auto at = [](double base, double size, double phase) {
            return [=](int i) { return base + size * std::sin(1.1 * (i + 1) + phase); };
        };
        const ComparedRun a = curve(series(40, at(0.002, 0.010, 0)));
        const ComparedRun b = curve(series(40, at(0.001, 0.010, 0.4)));
        ComparedRun c = curve(series(40, [](int i) { return -0.0005 + 0.012 * std::cos(2.3 * (i + 1)); }));
        c.t.removeAt(17); // the 18th day is missing in this one
        c.equity.removeAt(17);
        c.t.append(c.t.last() + kDay); // and it runs a day longer
        c.equity.append(500);
        const RunComparison x = compare_runs({a, b, c}, 0, 0.04);
        QVERIFY(x.valid());
        QCOMPARE(x.returns, 39);
        QCOMPARE(x.from, QDate(2026, 1, 1));
        QCOMPARE(x.to, QDate(2026, 2, 10));
        NEAR(x.periods_per_year, 356.11875, 1e-6);
        NEAR(x.correlation[0][1], 0.9220323375018835, 1e-9);
        NEAR(x.correlation[2][1], -0.05962180203831587, 1e-9);
        NEAR(x.average_correlation, 0.2779450922811961, 1e-9);
        NEAR(x.effective_count, 2.1063370637945393, 1e-9);
        NEAR(x.runs[0].total, 0.08221934550590793, 1e-9);
        NEAR(x.runs[1].volatility, 0.13945332385685555, 1e-9);
        NEAR(x.runs[1].sharpe, 2.349420712953398, 1e-8);
        NEAR(x.runs[2].max_drawdown, -0.032719767216713214, 1e-9);
        QVERIFY(std::isnan(x.runs[0].annual)); // forty days are not a year
        NEAR(x.mix.total, 0.029312610130877603, 1e-9);
        NEAR(x.mix.volatility, 0.10301391789044849, 1e-9);
        NEAR(x.mix.sharpe, 2.2312886250348916, 1e-8);
        QCOMPARE(x.versus_baseline[0].n, 0);
        NEAR(x.versus_baseline[1].sharpe, -6.6784985838547595, 1e-8);
        // The lead follows itself from day to day, so its margin is wider.
        const double wider = std::sqrt((1 + 0.408048386772132) / (1 - 0.408048386772132));
        NEAR(x.versus_baseline[1].error, 3.1169648329661745 * wider, 1e-8);
        NEAR(x.versus_baseline[1].above_zero, normal_cdf(-6.6784985838547595 / (3.1169648329661745 * wider)), 1e-9);
    }

    void bars_of_an_hour_count_as_days() {
        // Five values a day; only the last one of each day is compared.
        const QVector<double> r = series(30, [](int i) { return 0.01 * std::sin(i); });
        const ComparedRun daily = curve(r);
        ComparedRun hourly;
        for (int i = 0; i < daily.t.size(); ++i) {
            for (int h = 0; h < 5; ++h) {
                hourly.t.append(daily.t.at(i) + (h + 10) * 3'600'000.0);
                hourly.equity.append(h == 4 ? daily.equity.at(i) : 1 + h);
            }
        }
        const RunComparison x = compare_runs({daily, hourly}, 0, 0);
        QCOMPARE(x.returns, 30);
        NEAR(x.correlation[0][1], 1, 1e-9);
        QCOMPARE(x.versus_baseline[1].n, 0); // the same run: no lead at all
    }

    void runs_with_nothing_in_common() {
        const ComparedRun a = curve(series(50, [](int i) { return 0.01 * std::sin(i); }));
        ComparedRun later = a;
        for (double& t : later.t)
            t += 400 * kDay;
        QVERIFY(!compare_runs({a, later}, 0, 0).valid());
        QCOMPARE(compare_runs({a, later}, 0, 0).returns, 0);
        QVERIFY(!compare_runs({a, {}}, 0, 0).valid()); // a run that could not be loaded
        QVERIFY(!compare_runs({a}, 0, 0).valid());
        QVERIFY(!compare_runs({}, 0, 0).valid());
        const ComparedRun brief = curve(series(12, [](int i) { return 0.01 * std::sin(i); }));
        QCOMPARE(compare_runs({a, brief}, 0, 0).returns, 12);
        QVERIFY(!compare_runs({a, brief}, 0, 0).valid());
        ComparedRun broken = a;
        broken.equity[5] = kNan;
        broken.equity[6] = -3;
        QCOMPARE(compare_runs({a, broken}, 7, 0).returns, 48); // and a baseline that does not exist
        QCOMPARE(compare_runs({a, broken}, 7, 0).versus_baseline[0].n, 0);
    }

    // ── What is worth saying ─────────────────────────────────────────────────

    void the_facts_of_one_run() {
        RunEvidence e;
        e.returns = 500;
        e.over_cash = evidence(1.3, 0.96);
        e.over_benchmark = evidence(0.4, 0.71);
        QVector<RunFact> f = run_facts(e, false);
        QCOMPARE(f.first().kind, Kind::ByLuck);
        NEAR(f.first().a, 0.04, 1e-12);
        NEAR(f.first().c, 5, 0);
        NEAR(find(f, Kind::LeadByLuck)->a, 0.29, 1e-12);
        NEAR(find(f, Kind::ManyTries)->a, 1 - std::pow(0.96, 10), 1e-12);
        NEAR(find(f, Kind::ManyTries)->b, 1 - std::pow(0.96, 100), 1e-12);
        e.over_benchmark = evidence(-0.4, 0.30);
        QVERIFY(find(run_facts(e, false), Kind::NoLead));
        e.over_benchmark = evidence(-2, 0.01);
        QVERIFY(find(run_facts(e, false), Kind::LagBeyondLuck));
        e.over_benchmark = {};
        e.over_cash = evidence(-0.2, 0.4);
        f = run_facts(e, true);
        QCOMPARE(f.size(), 2); // a ratio below zero needs no comparison with luck
        QCOMPARE(f[0].kind, Kind::MadeUpPrices);
        QCOMPARE(f[1].kind, Kind::NoReturn);
        e.returns = 30;
        QCOMPARE(find(run_facts(e, false), Kind::TooShort)->n, 30);
        QCOMPARE(run_facts(e, false).size(), 1);
    }

    void the_facts_of_several_runs() {
        const QVector<double> base = series(300, [](int i) { return 0.0004 + 0.01 * std::sin(1.7 * i); });
        QVector<double> twin = base;
        QVector<double> other = series(300, [](int i) { return 0.0005 + 0.01 * std::sin(2.9 * i + 1); });
        for (int i = 0; i < 300; ++i)
            twin[i] += 0.0003 + 0.001 * std::sin(0.7 * i * i);
        const RunComparison c = compare_runs({curve(base), curve(twin), curve(other)}, 0, 0);
        const QVector<RunFact> f = comparison_facts(c, 0);
        QCOMPARE(f.first().kind, Kind::BestVersusBase);
        QCOMPARE(f.first().n, 1);
        // The best of two: luck had two tries, and 5 % needs a record 1.41 times as long.
        const auto& lead = c.versus_baseline[1];
        const double one = lead.years / lead.n;
        QCOMPARE(f.first().tries, 2);
        NEAR(f.first().a, 1 - lead.above_zero * lead.above_zero, 1e-12);
        NEAR((f.first().c - one) / (lead.years_needed - one), 1.4119539626563025, 1e-9);
        QCOMPARE(find(f, Kind::AsOne)->n, 0);
        QCOMPARE(find(f, Kind::AsOne)->m, 1);
        QVERIFY(find(f, Kind::HowMany)->a > 1.5 && find(f, Kind::HowMany)->a < 2.5);
        QVERIFY(find(f, Kind::MixHelps)); // two opposite movements steady each other
        // Seen from the best one, nobody leads.
        const RunComparison back = compare_runs({curve(base), curve(twin)}, 1, 0);
        QVERIFY(find(comparison_facts(back, 1), Kind::NoneBeatsBase));
        QVERIFY(!find(comparison_facts(back, 1), Kind::HowMany)); // with two runs their correlation says it
        QVERIFY(find(comparison_facts(back, 1), Kind::AsOne) && !find(comparison_facts(back, 1), Kind::Pair));
        const RunComparison two = compare_runs({curve(base), curve(other)}, 0, 0);
        const QVector<RunFact> pair = comparison_facts(two, 0);
        NEAR(find(pair, Kind::Pair)->a, two.correlation[0][1], 1e-12);
        QCOMPARE(find(pair, Kind::BestVersusBase)->tries, 1);
        NEAR(find(pair, Kind::BestVersusBase)->a, 1 - two.versus_baseline[1].above_zero, 1e-12);
        NEAR(find(pair, Kind::BestVersusBase)->c, two.versus_baseline[1].years_needed, 1e-9);
        QCOMPARE(comparison_facts(compare_runs({curve(base), {}}, 0, 0), 0).first().kind, Kind::FewDays);
    }

    void any_runs_give_sound_facts() {
        std::mt19937 rng(9);
        std::normal_distribution<double> nd(0, 1);
        for (int round = 0; round < 200; ++round) {
            const int n = static_cast<int>(rng() % 200);
            const auto noise = [&](int) { return 0.0005 + 0.02 * nd(rng); };
            const RunEvidence e = run_evidence(series(n, noise), {}, 0.02, 252);
            const RunComparison c =
                compare_runs({curve(series(n, noise)), curve(series(n, noise)), curve(series(n, noise))}, 1, 0.02);
            for (const QVector<RunFact>& facts : {run_facts(e, round % 2 == 0), comparison_facts(c, 1)}) {
                QSet<int> seen;
                double last = std::numeric_limits<double>::infinity();
                for (const RunFact& f : facts) {
                    QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                    last = f.weight;
                    QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                    seen.insert(static_cast<int>(f.kind));
                }
            }
            if (c.valid()) {
                QVERIFY(c.effective_count >= 1 - 1e-9 && c.effective_count <= 3 + 1e-9);
                QVERIFY(c.mix.max_drawdown <= 0);
            }
        }
    }
};

QTEST_APPLESS_MAIN(TstRunEvidence)
#include "tst_run_evidence.moc"

// StressSplit: the parts of a stress result. The expected figures come from a separate Black-Scholes script
// (one long call, strike 100 at 100.00, 60 days, 25 % volatility, 4 % interest, contracts of 100).

#include "services/options/StressSplit.h"

#include <QtTest>

#include <cmath>
#include <limits>

using namespace fincept::services::options;
using namespace fincept::services::options::stress;
using Kind = Fact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

/// Of the long call, for 100 units.
Greeks call_greeks() {
    Greeks g;
    g.delta = 54.59958367026729;
    g.gamma = 3.909682291691752;
    g.vega_pt = 16.06718879219926;
    g.theta_day = -3.8978482697832245;
    g.rho_pct = 8.257759026619738;
    return g;
}

Case make(const char* name, const Greeks& g, const scenario::Shock& shock, double result) {
    Case c;
    c.name = QLatin1String(name);
    c.shock = shock;
    c.parts = split(g, 100, shock, result);
    return c;
}

/// Short 50 of the underlying, short gamma and volatility, long time.
Greeks short_greeks() {
    Greeks g;
    g.delta = -50;
    g.gamma = -2;
    g.vega_pt = -10;
    g.theta_day = 5;
    return g;
}

const Fact* find(const QVector<Fact>& list, Kind kind) {
    for (const Fact& f : list) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstStressSplit : public QObject {
    Q_OBJECT
  private slots:
    void a_small_move_is_explained();
    void a_move_in_everything();
    void a_crash_leaves_a_rest();
    void no_shock_and_no_numbers();
    void what_to_say();
    void the_rest_can_be_the_largest();
    void one_scenario_or_none();
};

void TstStressSplit::a_small_move_is_explained() {
    // +1 %, one point of volatility, one day: revalued 68.447023.
    const Split s = split(call_greeks(), 100, {1, 1, 0, 1}, 68.447023);
    NEAR(s.of(Part::Price), 54.599584, 1e-6);
    NEAR(s.of(Part::Curvature), 1.954841, 1e-6);
    NEAR(s.of(Part::Volatility), 16.067189, 1e-6);
    NEAR(s.of(Part::Time), -3.897848, 1e-6);
    NEAR(s.of(Part::Rates), 0, 0);
    NEAR(s.of(Part::Rest), -0.276743, 1e-6);
    QVERIFY(s.unexplained() < 0.01);
}

void TstStressSplit::a_move_in_everything() {
    const Split s = split(call_greeks(), 100, {-10, 5, 50, 7}, -320.790661);
    NEAR(s.of(Part::Price), -545.995837, 1e-6);
    NEAR(s.of(Part::Curvature), 195.484115, 1e-6);
    NEAR(s.of(Part::Volatility), 80.335944, 1e-6);
    NEAR(s.of(Part::Time), -27.284938, 1e-6);
    NEAR(s.of(Part::Rates), 4.128880, 1e-6);
    NEAR(s.of(Part::Rest), -27.458825, 1e-5);
    double sum = 0;
    for (const double v : s.value)
        sum += v;
    NEAR(sum, s.result, 1e-9);
    NEAR(s.unexplained(), 27.458825 / 880.688539, 1e-7);
}

void TstStressSplit::a_crash_leaves_a_rest() {
    const Split s = split(call_greeks(), 100, {-20, 25, 0, 0}, -304.944277);
    NEAR(s.of(Part::Rest), -396.568782, 1e-5);
    NEAR(s.unexplained(), 0.148407, 1e-5);
}

void TstStressSplit::no_shock_and_no_numbers() {
    const Split none = split(call_greeks(), 100, {}, 0);
    NEAR(none.gross(), 0, 0);
    NEAR(none.unexplained(), 0, 0);
    for (const double bad : {qQNaN(), qInf()}) {
        NEAR(split(call_greeks(), 100, {1, 0, 0, 0}, bad).gross(), 0, 0);
        NEAR(split(call_greeks(), bad, {1, 0, 0, 0}, 10).gross(), 0, 0);
        Greeks g = call_greeks();
        g.vega_pt = bad;
        NEAR(split(g, 100, {0, 1, 0, 0}, 10).gross(), 0, 0);
    }
    // Days do not run backwards.
    NEAR(split(call_greeks(), 100, {0, 0, 0, -5}, 0).of(Part::Time), 0, 0);
}

void TstStressSplit::what_to_say() {
    const Greeks g = short_greeks();
    const QVector<Case> cases{
        make("Up 10", g, {10, 0, 0, 0}, -650),     // price -500, curvature -100
        make("Down 10", g, {-10, 0, 0, 0}, 380),   // price +500, curvature -100
        make("Volatility", g, {0, 10, 0, 0}, -90), // -100
        make("A week", g, {0, 0, 0, 7}, 36),       // +35
        make("Crash", g, {-20, 25, 0, 0}, -40),    // price +1000, curvature -400, volatility -250, rest -390
        make("Up 5", g, {5, 0, 0, 0}, -280),       // price -250
        make("Down 5", g, {-5, 0, 0, 0}, 230),     // price +250
    };
    QCOMPARE(worst_case(cases), 0);
    const QVector<Fact> said = facts(cases, 4);
    const Fact* main = find(said, Kind::MainDriver);
    QVERIFY(main);
    QCOMPARE(main->part, Part::Curvature); // the largest of those that lose, not the largest of all
    NEAR(main->a, -400, 1e-9);
    NEAR(main->b, -40, 1e-9);
    const Fact* against = find(said, Kind::Offset);
    QVERIFY(against);
    QCOMPARE(against->part, Part::Price);
    NEAR(against->a, 1000, 1e-9);
    QVERIFY(!find(said, Kind::Unexplained)); // 390 of 2040
    const Fact* worst = find(said, Kind::Worst);
    QVERIFY(worst);
    QCOMPARE(worst->index, 0);
    NEAR(worst->a, -650, 0);
    const Fact* same = find(said, Kind::SameDriver);
    QVERIFY(same);
    QCOMPARE(same->part, Part::Price);
    QCOMPARE(same->n, 4);
    QCOMPARE(same->m, 7);
    for (int i = 1; i < said.size(); ++i)
        QVERIFY(said[i - 1].weight >= said[i].weight);

    // A counterweight under a tenth of all parts is noise.
    QVERIFY(!find(facts(cases, 0), Kind::Offset));
    QVERIFY(!find(facts(cases, 0), Kind::Unexplained));
}

void TstStressSplit::the_rest_can_be_the_largest() {
    // Price +111,043.5, curvature -71,024.6, volatility +5,760, time +475, rates -30: the rest is -94,523.9.
    const Case big{
        QStringLiteral("big"), {-12, 9, 75, 5}, split({-1250, -18, 640, 95, -40}, 740.29, {-12, 9, 75, 5}, -48'300)};
    NEAR(big.parts.of(Part::Rest), -94'523.9, 0.1);
    QVector<Fact> said = facts({big}, 0);
    QVERIFY(!find(said, Kind::MainDriver)); // curvature is not the largest part of the loss
    const Fact* rest = find(said, Kind::Unexplained);
    QVERIFY(rest);
    NEAR(rest->a, -94'523.9, 0.1);
    QVERIFY(find(said, Kind::Offset));
    QCOMPARE(find(said, Kind::Offset)->part, Part::Price);
    // -30, +23, +23 and a rest of +24: less than a quarter of all parts, and still the largest of the gain.
    const Case small{QStringLiteral("small"), {10, 10, 0, 0}, split({-3, 0.46, 2.3, 0, 0}, 100, {10, 10, 0, 0}, 40)};
    NEAR(small.parts.unexplained(), 0.24, 1e-12);
    said = facts({small}, 0);
    QVERIFY(!find(said, Kind::MainDriver));
    QVERIFY(find(said, Kind::Unexplained));
    // A named part can lead beside a large rest: curvature -70, rest +30.
    const Case both{QStringLiteral("both"), {10, 0, 0, 0}, split({0, -1.4, 0, 0, 0}, 100, {10, 0, 0, 0}, -40)};
    said = facts({both}, 0);
    QVERIFY(find(said, Kind::MainDriver));
    QCOMPARE(find(said, Kind::MainDriver)->part, Part::Curvature);
    NEAR(find(said, Kind::MainDriver)->a, -70, 1e-9);
    QVERIFY(find(said, Kind::Unexplained));
    NEAR(find(said, Kind::Unexplained)->a, 30, 1e-9);
    NEAR(find(said, Kind::Unexplained)->b, 0.3, 1e-12);
    // Such scenarios count, but for no part.
    QVERIFY(!find(facts({big, big, big, small}, 0), Kind::SameDriver));
}

void TstStressSplit::one_scenario_or_none() {
    QVERIFY(facts({}, 0).isEmpty());
    QCOMPARE(worst_case({}), -1);
    const Greeks g = short_greeks();
    const auto one = facts({make("Down", g, {-10, 0, 0, 0}, 380)}, 0);
    QVERIFY(find(one, Kind::MainDriver));
    QVERIFY(!find(one, Kind::NoLoss)); // the same figure again
    const auto gains = facts({make("Down", g, {-10, 0, 0, 0}, 380), make("A week", g, {0, 0, 0, 7}, 36)}, 9);
    QCOMPARE(gains.size(), 1); // nothing is selected
    QCOMPARE(gains[0].kind, Kind::NoLoss);
    QCOMPARE(gains[0].index, 1);
    NEAR(gains[0].a, 36, 0);
}

QTEST_APPLESS_MAIN(TstStressSplit)
#include "tst_stress_split.moc"

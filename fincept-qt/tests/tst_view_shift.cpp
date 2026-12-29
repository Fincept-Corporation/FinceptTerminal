// ViewShift: what Black-Litterman views changed, on a run of three assets worked out by hand.

#include "services/ai_quant_lab/ViewShift.h"

#include <QSet>
#include <QtTest>

#include <cmath>
#include <random>

using namespace fincept::services::quant;
using Kind = ViewFact::Kind;
using Map = QMap<QString, double>;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

const Map kPrior{{"A", 0.06}, {"B", 0.08}, {"C", 0.05}};
const Map kPosterior{{"A", 0.09}, {"B", 0.085}, {"C", 0.05}};
const Map kWeights{{"A", 0.7}, {"B", 0.3}, {"C", 0.0}};
const Map kMarket{{"A", 0.3}, {"B", 0.4}, {"C", 0.3}};

const ViewFact* find(const QVector<ViewFact>& facts, Kind kind) {
    for (const ViewFact& f : facts) {
        if (f.kind == kind)
            return &f;
    }
    return nullptr;
}

} // namespace

class TstViewShift : public QObject {
    Q_OBJECT
  private slots:
    void before_and_after() {
        const ViewShift s = view_shift(kPrior, kPosterior, kWeights, kMarket, {{"A", 0.12}}, 1);
        QVERIFY(s.valid() && s.names_views);
        QCOMPARE(s.assets.size(), 3);
        QCOMPARE(s.assets[0].asset, QStringLiteral("A"));
        NEAR(s.assets[0].shift(), 0.03, 1e-12);
        NEAR(s.assets[0].view, 0.12, 0);
        QVERIFY(std::isnan(s.assets[1].view));
        NEAR(s.spread_before, 1 / (0.09 + 0.16 + 0.09), 1e-12);
        NEAR(s.spread_after, 1 / (0.49 + 0.09), 1e-12);
    }

    void what_is_said_about_it() {
        const QVector<ViewFact> f = view_facts(view_shift(kPrior, kPosterior, kWeights, kMarket, {{"A", 0.12}}, 1));
        QCOMPARE(f.first().kind, Kind::Moved);
        QCOMPARE(f.first().names, QStringList{"A"});
        NEAR(f.first().a, 0.06, 0);
        NEAR(f.first().b, 0.09, 0);
        QCOMPARE(find(f, Kind::Spilled)->names, QStringList{"B"}); // moved along by half a point
        NEAR(find(f, Kind::Spilled)->a, 0.005, 1e-12);
        const ViewFact* grew = find(f, Kind::WeightGrew);
        QVERIFY(grew && !find(f, Kind::WeightShrank));
        QCOMPARE(grew->names, QStringList{"A"});
        NEAR(grew->a, 0.3, 0);
        NEAR(grew->b, 0.7, 0);
        QVERIFY(find(f, Kind::Narrower));
        QCOMPARE(find(f, Kind::LeftOut)->names, QStringList{"C"});
    }

    void a_result_that_does_not_name_the_views() {
        const ViewShift s = view_shift(kPrior, kPosterior, kWeights, {}, {}, 1);
        QVERIFY(!s.names_views && std::isnan(s.spread_before));
        const QVector<ViewFact> f = view_facts(s);
        QVERIFY(find(f, Kind::Moved) && !find(f, Kind::Spilled) && !find(f, Kind::WeightGrew) &&
                !find(f, Kind::Narrower));
    }

    void the_most_moved_asset_can_be_one_without_a_view() {
        // A view on B moved A more than B itself: one statement says both.
        const QVector<ViewFact> f = view_facts(view_shift(kPrior, kPosterior, kWeights, kMarket, {{"B", 0.09}}, 1));
        QCOMPARE(f.first().kind, Kind::MovedUnasked);
        QCOMPARE(f.first().names, QStringList{"A"});
        NEAR(f.first().b, 0.09, 0);
        QVERIFY(!find(f, Kind::Moved) && !find(f, Kind::Spilled));
    }

    void views_that_changed_nothing() {
        const QVector<ViewFact> f = view_facts(view_shift(kPrior, kPrior, kMarket, kMarket, {}, 0));
        QCOMPARE(f.size(), 1);
        QCOMPARE(f.first().kind, Kind::NoView);
    }

    void incomplete_results() {
        QVERIFY(!view_shift({}, {}, {}, {}, {}, 0).valid());
        QVERIFY(view_facts(view_shift({}, {}, {}, {}, {}, 0)).isEmpty());
        QVERIFY(!view_shift({}, kPosterior, kWeights, kMarket, {}, 1).valid()); // no prior: nothing to compare
        const ViewShift s = view_shift({{"A", 0.06}, {"B", kNoShift}}, kPosterior, {}, kMarket, {}, 1);
        QCOMPARE(s.assets.size(), 1);
        QVERIFY(std::isnan(s.spread_after));
        QVERIFY(find(view_facts(s), Kind::Moved));
    }

    void any_run_gives_sound_facts() {
        std::mt19937 rng(6);
        std::normal_distribution<double> nd(0, 0.03);
        std::uniform_real_distribution<double> u(0, 1);
        for (int run = 0; run < 300; ++run) {
            Map prior, posterior, weights, market, views;
            const int n = static_cast<int>(rng() % 8);
            for (int i = 0; i < n; ++i) {
                const QString name = QStringLiteral("N%1").arg(i);
                prior.insert(name, 0.05 + nd(rng));
                posterior.insert(name, prior.value(name) + (rng() % 3 ? nd(rng) : 0));
                weights.insert(name, u(rng) / n);
                market.insert(name, u(rng) / n);
                if (rng() % 2)
                    views.insert(name, nd(rng));
            }
            QSet<int> seen;
            double last = std::numeric_limits<double>::infinity();
            const QVector<ViewFact> facts = view_facts(view_shift(prior, posterior, weights, market, views, 2));
            QCOMPARE(facts.isEmpty(), n == 0);
            for (const ViewFact& f : facts) {
                QVERIFY(std::isfinite(f.weight) && f.weight <= last);
                last = f.weight;
                QVERIFY(!seen.contains(static_cast<int>(f.kind)));
                seen.insert(static_cast<int>(f.kind));
            }
        }
    }
};

QTEST_APPLESS_MAIN(TstViewShift)
#include "tst_view_shift.moc"

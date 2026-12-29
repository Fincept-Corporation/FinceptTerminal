// BasketDiversity: a basket of four names over forty days against figures worked out separately (NumPy), and
// the claims that a short or odd history must not lead to.

#include "services/analytics/BasketDiversity.h"

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace fincept::services::analytics::basket;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

// A moves with the market, B follows it more than one to one, C hardly at all, D against it.
const QVector<QVector<double>> kFour{
    {-0.011841, 0.004176,  0.01035,   -0.004732, -0.01289,  -0.000255, 0.00518,  0.011382,  -0.011759, -0.012529,
     0.007459,  0.005141,  0.015738,  0.010225,  -0.000618, -0.002342, 0.026105, -0.002488, -0.007449, -0.010983,
     0.001355,  0.001853,  -0.003049, -0.000222, 0.003131,  0.007324,  0.011368, 0.002498,  -0.017498, 0.007417,
     -0.013797, -0.001314, -0.014338, 0.000421,  -0.007386, 0.002539,  0.033403, -8.6e-05,  0.008823,  -0.012833},
    {-0.017729, 0.008496,  0.014119, -0.005144, -0.017632, -0.004382, 0.009507, 0.012686,  -0.008975, -0.019561,
     0.013187,  0.007207,  0.025843, 0.011906,  0.003131,  -0.003775, 0.041601, -0.000986, -0.009864, -0.018498,
     0.004968,  0.004467,  0.002299, -0.001818, 0.006602,  0.012285,  0.017047, 0.004331,  -0.023768, 0.007991,
     -0.023374, -0.003426, -0.01771, 0.006634,  -0.006432, 0.007767,  0.049873, 0.002673,  0.013086,  -0.01488},
    {0.011821,  -0.001786, -0.00348,  0.014734,  -0.00062,  0.007717,  0.008027, -0.006809, 0.017116,  0.011701,
     0.002907,  0.007048,  0.004163,  -0.005028, -0.00102,  0.002524,  0.014147, 0.005176,  -0.001014, 0.008642,
     -0.005815, 0.006714,  0.008288,  -0.00238,  -0.013699, -0.005786, 0.00417,  0.004722,  0.008886,  -0.00655,
     -0.002743, 0.004928,  -0.004129, -0.018873, 0.004975,  0.019006,  0.014715, -0.007357, -0.001534, -0.000792},
    {0.020855,  0.001616,  -0.004493, 0.011711,  0.005955,  0.011296,  -0.0067,   -0.00854,  0.010205, 0.01481,
     0.000194,  -0.000761, -0.018799, -0.009389, -0.003355, -0.00203,  -0.009534, -0.000767, 0.008451, 0.005986,
     -0.002674, -0.000218, 0.004097,  0.00526,   -0.00443,  -0.005058, -0.013866, 0.008374,  0.01746,  -0.004782,
     0.004028,  -0.006758, 0.008188,  0.001027,  0.016783,  0.000209,  -0.021369, -0.014625, 0.004045, 0.007553}};

const Member& member(const Diversity& d, int at) {
    return *std::find_if(d.members.cbegin(), d.members.cend(), [at](const Member& m) { return m.at == at; });
}

bool has(const QVector<DiversityFact>& facts, DiversityFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const DiversityFact& f) { return f.kind == kind; });
}

} // namespace

class TstBasketDiversity : public QObject {
    Q_OBJECT
  private slots:
    void how_much_is_independent() {
        const Diversity d = diversity(kFour, 0);
        QCOMPARE(d.names, 4);
        QCOMPARE(d.days, 40);
        NEAR(d.average_correlation, -0.059586324390536426, 1e-12);
        NEAR(d.independent, 2.220024150864322, 1e-9);
        NEAR(d.first_share, 0.6793524388374602, 1e-9);
        NEAR(d.by_luck, 0.433113883008419, 1e-12);
    }

    void the_mix_against_its_names() {
        const Diversity d = diversity(kFour, 0);
        NEAR(d.mix_volatility, 0.08889350216993669, 1e-12);
        NEAR(d.average_volatility, 0.1775245227130739, 1e-12);
        NEAR(d.calmer(), 1 - 0.08889350216993669 / 0.1775245227130739, 1e-12);
        NEAR(d.mix_bad_day, -0.006331775, 1e-12);
        NEAR(d.average_bad_day, -0.014020874999999999, 1e-12);
        NEAR(d.mix_fall, -0.022832863352916122, 1e-12);
        NEAR(d.average_fall, -0.04571141760598807, 1e-12);
        QCOMPARE(d.worst_days, 5);
        NEAR(d.falling_then, 3, 1e-12);
        NEAR(d.mix_beta, 0.4301302768761516, 1e-12);
    }

    void who_carries_it() {
        const Diversity d = diversity(kFour, 0);
        QCOMPARE(d.members.size(), 4);
        QCOMPARE(d.members.first().at, 1); // the largest share first
        NEAR(member(d, 0).risk_share, 0.40288882484255445, 1e-12);
        NEAR(member(d, 1).risk_share, 0.6001902971358306, 1e-12);
        NEAR(member(d, 2).risk_share, 0.17780413086830382, 1e-12);
        NEAR(member(d, 3).risk_share, -0.180883252846689, 1e-12);
        NEAR(member(d, 1).beta, 1.4370740446899344, 1e-12);
        NEAR(member(d, 3).beta, -0.7093335764400349, 1e-12);
        NEAR(member(d, 1).volatility, 0.2513391624732176, 1e-12);
        NEAR(member(d, 0).with_others, (0.98381082781 - 0.009369339957 - 0.791963323907) / 3, 1e-10);
        const Diversity without = diversity(kFour, -1);
        QVERIFY(std::isnan(without.mix_beta));
        QVERIFY(std::isnan(without.members.first().beta));
    }

    void pairs_from_closest_to_most_opposite() {
        const Diversity d = diversity(kFour, 0);
        QCOMPARE(d.pairs.size(), 6);
        QCOMPARE(d.pairs.first().a, 0);
        QCOMPARE(d.pairs.first().b, 1);
        NEAR(d.pairs.first().r, 0.9838108278103931, 1e-12);
        NEAR(d.pairs.first().low, 0.9693854101461137, 1e-9);
        NEAR(d.pairs.first().high, 0.9914685178238913, 1e-9);
        QCOMPARE(d.pairs.last().a, 0);
        QCOMPARE(d.pairs.last().b, 3);
        NEAR(d.pairs.last().r, -0.791963323907, 1e-10);
    }

    void what_is_worth_saying() {
        using Kind = DiversityFact::Kind;
        const QVector<DiversityFact> facts = diversity_facts(diversity(kFour, 0));
        QVERIFY(has(facts, Kind::OneForce));
        QVERIFY(has(facts, Kind::SameThing));  // A and B
        QVERIFY(has(facts, Kind::Offset));     // A and D
        QVERIFY(has(facts, Kind::OneCarries)); // B: 60 % of the risk with a quarter of the money
        QVERIFY(has(facts, Kind::Lowers));     // D
        QVERIFY(has(facts, Kind::ShortHistory));
        QVERIFY(!has(facts, Kind::NoOffset));
        for (int i = 1; i < facts.size(); ++i)
            QVERIFY(facts.at(i - 1).weight >= facts.at(i).weight);
        for (const DiversityFact& f : facts) {
            if (f.kind == Kind::OneCarries) {
                QCOMPARE(f.i, 1);
                NEAR(f.a, 0.6001902971358306, 1e-12);
            }
        }
        // Two names that move alike and nothing against them.
        const QVector<DiversityFact> two = diversity_facts(diversity({kFour.at(0), kFour.at(1)}, -1));
        QVERIFY(has(two, Kind::NoOffset));
        QVERIFY(!has(two, Kind::Offset));
        QVERIFY(!has(two, Kind::Lowers));
    }

    void not_enough_to_say() {
        QVector<QVector<double>> few = kFour;
        for (QVector<double>& s : few)
            s.resize(19);
        const Diversity d = diversity(few, 0);
        QCOMPARE(d.names, 4);
        QCOMPARE(d.days, 19);
        QVERIFY(!d.usable());
        QVERIFY(std::isnan(d.independent));
        QVERIFY(d.pairs.isEmpty() && d.members.isEmpty());
        QVERIFY(diversity_facts(d).isEmpty());
        QVERIFY(!diversity({}, 0).usable());
        QVERIFY(!diversity({kFour.at(0)}, 0).usable()); // one name is no mix
        // Series of different length are not one history.
        QVERIFY(!diversity({kFour.at(0), QVector<double>(30, 0.01)}, 0).usable());
        // A name that never moves has no correlation with anything.
        QVERIFY(!diversity({kFour.at(0), QVector<double>(40, 0.0)}, 0).usable());
        QVector<QVector<double>> hole = kFour;
        hole[2][7] = std::numeric_limits<double>::quiet_NaN();
        QVERIFY(!diversity(hole, 0).usable());
        QVERIFY(diversity(kFour, 99).usable()); // no such benchmark: no beta
        QVERIFY(std::isnan(diversity(kFour, 99).mix_beta));
    }
};

QTEST_APPLESS_MAIN(TstBasketDiversity)
#include "tst_basket_diversity.moc"

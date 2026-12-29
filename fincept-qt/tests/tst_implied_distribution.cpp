// ImpliedDistribution: the chances option prices give to every price at expiry. The expected figures come
// from a separate script that priced puts with the same smile and took their slopes by differences, and from
// the slopes of the quoted premiums of a recorded chain (tests/data/derivatives/spy_chain_cboe_sample.json).

#include "services/options/DerivMarketData.h"
#include "services/options/ImpliedDistribution.h"

#include <QFile>
#include <QtTest>

#include <cmath>

using namespace fincept::services::options;
using namespace fincept::services::options::implied;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

/// 20 % volatility for a quarter of a year at every strike: total variance 0.01.
Slice flat() {
    Slice s;
    s.svi = {0.01, 0, 0, 0, 0.1};
    s.forward = 100;
    s.years = 0.25;
    s.k_lo = std::log(0.6);
    s.k_hi = std::log(1.6);
    return s;
}

/// A smile that rises towards low strikes, as that of a stock index does.
Slice skewed() {
    Slice s;
    s.svi = {0.01, 0.1, -0.5, 0, 0.15};
    s.forward = 100;
    s.years = 0.5;
    s.k_lo = std::log(0.6);
    s.k_hi = std::log(1.3);
    return s;
}

QByteArray fixture(const char* name) {
    QString root = qEnvironmentVariable("FINCEPT_DERIV_TEST_DATA");
    if (root.isEmpty())
        root = QFINDTESTDATA("data/derivatives");
    QFile f(root + QLatin1Char('/') + QLatin1String(name));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

} // namespace

class TstImpliedDistribution : public QObject {
    Q_OBJECT
  private slots:
    void one_volatility_is_a_plain_bell_curve();
    void a_skewed_smile();
    void the_density_is_the_slope_of_the_chances();
    void only_between_the_quoted_strikes();
    void an_unusable_smile();
    void the_tails();
    void a_fall_against_a_rise();
    void agrees_with_the_quoted_premiums();
};

void TstImpliedDistribution::one_volatility_is_a_plain_bell_curve() {
    const Slice s = flat();
    NEAR(s.sd(), 0.1, 1e-12);
    NEAR(chance_below(s, 100), 0.5199388058383725, 1e-12);
    NEAR(chance_below(s, 90), 0.157784484044186, 1e-12);
    NEAR(price_at(s, 0.5), 99.50124791926824, 1e-9);
    NEAR(price_at(s, 0.05), 84.40991097259335, 1e-9);
    NEAR(price_at(s, 0.95), 117.2907093896382, 1e-9);
    for (const double price : {65.0, 80.0, 100.0, 125.0, 155.0})
        NEAR(chance_below(s, price), plain_below(s, price), 1e-12);
    const auto curve = density(s, 0, 1000);
    QCOMPARE(curve.size(), 161);
    for (const DensityPoint& p : curve)
        NEAR(p.implied, p.plain, 1e-12);
    const Outlook o = outlook(s);
    NEAR(o.lower.times(), 1, 1e-9);
    NEAR(o.upper.times(), 1, 1e-9);
}

void TstImpliedDistribution::a_skewed_smile() {
    const Slice s = skewed();
    NEAR(chance_below(s, 60), 0.0300476794, 1e-7);
    NEAR(chance_below(s, 75), 0.0741583814, 1e-7);
    NEAR(chance_below(s, 90), 0.2104181888, 1e-7);
    NEAR(chance_below(s, 100), 0.4686248330, 1e-7);
    NEAR(chance_below(s, 110), 0.7630737544, 1e-7);
    NEAR(chance_below(s, 130), 0.9640778725, 1e-7);
    NEAR(plain_below(s, 75), 0.0408940307, 1e-9);
    NEAR(price_at(s, 0.05), 68.448746, 1e-4);
    NEAR(price_at(s, 0.25), 92.108773, 1e-4);
    NEAR(price_at(s, 0.50), 100.948554, 1e-4);
    NEAR(price_at(s, 0.75), 109.422243, 1e-4);
    NEAR(price_at(s, 0.95), 126.360343, 1e-4);
    NEAR(plain_price_at(s, 0.05), 76.14169346, 1e-6);
    NEAR(plain_price_at(s, 0.95), 128.09143949, 1e-6);
    // There and back.
    for (const double chance : {0.04, 0.2, 0.6, 0.9})
        NEAR(chance_below(s, price_at(s, chance)), chance, 1e-10);
}

void TstImpliedDistribution::the_density_is_the_slope_of_the_chances() {
    const Slice s = skewed();
    const auto curve = density(s, 60, 130, 201);
    QCOMPARE(curve.size(), 201);
    NEAR(curve.first().price, 60, 1e-9);
    NEAR(curve.last().price, 130, 1e-9);
    // Per 1 % of the forward, so per 1.00 here: the second difference of the put prices at 90.10.
    double at_90 = 0;
    double sum = 0;
    for (int i = 0; i < curve.size(); ++i) {
        if (std::abs(curve[i].price - 90.1) < 1e-9)
            at_90 = curve[i].implied;
        if (i > 0)
            sum += (curve[i].implied + curve[i - 1].implied) / 2 * (curve[i].price - curve[i - 1].price);
        QVERIFY(curve[i].implied >= 0);
    }
    NEAR(at_90, (chance_below(s, 90.11) - chance_below(s, 90.09)) / 0.02, 1e-7);
    NEAR(at_90, 0.0171079824, 1e-6);
    NEAR(sum, chance_below(s, 130) - chance_below(s, 60), 1e-5);
}

void TstImpliedDistribution::only_between_the_quoted_strikes() {
    const Slice s = skewed();
    QVERIFY(std::isfinite(chance_below(s, 60)));
    QVERIFY(std::isfinite(chance_below(s, 130)));
    QVERIFY(std::isnan(chance_below(s, 59.9)));
    QVERIFY(std::isnan(chance_below(s, 130.1)));
    QVERIFY(std::isnan(price_at(s, 0.02))); // 3 % lie below the lowest strike
    QVERIFY(std::isnan(price_at(s, 0.99)));
    QVERIFY(std::isfinite(plain_below(s, 10))); // the plain curve has no strikes
    const Outlook o = outlook(s);
    NEAR(o.below_strikes, 0.0300476794, 1e-7);
    NEAR(o.above_strikes, 1 - 0.9640778725, 1e-7);
    // Few strikes: the middle is known, the outer range is not.
    Slice few = s;
    few.k_lo = std::log(0.9);
    few.k_hi = std::log(1.1);
    const Outlook narrow = outlook(few);
    QVERIFY(std::isfinite(narrow.q25));
    QVERIFY(std::isnan(narrow.q05));
    QVERIFY(std::isnan(narrow.lower.price));
    for (const double bad : {0.0, -5.0, qQNaN(), qInf()})
        QVERIFY(std::isnan(chance_below(s, bad)));
    for (const double bad : {0.0, 1.0, -0.1, 1.1, qQNaN()})
        QVERIFY(std::isnan(price_at(s, bad)));
}

void TstImpliedDistribution::an_unusable_smile() {
    QVERIFY(!Slice().usable());
    Slice s = skewed();
    s.years = 0;
    QVERIFY(!s.usable());
    s = skewed();
    s.forward = qQNaN();
    QVERIFY(!s.usable());
    s = skewed();
    s.k_lo = 0.02; // no strike below the forward
    QVERIFY(!s.usable());
    s = skewed();
    s.svi.a = -1; // negative variance
    QVERIFY(!s.usable());
    QVERIFY(std::isnan(chance_below(s, 100)));
    QVERIFY(std::isnan(price_at(s, 0.5)));
    QVERIFY(std::isnan(plain_price_at(s, 0.5)));
    QVERIFY(density(s, 60, 130).isEmpty());
    QVERIFY(std::isnan(even_move(s, 100).move));
    QVERIFY(outlook_facts(s, 100).isEmpty());
    QVERIFY(std::isnan(outlook(s).median));
    QVERIFY(density(skewed(), 60, 130, 1).isEmpty());
    QVERIFY(density(skewed(), 100, 100).isEmpty());
    QVERIFY(density(skewed(), qQNaN(), qQNaN()).isEmpty());
    NEAR(density(skewed(), 90, 110, 3)[1].price, 100, 1e-9);
}

void TstImpliedDistribution::the_tails() {
    const Outlook o = outlook(skewed());
    NEAR(o.lower.price, 76.14169346, 1e-6);
    NEAR(o.lower.plain, 0.05, 0);
    NEAR(o.lower.implied, 0.07956988389, 1e-8);
    NEAR(o.lower.times(), 1.5913976778, 1e-7);
    NEAR(o.upper.price, 128.09143949, 1e-6);
    NEAR(o.upper.implied, 0.04267657769, 1e-8);
    // The strikes end before the plain curve's 5 %: its 10 % is read instead.
    Slice s = skewed();
    s.k_lo = std::log(0.79);
    const Outlook ten = outlook(s);
    NEAR(ten.lower.plain, 0.10, 0);
    NEAR(ten.lower.price, 80.64357141, 1e-6);
}

void TstImpliedDistribution::a_fall_against_a_rise() {
    using Kind = OutlookFact::Kind;
    // 1.3 × 15.8 % = 21 %: below 79 against above 121.
    const EvenMove m = even_move(skewed(), 100);
    NEAR(m.move, 0.21, 1e-12);
    NEAR(m.fall, 0.0953166727, 1e-7);
    NEAR(m.rise, 0.0826083229, 1e-7);
    // Strikes up to 118 only: one standard deviation is read instead.
    Slice s = skewed();
    s.k_hi = std::log(1.18);
    NEAR(even_move(s, 100).move, 0.16, 1e-12);
    QVERIFY(std::isnan(even_move(skewed(), 0).move));
    QVERIFY(std::isnan(even_move(skewed(), qQNaN()).move));

    const auto facts = outlook_facts(skewed(), 100);
    QCOMPARE(facts.size(), 2);
    QCOMPARE(facts[0].kind, Kind::FallLikeRise); // 9.5 % and 8.3 %
    QCOMPARE(facts[1].kind, Kind::FallDearer);
    NEAR(facts[1].b, 0.07956988389, 1e-8);
    NEAR(facts[1].c, 0.05, 0);

    // The strikes end where a good part of the chance still lies beyond them.
    s.k_lo = std::log(0.9);
    const auto cut = outlook_facts(s, 100);
    QCOMPARE(cut.last().kind, Kind::StrikesEndHigh);
    QCOMPARE(cut[cut.size() - 2].kind, Kind::StrikesEndLow);
    NEAR(cut[cut.size() - 2].b, 0.2104181888, 1e-7);
    // One volatility at every strike: nothing stands out but the even move.
    const auto even = outlook_facts(flat(), 100);
    QCOMPARE(even.size(), 1);
    QCOMPARE(even[0].kind, Kind::FallLikeRise);
}

void TstImpliedDistribution::agrees_with_the_quoted_premiums() {
    market::FreeChain c = market::parse_free_chain(fixture("spy_chain_cboe_sample.json"));
    QVERIFY(c.ok());
    market::analyse_chain(c, market::zero_curve(market::parse_treasury_curve(fixture("treasury_curve_sample.json"))),
                          0.04);
    const market::FreeExpiry& x = c.expiries[1]; // 32 days
    QVERIFY(x.svi.ok);
    QVERIFY(x.butterfly.ok);
    const Slice s{x.svi.params, x.forward, x.years, x.k_lo, x.k_hi};
    QVERIFY(s.usable());
    // Slopes of the mid premiums over 20.00 of strike, out-of-the-money options only.
    const QVector<QPair<double, double>> quoted{{690, 0.1033}, {700, 0.1352}, {710, 0.1753}, {720, 0.2280},
                                                {730, 0.2975}, {740, 0.3858}, {750, 0.4820}, {760, 0.6150},
                                                {770, 0.7479}, {780, 0.8565}};
    for (const auto& q : quoted)
        QVERIFY2(
            std::abs(chance_below(s, q.first) - q.second) < 0.015,
            qPrintable(QStringLiteral("%1: %2 against %3").arg(q.first).arg(chance_below(s, q.first)).arg(q.second)));
    const Outlook o = outlook(s);
    QVERIFY(o.q05 < o.q25 && o.q25 < o.median && o.median < o.q75 && o.q75 < o.q95);
    QVERIFY(o.lower.times() > 1.2); // an index smile: falls cost extra
    QVERIFY(o.upper.times() < 1.0);
    QCOMPARE(outlook_facts(s, c.spot).first().kind, OutlookFact::Kind::FallAgainstRise);
}

QTEST_APPLESS_MAIN(TstImpliedDistribution)
#include "tst_implied_distribution.moc"

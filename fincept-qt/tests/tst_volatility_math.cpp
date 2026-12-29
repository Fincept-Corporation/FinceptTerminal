// The expected move, the skew, volatility over time and the gamma of the open contracts, on chains priced from known
// volatilities.

#include "services/options/VolatilityMath.h"

#include <QTest>

using namespace fincept::services::options;
using namespace fincept::services::options::volatility;
using fincept::trading::BrokerQuote;

namespace {

constexpr double kSpot = 25000.0, kYears = 20.0 / 365.0, kRate = 0.065;

/// A smile that rises towards low strikes: 14 % at the money, 1 point more per 2 % below it.
double smile(double strike) {
    return 0.14 - 0.5 * (strike / kSpot - 1);
}

OptionChain priced_chain(double width = 0.10) {
    OptionChain c;
    c.spot = kSpot;
    for (int i = -40; i <= 40; ++i) {
        OptionChainRow r;
        r.strike = kSpot * (1 + width * i / 40);
        r.ce_quote.ltp = pricing::bs_call(kSpot, r.strike, kYears, kRate, smile(r.strike));
        r.pe_quote.ltp = pricing::bs_put(kSpot, r.strike, kYears, kRate, smile(r.strike));
        c.rows.append(r);
    }
    chain_math::price(c, kYears, kRate);
    return c;
}

bool close_to(double a, double b, double tolerance) {
    return std::abs(a - b) <= tolerance;
}

} // namespace

class TestVolatilityMath : public QObject {
    Q_OBJECT
  private slots:
    void the_expected_move() {
        const OptionChain c = priced_chain();
        const ExpectedMove m = expected_move(c, kYears);
        QVERIFY(close_to(m.to_expiry, kSpot * 0.14 * std::sqrt(kYears), 0.5));
        QVERIFY(close_to(m.one_day, kSpot * 0.14 / std::sqrt(252.0), 0.5));
        // The straddle is the mean move, 0.8 standard deviations, plus what the forward lies above the spot.
        QVERIFY(m.straddle > 0.79 * m.to_expiry && m.straddle < 0.83 * m.to_expiry);
    }

    void no_move_without_prices() {
        OptionChain c = priced_chain();
        QVERIFY(std::isnan(expected_move(c, 0).to_expiry)); // expired
        c.rows[40].pe_quote = BrokerQuote();
        QVERIFY(std::isnan(expected_move(c, kYears).straddle)); // one leg is not a straddle
        const ExpectedMove none = expected_move(OptionChain(), kYears);
        QVERIFY(std::isnan(none.straddle) && std::isnan(none.to_expiry) && std::isnan(none.one_day));
    }

    void the_skew_is_read_at_the_delta() {
        const OptionChain c = priced_chain();
        const Skew s = skew(c);
        // Where the put has a delta of -0.25, by bisection on the smile the chain was priced with.
        const auto strike_of = [](bool call, double lo, double hi) {
            for (int i = 0; i < 60; ++i) {
                const double k = (lo + hi) / 2;
                const double d = std::abs(pricing::bsm_greeks(call, kSpot, k, kYears, kRate, smile(k), 0).delta);
                ((d > 0.25) == call ? lo : hi) = k;
            }
            return (lo + hi) / 2;
        };
        QVERIFY(close_to(s.put, smile(strike_of(false, 0.9 * kSpot, kSpot)), 1e-4));
        QVERIFY(close_to(s.call, smile(strike_of(true, kSpot, 1.1 * kSpot)), 1e-4));
        QVERIFY(s.risk_reversal < 0 && close_to(s.risk_reversal, s.call - s.put, 1e-12));
        QVERIFY(close_to(s.butterfly, (s.put + s.call) / 2 - 0.14, 2e-4));
        // A chain that ends before that delta says nothing about it.
        const Skew narrow = skew(priced_chain(0.005));
        QVERIFY(std::isnan(narrow.put) && std::isnan(narrow.call) && std::isnan(narrow.risk_reversal));
        QVERIFY(std::isnan(skew(OptionChain()).butterfly));
    }

    void volatility_of_thirty_days() {
        // 20 days at 10 % and 40 at 20 %: the variance until day 30 lies half-way.
        const double v = constant_maturity_iv({{40, 0.20}, {20, 0.10}});
        QVERIFY(close_to(v, std::sqrt((0.01 * 20 + 0.04 * 40) / 2 / 30), 1e-12));
        QCOMPARE(constant_maturity_iv({{12, 0.15}, {60, 0.15}}), 0.15);
        QCOMPARE(constant_maturity_iv({{30, 0.18}, {61, 0.3}}), 0.18);
        // The closest pair counts, and an expiry in its last days does not.
        QCOMPARE(constant_maturity_iv({{2, 0.9}, {20, 0.16}, {27, 0.17}, {34, 0.17}, {300, 0.4}}), 0.17);
        QCOMPARE(constant_maturity_iv({{2, 0.9}, {33, 0.17}}), 0.17); // nothing nearer than 33 days
        QVERIFY(std::isnan(constant_maturity_iv({{2, 0.9}})));
        QVERIFY(std::isnan(constant_maturity_iv({{12, 0.2}}))); // too short to stand for thirty days
        QVERIFY(std::isnan(constant_maturity_iv({{70, 0.2}})));
        QVERIFY(std::isnan(constant_maturity_iv({})));
        QVERIFY(std::isnan(constant_maturity_iv({{30, 0.0}, {30, kNone}})));
    }

    void rank_and_percentile() {
        const QVector<double> year = {0.10, 0.12, 0.14, 0.30};
        const Standing s = standing(year, 0.20);
        QCOMPARE(s.days, 4);
        QCOMPARE(s.rank, 50.0); // half-way between the extremes, though three days in four were lower
        QCOMPARE(s.percentile, 75.0);
        const Standing record = standing(year, 0.40);
        QCOMPARE(record.rank, 100.0);
        QCOMPARE(record.high, 0.40);
        QCOMPARE(standing(year, 0.05).rank, 0.0);
        QVERIFY(std::isnan(standing({0.2, 0.2}, 0.2).rank)); // no range to stand in
        QVERIFY(std::isnan(standing({}, 0.2).percentile) && std::isnan(standing(year, kNone).rank));
    }

    void realised() {
        QVector<double> closes = {100};
        for (int i = 0; i < 21; ++i)
            closes.append(closes.last() * std::exp(i % 2 ? 0.01 : -0.01));
        const double mean = -0.01 / 21; // eleven falls, ten rises
        const double expected = std::sqrt((0.0001 - mean * mean) * 21 / 20 * 252);
        QVERIFY(close_to(realised_volatility(closes, 21), expected, 1e-12));
        QVERIFY(std::isnan(realised_volatility(closes, 20))); // not enough moves
        QVERIFY(std::isnan(realised_volatility(closes, 22)));
        QVector<double> split = closes;
        for (int i = 10; i < split.size(); ++i)
            split[i] /= 2;
        QVERIFY(std::isnan(realised_volatility(split, 21)));
        closes[5] = 0;
        QVERIFY(std::isnan(realised_volatility(closes, 21)));
    }

    void gamma_by_strike() {
        const OpenOptions call{true, 25500, kYears, 0.14, kRate, 0, 1000};
        const double gamma = pricing::bsm_greeks(true, kSpot, 25500, kYears, kRate, 0.14, 0).gamma;
        QCOMPARE(hedge_per_percent(call, kSpot), gamma * 1000 * kSpot * (kSpot * 0.01));
        OpenOptions put = call;
        put.is_call = false;
        QCOMPARE(hedge_per_percent(put, kSpot), -hedge_per_percent(call, kSpot)); // the same gamma, the other side
        OpenOptions later = call;
        later.years *= 2;
        const GammaProfile p = gamma_profile({call, put, later}, kSpot);
        QCOMPARE(p.strikes.size(), 1);
        QCOMPARE(p.strikes[0].calls, hedge_per_percent(call, kSpot) + hedge_per_percent(later, kSpot));
        QCOMPARE(p.strikes[0].puts, hedge_per_percent(put, kSpot));
        QVERIFY(close_to(p.net, hedge_per_percent(later, kSpot), 1e-6));
        QCOMPARE(p.by_spot[p.by_spot.size() / 2].x(), kSpot);
    }

    void the_level_at_which_gamma_changes_its_sign() {
        const OpenOptions put{false, 24000, kYears, 0.15, kRate, 0, 5000},
            call{true, 26000, kYears, 0.15, kRate, 0, 5000};
        const GammaProfile p = gamma_profile({put, call}, kSpot);
        QVERIFY(p.flip > 24000 && p.flip < 26000);
        const double at_flip = hedge_per_percent(put, p.flip) + hedge_per_percent(call, p.flip);
        QVERIFY(std::abs(at_flip) < 0.05 * std::abs(p.by_spot.first().y()) + 0.05 * hedge_per_percent(call, 26000));
        QVERIFY(p.by_spot.first().y() < 0 && p.by_spot.last().y() > 0);
        // Calls alone never change sign, and nothing is made up for contracts that are worthless or expired.
        QVERIFY(std::isnan(gamma_profile({call}, kSpot).flip));
        OpenOptions expired = call;
        expired.years = 0;
        OpenOptions unpriced = call;
        unpriced.iv = 0;
        const GammaProfile none = gamma_profile({expired, unpriced, OpenOptions{}}, kSpot);
        QVERIFY(none.strikes.isEmpty() && none.by_spot.isEmpty() && std::isnan(none.net) && std::isnan(none.flip));
        QVERIFY(gamma_profile({call}, 0).strikes.isEmpty());
    }
};

QTEST_APPLESS_MAIN(TestVolatilityMath)
#include "tst_volatility_math.moc"

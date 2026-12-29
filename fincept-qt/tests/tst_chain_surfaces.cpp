// Local volatility, bid-ask width and implied dividends of an option chain: put in through the
// quotes, they must come out again.

#include "services/options/ChainSurfaces.h"
#include "services/options/OptionPricing.h"

#include <QFile>
#include <QTest>
#include <QTimeZone>

#include <cmath>
#include <functional>

using namespace fincept::services::options;
using market::FreeChain;
using market::SurfaceGrid;

namespace {

constexpr double kSpot = 100.0;
constexpr double kRate = 0.04;

rates::ZeroCurve flat_curve() {
    // A flat par curve at the bond-equivalent of 4 % continuous.
    const double y = 200.0 * (std::exp(kRate / 2.0) - 1.0);
    return rates::bootstrap_par_curve({0.25, 0.5, 1, 2, 5}, {y, y, y, y, y});
}

/// Quotes of a whole chain from a volatility per (k = ln(K/F), expiry) and a dividend value per
/// expiry; every market is `width` wide.
FreeChain make_chain(const QVector<int>& days, const std::function<double(double, int)>& vol,
                     const QVector<double>& dividends = {}, double width = 0.02) {
    FreeChain c;
    c.symbol = "ZZZ";
    c.spot = kSpot;
    c.quote_time = QDateTime(QDate(2026, 12, 23), QTime(16, 0), QTimeZone("America/New_York")).toUTC();
    for (int e = 0; e < days.size(); ++e) {
        market::FreeExpiry x;
        x.date = QDate(2026, 12, 23).addDays(days[e]);
        x.begin = c.quotes.size();
        const double t = days[e] / 365.0;
        const double carried = kSpot - (e < dividends.size() ? dividends[e] : 0.0);
        const double forward = carried * std::exp(kRate * t);
        for (double strike = 70; strike <= 135; strike += 1) {
            const double sigma = vol(std::log(strike / forward), e);
            for (bool call : {false, true}) {
                const double p = call ? pricing::bs_call(carried, strike, t, kRate, sigma)
                                      : pricing::bs_put(carried, strike, t, kRate, sigma);
                market::FreeOptionQuote q;
                q.expiry = e;
                q.strike = strike;
                q.is_call = call;
                if (p > width) {
                    q.bid = p - 0.5 * width;
                    q.ask = p + 0.5 * width;
                }
                c.quotes.append(q);
            }
        }
        x.end = c.quotes.size();
        c.expiries.append(x);
    }
    market::analyse_chain(c, flat_curve(), 0.04);
    return c;
}

/// The rows of the grids, 0.80 … 1.20 of `unit`: the spot, or an expiry's forward.
QVector<double> strikes_of(double unit) {
    QVector<double> out;
    for (double m : market::surface_rows())
        out.append(m * unit);
    return out;
}

int row_of(double multiple) {
    const auto rows = market::surface_rows();
    for (int i = 0; i < rows.size(); ++i)
        if (std::fabs(rows[i] - multiple) < 1e-9)
            return i;
    return -1;
}

int finite_cells(const SurfaceGrid& g) {
    int n = 0;
    for (const auto& row : g)
        for (double v : row)
            n += std::isfinite(v) ? 1 : 0;
    return n;
}

QString text(double a, double b) {
    return QStringLiteral("%1, wanted %2").arg(a, 0, 'g', 8).arg(b, 0, 'g', 8);
}

} // namespace

class TestChainSurfaces : public QObject {
    Q_OBJECT
  private slots:
    void a_flat_volatility_is_flat_locally() {
        const FreeChain c = make_chain({30, 90, 180, 365}, [](double, int) { return 0.25; });
        const SurfaceGrid g = market::local_vol_grid(c, strikes_of(kSpot));
        QCOMPARE(g.size(), market::surface_rows().size());
        QVERIFY(finite_cells(g) > 40);
        for (const auto& row : g)
            for (double v : row)
                if (std::isfinite(v))
                    QVERIFY2(std::fabs(v - 0.25) < 0.004, qPrintable(text(v, 0.25)));
    }

    void rising_volatility_is_paid_for_later() {
        // 20 % for the first 90 days, 25 % over 180: the second half has to run at 29.2 %.
        const FreeChain c = make_chain({90, 180}, [](double, int e) { return e == 0 ? 0.20 : 0.25; });
        const SurfaceGrid g = market::local_vol_grid(c, strikes_of(kSpot));
        const int atm = row_of(1.0);
        QVERIFY2(std::fabs(g[atm][0] - 0.20) < 0.002, qPrintable(text(g[atm][0], 0.20)));
        const double later = std::sqrt((0.0625 * 180 - 0.04 * 90) / 90.0);
        QVERIFY2(std::fabs(g[atm][1] - later) < 0.004, qPrintable(text(g[atm][1], later)));
    }

    void a_skew_against_dupires_own_derivatives() {
        // Implied: 30 % at the money, a point more for every 5 % below. Total variance is linear in
        // time, so the call prices of one expiry and a day before it give Dupire's formula directly.
        const auto vol_at = [](double k) { return 0.30 - 0.20 * k; };
        const FreeChain c = make_chain({60, 120}, [&](double k, int) { return vol_at(k); });
        const SurfaceGrid g = market::local_vol_grid(c, strikes_of(c.expiries[1].forward));
        const double T = 120 / 365.0;
        const auto call = [&](double strike, double t) { // on the forward, undiscounted: F = 1
            return pricing::bs_call(1.0, strike, t, 0.0, vol_at(std::log(strike)));
        };
        for (double m : {0.9, 1.0, 1.1}) {
            const double h = 1e-3, dt = 1e-4;
            const double by_time = (call(m, T + dt) - call(m, T - dt)) / (2 * dt);
            const double by_strike = (call(m + h, T) - 2 * call(m, T) + call(m - h, T)) / (h * h);
            const double dupire = std::sqrt(2 * by_time / (m * m * by_strike));
            const double v = g[row_of(m)][1];
            QVERIFY2(std::fabs(v - dupire) < 0.01, qPrintable(text(v, dupire)));
        }
        QVERIFY(g[row_of(0.9)][1] > vol_at(std::log(0.9))); // the local skew is about twice the implied one
    }

    void arbitrage_has_no_local_volatility() {
        // Less total variance at 100 days than at 90.
        const FreeChain c = make_chain({90, 100}, [](double, int e) { return e == 0 ? 0.40 : 0.20; });
        const SurfaceGrid g = market::local_vol_grid(c, strikes_of(kSpot));
        QVERIFY(std::isfinite(g[row_of(1.0)][0]));
        QVERIFY(std::isnan(g[row_of(1.0)][1]));
    }

    void nothing_outside_the_quotes() {
        const FreeChain c = make_chain({7, 180}, [](double, int) { return 0.15; });
        for (const SurfaceGrid& g :
             {market::local_vol_grid(c, strikes_of(kSpot)), market::implied_vol_grid(c, strikes_of(kSpot))}) {
            QVERIFY(std::isnan(g[row_of(0.8)][0])); // a week cannot say anything about 20 % down
            QVERIFY(std::isfinite(g[row_of(1.0)][0]) && std::isfinite(g[row_of(0.9)][1]));
        }
        QCOMPARE(finite_cells(market::local_vol_grid(FreeChain{}, strikes_of(kSpot))), 0);
        QCOMPARE(finite_cells(market::implied_vol_grid(FreeChain{}, strikes_of(kSpot))), 0);
        QVERIFY(market::implied_vol_grid(c, {}).isEmpty());
    }

    void a_strike_keeps_its_volatility_as_the_forward_grows() {
        // A volatility that hangs on the strike in money. In two years the forward is 8 % above the spot:
        // read by moneyness, the 100 strike would get the volatility of the 108 one.
        const QVector<int> days{30, 730};
        const auto vol_of_strike = [](double strike) { return 0.45 - 0.002 * strike; };
        const FreeChain c = make_chain(days, [&](double k, int e) {
            return vol_of_strike(kSpot * std::exp(kRate * days[e] / 365.0) * std::exp(k));
        });
        const QVector<double> strikes = strikes_of(kSpot);
        const SurfaceGrid g = market::implied_vol_grid(c, strikes);
        for (double m : {0.95, 1.0, 1.05})
            for (int e : {0, 1})
                QVERIFY2(std::fabs(g[row_of(m)][e] - vol_of_strike(m * kSpot)) < 0.002,
                         qPrintable(text(g[row_of(m)][e], vol_of_strike(m * kSpot))));
        QVERIFY(c.surface_iv[row_of(1.0)][1] < vol_of_strike(kSpot) - 0.01); // by K / forward
    }

    void the_volatility_at_a_delta() {
        const auto vol_at = [](double k) { return 0.30 - 0.20 * k; };
        const FreeChain c = make_chain({60}, [&](double k, int) { return vol_at(k); });
        const market::SmileCurve smile(c, 0);
        const double t = 60 / 365.0;
        for (double delta : {0.10, 0.25, 0.50, 0.75, 0.90}) {
            // The strike with that delta, from the volatility that was put in.
            double lo = -0.5, hi = 0.5;
            for (int i = 0; i < 60; ++i) {
                const double k = 0.5 * (lo + hi), sd = vol_at(k) * std::sqrt(t);
                (0.5 * std::erfc((k / sd - 0.5 * sd) / std::sqrt(2.0)) > delta ? lo : hi) = k;
            }
            QVERIFY2(std::fabs(smile.at_call_delta(delta) - vol_at(lo)) < 0.001,
                     qPrintable(text(smile.at_call_delta(delta), vol_at(lo))));
        }
        const auto& stats = c.expiries[0].smile;
        QVERIFY(stats.has_25d);
        QVERIFY2(std::fabs(smile.at_call_delta(0.25) - stats.iv_25c) < 0.002,
                 qPrintable(text(smile.at_call_delta(0.25), stats.iv_25c)));
        QVERIFY2(std::fabs(smile.at_call_delta(0.75) - stats.iv_25p) < 0.002,
                 qPrintable(text(smile.at_call_delta(0.75), stats.iv_25p)));
        QVERIFY(std::isnan(smile.at_call_delta(0.0)) && std::isnan(smile.at_call_delta(1.0)));
        // Beyond the last quote: that one's volatility, never the one at the money.
        QVERIFY(std::isnan(smile.at(-1.0)));
        QVERIFY(std::fabs(smile.nearest(-1.0) - vol_at(c.expiries[0].k_lo)) < 0.01);
        QCOMPARE(smile.nearest(0.05), smile.at(0.05));
        QVERIFY(std::isnan(market::SmileCurve(c, 7).nearest(0.0)));
        QVERIFY(std::isnan(market::SmileCurve(c, 7).at_call_delta(0.5)));
        QVERIFY(std::isnan(market::SmileCurve(FreeChain{}, 0).at(0.0)));
    }

    void the_width_of_the_market() {
        const FreeChain c = make_chain({90}, [](double, int) { return 0.25; }, {}, 0.10);
        const SurfaceGrid g = market::spread_grid(c, strikes_of(kSpot));
        const double call = pricing::bs_call(kSpot, 1.05 * kSpot, 90 / 365.0, kRate, 0.25);
        const double v = g[row_of(1.05)][0];
        QVERIFY2(std::fabs(v - 1e4 * 0.10 / call) < 20, qPrintable(text(v, 1e4 * 0.10 / call)));
        QVERIFY(g[row_of(1.2)][0] > v); // further out, wider
        QCOMPARE(finite_cells(market::spread_grid(FreeChain{}, strikes_of(kSpot))), 0);
    }

    void dividends_come_back_from_parity() {
        const FreeChain c = make_chain({30, 180, 365}, [](double, int) { return 0.25; }, {0.0, 1.2, 2.5});
        const market::DividendGrid d = market::implied_dividends(c);
        QCOMPARE(d.strikes, QVector<double>({98, 99, 100, 101, 102}));
        const QVector<double> want{0.0, 1.2, 2.5};
        for (const auto& row : d.value)
            for (int e = 0; e < 3; ++e)
                QVERIFY2(std::fabs(row[e] - want[e]) < 0.01, qPrintable(text(row[e], want[e])));
        QCOMPARE(market::implied_dividends(c, 0).strikes.size(), 0);
    }

    void no_dividends_at_an_assumed_rate() {
        FreeChain c = make_chain({365}, [](double, int) { return 0.25; }, {2.5});
        QVERIFY(c.rates_known);
        market::analyse_chain(c, {}, 0.05); // no Treasury curve
        QVERIFY(!c.rates_known);
        QVERIFY(market::implied_dividends(c).strikes.isEmpty());
        c.rates_known = true;
        c.spot = market::kNoValue;
        QVERIFY(market::implied_dividends(c).strikes.isEmpty());
    }

    void no_max_pain_without_open_interest() {
        FreeChain c = make_chain({30}, [](double, int) { return 0.25; });
        QVERIFY(std::isnan(c.expiries[0].max_pain));
        for (auto& q : c.quotes)
            q.open_interest = q.strike == 100 ? 10 : 0;
        market::analyse_chain(c, flat_curve(), 0.04);
        QCOMPARE(c.expiries[0].max_pain, 100.0);
    }

    void a_recorded_chain() {
        QFile f(QFINDTESTDATA("data/derivatives/spy_chain_cboe_sample.json"));
        if (!f.open(QIODevice::ReadOnly))
            QSKIP("fixture not found");
        FreeChain c = market::parse_free_chain(f.readAll());
        market::analyse_chain(c, flat_curve(), 0.04);
        const auto strikes = strikes_of(c.spot);
        const SurfaceGrid iv = market::implied_vol_grid(c, strikes), lv = market::local_vol_grid(c, strikes),
                          width = market::spread_grid(c, strikes);
        QVERIFY(finite_cells(lv) > 0 && finite_cells(width) > 0);
        for (const auto& row : lv)
            for (double v : row)
                QVERIFY2(std::isnan(v) || (v > 0.01 && v < 1.5), qPrintable(QString::number(v)));
        // At the money it is close to the implied volatility.
        const int atm = row_of(1.0);
        for (int e = 0; e < c.expiries.size(); ++e)
            QVERIFY2(std::fabs(lv[atm][e] - iv[atm][e]) < 0.02, qPrintable(text(lv[atm][e], iv[atm][e])));
        for (const auto& row : width)
            for (double v : row)
                QVERIFY2(std::isnan(v) || (v >= 0 && v <= 20000), qPrintable(QString::number(v)));
    }
};

QTEST_APPLESS_MAIN(TestChainSurfaces)
#include "tst_chain_surfaces.moc"

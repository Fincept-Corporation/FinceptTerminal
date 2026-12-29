#include "services/options/ChainSurfaces.h"

#include <QHash>
#include <QMap>

#include <algorithm>
#include <cmath>

namespace fincept::services::options::market {

namespace {

constexpr double kQuotedMargin = 0.02; // in k, past the outermost quoted strike
constexpr double kMinDensity = 0.1;    // below it the quotes are a hair from arbitrage: dividing by it is noise

SurfaceGrid csf_empty_grid(const FreeChain& chain, const QVector<double>& strikes) {
    return SurfaceGrid(strikes.size(), QVector<double>(chain.expiries.size(), kNoValue));
}

/// Whether the expiry's fitted smile stands for quotes at log-moneyness k.
bool csf_smile_at(const FreeExpiry& x, double k) {
    return x.svi.ok && x.svi.rmse_vol < kMaxFitErrorVol && x.years > 0 && k >= x.k_lo - kQuotedMargin &&
           k <= x.k_hi + kQuotedMargin;
}

} // namespace

SurfaceGrid implied_vol_grid(const FreeChain& chain, const QVector<double>& strikes) {
    SurfaceGrid grid = csf_empty_grid(chain, strikes);
    for (int e = 0; e < chain.expiries.size(); ++e) {
        const SmileCurve smile(chain, e);
        for (int row = 0; row < grid.size(); ++row)
            grid[row][e] = smile.at(std::log(strikes[row] / chain.expiries[e].forward));
    }
    return grid;
}

SurfaceGrid local_vol_grid(const FreeChain& chain, const QVector<double>& strikes) {
    SurfaceGrid grid = csf_empty_grid(chain, strikes);
    for (int row = 0; row < grid.size(); ++row) {
        for (int e = 0; e < chain.expiries.size(); ++e) {
            const FreeExpiry& x = chain.expiries[e];
            const double k = std::log(strikes[row] / x.forward); // the forward grows with the term
            if (!csf_smile_at(x, k))
                continue;
            const FreeExpiry* before = nullptr;
            for (int b = e - 1; b >= 0 && !before; --b)
                if (csf_smile_at(chain.expiries[b], k))
                    before = &chain.expiries[b];
            const double w0 = before ? vol::svi_w(before->svi.params, k) : 0.0;
            const double t0 = before ? before->years : 0.0;
            const double slope = x.years > t0 ? (vol::svi_w(x.svi.params, k) - w0) / (x.years - t0) : 0.0;
            const double density = vol::svi_density_g(x.svi.params, k);
            if (slope > 0 && density >= kMinDensity)
                grid[row][e] = std::sqrt(slope / density);
        }
    }
    return grid;
}

SurfaceGrid spread_grid(const FreeChain& chain, const QVector<double>& strikes) {
    SurfaceGrid grid = csf_empty_grid(chain, strikes);
    const int rows = strikes.size();
    if (rows < 2)
        return grid;
    const double half_step = 0.5 * (strikes[1] - strikes[0]) + 1e-9;
    for (int e = 0; e < chain.expiries.size(); ++e) {
        const FreeExpiry& x = chain.expiries[e];
        if (!(x.forward > 0))
            continue;
        QVector<double> nearest(rows, half_step);
        for (int i = x.begin; i < x.end; ++i) {
            const FreeOptionQuote& q = chain.quotes[i];
            if (!q.quoted() || q.is_call != (q.strike >= x.forward))
                continue;
            for (int row = 0; row < rows; ++row) {
                const double gap = std::fabs(q.strike - strikes[row]);
                if (gap > nearest[row])
                    continue;
                nearest[row] = gap;
                grid[row][e] = 1e4 * (q.ask - q.bid) / (0.5 * (q.ask + q.bid));
            }
        }
    }
    return grid;
}

DividendGrid implied_dividends(const FreeChain& chain, int count) {
    constexpr double kNearSpot = 0.05; // further out one side is mostly intrinsic value and trades wide
    DividendGrid out;
    if (!chain.rates_known || !(chain.spot > 0))
        return out;
    QVector<QHash<double, double>> by_expiry(chain.expiries.size()); // strike -> dividend
    QMap<double, int> seen;
    for (int e = 0; e < chain.expiries.size(); ++e) {
        const FreeExpiry& x = chain.expiries[e];
        for (int i = x.begin; i + 1 < x.end; ++i) { // sorted by strike, put before call
            const FreeOptionQuote& put = chain.quotes[i];
            const FreeOptionQuote& call = chain.quotes[i + 1];
            if (put.is_call || !call.is_call || put.strike != call.strike || !put.quoted() || !call.quoted() ||
                std::fabs(put.strike / chain.spot - 1.0) > kNearSpot)
                continue;
            by_expiry[e].insert(put.strike, chain.spot - 0.5 * (call.bid + call.ask - put.bid - put.ask) -
                                                put.strike * std::exp(-x.rate * x.years));
            ++seen[put.strike];
        }
    }
    // The strikes listed for the most expiries, the nearest of them first: comparable down the term.
    out.strikes = seen.keys().toVector();
    std::stable_sort(out.strikes.begin(), out.strikes.end(), [&](double a, double b) {
        if (seen.value(a) != seen.value(b))
            return seen.value(a) > seen.value(b);
        return std::fabs(a - chain.spot) < std::fabs(b - chain.spot);
    });
    if (out.strikes.size() > count)
        out.strikes.resize(std::max(count, 0));
    std::sort(out.strikes.begin(), out.strikes.end());
    for (const double strike : out.strikes) {
        QVector<double> row;
        for (const auto& dividends : by_expiry)
            row.append(dividends.value(strike, kNoValue));
        out.value.append(row);
    }
    return out;
}

} // namespace fincept::services::options::market

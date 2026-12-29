#pragma once
// ChainSurfaces — an analysed option chain by strike and expiry: implied and local volatility, how
// wide the market is, and the dividends priced in. Pure functions of a market::FreeChain
// (DerivMarketData), whichever source the quotes are from.

#include "services/options/DerivMarketData.h"

namespace fincept::services::options::market {

/// One value per strike (row) and expiry; NaN = none.
using SurfaceGrid = QVector<QVector<double>>;

/// Implied volatility (decimal) by the smile of each expiry (SmileCurve): none outside its quotes.
SurfaceGrid implied_vol_grid(const FreeChain& chain, const QVector<double>& strikes);

/// Local volatility (decimal) by Dupire's formula in total implied variance w(k, T), k = ln(K/F)
/// [Gatheral (2006), The Volatility Surface, eq. 1.10]:
///     local variance = (dw/dT) / g(k),   g = vol::svi_density_g
/// w(k) is the SVI smile fitted to each expiry; dw/dT is the step from the last earlier expiry that
/// is quoted at k (from zero when none is), so the variance is constant in between. None where the
/// expiry has no good fit, outside its quoted strikes, and where the quotes admit arbitrage or are
/// next to it (total variance falling with time, density not clearly positive).
SurfaceGrid local_vol_grid(const FreeChain& chain, const QVector<double>& strikes);

/// Bid-ask spread in basis points of the mid, of the out-of-the-money contract next to each strike (evenly
/// spaced, ascending); none when the next one is more than half a step away.
SurfaceGrid spread_grid(const FreeChain& chain, const QVector<double>& strikes);

struct DividendGrid {
    QVector<double> strikes; ///< next to the spot, ascending
    SurfaceGrid value;       ///< [strike][expiry], per share in the chain's currency
};

/// Present value of the dividends up to each expiry by put-call parity, S − (C − P) − K·e^(−rT), at
/// up to `count` strikes next to the spot. Empty without a spot, or when the chain was analysed at an
/// assumed rate: over a year one point of it moves the result by one percent of the strike.
DividendGrid implied_dividends(const FreeChain& chain, int count = 5);

} // namespace fincept::services::options::market

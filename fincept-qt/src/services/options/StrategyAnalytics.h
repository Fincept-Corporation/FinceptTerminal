#pragma once
// StrategyAnalytics — pure functions that turn a `Strategy` (+ the chain on screen) into the
// numbers the F&O Builder's ribbon and payoff chart show.
//
// The maths is StrategyMath's: each leg with its own expiry, breakevens and bounds over all
// prices, a lognormal probability of profit. This module speaks the F&O tab's terms: lots,
// lot sizes, expiry texts, a chain's quotes and the moment they are from.
//
// Model: Black-Scholes at the rate and carry the chain was priced with. "At expiry" is the first
// expiry among the active legs; a leg that expires later is valued with the model at that
// moment. A futures leg follows the underlying one to one.
//
// What cannot be computed is NaN ("—" on screen), never a stand-in figure: no time to an
// expiry that cannot be read, no probability without the chain's own volatility.

#include "services/options/OptionChainTypes.h"
#include "services/options/OptionExpiry.h"

#include <QDateTime>
#include <QVector>

namespace fincept::services::options::analytics {

/// Knobs the caller can tune. All defaults are picker-friendly.
struct PayoffComputeOptions {
    /// Evenly spaced curve points across [spot_min, spot_max]; the strikes in between are
    /// added, so that the curve bends where the payoff does.
    int n_points = 201;

    /// Lower / upper bounds for the spot axis. 0 = auto: what the underlying can move by the
    /// first expiry (5 to 30 % around `current_spot`), wide enough for every strike and breakeven.
    double spot_min = 0.0;
    double spot_max = 0.0;

    /// Target date for the dashed pre-expiry curve, in calendar days from `now`. 0 = T+0
    /// (today's curve). From the first expiry on it is the expiry curve.
    int days_to_target = 0;

    /// Risk-free rate (decimal). Default mirrors fno.risk_free_rate.
    double risk_free_rate = 0.067;
    /// Dividend yield (decimal), as OptionChain::carry.
    double carry = 0.0;

    /// Volatility (decimal) for a leg without one of its own: a strike the chain does not
    /// carry, a price that implies none. 0 = none; such a leg then leaves no target curve.
    double fallback_iv = 0.0;

    /// Current spot: the middle of the auto bounds, and where the probability starts from.
    double current_spot = 0.0;

    /// Where the legs expire, and the moment their premiums and volatilities are from
    /// (invalid = the current time).
    ExpiryVenue venue = ExpiryVenue::India;
    QDateTime now;
};

/// The strategy with each leg's volatility as `chain` implies it now. Legs the chain does
/// not carry keep the volatility captured when they were added.
Strategy with_chain_ivs(Strategy s, const OptionChain& chain);

/// The payoff over the spot axis, ascending: P&L at the first expiry and at the target date
/// (NaN when it cannot be valued there). Empty when no leg is on, or one of them has no lot
/// size or strike yet.
QVector<PayoffPoint> compute_payoff(const Strategy& s, const PayoffComputeOptions& opts);

/// Spots within a curve where pnl_expiry reaches or leaves zero, ascending, interpolated
/// between its points. compute_all() has those of the whole price range.
QVector<double> compute_breakevens(const QVector<PayoffPoint>& curve);

/// Sum of the active legs' live Greeks × signed (lots × lot_size). Not valid when a leg has
/// none (not in `chain`, or without a usable price): a sum of the others would be the Greeks
/// of another position. Vega and rho stay in the struct's "per 1.00 σ / r" convention.
OptionGreeks combined_greeks(const Strategy& s, const OptionChain& chain);

/// Everything `StrategyAnalytics` carries, from the chain's quotes, spot, volatility and time.
/// Margin stays 0: it is the broker's (IBroker::get_basket_margins).
StrategyAnalytics compute_all(const Strategy& s, const OptionChain& chain, const PayoffComputeOptions& opts);

} // namespace fincept::services::options::analytics

#pragma once
// ChainMath — everything the F&O tab derives from one option chain's quotes: ATM strike,
// put/call ratio, max pain, and each leg's implied volatility and Greeks.
//
// chain_math::price() computes all of it in one go, so every figure on screen is from the same quotes,
// the same spot and the same moment. Pure functions: no clock, no I/O, no state between
// calls. OptionChainService feeds them; tests/tst_option_chain_math.cpp covers them.

#include "services/options/OptionChainTypes.h"

#include <QHash>

namespace fincept::services::options::chain_math {

/// Strike nearest to the spot; 0 without rows or a spot.
double atm_strike(const QVector<OptionChainRow>& rows, double spot);

/// Put OI / call OI; 0 without call OI. Also hands out both totals.
double put_call_ratio(const QVector<OptionChainRow>& rows, double& total_ce_oi, double& total_pe_oi);

/// The strike at which option holders would be paid least at expiry; 0 without any OI.
double max_pain(const QVector<OptionChainRow>& rows);

/// The price a leg is valued at: the middle of bid and ask when both are quoted, else the
/// last trade; 0 when there is neither.
double leg_price(const fincept::trading::BrokerQuote& q);

struct LegValue {
    double iv = 0;       ///< decimal; 0 = none
    OptionGreeks greeks; ///< greeks.valid == false: the price implies no usable volatility
};

/// Implied volatility from the leg's price, then BSM Greeks at that volatility (units of
/// OptionGreeks). None when the option has expired, an input is not positive, the price is
/// outside the no-arbitrage bounds, or the volatility is not in (0, 500 %].
LegValue value_leg(double spot, double strike, double years, double rate, double dividend_yield, bool is_call,
                   double price);

/// Sets ATM, PCR, totals, max pain, and each leg's IV and Greeks from the chain's own quotes
/// and spot. `years` left to expiry (0 = expired). What cannot be computed is cleared, never
/// kept from an earlier call.
void price(OptionChain& chain, double years, double rate, double dividend_yield = 0.0);

/// At-the-money implied volatility of a priced chain (decimal): the mean of call and put
/// where both have one; 0 without any.
double atm_iv(const OptionChain& chain);

/// Legs with a price or open interest.
int quoted_legs(const OptionChain& chain);

/// Whether `symbol` ("NIFTY29DEC2624000CE", "NSE:NIFTY26D2924000CE", "SPY 261218C00600000")
/// is a contract on `underlying`: its name, and then no further letter ("NIFTYNXT50...").
bool symbol_names(const QString& symbol, const QString& underlying);

/// The row that holds a strategy leg's contract; nullptr when the chain does not carry it:
/// another underlying or expiry, an unlisted strike, a futures leg. The same strike of
/// another series is another contract, with another price.
const OptionChainRow* leg_row(const OptionChain& chain, const StrategyLeg& leg);

/// A live tick on top of what is known of the leg. A tick often carries only a few fields:
/// the others keep their last value, except a bid / ask the new trade has left behind.
/// The day change is measured from the previous close already known when the tick has none.
fincept::trading::BrokerQuote merge_tick(const fincept::trading::BrokerQuote& held,
                                         const fincept::trading::BrokerQuote& tick);

/// Change of `oi` against `base` in percent; 0 ("not known") unless both are positive.
double oi_change_pct(qint64 oi, double base);

/// Per leg token, the open interest its day change is measured from: what the broker's own
/// percentage implies, else the previous session's close in `stored`. A leg with neither is
/// missing.
QHash<qint64, double> oi_bases(const OptionChain& chain, const QHash<qint64, qint64>& stored);

/// Sets every leg's OI change against `bases`; 0 ("not known") for a leg without one.
void apply_oi_bases(OptionChain& chain, const QHash<qint64, double>& bases);

/// Whether `price` is one the exchange takes: a whole number of ticks. Any price is without a tick.
bool on_tick(double price, double tick);

} // namespace fincept::services::options::chain_math

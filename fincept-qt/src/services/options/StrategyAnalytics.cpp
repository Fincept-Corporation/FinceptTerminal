#include "services/options/StrategyAnalytics.h"

#include "services/options/ChainMath.h"
#include "services/options/StrategyMath.h"

#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace fincept::services::options::analytics {

using fincept::trading::InstrumentType;

namespace {

constexpr double kStratNoValue = std::numeric_limits<double>::quiet_NaN();

/// A strategy in StrategyMath's terms: units of the underlying and years to each expiry.
struct StratPosition {
    strategy::Spec spec;
    strategy::Market market;
    bool complete = true; ///< every leg names a contract: type, strike and lot size
    bool timed = true;    ///< every expiry could be read
    bool valued = true;   ///< every option leg has a volatility
};

StratPosition strat_position(const Strategy& s, const PayoffComputeOptions& o) {
    StratPosition p;
    p.spec.multiplier = 1.0; // the quantities below are units already
    p.market.spot = o.current_spot;
    p.market.r = o.risk_free_rate;
    p.market.q = o.carry;
    const QDateTime now = o.now.isValid() ? o.now : QDateTime::currentDateTimeUtc();
    for (const StrategyLeg& leg : s.legs) {
        if (!leg.is_active || leg.lots == 0)
            continue;
        strategy::Leg l;
        l.quantity = double(leg.lots) * double(leg.lot_size);
        l.entry_price = leg.entry_price;
        if (leg.type == InstrumentType::FUT) {
            l.kind = strategy::LegKind::Underlying;
            p.complete = p.complete && leg.lot_size > 0;
        } else {
            const bool option = leg.type == InstrumentType::CE || leg.type == InstrumentType::PE;
            p.complete = p.complete && option && leg.strike > 0 && leg.lot_size > 0;
            l.kind = leg.type == InstrumentType::CE ? strategy::LegKind::Call : strategy::LegKind::Put;
            l.strike = leg.strike;
            l.iv = leg.iv_at_entry > 0 ? leg.iv_at_entry : o.fallback_iv;
            p.valued = p.valued && l.iv > 0;
            const auto years = option_years_left(leg.expiry, o.venue, now);
            p.timed = p.timed && years.has_value();
            l.expiry_years = years.value_or(0.0);
        }
        p.spec.legs.push_back(l);
    }
    if (!p.timed) // the payoff at each leg's own expiry is all that is left to say
        for (strategy::Leg& l : p.spec.legs)
            l.expiry_years = 0.0;
    return p;
}

/// Whether the P&L at the first expiry is known: a leg that expires later needs a volatility.
bool strat_known_at_expiry(const StratPosition& p) {
    if (!p.complete || p.spec.legs.empty())
        return false;
    const double first = strategy::first_expiry(p.spec);
    return p.valued || std::none_of(p.spec.legs.cbegin(), p.spec.legs.cend(), [first](const strategy::Leg& l) {
               return l.kind != strategy::LegKind::Underlying && l.expiry_years > first;
           });
}

/// Net premium. Positive = net debit (paid), negative = net credit (received). A future is
/// entered without one.
double strat_net_premium(const Strategy& s) {
    double net = 0;
    for (const StrategyLeg& leg : s.legs)
        if (leg.is_active && leg.type != InstrumentType::FUT)
            net += double(leg.lots) * double(leg.lot_size) * leg.entry_price;
    return net;
}

/// Whether the chain's spot and at-the-money volatility are those of the strategy: every leg
/// is on the chain's underlying, and the first of them expires with the chain.
bool strat_is_on_chain(const Strategy& s, const OptionChain& chain) {
    QDate first;
    for (const StrategyLeg& leg : s.legs) {
        if (!leg.is_active || leg.lots == 0)
            continue;
        if (!leg.symbol.isEmpty() && !chain_math::symbol_names(leg.symbol, chain.underlying))
            return false;
        if (leg.type == InstrumentType::FUT)
            continue;
        const QDate expiry = parse_option_expiry(leg.expiry);
        if (!first.isValid() || expiry < first)
            first = expiry;
    }
    return first.isValid() && first == parse_option_expiry(chain.expiry);
}

} // namespace

// ── Public API ──────────────────────────────────────────────────────────────

Strategy with_chain_ivs(Strategy s, const OptionChain& chain) {
    for (StrategyLeg& leg : s.legs) {
        const OptionChainRow* row = chain_math::leg_row(chain, leg);
        const double iv = !row ? 0.0 : leg.type == InstrumentType::CE ? row->ce_iv : row->pe_iv;
        if (iv > 0)
            leg.iv_at_entry = iv;
    }
    return s;
}

QVector<PayoffPoint> compute_payoff(const Strategy& s, const PayoffComputeOptions& opts) {
    QVector<PayoffPoint> out;
    const StratPosition p = strat_position(s, opts);
    if (!strat_known_at_expiry(p))
        return out;

    const double expiry = strategy::first_expiry(p.spec);
    double lo = opts.spot_min;
    double hi = opts.spot_max;
    if (lo <= 0 || hi <= lo) {
        double strike_lo = std::numeric_limits<double>::infinity();
        double strike_hi = 0;
        double iv = opts.fallback_iv;
        for (const strategy::Leg& l : p.spec.legs) {
            if (l.kind == strategy::LegKind::Underlying)
                continue;
            strike_lo = std::min(strike_lo, l.strike);
            strike_hi = std::max(strike_hi, l.strike);
            iv = std::max(iv, l.iv);
        }
        const double anchor = opts.current_spot > 0 ? opts.current_spot
                              : strike_hi > 0       ? 0.5 * (strike_lo + strike_hi)
                                                    : p.spec.legs.front().entry_price;
        if (!(anchor > 0))
            return out;
        // Four standard deviations; without a volatility or a time the full 30 %.
        const double move = p.timed && iv > 0 ? std::clamp(4.0 * iv * std::sqrt(expiry), 0.05, 0.30) : 0.30;
        lo = anchor * (1.0 - move);
        hi = anchor * (1.0 + move);
        if (strike_hi > 0) {
            lo = std::min(lo, 0.98 * strike_lo);
            hi = std::max(hi, 1.02 * strike_hi);
        }
        for (const double be : strategy::breakevens(p.spec, p.market)) {
            // One far away (a leg entered at a price that makes no sense) would flatten the rest.
            if (be > 0.5 * anchor && be < 2.0 * anchor) {
                lo = std::min(lo, 0.98 * be);
                hi = std::max(hi, 1.02 * be);
            }
        }
    }

    const int n = std::max(opts.n_points, 2);
    std::vector<double> spots;
    spots.reserve(size_t(n) + p.spec.legs.size());
    for (int i = 0; i < n; ++i)
        spots.push_back(lo + (hi - lo) * i / (n - 1));
    for (const strategy::Leg& l : p.spec.legs)
        if (l.kind != strategy::LegKind::Underlying && l.strike > lo && l.strike < hi)
            spots.push_back(l.strike);
    std::sort(spots.begin(), spots.end());
    spots.erase(std::unique(spots.begin(), spots.end()), spots.end());

    const double target = std::clamp(opts.days_to_target / 365.0, 0.0, expiry);
    const bool has_target = p.timed && p.valued;
    out.reserve(qsizetype(spots.size()));
    for (const double S : spots) {
        PayoffPoint point;
        point.spot = S;
        point.pnl_expiry = strategy::pnl_at(p.spec, p.market, S, expiry);
        point.pnl_target = has_target ? strategy::pnl_at(p.spec, p.market, S, target) : kStratNoValue;
        out.append(point);
    }
    return out;
}

QVector<double> compute_breakevens(const QVector<PayoffPoint>& curve) {
    QVector<double> bes;
    for (qsizetype i = 0; i < curve.size(); ++i) {
        const double a = curve[i].pnl_expiry;
        const bool last = i + 1 == curve.size();
        if (a == 0) {
            // Zero throughout a range (a leg entered at 0): only its ends are breakevens.
            const bool from_zero = i == 0 || curve[i - 1].pnl_expiry == 0;
            const bool to_zero = last || curve[i + 1].pnl_expiry == 0;
            if (!from_zero || !to_zero)
                bes.append(curve[i].spot);
            continue;
        }
        if (last)
            break;
        const double b = curve[i + 1].pnl_expiry;
        if ((a < 0 && b > 0) || (a > 0 && b < 0))
            bes.append(curve[i].spot + a / (a - b) * (curve[i + 1].spot - curve[i].spot));
    }
    return bes;
}

OptionGreeks combined_greeks(const Strategy& s, const OptionChain& chain) {
    OptionGreeks sum;
    for (const StrategyLeg& leg : s.legs) {
        if (!leg.is_active || leg.lots == 0)
            continue;
        const double units = double(leg.lots) * double(leg.lot_size);
        if (leg.lot_size <= 0)
            return {};
        if (leg.type == InstrumentType::FUT) {
            sum.delta += units;
            sum.valid = true;
            continue;
        }
        const OptionChainRow* row = chain_math::leg_row(chain, leg);
        if (!row)
            return {};
        const OptionGreeks& g = leg.type == InstrumentType::CE ? row->ce_greeks : row->pe_greeks;
        if (!g.valid)
            return {};
        sum.delta += units * g.delta;
        sum.gamma += units * g.gamma;
        sum.theta += units * g.theta;
        sum.vega += units * g.vega;
        sum.rho += units * g.rho;
        sum.valid = true;
    }
    return sum;
}

StrategyAnalytics compute_all(const Strategy& s, const OptionChain& chain, const PayoffComputeOptions& opts) {
    StrategyAnalytics out;
    out.max_profit = out.max_loss = out.pop = out.premium_paid = kStratNoValue;

    PayoffComputeOptions o = opts;
    const double atm_iv = chain_math::atm_iv(chain);
    if (o.current_spot <= 0)
        o.current_spot = chain.spot;
    if (o.fallback_iv <= 0)
        o.fallback_iv = atm_iv;
    if (!o.now.isValid() && chain.timestamp_ms > 0)
        o.now = QDateTime::fromMSecsSinceEpoch(chain.timestamp_ms, QTimeZone::UTC);

    const StratPosition p = strat_position(with_chain_ivs(s, chain), o);
    if (!p.complete || p.spec.legs.empty())
        return out;
    out.premium_paid = strat_net_premium(s);
    out.combined = combined_greeks(s, chain);
    if (!strat_known_at_expiry(p))
        return out;

    const strategy::Extremes ex = strategy::extremes(p.spec, p.market);
    constexpr double kUnlimited = std::numeric_limits<double>::infinity();
    out.max_profit = ex.profit_unbounded ? kUnlimited : ex.max_profit;
    out.max_loss = ex.loss_unbounded ? -kUnlimited : ex.max_loss;
    for (const double be : strategy::breakevens(p.spec, p.market))
        out.breakevens.append(be);

    if (!p.timed || !(o.current_spot > 0) || !strat_is_on_chain(s, chain))
        return out;
    if (!(strategy::first_expiry(p.spec) > 0)) // expired: no longer a matter of chance
        out.pop = strategy::pnl_at(p.spec, p.market, o.current_spot, 0.0) > 0 ? 1.0 : 0.0;
    else if (const auto pop = strategy::probability_of_profit(p.spec, p.market, atm_iv); pop.valid)
        out.pop = pop.pop;
    return out;
}

} // namespace fincept::services::options::analytics

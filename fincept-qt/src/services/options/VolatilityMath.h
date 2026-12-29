#pragma once
// VolatilityMath — what option prices say about the moves to come, for the F&O tab's volatility view: the expected
// move, the skew of the smile, where today's volatility stands within the past year, and the gamma of the contracts
// outstanding.
//
// Pure functions, no clock, no I/O; NaN = cannot be computed. Covered by tests/tst_volatility_math.cpp.

#include "services/options/ChainMath.h"
#include "services/options/IvPercentile.h"
#include "services/options/OptionChainTypes.h"
#include "services/options/OptionPricing.h"

#include <QMap>
#include <QPair>
#include <QPointF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::options::volatility {

inline constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
inline constexpr double kSessionsPerYear = 252.0;

// ── Expected move ───────────────────────────────────────────────────────────

struct ExpectedMove {
    double straddle = kNone;  ///< the call and the put at the money: what the market pays for the move to expiry
    double to_expiry = kNone; ///< one standard deviation until then, at the money volatility
    double one_day = kNone;   ///< one standard deviation over one trading day
};

/// Of a priced chain with `years` left, in points of the underlying.
inline ExpectedMove expected_move(const OptionChain& chain, double years) {
    ExpectedMove m;
    for (const OptionChainRow& row : chain.rows) {
        if (row.strike != chain.atm_strike)
            continue;
        const double call = chain_math::leg_price(row.ce_quote), put = chain_math::leg_price(row.pe_quote);
        if (call > 0 && put > 0)
            m.straddle = call + put;
    }
    const double iv = chain_math::atm_iv(chain);
    if (iv > 0 && chain.spot > 0 && years > 0) {
        m.to_expiry = chain.spot * iv * std::sqrt(years);
        m.one_day = chain.spot * iv / std::sqrt(kSessionsPerYear);
    }
    return m;
}

// ── Skew ────────────────────────────────────────────────────────────────────

/// The implied volatility at which the out-of-the-money call or put has this delta (0.25), between the two strikes
/// around it; NaN when the chain has none on one side of it.
inline double iv_at_delta(const OptionChain& chain, bool is_call, double delta) {
    double under = 0, under_iv = kNone, over = 1, over_iv = kNone; // the closest deltas below and above
    for (const OptionChainRow& row : chain.rows) {
        if (is_call ? row.strike < chain.spot : row.strike > chain.spot)
            continue;
        const OptionGreeks& g = is_call ? row.ce_greeks : row.pe_greeks;
        const double iv = is_call ? row.ce_iv : row.pe_iv;
        const double d = std::abs(g.delta);
        if (!g.valid || !(iv > 0))
            continue;
        if (d <= delta && d > under) {
            under = d;
            under_iv = iv;
        }
        if (d >= delta && d < over) {
            over = d;
            over_iv = iv;
        }
    }
    if (std::isnan(under_iv) || std::isnan(over_iv))
        return kNone;
    return over > under ? under_iv + (over_iv - under_iv) * (delta - under) / (over - under) : over_iv;
}

struct Skew {
    double put = kNone;           ///< of the 25-delta put
    double call = kNone;          ///< of the 25-delta call
    double risk_reversal = kNone; ///< call less put: negative = protection against a fall costs more
    double butterfly = kNone;     ///< how far both lie above the volatility at the money, on average
};

inline Skew skew(const OptionChain& chain) {
    Skew s{iv_at_delta(chain, false, 0.25), iv_at_delta(chain, true, 0.25), kNone, kNone};
    s.risk_reversal = s.call - s.put;
    if (const double atm = chain_math::atm_iv(chain); atm > 0)
        s.butterfly = (s.call + s.put) / 2 - atm;
    return s;
}

// ── Volatility over time ────────────────────────────────────────────────────

/// The at-the-money volatility of one expiry.
struct TermPoint {
    double days = 0; ///< left until it
    double iv = 0;   ///< decimal
};

/// The volatility of an option with `days` left: between the expiries around it, linear in the variance until then.
/// Only one side has an expiry: its volatility when it is not further than half of `days` away. The last days of an
/// option are left out: there a volatility is mostly the size of a tick.
inline double constant_maturity_iv(const QVector<TermPoint>& points, double days = 30) {
    constexpr double kLastDays = 5;
    const TermPoint *before = nullptr, *after = nullptr;
    for (const TermPoint& p : points) {
        if (!(p.iv > 0) || p.days < kLastDays)
            continue;
        if (p.days <= days && (!before || p.days > before->days))
            before = &p;
        if (p.days >= days && (!after || p.days < after->days))
            after = &p;
    }
    if (before && after && after->days > before->days) {
        const double v0 = before->iv * before->iv * before->days, v1 = after->iv * after->iv * after->days;
        const double v = v0 + (v1 - v0) * (days - before->days) / (after->days - before->days);
        return v > 0 ? std::sqrt(v / days) : kNone;
    }
    const TermPoint* only = before ? before : after;
    return only && std::abs(only->days - days) <= days / 2 ? only->iv : kNone;
}

/// Where `now` stands among the volatilities of `earlier` days.
struct Standing {
    int days = 0; ///< that `earlier` holds
    double low = kNone, high = kNone;
    double rank = kNone;       ///< 0 = the lowest, 100 = the highest of them
    double percentile = kNone; ///< the share of the days with a lower one
};

inline Standing standing(const QVector<double>& earlier, double now) {
    Standing s;
    s.days = int(earlier.size());
    if (earlier.isEmpty() || !(now > 0))
        return s;
    const auto [lowest, highest] = std::minmax_element(earlier.cbegin(), earlier.cend());
    s.low = std::min(*lowest, now);
    s.high = std::max(*highest, now);
    if (s.high > s.low)
        s.rank = 100.0 * (now - s.low) / (s.high - s.low);
    s.percentile = iv_percentile(earlier, now);
    return s;
}

/// Volatility of the last `n` daily moves up to `closes[last]`, per year. NaN when one of them is no move but a split
/// (prices as traded halve overnight).
inline double realised_volatility(const QVector<double>& closes, int last, int n = 21) {
    constexpr double kNoMove = 0.4;
    if (n < 2 || last < n || last >= closes.size())
        return kNone;
    double sum = 0, squares = 0;
    for (int i = last - n + 1; i <= last; ++i) {
        if (!(closes[i] > 0) || !(closes[i - 1] > 0))
            return kNone;
        const double move = std::log(closes[i] / closes[i - 1]);
        if (std::abs(move) > kNoMove)
            return kNone;
        sum += move;
        squares += move * move;
    }
    const double variance = (squares - sum * sum / n) / (n - 1);
    return std::sqrt(std::max(0.0, variance) * kSessionsPerYear);
}

// ── Gamma of the contracts outstanding ──────────────────────────────────────

/// The open contracts of one strike and expiry.
struct OpenOptions {
    bool is_call = true;
    double strike = 0;
    double years = 0;
    double iv = 0; ///< decimal
    double rate = 0;
    double carry = 0;
    double shares = 0; ///< that the open interest stands for
};

/// The shares, in money, that dealers have to trade for every 1 % the underlying moves, to stay hedged. Positive:
/// against the move (they sell into a rise and buy into a fall), which calms it; negative: with the move. Nobody
/// publishes who holds what. This is the usual assumption: customers have sold the calls and bought the puts, so that
/// dealers are long the calls and short the puts.
struct GammaProfile {
    struct Strike {
        double strike = 0;
        double calls = 0; ///< positive
        double puts = 0;  ///< negative
    };
    QVector<Strike> strikes;  ///< ascending
    double net = kNone;       ///< of all strikes, at the spot
    double flip = kNone;      ///< the level nearest to the spot at which the net figure changes its sign
    QVector<QPointF> by_spot; ///< the net figure if the underlying stood elsewhere, every volatility unchanged
};

/// The figure of one series with the underlying at `spot`.
inline double hedge_per_percent(const OpenOptions& o, double spot) {
    if (!(o.shares > 0) || !(o.iv > 0) || !(o.years > 0) || !(o.strike > 0) || !(spot > 0))
        return 0;
    const double deviation = o.iv * std::sqrt(o.years);
    const double d1 = (std::log(spot / o.strike) + (o.rate - o.carry) * o.years) / deviation + deviation / 2;
    const double gamma = std::exp(-o.carry * o.years) * pricing::normal_pdf(d1) / (spot * deviation);
    return (o.is_call ? 1 : -1) * gamma * o.shares * spot * spot * 0.01;
}

/// `reach`: how far to both sides of the spot the profile goes.
inline GammaProfile gamma_profile(const QVector<OpenOptions>& open, double spot, double reach = 0.15) {
    GammaProfile out;
    if (!(spot > 0))
        return out;
    QMap<double, GammaProfile::Strike> by_strike;
    QVector<OpenOptions> counted;
    for (const OpenOptions& o : open) {
        const double figure = hedge_per_percent(o, spot);
        if (figure == 0)
            continue;
        counted.append(o);
        GammaProfile::Strike& s = by_strike[o.strike];
        s.strike = o.strike;
        (o.is_call ? s.calls : s.puts) += figure;
    }
    if (counted.isEmpty())
        return out;
    out.strikes = QVector<GammaProfile::Strike>(by_strike.cbegin(), by_strike.cend());
    constexpr int kSteps = 30; // to each side
    for (int i = -kSteps; i <= kSteps; ++i) {
        const double level = spot * (1 + reach * i / kSteps);
        double net = 0;
        for (const OpenOptions& o : counted)
            net += hedge_per_percent(o, level);
        out.by_spot.append({level, net});
    }
    out.net = out.by_spot[kSteps].y();
    for (int i = 1; i < out.by_spot.size(); ++i) {
        const QPointF a = out.by_spot[i - 1], b = out.by_spot[i];
        if ((a.y() < 0) == (b.y() < 0))
            continue;
        const double level = a.x() + (b.x() - a.x()) * a.y() / (a.y() - b.y());
        if (std::isnan(out.flip) || std::abs(level - spot) < std::abs(out.flip - spot))
            out.flip = level;
    }
    return out;
}

} // namespace fincept::services::options::volatility

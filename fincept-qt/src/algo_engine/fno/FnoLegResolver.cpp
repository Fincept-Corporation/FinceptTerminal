#include "algo_engine/fno/FnoLegResolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::algo::fno {

using fincept::services::options::OptionChain;
using fincept::services::options::OptionChainRow;

// Deltas come in steps. A target this far outside those of the chain counts as its last one.
static constexpr double kFnoDeltaTolerance = 0.02;

static int FnoLegResolver_nearest_strike_index(const OptionChain& chain, double strike) {
    int idx = -1;
    double best = std::numeric_limits<double>::max();
    for (int i = 0; i < chain.rows.size(); ++i) {
        const double d = std::abs(chain.rows[i].strike - strike);
        if (d < best) {
            best = d;
            idx = i;
        }
    }
    return idx;
}

static QString FnoLegResolver_number(double v) {
    return QString::number(v, 'g', 10);
}

static QString FnoLegResolver_strikes(const OptionChain& chain) {
    return FnoLegResolver::tr("%1 to %2")
        .arg(FnoLegResolver_number(chain.rows.first().strike), FnoLegResolver_number(chain.rows.last().strike));
}

// A rule names one contract, and that one or none is traded. The nearest there is would be
// another trade: a hedge that lands on the strike it is to protect, say.
ResolvedLeg FnoLegResolver::resolve_one(const AlgoFnoLeg& leg, const OptionChain& chain) {
    ResolvedLeg out;
    out.kind = leg.kind;
    out.side = leg.side;
    out.lots = leg.lots;

    if (chain.rows.isEmpty()) {
        out.error = tr("the option chain is empty");
        return out;
    }
    if (leg.kind != QLatin1String("CE") && leg.kind != QLatin1String("PE")) {
        out.error = tr("only option legs (CE, PE) can be traded");
        return out;
    }
    const bool is_call = (leg.kind == QLatin1String("CE"));

    int idx = -1;
    if (leg.strike_mode == QLatin1String("ABSOLUTE")) {
        idx = FnoLegResolver_nearest_strike_index(chain, leg.strike_value);
        if (idx >= 0 && std::abs(chain.rows[idx].strike - leg.strike_value) > 1e-6) {
            out.error = tr("strike %1 is not in the option chain (%2)")
                            .arg(FnoLegResolver_number(leg.strike_value), FnoLegResolver_strikes(chain));
            return out;
        }
    } else if (leg.strike_mode == QLatin1String("ATM") || leg.strike_mode == QLatin1String("ATM_OFFSET")) {
        if (!(chain.atm_strike > 0)) {
            out.error = tr("the at-the-money strike is unknown, the option chain has no price of the underlying");
            return out;
        }
        const int offset =
            leg.strike_mode == QLatin1String("ATM") ? 0 : static_cast<int>(std::lround(leg.strike_value));
        idx = FnoLegResolver_nearest_strike_index(chain, chain.atm_strike) + offset;
        if (idx < 0 || idx >= chain.rows.size()) {
            out.error = tr("ATM %1 is outside the option chain (%2)")
                            .arg((offset > 0 ? QStringLiteral("+") : QString()) + QString::number(offset),
                                 FnoLegResolver_strikes(chain));
            return out;
        }
    } else if (leg.strike_mode == QLatin1String("DELTA")) {
        const double target = std::abs(leg.strike_value);
        double best = std::numeric_limits<double>::max();
        double lowest = std::numeric_limits<double>::max();
        double highest = 0;
        for (int i = 0; i < chain.rows.size(); ++i) {
            const auto& g = is_call ? chain.rows[i].ce_greeks : chain.rows[i].pe_greeks;
            if (!g.valid)
                continue;
            const double delta = std::abs(g.delta);
            lowest = std::min(lowest, delta);
            highest = std::max(highest, delta);
            if (std::abs(delta - target) < best) {
                best = std::abs(delta - target);
                idx = i;
            }
        }
        if (idx < 0) {
            out.error = tr("the option chain has no deltas");
            return out;
        }
        if (target < lowest - kFnoDeltaTolerance || target > highest + kFnoDeltaTolerance) {
            out.error = tr("no contract of the option chain is near delta %1 (it has %2 to %3)")
                            .arg(FnoLegResolver_number(target), QString::number(lowest, 'f', 2),
                                 QString::number(highest, 'f', 2));
            return out;
        }
    } else {
        out.error = tr("unknown strike rule %1").arg(leg.strike_mode);
        return out;
    }

    if (idx < 0 || idx >= chain.rows.size()) {
        out.error = tr("strike not found");
        return out;
    }
    const OptionChainRow& r = chain.rows[idx];
    out.strike = r.strike;
    out.token = is_call ? r.ce_token : r.pe_token;
    out.symbol = is_call ? r.ce_symbol : r.pe_symbol;
    out.valid = (out.token != 0 && !out.symbol.isEmpty());
    if (!out.valid)
        out.error = tr("the option chain has no contract at strike %1").arg(FnoLegResolver_number(r.strike));
    return out;
}

QVector<ResolvedLeg> FnoLegResolver::resolve(const QVector<AlgoFnoLeg>& legs, const OptionChain& chain) {
    QVector<ResolvedLeg> out;
    out.reserve(legs.size());
    for (const auto& l : legs)
        out.append(resolve_one(l, chain));
    return out;
}

} // namespace fincept::algo::fno

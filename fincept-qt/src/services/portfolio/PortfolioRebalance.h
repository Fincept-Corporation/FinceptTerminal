#pragma once
// PortfolioRebalance — the trades that move a book from its current weights to the
// weights of an optimiser result. Qt Core only and pure (tests/tst_portfolio_rebalance.cpp).
//
// Conventions
//   * Weights are fractions of the VALUED holdings, the base of HoldingWithQuote::weight.
//     Cash is not part of it: tracked cash is neither invested here nor does it enlarge a trade.
//   * One unit is worth market_value / quantity. That is the base currency with FX and minor
//     units applied; a quote is in the holding's own currency and must not divide base money.
//   * A valued holding the optimiser could not see (no price history) keeps its weight. The
//     optimised weights sum to 1 over the OTHER holdings, so each is scaled by
//     (1 − Σ kept weights). Without that the list buys more than it sells.
//   * A holding without a value (no price or no FX rate) has no weight and gets no trade.

#include "screens/portfolio/PortfolioTypes.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::portfolio {

struct RebalancePosition {
    QString symbol;
    double quantity = 0.0;
    double market_value = kAbsent; ///< base currency; NaN = not valued
    bool whole_units = false;      ///< trades in whole units only (shares, not coins or fund units)
};

enum class RebalanceAction {
    Hold,         ///< the change is below the threshold
    BelowOneUnit, ///< the change is worth less than half a unit of a whole-unit instrument
    Buy,
    Sell,
    NoHistory, ///< the optimiser had no price history: the holding keeps its weight
    NotValued, ///< no price or FX rate: no weight, no trade
};

struct RebalanceLine {
    QString symbol;
    RebalanceAction action = RebalanceAction::Hold;
    double current_weight = kAbsent; ///< fraction of the valued holdings
    double target_weight = kAbsent;  ///< same base; equals current_weight for NoHistory
    double quantity = 0.0;           ///< units to trade: + buy, − sell
    double value = 0.0;              ///< quantity × unit value, base currency
};

struct RebalancePlan {
    QVector<RebalanceLine> lines; ///< one per position, in the order given
    double base_value = 0.0;      ///< Σ value of the valued holdings
    double kept_weight = 0.0;     ///< Σ weight of the NoHistory holdings
    double turnover = 0.0;        ///< ½ Σ |target − current|, fraction
    double net_value = 0.0;       ///< Σ line values: > 0 needs cash, < 0 frees it (rounding, skipped changes)
};

/// `target`: optimised weight per symbol (fractions summing to 1 over the holdings the
/// optimiser saw; a symbol that is missing was not seen). A change smaller than
/// `min_change` (fraction of the book) is not traded.
inline RebalancePlan plan_rebalance(const QVector<RebalancePosition>& book, const QHash<QString, double>& target,
                                    double min_change = 0.005) {
    // Solvers return 1e-17 for "none": such a target closes the position.
    constexpr double kNothing = 1e-6;
    const auto valued = [](const RebalancePosition& p) {
        return std::isfinite(p.market_value) && p.market_value > 0.0 && p.quantity > 0.0;
    };
    const auto seen = [&target](const RebalancePosition& p) {
        const auto it = target.constFind(p.symbol);
        return it != target.constEnd() && std::isfinite(it.value());
    };

    RebalancePlan plan;
    plan.lines.reserve(book.size());
    for (const RebalancePosition& p : book)
        if (valued(p))
            plan.base_value += p.market_value;
    for (const RebalancePosition& p : book)
        if (valued(p) && !seen(p))
            plan.kept_weight += p.market_value / plan.base_value;

    for (const RebalancePosition& p : book) {
        RebalanceLine line;
        line.symbol = p.symbol;
        if (!valued(p)) {
            line.action = RebalanceAction::NotValued;
            plan.lines.append(line);
            continue;
        }
        line.current_weight = p.market_value / plan.base_value;
        if (!seen(p)) {
            line.target_weight = line.current_weight;
            line.action = RebalanceAction::NoHistory;
            plan.lines.append(line);
            continue;
        }
        const double wanted = std::max(0.0, target.value(p.symbol));
        const bool close = wanted < kNothing;
        line.target_weight = close ? 0.0 : wanted * (1.0 - plan.kept_weight);
        const double change = line.target_weight - line.current_weight;
        plan.turnover += std::abs(change) / 2.0;
        if (std::abs(change) < min_change) {
            plan.lines.append(line);
            continue;
        }
        const double unit_value = p.market_value / p.quantity;
        double units = close ? -p.quantity : change * plan.base_value / unit_value;
        if (p.whole_units)
            units = std::round(units);
        units = std::max(units, -p.quantity); // never sell more than is held
        if (units == 0.0) {
            line.action = RebalanceAction::BelowOneUnit;
            plan.lines.append(line);
            continue;
        }
        line.action = units > 0.0 ? RebalanceAction::Buy : RebalanceAction::Sell;
        line.quantity = units;
        line.value = units * unit_value;
        plan.net_value += line.value;
        plan.lines.append(line);
    }
    return plan;
}

} // namespace fincept::portfolio

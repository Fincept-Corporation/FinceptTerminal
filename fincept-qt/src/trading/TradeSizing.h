#pragma once
// TradeSizing — how much to buy or sell for the loss one is ready to take, what a trade with a stop
// and a target risks and can make, and how an order that is too large for the exchange is cut up.
//
// Pure, Qt Core only; covered by tests/tst_trade_sizing.cpp.

#include "trading/TradingTypes.h"
#include "trading/charges/ContractName.h"

#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::trading {

/// What one unit of `quantity` loses or makes per 1.00 of price: 100 for a US option contract
/// ("AAPL  250117C00190000"), else 1 (Indian contracts are counted in units, not lots).
inline double value_per_point(const QString& symbol) {
    const auto contract = contract_parts(symbol.section(QLatin1Char(':'), -1));
    return contract && contract->us_option ? 100.0 : 1.0;
}

/// An exchange's limit in whole lots. Some lists give the last quantity that passes (1800), some the
/// first that does not (1801): with a lot of 65 both mean 1755.
inline int limit_in_lots(int limit, int lot) {
    return limit > 0 && lot > 0 ? limit / lot * lot : 0;
}

/// `quantity` in orders of at most `most` each (0 = no limit).
inline QVector<double> order_pieces(double quantity, double most) {
    if (most <= 0 || quantity <= most + 1e-9)
        return {quantity};
    QVector<double> pieces;
    for (double left = quantity; left > 1e-9; left -= most)
        pieces.append(std::min(left, most));
    return pieces;
}

/// The largest quantity, in whole lots, that loses no more than `risk` between `entry` and `stop`;
/// 0 when not even one lot fits. `risk` is in the price's currency. `lot` 0 = any fraction
/// (crypto).
inline double quantity_for_risk(double risk, double entry, double stop, double lot, double per_point = 1.0) {
    const double loss = std::abs(entry - stop) * per_point;
    if (!(risk > 0) || !(entry > 0) || !(stop > 0) || !(loss > 0))
        return 0;
    const double quantity = risk / loss;
    return lot > 0 ? std::floor(quantity / lot + 1e-9) * lot : quantity;
}

struct TradeOutlook {
    double risk = 0;   // lost when the stop is hit; 0 = no stop
    double reward = 0; // made when the target is hit; 0 = no target
    /// How many times the risk the reward is; nothing without both.
    std::optional<double> ratio() const { return risk > 0 && reward > 0 ? std::optional(reward / risk) : std::nullopt; }
};

/// In the price's currency. A level on the wrong side of the entry counts as none.
inline TradeOutlook trade_outlook(OrderSide side, double quantity, double entry, double stop, double target,
                                  double per_point = 1.0) {
    const double sign = side == OrderSide::Buy ? 1 : -1;
    TradeOutlook out;
    if (!(quantity > 0) || !(entry > 0))
        return out;
    if (stop > 0)
        out.risk = std::max(0.0, (entry - stop) * sign * quantity * per_point);
    if (target > 0)
        out.reward = std::max(0.0, (target - entry) * sign * quantity * per_point);
    return out;
}

} // namespace fincept::trading

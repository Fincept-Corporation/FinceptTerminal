#pragma once
// Sizing rules of the crypto order ticket. Pure functions, unit-tested without widgets.

#include "trading/TradeSizing.h"

#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::screens::crypto {

/// The leverage this order gets: the ticket's for a contract, none for spot.
inline int effective_leverage(bool contract, int ticket_leverage) {
    return contract ? std::max(1, ticket_leverage) : 1;
}

/// The size `pct` percent of `balance` pays for at `price`, cut to 8 decimals (rounding up could
/// cost more than there is). The fee is charged on the whole order value while the margin is only
/// 1 / leverage of it: at 100x a 0.07 % fee takes 7 % of the money used.
inline double affordable_size(double balance, int leverage, double price, double fee_rate, int pct) {
    if (!(balance > 0.0) || !(price > 0.0) || pct <= 0 || !std::isfinite(balance) || !std::isfinite(price))
        return 0.0;
    const double fee = std::isfinite(fee_rate) ? std::max(0.0, fee_rate) : 0.0;
    const double cost_per_unit = price * (1.0 / std::max(1, leverage) + fee);
    const double size = balance * std::min(pct, 100) / 100.0 / cost_per_unit;
    return std::isfinite(size) ? std::floor(size * 1e8) / 1e8 : 0.0;
}

/// `pct` percent of a held amount, cut to 8 decimals (a spot sale is sized from the coins held).
inline double held_size(double held, int pct) {
    if (!(held > 0.0) || !std::isfinite(held) || pct <= 0)
        return 0.0;
    if (pct >= 100)
        return std::floor(held * 1e8) / 1e8;
    return std::floor(held * pct / 100.0 * 1e8) / 1e8;
}

/// The size that loses `risk` (in the pair's quote asset) when it is opened at `entry` and stopped at `stop`, the
/// taker fee of both orders included; cut to 8 decimals. 0 when a price is missing or the stop is on the wrong side.
inline double size_for_risk(double risk, bool buy, double entry, double stop, double fee_rate) {
    if (!(entry > 0.0) || !(stop > 0.0) || (buy ? stop >= entry : stop <= entry))
        return 0.0;
    const double fees = std::max(0.0, fee_rate) * (entry + stop);
    const double per_point = 1.0 + fees / std::abs(entry - stop); // a coin loses that much more per 1.00 of price
    return std::floor(trading::quantity_for_risk(risk, entry, stop, 0, per_point) * 1e8) / 1e8;
}

/// One limit order of a ladder.
struct Rung {
    double price = 0.0;
    double size = 0.0;
};

/// `total` spread over `count` limit orders at equal distances from `first` to `last`: all the same size, or `growing`
/// from 1 part at `first` to `count` parts at `last`. Sizes are cut to 8 decimals, prices to 10 digits. Empty when a
/// figure is missing or there is no distance to spread over.
inline QVector<Rung> ladder(double total, double first, double last, int count, bool growing) {
    if (!(total > 0.0) || !(first > 0.0) || !(last > 0.0) || first == last || count < 2)
        return {};
    QVector<Rung> rungs;
    const double parts = growing ? count * (count + 1) / 2.0 : count;
    for (int i = 0; i < count; ++i) {
        const double price = first + (last - first) * i / (count - 1);
        const double digits = std::pow(10.0, 9 - std::floor(std::log10(price)));
        rungs.append({std::round(price * digits) / digits,
                      std::floor(total * (growing ? i + 1 : 1) / parts * 1e8 + 1e-6) / 1e8});
    }
    return rungs;
}

/// What one unit costs on average once every rung has filled; 0 without rungs.
inline double average_price(const QVector<Rung>& rungs) {
    double value = 0.0, size = 0.0;
    for (const Rung& r : rungs) {
        value += r.price * r.size;
        size += r.size;
    }
    return size > 0.0 ? value / size : 0.0;
}

/// Whether a position with only its own margin behind it is liquidated before the price reaches the stop: it can lose
/// the margin less about half a percent of its value, which the exchanges want left.
inline bool liquidated_before(double entry, double stop, int leverage) {
    return leverage > 1 && entry > 0.0 && std::abs(entry - stop) / entry >= 1.0 / leverage - 0.005;
}

} // namespace fincept::screens::crypto

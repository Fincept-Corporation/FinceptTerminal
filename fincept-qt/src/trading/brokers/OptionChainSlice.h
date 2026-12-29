#pragma once
// slice_around_atm — keeps the `strike_count` strikes nearest the money of an option chain.
// Shared by the brokers whose option-chain endpoint returns every strike of an expiry.

#include "trading/TradingTypes.h"

#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::trading {

/// `sorted` is ordered by strike. At the money is the strike nearest `spot`; without a spot price
/// (spot <= 0) it is the strike where call and put trade closest together, and without those
/// prices the middle of the list. `strike_count` <= 0 returns the whole chain.
inline QVector<OptionChainEntry> slice_around_atm(const QVector<OptionChainEntry>& sorted, int strike_count,
                                                  double spot) {
    const int total = static_cast<int>(sorted.size());
    if (strike_count <= 0 || total <= strike_count)
        return sorted;

    int atm = total / 2;
    double best = std::numeric_limits<double>::max();
    for (int i = 0; i < total; ++i) {
        const OptionChainEntry& e = sorted.at(i);
        double distance = 0.0;
        if (spot > 0.0)
            distance = std::abs(e.strike_price - spot);
        else if (e.ce_quote.ltp > 0.0 && e.pe_quote.ltp > 0.0)
            distance = std::abs(e.ce_quote.ltp - e.pe_quote.ltp);
        else
            continue;
        if (distance < best) {
            best = distance;
            atm = i;
        }
    }
    return sorted.mid(std::clamp(atm - strike_count / 2, 0, total - strike_count), strike_count);
}

} // namespace fincept::trading

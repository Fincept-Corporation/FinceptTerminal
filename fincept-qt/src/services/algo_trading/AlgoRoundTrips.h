#pragma once
// AlgoRoundTrips — the stored fills of a deployment as closed trades, so that they are counted like
// the trades of its backtest. One trade is everything from the first entry fill until nothing is
// left open, however many orders, partial fills and option legs that took.

#include "algo_engine/PerformanceMetrics.h"
#include "services/algo_trading/AlgoMonitorStore.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::algo {

/// The closed trades in `fills` (newest first, as monitor_store::trades() returns them), oldest
/// first. `flat`: the deployment holds nothing now, so the newest trade is closed even if its
/// quantities do not add up: part of the position was closed by hand at the broker. A trade whose
/// result nothing here tells is left out.
inline QVector<fincept::algo::perf::ClosedTrade> round_trips(const QVector<AlgoTradeRow>& fills, bool flat) {
    struct Trip {
        fincept::algo::perf::ClosedTrade trade;
        QHash<QString, double> held; // contract -> quantity still open, negative = short
        double bought_for = 0;       // what the entry fills were worth
        double cash = 0;             // paid out by the fills: sales minus purchases
        bool left = false;           // at least one exit fill
        bool legs = false;
        bool is_flat() const {
            return std::all_of(held.cbegin(), held.cend(), [](double q) { return std::fabs(q) < 1e-9; });
        }
    };
    QVector<fincept::algo::perf::ClosedTrade> out;
    Trip trip;
    const auto close = [&out, &trip] {
        // Earlier versions wrote no result to the rows of option legs: it is in their prices.
        bool known = trip.left;
        if (trip.legs && trip.trade.net_pnl == 0 && trip.trade.gross_pnl == 0) {
            known = known && trip.is_flat();
            trip.trade.gross_pnl = trip.cash;
            trip.trade.net_pnl = trip.cash - trip.trade.fees;
        }
        if (known) {
            trip.trade.ret_pct = trip.bought_for > 0 ? trip.trade.net_pnl / trip.bought_for * 100.0 : 0.0;
            out.append(trip.trade);
        }
        trip = Trip{};
    };
    for (auto it = fills.crbegin(); it != fills.crend(); ++it) {
        const AlgoTradeRow& fill = *it;
        const bool exit = fill.is_exit();
        if (!exit && trip.left)
            close(); // it enters only when it holds nothing
        const double value = fill.quantity * fill.price;
        const bool buy = fill.side == QLatin1String("BUY");
        trip.held[fill.leg_symbol] += buy ? fill.quantity : -fill.quantity;
        trip.cash += buy ? -value : value;
        trip.trade.fees += fill.fees;
        trip.legs = trip.legs || !fill.leg_symbol.isEmpty();
        if (!exit) {
            if (trip.trade.entry_ms == 0)
                trip.trade.entry_ms = fill.t_ms;
            trip.bought_for += value;
            continue;
        }
        trip.left = true;
        trip.trade.exit_ms = fill.t_ms;
        trip.trade.net_pnl += fill.pnl;
        trip.trade.gross_pnl += fill.gross_pnl;
        if (trip.is_flat())
            close();
    }
    if (flat)
        close();
    return out;
}

} // namespace fincept::services::algo

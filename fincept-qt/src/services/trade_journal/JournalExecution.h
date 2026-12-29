#pragma once
// JournalExecution — how much worse, or better, orders were filled than the market stood when they went
// out (slippage). The terminal keeps the last price at the moment it sends an order
// (SentOrderRepository); a fill of that order is measured against it. A cost is negative.
//
//   * Only orders sent from this terminal can be measured. ExecutionStats says how many those were.
//   * A stop order waits for its price, and an order that could have been filled at once (it had no limit,
//     or one beyond the market) and was not within a minute for the next session. How far the market went
//     meanwhile is not what the execution cost, so these are told apart and are in no average.
//   * Every other limit order is filled when the price comes to it. Their figures are always too good: the
//     orders that were never filled are not in them.
//
// Pure (Qt Core); covered by tests/tst_journal_execution.cpp.

#include "services/trade_journal/JournalTypes.h"

#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>

#include <optional>

namespace fincept::services::journal {

/// An order as it was sent.
struct SentAt {
    qint64 time_ms = 0;
    double arrival = 0;     ///< the market's last price then
    double limit_price = 0; ///< 0 = none
    double stop_price = 0;  ///< its trigger; 0 = none
};
/// By account and order number.
using SentOrders = QHash<QPair<QString, QString>, SentAt>;

enum class OrderKind { Market, Limit, Waited };

/// Of one fill.
struct Slippage {
    std::optional<OrderKind> kind; ///< nothing: its order was not sent from here
    double arrival = 0;
    double money = 0; ///< better (above zero) or worse than at the arrival price, in the fill's currency
    double value = 0; ///< of the fill at the arrival price

    bool is_measured() const { return kind && *kind != OrderKind::Waited; }
};
QVector<Slippage> slippages(const QVector<Fill>& fills, const SentOrders& sent);

/// Trade::slippage of each: over those of its fills that are measured.
void attach_slippage(QVector<Trade>& trades, const QVector<Fill>& fills, const QVector<Slippage>& slips);

struct ExecutionStats {
    int executions = 0; ///< all there are
    int measured = 0;   ///< of them; everything below is over these
    int waited = 0;     ///< fills of stops and of orders for the next session
    int orders = 0;
    double money = 0;
    double value = 0;
    double worst = 0; ///< of one order; zero or below

    /// Weighted by value: a large order counts for more than a small one.
    double basis_points() const { return value > 0 ? money / value * 10'000.0 : kNoValue; }
    double per_order() const { return orders > 0 ? money / orders : kNoValue; }
};
/// Over the fills of these trades, which are of one currency.
ExecutionStats execution_statistics(const QVector<Trade>& trades, const QVector<Fill>& fills,
                                    const QVector<Slippage>& slips);

enum class ExecutionBy { Kind, Symbol, Hour };
struct ExecutionGroup {
    /// Kind: "market" or "limit". Symbol: what contracts are on, else the symbol. Hour: "09" on the
    /// exchange's clock, "" = not known.
    QString key;
    ExecutionStats stats;
};
/// Of the measured fills: symbols by what they cost, the dearest first; the others in their order.
QVector<ExecutionGroup> execution_by(const QVector<Trade>& trades, const QVector<Fill>& fills,
                                     const QVector<Slippage>& slips, ExecutionBy by);

} // namespace fincept::services::journal

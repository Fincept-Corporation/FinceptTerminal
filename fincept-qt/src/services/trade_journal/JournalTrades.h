#pragma once
// JournalTrades — what fills cost, and the trades they make: from flat to flat in one instrument.
//
//   costs  = fill_costs(fills, plan_for, now);
//   trades = build_trades(fills, costs, now);
//   attach_notes(trades, fills, notes);
//
// HOW FILLS BECOME TRADES
//   * A trade begins when a position is opened and ends when it is flat again; adding to it and
//     taking parts off belong to the same trade, at average prices. A fill that goes through zero
//     closes one trade and opens the next with what is left of it.
//   * India's brokers keep positions apart by product, so intraday and carried positions in one
//     instrument are separate trades. An intraday position that is still open when its day is over was
//     converted: what was closed the same day is a trade of its own, the rest goes on as a delivery or
//     carried position. Files that do not name the product are read the same way for shares; that is
//     also how the exchange tells the two apart.
//   * Shares held in delivery are the same on NSE and BSE, and cannot be sold short: a sale of more
//     than the journal saw bought is a trade whose entry is missing (bought before the journal began,
//     a bonus issue, a transfer), without a result.
//   * Elsewhere there is one position per instrument. The paper engine keeps products apart where its
//     orders have one, and may be short in any.
//
// Pure (Qt Core); covered by tests/tst_journal_trades.cpp.

#include "services/trade_journal/JournalTypes.h"

#include <QHash>
#include <QVector>

#include <functional>

namespace fincept::services::journal {

/// The brokerage plan that applies to a fill; nothing when nobody has said what the broker takes.
using PlanFor = std::function<std::optional<trading::charges::BrokeragePlan>(const Fill&)>;

/// What each of `fills` cost, in their order. Reported costs are taken as they are. The rest is worked
/// out per order (a cap or a flat fee is for the whole of it), and shares bought and sold on the same
/// day are charged as intraday whatever the product; then it is divided among the order's fills.
QVector<FillCost> fill_costs(const QVector<Fill>& fills, const PlanFor& plan_for, qint64 now_ms);

/// The trades, by the time they were opened. `costs` belongs to `fills`; `now_ms` tells which
/// exchange's day is still running.
QVector<Trade> build_trades(const QVector<Fill>& fills, const QVector<FillCost>& costs, qint64 now_ms);

/// Notes by account and the key they are kept under.
using Notes = QHash<QPair<QString, QString>, Note>;

/// Gives each trade its note: the one of the fill that opened it, or of any other of its fills that
/// opened a trade before older fills were added. Fills in the R multiple.
void attach_notes(QVector<Trade>& trades, const QVector<Fill>& fills, const Notes& notes);

/// The net result in units of the money the planned stop puts at risk (the largest size held times
/// the distance from the average entry). Nothing without a result, or when the stop is no loss.
std::optional<double> r_multiple(const Trade& trade, const std::optional<double>& stop);

/// Names the instrument whatever the exchange's spelling: for grouping contracts by what they are on.
QString underlying_of(const QString& symbol);

} // namespace fincept::services::journal

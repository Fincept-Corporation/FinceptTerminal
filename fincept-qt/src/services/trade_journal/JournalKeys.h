#pragma once
// JournalKeys — telling executions apart, so that none is recorded twice: brokers list the whole day
// every time they are asked, and an imported history covers days the terminal recorded itself.
//
// Pure (Qt Core); covered by tests/tst_journal_trades.cpp.

#include "services/trade_journal/JournalTypes.h"

#include <QVector>

namespace fincept::services::journal {

/// Puts the fills of one answer or one file in the order of time and gives each its key: the trade
/// number with day, exchange and side, or without a number the order, time, size and price. The same
/// fill has the same key every time. A number that stands there twice with the same time, size and
/// price is one fill, and taken out; the answer is how many were. Without numbers, two that look
/// exactly alike are two.
int assign_keys(QVector<Fill>& batch);

struct NewFills {
    QVector<Fill> fresh;
    int known = 0; ///< how many the journal already has
};

/// What `batch` (one account's, with keys) brings that `held` lacks. A fill of a file is also the same
/// as one the broker reported when day, instrument, side, size, price and time agree, whatever their
/// numbers are; and so is one of the same order and time of day some days earlier: a list that has
/// not begun anew since then, stamped with a later date.
NewFills fills_to_add(const QVector<Fill>& held, const QVector<Fill>& batch);

} // namespace fincept::services::journal

#pragma once
// JournalFills — the journal's fills made of what brokers and the paper engine report: whose clock a
// time is on, in which currency the result is, and what a point of price is worth.
//
// Pure (Qt Core); covered by tests/tst_journal_files.cpp.

#include "services/trade_journal/JournalTypes.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <functional>

namespace fincept::services::journal {

struct FillOwner {
    QString account_id;
    QString account_name;
    QString broker_id;
    bool paper = false;
    QString currency; ///< the broker's, for instruments that do not tell their own
};

/// How far the clock of `exchange` is ahead of UTC at that moment, in seconds; `otherwise` for one the
/// app does not know.
int clock_offset_s(const QString& exchange, qint64 time_ms, int otherwise = 0);

/// Fills in currency and multiplier of a fill that has its symbol and exchange. `lot_size`: units the
/// broker counts as one lot, 0 = not known.
void complete_money(Fill& fill, const QString& broker_currency, double lot_size);

/// What one broker listed as today's executions, with keys, in the order of time. Rows without a
/// symbol, a size or a price are left out. `product_of` reads the broker's word for the product.
QVector<Fill> fills_of_broker(const QVector<trading::BrokerFill>& executions, const FillOwner& owner,
                              const std::function<trading::ProductType(const QString&)>& product_of,
                              const std::function<double(const QString& symbol, const QString& exchange)>& lot_size_of,
                              qint64 now_ms);

/// The fills of one paper portfolio. `orders` by id: a paper trade does not repeat the product and
/// the exchange of its order.
QVector<Fill> fills_of_paper(const QVector<trading::PtTrade>& trades, const QHash<QString, trading::PtOrder>& orders,
                             const trading::PtPortfolio& portfolio, const FillOwner& owner);

} // namespace fincept::services::journal

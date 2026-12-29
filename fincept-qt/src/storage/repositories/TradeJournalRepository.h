#pragma once
// TradeJournalRepository — the recorded executions and the notes on trades (migration v077). Main
// thread only.
//
// On a database without the tables (opened before v077 was registered) every read is empty and every
// write is an error that says so.

#include "services/trade_journal/JournalTrades.h"
#include "storage/repositories/BaseRepository.h"

#include <QString>
#include <QVector>

namespace fincept {

class TradeJournalRepository : public BaseRepository<services::journal::Fill> {
  public:
    static TradeJournalRepository& instance();

    /// In the order of time: every one, or those recorded after the row `after_id`.
    Result<QVector<services::journal::Fill>> fills(qint64 after_id = 0) const;
    /// All of them or none. One whose key its account already has changes nothing.
    Result<void> add_fills(const QVector<services::journal::Fill>& fills);
    Result<void> remove_fills(const QVector<qint64>& ids);
    /// What a point of price is worth for these; 0 = not known.
    Result<void> set_multiplier(const QVector<qint64>& ids, double multiplier);

    Result<services::journal::Notes> notes() const;
    /// Replaces the note under this key; an empty one is removed.
    Result<void> save_note(const QString& account_id, const QString& fill_key, const services::journal::Note& note);

    /// The tables are there.
    bool available() const;

  private:
    TradeJournalRepository() = default;
    static Result<void> no_tables();
    /// Runs `rows` through one statement as one transaction.
    Result<void> write_all(const QString& sql, const QVector<QVariantList>& rows) const;

    mutable bool available_ = false;
};

} // namespace fincept

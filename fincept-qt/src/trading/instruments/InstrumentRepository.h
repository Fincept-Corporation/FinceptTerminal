#pragma once
#include "storage/repositories/BaseRepository.h"
#include "trading/instruments/InstrumentTypes.h"

#include <QDateTime>

#include <vector>

namespace fincept::trading {

class InstrumentRepository : public fincept::BaseRepository<Instrument> {
  public:
    static InstrumentRepository& instance();

    // ── Write ────────────────────────────────────────────────────────────────

    /// Make `instruments`, one row per token and exchange, this broker's list. Call it off the
    /// GUI thread: it takes some seconds, but holds the database's write lock for a tenth of one
    /// at a time. Cut short, the table has rows of both lists and counts as outdated.
    fincept::Result<void> replace_all(const QString& broker_id, const std::vector<Instrument>& instruments);

    // ── Read ─────────────────────────────────────────────────────────────────

    /// Cross-broker search for the unified symbol picker. Searches symbol, brsymbol
    /// and name over the union of `broker_ids` (empty = all brokers), one row per
    /// (broker, instrument), with the first broker in the list sorted first.
    QVector<Instrument> search_all(const QString& query, const QString& exchange, const QStringList& broker_ids,
                                   int limit = 50) const;

    /// All instruments for a broker+exchange (used for option chains etc.)
    QVector<Instrument> list(const QString& exchange, const QString& broker_id,
                             InstrumentType type = InstrumentType::UNKNOWN) const;

    /// Count rows for a broker (quick freshness check).
    int count(const QString& broker_id) const;

    /// Most recent updated_at across this broker's instruments, or an invalid
    /// QDateTime if no rows exist. Used for age-based refresh freshness checks.
    QDateTime last_updated(const QString& broker_id) const;

    /// Map a positioned QSqlQuery row to an Instrument. Public for use by async loaders.
    static Instrument map_row_static(QSqlQuery& q);

  private:
    InstrumentRepository() = default;
    static Instrument map_row(QSqlQuery& q);
};

} // namespace fincept::trading

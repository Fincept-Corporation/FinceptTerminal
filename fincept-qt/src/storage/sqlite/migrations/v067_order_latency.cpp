// v067_order_latency — persistent storage for LatencyTracker records.
//
// Keeps ORDER-type records forever and supports fast auto-purging of DATA-type
// records older than N days via a partial index on (timestamp_ms) WHERE
// record_type = 'DATA'. Timestamps are stored as UTC epoch milliseconds in
// `timestamp_ms` so cutoff queries and restarts are immune to DST / locale
// formatting differences.
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE TABLE / INDEX IF NOT
// EXISTS only; nothing existing is altered or dropped.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp after
// register_migration_v066(), listed in LegacyRootAdoption.cpp
// register_known_migrations() (kKnownHighestMigration = 67).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v067();

namespace {

Result<void> sql_v067(QSqlDatabase& db, const QString& stmt) {
    QSqlQuery q(db);
    if (!q.exec(stmt))
        return Result<void>::err(
            QStringLiteral("v067: %1 — %2").arg(stmt.left(80), q.lastError().text()).toStdString());
    return Result<void>::ok();
}

Result<void> apply_v067(QSqlDatabase& db) {
    static const char* kStatements[] = {
        "CREATE TABLE IF NOT EXISTS order_latency ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  order_id TEXT NOT NULL DEFAULT '',"
        "  account_id TEXT NOT NULL DEFAULT '',"
        "  broker TEXT NOT NULL DEFAULT '',"
        "  symbol TEXT NOT NULL DEFAULT '',"
        "  order_type TEXT NOT NULL DEFAULT '',"
        "  record_type TEXT NOT NULL DEFAULT 'ORDER',"
        "  validation_ms REAL NOT NULL DEFAULT 0,"
        "  broker_rtt_ms REAL NOT NULL DEFAULT 0,"
        "  response_ms REAL NOT NULL DEFAULT 0,"
        "  total_ms REAL NOT NULL DEFAULT 0,"
        "  status TEXT NOT NULL DEFAULT '',"
        "  error TEXT NOT NULL DEFAULT '',"
        "  timestamp_ms INTEGER NOT NULL DEFAULT 0,"
        "  created_at TEXT NOT NULL DEFAULT (datetime('now'))"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_ts ON order_latency (timestamp_ms DESC)",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_account_ts ON order_latency (account_id, timestamp_ms DESC)",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_broker_ts ON order_latency (broker, timestamp_ms DESC)",
        ("CREATE INDEX IF NOT EXISTS idx_order_latency_data_ts ON order_latency (timestamp_ms) "
         "WHERE record_type = 'DATA'"),
    };

    for (const char* stmt : kStatements) {
        auto r = sql_v067(db, QString::fromLatin1(stmt));
        if (r.is_err())
            return r;
    }
    return Result<void>::ok();
}

struct V067Registrar {
    V067Registrar() { register_migration_v067(); }
};
const V067Registrar s_v067_registrar;

} // namespace

void register_migration_v067() {
    static bool registered = false;
    if (registered)
        return;
    registered = true;
    MigrationRunner::register_migration({67, "order_latency", apply_v067});
}

} // namespace fincept

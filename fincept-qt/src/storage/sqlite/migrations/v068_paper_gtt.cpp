// v068_paper_gtt — persistent storage for paper-trading GTT (Good-Till-Triggered)
// orders (Single and OCO triggers).
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE TABLE / INDEX IF NOT
// EXISTS only; nothing existing is altered or dropped.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp after
// register_migration_v067(), listed in LegacyRootAdoption.cpp
// register_known_migrations() (kKnownHighestMigration = 68).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v068();

namespace {

Result<void> sql_v068(QSqlDatabase& db, const QString& stmt) {
    QSqlQuery q(db);
    if (!q.exec(stmt))
        return Result<void>::err(
            QStringLiteral("v068: %1 — %2").arg(stmt.left(80), q.lastError().text()).toStdString());
    return Result<void>::ok();
}

Result<void> apply_v068(QSqlDatabase& db) {
    static const char* kStatements[] = {
        "CREATE TABLE IF NOT EXISTS pt_gtt_orders ("
        "  id TEXT PRIMARY KEY,"
        "  portfolio_id TEXT NOT NULL REFERENCES pt_portfolios(id) ON DELETE CASCADE,"
        "  symbol TEXT NOT NULL,"
        "  exchange TEXT NOT NULL DEFAULT '',"
        "  gtt_type TEXT NOT NULL DEFAULT 'single',"
        "  last_price REAL NOT NULL DEFAULT 0,"
        "  status TEXT NOT NULL DEFAULT 'active',"
        "  triggers_json TEXT NOT NULL,"
        "  triggered_leg_index INTEGER,"
        "  triggered_order_id TEXT NOT NULL DEFAULT '',"
        "  created_at TEXT NOT NULL,"
        "  updated_at TEXT NOT NULL"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_pt_gtt_portfolio_status ON pt_gtt_orders (portfolio_id, status)",
        ("CREATE INDEX IF NOT EXISTS idx_pt_gtt_symbol_active ON pt_gtt_orders (symbol, portfolio_id) "
         "WHERE status = 'active'"),
    };

    for (const char* stmt : kStatements) {
        auto r = sql_v068(db, QString::fromLatin1(stmt));
        if (r.is_err())
            return r;
    }
    return Result<void>::ok();
}

struct V068Registrar {
    V068Registrar() { register_migration_v068(); }
};
const V068Registrar s_v068_registrar;

} // namespace

void register_migration_v068() {
    static bool registered = false;
    if (registered)
        return;
    registered = true;
    MigrationRunner::register_migration({68, "paper_gtt", apply_v068});
}

} // namespace fincept

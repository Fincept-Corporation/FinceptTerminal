// v075_trading_desk — what the trading layer keeps between runs:
//
//   exit_plans          the stop and target of an entry order, until the position they protect is
//                       closed (trading/ExitPlan.h, ExitPlanRepository)
//   sent_orders         the market price when an order went out (SentOrderRepository)
//   pt_orders.leverage  the leverage a paper order was placed with; 0 = the portfolio's
//   pt_positions.exchange  where a paper position trades (its session decides the square-off)
//   pt_orders.worth, pt_positions.worth  money per 1.00 of price for one unit: 100 for a US option
//   pt_trades.value     what a fill was worth, in the book's currency; 0 = from before
//   instruments.freeze_quantity, qty_freeze  the most an exchange takes in one order: from the
//                       brokers' lists, and for those that do not say it the indices' limits of
//                       December 2026
//   instruments         emptied: lists stored by earlier versions carry wrong symbols for some
//                       contracts and miss others, and would count as today's. Each broker's list is
//                       downloaded again when it is next used. Three indexes that no query uses go
//                       with them (they doubled the time it takes to store a list).
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE … IF NOT EXISTS, DROP INDEX IF EXISTS, a
// column added only when it is missing; `instruments` holds nothing but downloaded lists.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp, listed in
// LegacyRootAdoption.cpp register_known_migrations() (kKnownHighestMigration).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>

namespace fincept {

void register_migration_v075();

namespace {

Result<void> sql_v075(QSqlDatabase& db, const QString& stmt) {
    QSqlQuery q(db);
    if (!q.exec(stmt))
        return Result<void>::err(
            QStringLiteral("v075: %1 — %2").arg(stmt.left(80), q.lastError().text()).toStdString());
    return Result<void>::ok();
}

Result<void> apply_v075(QSqlDatabase& db) {
    QStringList statements{
        "CREATE TABLE IF NOT EXISTS exit_plans ("
        "  id               INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  account_id       TEXT NOT NULL DEFAULT '',"
        "  portfolio_id     TEXT NOT NULL DEFAULT '',"
        "  entry_order_id   TEXT NOT NULL DEFAULT '',"
        "  symbol           TEXT NOT NULL,"
        "  exchange         TEXT NOT NULL DEFAULT '',"
        "  product          TEXT NOT NULL DEFAULT '',"
        "  instrument_token TEXT NOT NULL DEFAULT '',"
        "  entry_side       TEXT NOT NULL,"
        "  stop             REAL NOT NULL DEFAULT 0,"
        "  target           REAL NOT NULL DEFAULT 0,"
        "  trail            REAL NOT NULL DEFAULT 0,"
        "  method           INTEGER NOT NULL,"
        "  state            INTEGER NOT NULL,"
        "  live             INTEGER NOT NULL DEFAULT 1,"
        "  ordered          REAL NOT NULL DEFAULT 0,"
        "  opened           REAL NOT NULL DEFAULT 0,"
        "  netted           REAL NOT NULL DEFAULT 0,"
        "  covered          REAL NOT NULL DEFAULT 0,"
        "  asked            REAL NOT NULL DEFAULT 0,"
        "  orders           TEXT NOT NULL DEFAULT '',"
        "  note             TEXT NOT NULL DEFAULT '',"
        "  created_ms       INTEGER NOT NULL DEFAULT 0,"
        "  placed_ms        INTEGER NOT NULL DEFAULT 0"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_exit_plans_state ON exit_plans(state)",
        "CREATE TABLE IF NOT EXISTS sent_orders ("
        "  account_id  TEXT NOT NULL,"
        "  order_id    TEXT NOT NULL,"
        "  sent_ms     INTEGER NOT NULL,"
        "  arrival     REAL NOT NULL,"
        "  limit_price REAL NOT NULL DEFAULT 0,"
        "  stop_price  REAL NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (account_id, order_id)"
        ") WITHOUT ROWID",
        "DROP INDEX IF EXISTS idx_inst_token",
        "DROP INDEX IF EXISTS idx_inst_brsymbol",
        "DROP INDEX IF EXISTS idx_inst_name",
    };
    if (db.tables().contains(QStringLiteral("instruments")))
        statements << "DELETE FROM instruments";
    const auto add_column = [&](const QString& table, const QString& column, const QString& type) {
        const QSqlRecord there = db.record(table);
        if (!there.isEmpty() && !there.contains(column))
            statements << QStringLiteral("ALTER TABLE %1 ADD COLUMN %2 %3").arg(table, column, type);
    };
    add_column("pt_orders", "leverage", "REAL NOT NULL DEFAULT 0");
    add_column("pt_positions", "exchange", "TEXT NOT NULL DEFAULT ''");
    add_column("pt_orders", "worth", "REAL NOT NULL DEFAULT 1");
    add_column("pt_positions", "worth", "REAL NOT NULL DEFAULT 1");
    add_column("pt_trades", "value", "REAL NOT NULL DEFAULT 0");
    add_column("instruments", "freeze_quantity", "INTEGER NOT NULL DEFAULT 0");
    if (db.tables().contains(QStringLiteral("qty_freeze")))
        statements << "INSERT OR REPLACE INTO qty_freeze (symbol, exchange, freeze_qty) VALUES "
                      "('NIFTY', 'NFO', 1800), ('BANKNIFTY', 'NFO', 600), ('FINNIFTY', 'NFO', 1200), "
                      "('MIDCPNIFTY', 'NFO', 2800), ('SENSEX', 'BFO', 1000)";
    for (const QString& stmt : std::as_const(statements)) {
        if (auto r = sql_v075(db, stmt); r.is_err())
            return r;
    }
    return Result<void>::ok();
}

} // anonymous namespace

void register_migration_v075() {
    static bool done = false;
    if (done)
        return;
    done = true;
    MigrationRunner::register_migration({75, "trading_desk", apply_v075});
}

} // namespace fincept

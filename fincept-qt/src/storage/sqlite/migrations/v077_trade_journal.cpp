// v077_trade_journal - the executions of the user's broker accounts and the notes on the trades made
// of them (services/trade_journal). Brokers list only the day's executions; what is not kept here is
// gone from the terminal the next day.
//
//   journal_fills   one row per execution. fill_key is unique within an account, so that reading a
//                   broker's list again adds nothing (JournalKeys.h). multiplier and charges are NULL
//                   while they are not known.
//   journal_notes   the user's words and plan for a trade, under the key of the fill that opened it.
//                   They outlive the fills: an import that is taken back and repeated finds them.
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE ... IF NOT EXISTS only.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp, listed in
// LegacyRootAdoption.cpp register_known_migrations() (kKnownHighestMigration).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v077();

namespace {

Result<void> apply_v077(QSqlDatabase& db) {
    static const char* const kStatements[] = {
        "CREATE TABLE IF NOT EXISTS journal_fills ("
        "  id           INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  account_id   TEXT    NOT NULL,"
        "  account_name TEXT    NOT NULL DEFAULT '',"
        "  broker_id    TEXT    NOT NULL DEFAULT '',"
        "  paper        INTEGER NOT NULL DEFAULT 0,"
        "  fill_key     TEXT    NOT NULL,"
        "  fill_id      TEXT    NOT NULL DEFAULT '',"
        "  order_id     TEXT    NOT NULL DEFAULT '',"
        "  symbol       TEXT    NOT NULL,"
        "  exchange     TEXT    NOT NULL DEFAULT '',"
        "  product      TEXT    NOT NULL DEFAULT '',"
        "  side         TEXT    NOT NULL CHECK (side IN ('buy', 'sell')),"
        "  quantity     REAL    NOT NULL,"
        "  price        REAL    NOT NULL,"
        "  multiplier   REAL,"
        "  charges      REAL,"
        "  currency     TEXT    NOT NULL DEFAULT '',"
        "  time_ms      INTEGER NOT NULL,"
        "  time_known   INTEGER NOT NULL DEFAULT 1,"
        "  utc_offset_s INTEGER NOT NULL DEFAULT 0,"
        "  source       TEXT    NOT NULL,"
        "  recorded_at  INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),"
        "  UNIQUE (account_id, fill_key)"
        ")",
        "CREATE TABLE IF NOT EXISTS journal_notes ("
        "  account_id TEXT    NOT NULL,"
        "  fill_key   TEXT    NOT NULL,"
        "  setup      TEXT    NOT NULL DEFAULT '',"
        "  tags       TEXT    NOT NULL DEFAULT '',"
        "  stop       REAL,"
        "  target     REAL,"
        "  rating     INTEGER NOT NULL DEFAULT 0,"
        "  body       TEXT    NOT NULL DEFAULT '',"
        "  updated_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),"
        "  PRIMARY KEY (account_id, fill_key)"
        ") WITHOUT ROWID",
    };
    for (const char* stmt : kStatements) {
        QSqlQuery q(db);
        if (!q.exec(QString::fromLatin1(stmt)))
            return Result<void>::err(QStringLiteral("v077: %1 - %2")
                                         .arg(QString::fromLatin1(stmt).left(60), q.lastError().text())
                                         .toStdString());
    }
    return Result<void>::ok();
}

} // anonymous namespace

void register_migration_v077() {
    static bool done = false;
    if (done)
        return;
    done = true;
    MigrationRunner::register_migration({77, "trade_journal", apply_v077});
}

} // namespace fincept

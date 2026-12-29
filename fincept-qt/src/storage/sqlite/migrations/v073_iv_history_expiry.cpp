// v073_iv_history_expiry - daily option figures for the F&O tab, and the removal of wrong values
// recorded before them:
//
//   iv_history_expiry   one row per underlying, expiry and trading day: the day's last ATM IV
//                       (decimal) and how many days the option had left. Volatility depends on
//                       the time to expiry, so weeklies and monthlies must not share a history.
//   option_daily        one row per underlying and trading day: its closing price, the volume and open
//                       interest of all its calls and puts (in shares) and its volatility: at the
//                       money for 30 days (NSE, BSE), or the source's own figure (US). NULL = not
//                       known.
//   iv_history_daily    (v028) held one value per underlying and day, whichever expiry was on
//                       screen. For Indian chains it was solved with a time to expiry of a day
//                       at most (two-digit years were read as 19xx), several times too high.
//                       Its rows do not say which broker they are from, so the right ones
//                       (Fyers sent its own IV) cannot be told from the wrong ones: every row
//                       is deleted except those of the US names, whose dates were read right.
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE ... IF NOT EXISTS and one DELETE that finds
// nothing the second time.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp, listed in
// LegacyRootAdoption.cpp register_known_migrations() (kKnownHighestMigration).

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v073();

namespace {

Result<void> apply_v073(QSqlDatabase& db) {
    static const char* const kStatements[] = {
        "CREATE TABLE IF NOT EXISTS iv_history_expiry ("
        "  underlying TEXT NOT NULL,"
        "  expiry_iso TEXT NOT NULL,"
        "  date_iso   TEXT NOT NULL,"
        "  days_left  REAL NOT NULL,"
        "  atm_iv     REAL NOT NULL,"
        "  updated_at TEXT NOT NULL DEFAULT (datetime('now')),"
        "  PRIMARY KEY (underlying, expiry_iso, date_iso)"
        ") WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS option_daily ("
        "  exchange    TEXT NOT NULL," // NSE, BSE, US
        "  underlying  TEXT NOT NULL,"
        "  date_iso    TEXT NOT NULL,"
        "  spot        REAL,"
        "  call_volume REAL,"
        "  put_volume  REAL,"
        "  call_oi     REAL,"
        "  put_oi      REAL,"
        "  iv          REAL,"
        "  hv          REAL,"
        "  PRIMARY KEY (exchange, underlying, date_iso)"
        ") WITHOUT ROWID",
        "CREATE INDEX IF NOT EXISTS idx_option_daily_date ON option_daily (exchange, date_iso)",
        // The US names the F&O tab offers (OptionChainService::databento_underlyings).
        "DELETE FROM iv_history_daily WHERE underlying NOT IN ("
        "'SPY','QQQ','IWM','DIA','AAPL','MSFT','AMZN','GOOGL','TSLA','NVDA',"
        "'META','AMD','JPM','BAC','GS','XLF','XLE','XLK','GLD','SLV')",
    };
    for (const char* stmt : kStatements) {
        QSqlQuery q(db);
        if (!q.exec(QString::fromLatin1(stmt)))
            return Result<void>::err(QStringLiteral("v073: %1 - %2")
                                         .arg(QString::fromLatin1(stmt).left(60), q.lastError().text())
                                         .toStdString());
    }
    return Result<void>::ok();
}

} // anonymous namespace

void register_migration_v073() {
    static bool done = false;
    if (done)
        return;
    done = true;
    MigrationRunner::register_migration({73, "iv_history_expiry", apply_v073});
}

} // namespace fincept

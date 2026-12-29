// v069_research_desk — what the research screens keep for the user:
//
//   screen_watches      one row per saved screen that is watched: its schedule, the matches of
//                       the last complete run, and the matches the user has seen. The saved
//                       screens themselves stay in the settings key "screener.saved_screens".
//   equity_valuations   valuations the user saved, with every assumption, dated
//   calendar_reminders  events the user wants to hear about, and the ones a standing rule
//                       ("my names, N days before") has told already
//   news_articles       + undated: 1 = the feed gave no publication time, sort_ts is only when the
//                       article was first seen; NULL = stored before the column existed
//
// SAFE ON A POPULATED DATABASE AND IDEMPOTENT: CREATE … IF NOT EXISTS, and the column only where it
// is missing.
//
// REGISTRATION: declared in MigrationRunner.h, called from main.cpp, listed in
// LegacyRootAdoption.cpp register_known_migrations().

#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QSqlError>
#include <QSqlQuery>

namespace fincept {

void register_migration_v069();

namespace {

/// news_articles is created by v013; a database without it has nothing to extend.
Result<void> v069_add_undated(QSqlDatabase& db) {
    bool table = false, column = false;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("PRAGMA table_info(news_articles)")))
        return Result<void>::err("v069: " + q.lastError().text().toStdString());
    while (q.next()) {
        table = true;
        column = column || q.value(1).toString() == QLatin1String("undated");
    }
    q.finish();
    if (table && !column && !q.exec(QStringLiteral("ALTER TABLE news_articles ADD COLUMN undated INTEGER")))
        return Result<void>::err("v069: " + q.lastError().text().toStdString());
    return Result<void>::ok();
}

Result<void> apply_v069(QSqlDatabase& db) {
    static const char* const kCreate[] = {
        "CREATE TABLE IF NOT EXISTS screen_watches ("
        "  name         TEXT PRIMARY KEY COLLATE NOCASE,"
        "  mode         TEXT NOT NULL DEFAULT 'off'," // off | daily | hours
        "  every_hours  INTEGER NOT NULL DEFAULT 0,"
        "  query_key    TEXT NOT NULL DEFAULT ''," // the definition the matches belong to
        "  matches_json TEXT NOT NULL DEFAULT '[]',"
        "  matches_at   INTEGER NOT NULL DEFAULT 0," // epoch s; 0 = no complete run yet
        "  seen_json    TEXT NOT NULL DEFAULT '[]',"
        "  seen_at      INTEGER NOT NULL DEFAULT 0,"
        "  last_run_at  INTEGER NOT NULL DEFAULT 0,"
        "  last_error   TEXT NOT NULL DEFAULT ''"
        ")",
        "CREATE TABLE IF NOT EXISTS equity_valuations ("
        "  id              INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  symbol          TEXT NOT NULL,"
        "  company         TEXT NOT NULL DEFAULT '',"
        "  name            TEXT NOT NULL DEFAULT '',"
        "  note            TEXT NOT NULL DEFAULT '',"
        "  created_at      INTEGER NOT NULL,"         // epoch s
        "  method          TEXT NOT NULL,"            // fcfe | fcff | ddm | ri
        "  currency        TEXT NOT NULL DEFAULT ''," // of value_per_share
        "  value_per_share REAL,"                     // NULL = the model gave none
        "  price           REAL,"                     // the quote then, in price_currency
        "  price_currency  TEXT NOT NULL DEFAULT '',"
        "  upside          REAL,"
        "  inputs_json     TEXT NOT NULL DEFAULT '{}'"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_equity_valuations_symbol ON equity_valuations(symbol, created_at)",
        "CREATE TABLE IF NOT EXISTS calendar_reminders ("
        "  id          INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  kind        TEXT NOT NULL," // earnings | ex_dividend | dividend | ipo | split | economic
        "  event_key   TEXT NOT NULL," // the event whatever its date: "AAPL", "US|CPI YoY"
        "  symbol      TEXT NOT NULL DEFAULT '',"
        "  title       TEXT NOT NULL,"
        "  event_date  TEXT NOT NULL,"              // ISO date
        "  event_at    INTEGER NOT NULL DEFAULT 0," // epoch s; 0 = no time known
        "  days_before INTEGER NOT NULL DEFAULT 1,"
        "  standing    INTEGER NOT NULL DEFAULT 0," // 1 = told by the rule for the user's names
        "  created_at  INTEGER NOT NULL,"
        "  told_at     INTEGER NOT NULL DEFAULT 0," // 0 = still to come
        "  UNIQUE (kind, event_key, event_date, standing)"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_calendar_reminders_date ON calendar_reminders(event_date)",
    };
    for (const char* stmt : kCreate) {
        QSqlQuery q(db);
        if (!q.exec(QString::fromLatin1(stmt)))
            return Result<void>::err(QStringLiteral("v069: %1 — %2")
                                         .arg(QString::fromLatin1(stmt).left(80), q.lastError().text())
                                         .toStdString());
    }
    return v069_add_undated(db);
}

} // anonymous namespace

void register_migration_v069() {
    static bool done = false;
    if (done)
        return;
    done = true;
    MigrationRunner::register_migration({69, "research_desk", apply_v069});
}

} // namespace fincept

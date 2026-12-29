// src/storage/Retention and the shrinking files of storage/sqlite/SqliteSupport, on real database files:
// which records go, which stay whatever their age, and that the file gets smaller.

#include "storage/Retention.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/SqliteSupport.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QDateTime>
#include <QFileInfo>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <memory>

using fincept::Database;
using fincept::MigrationRunner;
using fincept::Result;
using fincept::Retention;
namespace db = fincept::db;

namespace {

constexpr qint64 kDay = 24LL * 3600 * 1000;
const qint64 kNow = QDateTime(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::UTC).toMSecsSinceEpoch();

bool never() {
    return false;
}

QVariant value(const QString& sql) {
    auto r = Database::instance().execute(sql);
    if (r.is_err())
        return QString::fromStdString(r.error());
    return r.value().next() ? r.value().value(0) : QVariant();
}

bool run(const QString& sql, const QVariantList& params = {}) {
    const auto r = Database::instance().execute(sql, params);
    if (r.is_err())
        qWarning("%s", r.error().c_str());
    return r.is_ok();
}

QString iso_seconds(qint64 ms) {
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

} // namespace

class TstRetention : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir_;
    QString path() const { return dir_->filePath(QStringLiteral("t.db")); }

    static int removed(const QVector<Retention::Removed>& all, const char* what) {
        for (const auto& r : all) {
            if (r.what == QLatin1String(what))
                return r.rows;
        }
        return 0;
    }

  private slots:

    void initTestCase() {
        // The tables as the terminal's own migrations make them.
        MigrationRunner::register_migration(
            {1, QStringLiteral("records"), [](QSqlDatabase& d) {
                 for (const char* sql :
                      {"CREATE TABLE workflow_audit_log (id INTEGER PRIMARY KEY AUTOINCREMENT, timestamp TEXT, event "
                       "TEXT)",
                       "CREATE TABLE arena_decisions (id TEXT PRIMARY KEY, round_seq INTEGER, system_prompt TEXT NOT "
                       "NULL "
                       "DEFAULT '', user_prompt TEXT NOT NULL DEFAULT '', raw_response TEXT NOT NULL DEFAULT '', "
                       "actions_json "
                       "TEXT NOT NULL DEFAULT '[]', prompt_tokens INTEGER NOT NULL DEFAULT 0, ts INTEGER NOT NULL "
                       "DEFAULT 0)",
                       "CREATE TABLE arena_events (seq INTEGER PRIMARY KEY AUTOINCREMENT, type TEXT NOT NULL, ts "
                       "INTEGER)",
                       "CREATE TABLE arena_equity_snapshots (round_seq INTEGER PRIMARY KEY, ts INTEGER, equity REAL)",
                       "CREATE TABLE security_audit_log (id INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER NOT NULL, "
                       "event TEXT)",
                       "CREATE TABLE order_latency (id INTEGER PRIMARY KEY AUTOINCREMENT, record_type TEXT, "
                       "timestamp_ms INTEGER)",
                       "CREATE TABLE iv_history_expiry (underlying TEXT NOT NULL, expiry_iso TEXT NOT NULL, date_iso "
                       "TEXT NOT "
                       "NULL, atm_iv REAL, PRIMARY KEY (underlying, expiry_iso, date_iso)) WITHOUT ROWID",
                       "CREATE TABLE portfolio_snapshots (id INTEGER PRIMARY KEY, portfolio_id TEXT, snapshot_date "
                       "TEXT)"}) {
                     QSqlQuery q(d);
                     if (!q.exec(QString::fromLatin1(sql)))
                         return Result<void>::err(q.lastError().text().toStdString());
                 }
                 return Result<void>::ok();
             }});
    }

    void init() {
        dir_ = std::make_unique<QTemporaryDir>();
        QVERIFY(dir_->isValid());
        const auto r = Database::instance().open(path());
        QVERIFY2(r.is_ok(), r.is_err() ? r.error().c_str() : "");
    }
    void cleanup() {
        Database::instance().close();
        dir_.reset();
    }

    void what_an_arena_did_stays() {
        for (int day = 60; day >= 0; --day) {
            const qint64 ts = kNow - day * kDay;
            QVERIFY(run(
                QStringLiteral("INSERT INTO arena_decisions (id, round_seq, system_prompt, user_prompt, raw_response, "
                               "actions_json, prompt_tokens, ts) VALUES (?, ?, 'rules', 'prices', 'answer', "
                               "'[\"buy\"]', 900, ?)"),
                {QStringLiteral("d%1").arg(day), 60 - day, ts}));
            QVERIFY(run(QStringLiteral("INSERT INTO arena_equity_snapshots VALUES (?, ?, 10000)"), {60 - day, ts}));
        }
        Retention retention;
        const auto first = retention.sweep(Database::instance(), kNow, never);
        QCOMPARE(removed(first, "arena prompts and answers"), 30); // days 60…31; day 30 is not over yet
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM arena_decisions WHERE raw_response <> ''")).toInt(), 31);
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM arena_decisions WHERE actions_json = '[\"buy\"]' AND "
                                      "prompt_tokens = 900"))
                     .toInt(),
                 61);
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM arena_equity_snapshots")).toInt(), 61);
        QCOMPARE(
            value(QStringLiteral("SELECT raw_response || system_prompt || user_prompt FROM arena_decisions WHERE id = "
                                 "'d31'"))
                .toString(),
            QString());
        QVERIFY(retention.sweep(Database::instance(), kNow, never).isEmpty());
        QCOMPARE(removed(retention.sweep(Database::instance(), kNow + kDay, never), "arena prompts and answers"), 1);
        // Another start knows nothing of the first one's progress.
        QCOMPARE(removed(Retention().sweep(Database::instance(), kNow + 2 * kDay, never), "arena prompts and answers"),
                 1);
    }

    void old_records_go_in_steps() {
        QVERIFY(Database::instance().begin_transaction().is_ok());
        for (int i = 0; i < 1300; ++i) {
            QVERIFY(
                run(QStringLiteral("INSERT INTO arena_events (type, ts) VALUES ('e', ?)"), {kNow - 100 * kDay + i}));
            QVERIFY(run(QStringLiteral("INSERT INTO order_latency (record_type, timestamp_ms) VALUES ('ORDER', ?)"),
                        {kNow - 400 * kDay + i}));
        }
        for (int i = 0; i < 10; ++i) {
            QVERIFY(run(QStringLiteral("INSERT INTO arena_events (type, ts) VALUES ('e', ?)"), {kNow - 89 * kDay}));
            QVERIFY(run(QStringLiteral("INSERT INTO order_latency (record_type, timestamp_ms) VALUES ('ORDER', ?)"),
                        {kNow - 364 * kDay}));
        }
        QVERIFY(run(QStringLiteral("INSERT INTO workflow_audit_log (timestamp, event) VALUES (?, 'old'), (?, 'new')"),
                    {iso_seconds(kNow - 91 * kDay), iso_seconds(kNow - 89 * kDay)}));
        QVERIFY(run(QStringLiteral("INSERT INTO iv_history_expiry VALUES ('NIFTY', '2024-01-01', '2023-12-20', 0.1), "
                                   "('NIFTY', '2024-06-01', '2024-05-20', 0.1)")));
        QVERIFY(run(QStringLiteral("INSERT INTO portfolio_snapshots VALUES (1, 'p', '2015-01-01')")));
        QVERIFY(Database::instance().commit().is_ok());

        // The application closes after the first step.
        int asked = 0;
        const auto some = Retention().sweep(Database::instance(), kNow, [&asked]() { return ++asked > 3; });
        QCOMPARE(removed(some, "workflow steps"), 1);
        QVERIFY(removed(some, "arena events") < 1300);

        const auto rest = Retention().sweep(Database::instance(), kNow, never);
        QCOMPARE(removed(some, "arena events") + removed(rest, "arena events"), 1300);
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM arena_events")).toInt(), 10);
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM order_latency")).toInt(), 10);
        QCOMPARE(value(QStringLiteral("SELECT group_concat(event) FROM workflow_audit_log")).toString(),
                 QStringLiteral("new"));
        QCOMPARE(value(QStringLiteral("SELECT group_concat(date_iso) FROM iv_history_expiry")).toString(),
                 QStringLiteral("2024-05-20"));
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM portfolio_snapshots")).toInt(), 1); // the user's history
    }

    void the_newest_security_events_stay_whatever_their_age() {
        QVERIFY(Database::instance().begin_transaction().is_ok());
        for (int i = 0; i < 1400; ++i)
            QVERIFY(run(QStringLiteral("INSERT INTO security_audit_log (ts, event) VALUES (?, 'pin')"),
                        {(kNow - 800 * kDay) / 1000 + i}));
        QVERIFY(Database::instance().commit().is_ok());
        QCOMPARE(removed(Retention().sweep(Database::instance(), kNow, never), "security events"), 400);
        QCOMPARE(value(QStringLiteral("SELECT count(*) FROM security_audit_log")).toInt(), Retention::kSecurityRows);
        QCOMPARE(value(QStringLiteral("SELECT min(id) FROM security_audit_log")).toInt(), 401);
    }

    void parts_that_were_never_used_are_no_error() {
        for (const char* table : {"arena_decisions", "arena_events", "iv_history_expiry", "order_latency"})
            QVERIFY(run(QStringLiteral("DROP TABLE %1").arg(QLatin1String(table))));
        QVERIFY(Retention().sweep(Database::instance(), kNow, never).isEmpty());
    }

    // ── The file ──

    void a_new_file_gives_space_back() {
        QSqlDatabase conn = Database::instance().connection();
        QVERIFY(db::file_use(conn).shrinks);
        QVERIFY(run(QStringLiteral("CREATE TABLE big (body TEXT)")));
        QVERIFY(run(
            QStringLiteral("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) INSERT INTO "
                           "big SELECT hex(randomblob(2000)) FROM n")));
        db::checkpoint_truncate(conn);
        const qint64 full = QFileInfo(path()).size();
        QVERIFY(full > 8'000'000);
        QVERIFY(run(QStringLiteral("DELETE FROM big")));
        QVERIFY(db::file_use(conn).free > 7'000'000);
        QCOMPARE(db::shrink(conn, 0, []() { return true; }), 0);
        const qint64 freed = db::shrink(conn, 2'000'000, never);
        QVERIFY2(freed > 5'000'000 && db::file_use(conn).free <= 2'000'000, qPrintable(QString::number(freed)));
        db::checkpoint_truncate(conn);
        QVERIFY(QFileInfo(path()).size() < full - 5'000'000);
        QCOMPARE(value(QStringLiteral("PRAGMA integrity_check")).toString(), QStringLiteral("ok"));
    }

    void an_older_file_is_rewritten_when_it_is_worth_it() {
        const QString old = dir_->filePath(QStringLiteral("old.db"));
        const QString name = QStringLiteral("old");
        {
            QSqlDatabase d = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            d.setDatabaseName(old);
            QVERIFY(d.open());
            const auto exec = [&d](const char* sql) {
                QSqlQuery q(d);
                return q.exec(QString::fromLatin1(sql));
            };
            QVERIFY(exec("CREATE TABLE big (body TEXT)") && exec("CREATE TABLE notes (body TEXT)"));
            QVERIFY(exec("INSERT INTO notes VALUES ('mine')"));
            QVERIFY(
                exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 1000) INSERT INTO big "
                     "SELECT hex(randomblob(2000)) FROM n"));
            QVERIFY(!db::file_use(d).shrinks);
            QVERIFY(!db::rewrite_if_worth(d, 1'000'000)); // nothing is free
            QVERIFY(exec("DELETE FROM big"));
            QCOMPARE(db::shrink(d, 0, never), 0); // it cannot
            QVERIFY(!db::rewrite_if_worth(d));    // not for 4 MB
            const qint64 before = QFileInfo(old).size();
            QVERIFY(db::rewrite_if_worth(d, 1'000'000));
            QVERIFY(QFileInfo(old).size() < before / 10);
            QVERIFY(db::file_use(d).shrinks);
            QVERIFY(!db::rewrite_if_worth(d, 0)); // once
            QSqlQuery q(d);
            QVERIFY(q.exec(QStringLiteral("SELECT body FROM notes")) && q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("mine"));
        }
        QSqlDatabase::removeDatabase(name);
    }
};

QTEST_GUILESS_MAIN(TstRetention)
#include "tst_retention.moc"

// src/storage/LocalBackups.{h,cpp} — which copies of the database stay, what may be restored, and the
// restore itself, on real database files.

#include "storage/LocalBackups.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <memory>

using fincept::Database;
using fincept::LocalBackup;
using fincept::LocalBackups;
using fincept::Migration;
using fincept::MigrationRunner;
using fincept::Result;
using Kind = fincept::LocalBackup::Kind;

namespace {

/// `sql` on a connection of its own to `path`; the first column of the first row.
QVariant query(const QString& path, const QString& sql) {
    const QString name = QUuid::createUuid().toString();
    QVariant out;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery q(db);
            out = q.exec(sql) ? (q.next() ? q.value(0) : QVariant(true)) : QVariant(q.lastError().text());
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return out;
}

/// A database of this "terminal", with one note in it.
void make_database(const QString& path, const QString& note, int version = 2) {
    QFile::remove(path);
    query(path, QStringLiteral("CREATE TABLE schema_version (version INTEGER PRIMARY KEY, name TEXT, applied_at TEXT "
                               "DEFAULT (datetime('now')))"));
    query(path,
          QStringLiteral("CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT, category TEXT, updated_at TEXT)"));
    query(path, QStringLiteral("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)"));
    for (int v = 1; v <= version; ++v)
        query(path, QStringLiteral("INSERT INTO schema_version(version, name) VALUES(%1, 'v')").arg(v));
    query(path, QStringLiteral("INSERT INTO notes(body) VALUES('%1')").arg(note));
}

QString note(const QString& path) {
    return query(path, QStringLiteral("SELECT body FROM notes ORDER BY id DESC LIMIT 1")).toString();
}

LocalBackup copy(const char* day, Kind kind = Kind::Daily, qint64 bytes = 1000) {
    LocalBackup b;
    b.made = QDateTime::fromString(QString::fromLatin1(day), QStringLiteral("yyyy-MM-dd HH:mm"));
    b.path = QString::fromLatin1(day);
    b.kind = kind;
    b.bytes = bytes;
    return b;
}

} // namespace

class TstLocalBackups : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    void copies_are_recognised_by_their_names();
    void a_week_of_days_and_a_month_of_weeks_stay();
    void the_users_copies_stay();
    void the_total_size_is_limited();
    void one_copy_a_day_when_something_changed();
    void what_cannot_be_read_is_refused();
    void a_restore_happens_at_the_next_start();
    void a_restore_can_be_called_off();
    void a_restore_that_fails_changes_nothing();
    void a_damaged_database_is_moved_aside();
    void a_copy_holds_what_is_not_yet_in_the_file();
    void a_file_from_elsewhere_is_taken_in();
    void copies_are_made_and_deleted_on_request();

  private:
    QString db() const { return dir_->filePath(QStringLiteral("fincept.db")); }
    QString in_folder(const char* name) const {
        return LocalBackups::folder(db()) + QLatin1Char('/') + QLatin1String(name);
    }
    std::unique_ptr<QTemporaryDir> dir_;
};

void TstLocalBackups::initTestCase() {
    // This terminal's own schema: two versions.
    MigrationRunner::register_migration({1, QStringLiteral("settings"), [](QSqlDatabase& d) {
                                             QSqlQuery q(d);
                                             return q.exec(
                                                        QStringLiteral("CREATE TABLE settings (key TEXT PRIMARY KEY, "
                                                                       "value TEXT, category TEXT, updated_at TEXT)"))
                                                        ? Result<void>::ok()
                                                        : Result<void>::err("settings");
                                         }});
    MigrationRunner::register_migration(
        {2, QStringLiteral("notes"), [](QSqlDatabase& d) {
             QSqlQuery q(d);
             return q.exec(QStringLiteral("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)"))
                        ? Result<void>::ok()
                        : Result<void>::err("notes");
         }});
}

void TstLocalBackups::init() {
    dir_ = std::make_unique<QTemporaryDir>();
    QVERIFY(dir_->isValid());
    QVERIFY(QDir().mkpath(LocalBackups::folder(db())));
}

void TstLocalBackups::cleanup() {
    Database::instance().close();
    dir_.reset();
}

// ── Which copies there are, and which stay ───────────────────────────────────

void TstLocalBackups::copies_are_recognised_by_their_names() {
    const auto touch = [](const QString& path) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    };
    touch(in_folder("fincept.20261228-104200.daily.db"));
    touch(in_folder("fincept.20261227-104200-2.manual.db"));
    touch(in_folder("fincept.20261226-104200.before-restore.db"));
    touch(in_folder("fincept.community.20261225-104200.daily.db")); // another edition's
    touch(in_folder("fincept.20261224-104200.daily.db.partial"));
    touch(in_folder("letter.txt"));
    touch(db() + QStringLiteral(".pre-v60-to-v62.20261120-101500.bak"));
    touch(db() + QStringLiteral(".pre-v59.bak")); // of an old version, without a date in its name
    touch(dir_->filePath(QStringLiteral("fincept-precloud-20261101-080000.db")));

    const auto all = LocalBackups::list(db());
    QVector<Kind> kinds;
    for (const auto& b : all)
        kinds << b.kind;
    // The one without a date is as old as its file: new.
    QCOMPARE(kinds, (QVector<Kind>{Kind::BeforeUpdate, Kind::Daily, Kind::Manual, Kind::BeforeRestore,
                                   Kind::BeforeUpdate, Kind::BeforeSync}));
    QCOMPARE(all[2].made, QDateTime(QDate(2026, 12, 27), QTime(10, 42)));
    QCOMPARE(all[2].bytes, 1);
    QVERIFY(QFileInfo::exists(all[2].path));
    QCOMPARE(LocalBackups::list(dir_->filePath(QStringLiteral("fincept.community.db"))).size(), 1);
}

void TstLocalBackups::a_week_of_days_and_a_month_of_weeks_stay() {
    // Every day at ten for three months, and a second time on the last one.
    QVector<LocalBackup> all;
    const QDate last(2026, 12, 28); // a Monday
    LocalBackup again;
    again.made = QDateTime(last, QTime(15, 0));
    again.path = QStringLiteral("again");
    all.append(again);
    for (int i = 0; i < 90; ++i) {
        LocalBackup b;
        b.made = QDateTime(last.addDays(-i), QTime(10, 0));
        b.path = b.made.date().toString(Qt::ISODate);
        b.bytes = 1000;
        all.append(b);
    }
    const QStringList gone = LocalBackups::to_remove(all);
    QStringList stay;
    for (const auto& b : all) {
        if (!gone.contains(b.path))
            stay << b.path;
    }
    QCOMPARE(stay, (QStringList{QStringLiteral("again"), QStringLiteral("2026-12-27"), QStringLiteral("2026-12-26"),
                                QStringLiteral("2026-12-25"), QStringLiteral("2026-12-24"),
                                QStringLiteral("2026-12-23"), QStringLiteral("2026-12-22"),
                                // the Sundays of the four weeks before
                                QStringLiteral("2026-12-20"), QStringLiteral("2026-12-13"),
                                QStringLiteral("2026-12-06"), QStringLiteral("2026-11-29")}));

    // Used once a month, nothing is lost that did not have to be.
    const QVector<LocalBackup> rare{copy("2026-12-01 10:00"), copy("2026-11-02 10:00"), copy("2026-10-01 10:00")};
    QVERIFY(LocalBackups::to_remove(rare).isEmpty());
}

void TstLocalBackups::the_users_copies_stay() {
    QVector<LocalBackup> all;
    for (int i = 0; i < 40; ++i) {
        LocalBackup b;
        b.made = QDateTime(QDate(2026, 12, 28).addDays(-i), QTime(10, 0));
        b.bytes = 3LL * 1024 * 1024 * 1024;
        for (const Kind kind : {Kind::Manual, Kind::BeforeUpdate, Kind::BeforeSync, Kind::BeforeRestore}) {
            b.kind = kind;
            b.path = QStringLiteral("%1-%2").arg(int(kind)).arg(i);
            all.append(b);
        }
    }
    const QStringList gone = LocalBackups::to_remove(all);
    for (int i = 0; i < 40; ++i) {
        QVERIFY(!gone.contains(QStringLiteral("%1-%2").arg(int(Kind::Manual)).arg(i)));
        QVERIFY(!gone.contains(QStringLiteral("%1-%2").arg(int(Kind::BeforeUpdate)).arg(i))); // MigrationRunner's
        QCOMPARE(gone.contains(QStringLiteral("%1-%2").arg(int(Kind::BeforeSync)).arg(i)), i >= 3);
        QCOMPARE(gone.contains(QStringLiteral("%1-%2").arg(int(Kind::BeforeRestore)).arg(i)), i >= 3);
    }
}

void TstLocalBackups::the_total_size_is_limited() {
    const QVector<LocalBackup> all{
        copy("2026-12-28 10:00", Kind::Daily, 400), copy("2026-12-27 10:00", Kind::Daily, 400),
        copy("2026-12-26 10:00", Kind::Daily, 400), copy("2026-12-25 10:00", Kind::Daily, 100)};
    QCOMPARE(LocalBackups::to_remove(all, 1300), QStringList{});
    QCOMPARE(LocalBackups::to_remove(all, 1200), QStringList{QStringLiteral("2026-12-25 10:00")});
    // Two always stay: the newest may be the damaged one.
    QCOMPARE(LocalBackups::to_remove(all, 10),
             (QStringList{QStringLiteral("2026-12-26 10:00"), QStringLiteral("2026-12-25 10:00")}));
}

void TstLocalBackups::one_copy_a_day_when_something_changed() {
    const auto at = [](const char* s) {
        return QDateTime::fromString(QString::fromLatin1(s), QStringLiteral("yyyy-MM-dd HH:mm"));
    };
    const QVector<LocalBackup> all{copy("2026-12-28 12:00", Kind::Manual), copy("2026-12-27 10:00")};
    QVERIFY(LocalBackups::is_due({}, at("2026-12-28 09:00"), at("2026-12-28 08:00")));
    QVERIFY(LocalBackups::is_due(all, at("2026-12-28 09:00"), at("2026-12-28 08:00")));
    QVERIFY(!LocalBackups::is_due(all, at("2026-12-27 23:00"), at("2026-12-27 22:00"))); // one a day
    QVERIFY(!LocalBackups::is_due(all, at("2026-12-28 09:00"), at("2026-12-27 09:00"))); // nothing new
    QVERIFY(LocalBackups::is_due(all, at("2026-11-28 09:00"), at("2026-11-28 08:00")));  // the clock was wrong
}

void TstLocalBackups::what_cannot_be_read_is_refused() {
    make_database(db(), QStringLiteral("now"));
    QVERIFY(LocalBackups::check(db()).is_ok());

    const QString other = dir_->filePath(QStringLiteral("other.db"));
    const auto why = [&other]() {
        const auto r = LocalBackups::check(other);
        return r.is_err() ? QString::fromStdString(r.error()) : QString();
    };
    QVERIFY(why().contains(QStringLiteral("no such file")));
    {
        QFile f(other);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(10'000, 'x'));
    }
    QCOMPARE(why(), QStringLiteral("This is not a database of Fincept Terminal"));
    QFile::remove(other);
    query(other, QStringLiteral("CREATE TABLE recipes (id INTEGER)")); // somebody else's
    QVERIFY(!why().isEmpty());
    make_database(other, QStringLiteral("future"), 3);
    QVERIFY2(why().contains(QStringLiteral("newer version")), qPrintable(why()));
    make_database(other, QStringLiteral("foreign"));
    query(other, QStringLiteral("DROP TABLE notes"));
    QVERIFY2(why().contains(QStringLiteral("different edition")), qPrintable(why()));

    // Broken in the middle.
    make_database(other, QString(200'000, QLatin1Char('n')));
    QCOMPARE(why(), QString());
    {
        QFile f(other);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.seek(f.size() / 2));
        f.write(QByteArray(20'000, '\xff'));
    }
    QCOMPARE(why(), QStringLiteral("The file is damaged"));

    // Not closed: what is new is still beside it.
    make_database(other, QStringLiteral("open"));
    QFile wal(other + QStringLiteral("-wal"));
    QVERIFY(wal.open(QIODevice::WriteOnly));
    wal.write("something");
    wal.close();
    QVERIFY2(why().contains(QStringLiteral("still using")), qPrintable(why()));
}

// ── Restoring ────────────────────────────────────────────────────────────────

void TstLocalBackups::a_restore_happens_at_the_next_start() {
    make_database(db(), QStringLiteral("today"));
    const QString backup = in_folder("fincept.20261227-104200.daily.db");
    make_database(backup, QStringLiteral("yesterday"));
    QCOMPARE(LocalBackups::finish_restore(db()).value(), false); // nothing was asked for

    QVERIFY(LocalBackups::schedule_restore(db(), backup).is_ok());
    QCOMPARE(LocalBackups::scheduled_restore(db()), backup);
    QCOMPARE(note(db()), QStringLiteral("today")); // not under a running terminal

    const auto done = LocalBackups::finish_restore(db());
    QVERIFY2(done.is_ok(), done.is_err() ? done.error().c_str() : "");
    QVERIFY(done.value());
    QCOMPARE(note(db()), QStringLiteral("yesterday"));
    QVERIFY(LocalBackups::scheduled_restore(db()).isEmpty());
    QVERIFY(QFile::exists(backup)); // it stays

    // And the way back.
    const auto all = LocalBackups::list(db());
    QCOMPARE(all.size(), 2);
    QCOMPARE(all[0].kind, Kind::BeforeRestore);
    QCOMPARE(note(all[0].path), QStringLiteral("today"));
    QVERIFY(!QFile::exists(db() + QStringLiteral(".restoring")));
    QCOMPARE(LocalBackups::finish_restore(db()).value(), false);
}

void TstLocalBackups::a_restore_can_be_called_off() {
    make_database(db(), QStringLiteral("today"));
    const QString backup = in_folder("fincept.20261227-104200.daily.db");
    make_database(backup, QStringLiteral("yesterday"));
    QVERIFY(LocalBackups::schedule_restore(db(), backup).is_ok());
    LocalBackups::cancel_restore(db());
    QCOMPARE(LocalBackups::finish_restore(db()).value(), false);
    QCOMPARE(note(db()), QStringLiteral("today"));
}

void TstLocalBackups::a_restore_that_fails_changes_nothing() {
    make_database(db(), QStringLiteral("today"));
    const QString backup = in_folder("fincept.20261227-104200.daily.db");
    make_database(backup, QStringLiteral("future"), 3);
    QVERIFY(LocalBackups::schedule_restore(db(), backup).is_ok());
    const auto r = LocalBackups::finish_restore(db());
    QVERIFY(r.is_err());
    QVERIFY(QString::fromStdString(r.error()).contains(QStringLiteral("newer version")));
    QCOMPARE(note(db()), QStringLiteral("today"));
    QCOMPARE(LocalBackups::finish_restore(db()).value(), false); // said once

    QVERIFY(LocalBackups::schedule_restore(db(), in_folder("gone.db")).is_ok());
    QVERIFY(LocalBackups::finish_restore(db()).is_err());
    QCOMPARE(note(db()), QStringLiteral("today"));
}

void TstLocalBackups::a_damaged_database_is_moved_aside() {
    {
        QFile f(db());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(50'000, 'x'));
    }
    const QString backup = in_folder("fincept.20261227-104200.daily.db");
    make_database(backup, QStringLiteral("yesterday"));
    QVERIFY(LocalBackups::schedule_restore(db(), backup).is_ok());
    const auto done = LocalBackups::finish_restore(db());
    QVERIFY2(done.is_ok(), done.is_err() ? done.error().c_str() : "");
    QCOMPARE(note(db()), QStringLiteral("yesterday"));
    QCOMPARE(QDir(dir_->path()).entryList({QStringLiteral("fincept.db.corrupt-*")}).size(), 1);
}

void TstLocalBackups::a_copy_holds_what_is_not_yet_in_the_file() {
    make_database(db(), QStringLiteral("old"));
    QVERIFY(Database::instance().open(db()).is_ok());
    QCOMPARE(Database::instance().journal_mode(), QStringLiteral("wal"));
    QVERIFY(Database::instance().exec(QStringLiteral("INSERT INTO notes(body) VALUES('just written')")).is_ok());
    QVERIFY(QFileInfo(db() + QStringLiteral("-wal")).size() > 0);
    QSignalSpy done(&LocalBackups::instance(), &LocalBackups::done);
    QVERIFY(LocalBackups::instance().back_up_now());
    QVERIFY(LocalBackups::instance().busy());
    QVERIFY(!LocalBackups::instance().back_up_now()); // one at a time
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20'000);
    QVERIFY(!LocalBackups::instance().busy());
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    const QString path = done[0][2].toString();
    QCOMPARE(note(path), QStringLiteral("just written"));
    QCOMPARE(LocalBackups::list(db()).value(0).path, path);
    QCOMPARE(LocalBackups::list(db()).value(0).kind, Kind::Manual);
}

void TstLocalBackups::a_file_from_elsewhere_is_taken_in() {
    make_database(db(), QStringLiteral("here"));
    QVERIFY(Database::instance().open(db()).is_ok());
    const QString stick = dir_->filePath(QStringLiteral("My data 20260102-030405.db"));
    make_database(stick, QStringLiteral("from the old computer"), 1);
    query(stick, QStringLiteral("DROP TABLE notes")); // version 1 had none
    auto& backups = LocalBackups::instance();
    QSignalSpy done(&backups, &LocalBackups::done);
    QVERIFY(backups.bring_in(stick));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20'000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    const auto all = LocalBackups::list(db());
    QCOMPARE(all.size(), 1);
    QCOMPARE(all[0].kind, Kind::Manual);
    QCOMPARE(all[0].made, QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5)));

    QVERIFY(backups.prepare_restore(all[0].path));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 20'000);
    QVERIFY(done[1][0].toBool());
    QCOMPARE(LocalBackups::scheduled_restore(db()), all[0].path);

    QFile::remove(stick);
    QVERIFY(backups.bring_in(stick));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 3, 20'000);
    QVERIFY(!done[2][0].toBool());
    QVERIFY(!done[2][1].toString().isEmpty());
}

void TstLocalBackups::copies_are_made_and_deleted_on_request() {
    make_database(db(), QStringLiteral("here"));
    QVERIFY(Database::instance().open(db()).is_ok());
    auto& backups = LocalBackups::instance();
    QVERIFY(backups.daily()); // unless switched off
    QSignalSpy changed(&backups, &LocalBackups::changed);
    backups.set_daily(false);
    QVERIFY(!backups.daily());
    QVERIFY(!backups.busy());
    backups.set_daily(true); // the first of the day follows at once
    QTRY_VERIFY_WITH_TIMEOUT(!backups.busy() && LocalBackups::list(db()).size() == 1, 20'000);
    const LocalBackup daily = LocalBackups::list(db()).first();
    QCOMPARE(daily.kind, Kind::Daily);
    QVERIFY(backups.daily_problem().isEmpty());
    QVERIFY(changed.count() >= 3);

    const QString target = dir_->filePath(QStringLiteral("elsewhere.db"));
    QSignalSpy done(&backups, &LocalBackups::done);
    QVERIFY(backups.export_copy(daily.path, target));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20'000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(note(target), QStringLiteral("here"));
    QVERIFY(backups.export_copy(daily.path, dir_->filePath(QStringLiteral("no/such/folder.db"))));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 20'000);
    QVERIFY(!done[1][0].toBool());

    QVERIFY(backups.remove(target).is_err()); // not one of ours
    QVERIFY(backups.remove(db()).is_err());
    QVERIFY(LocalBackups::schedule_restore(db(), daily.path).is_ok());
    QVERIFY(backups.remove(daily.path).is_ok());
    QVERIFY(LocalBackups::list(db()).isEmpty());
    QVERIFY(LocalBackups::scheduled_restore(db()).isEmpty());
}

QTEST_GUILESS_MAIN(TstLocalBackups)
#include "tst_local_backups.moc"

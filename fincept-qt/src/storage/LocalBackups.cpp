#include "storage/LocalBackups.h"

#include "core/logging/Logger.h"
#include "core/privacy/LogRedact.h"
#include "storage/repositories/SettingsRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sqlite/SqliteSupport.h"
#include "storage/sqlite/migrations/MigrationRunner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fincept {

using LbkKind = LocalBackup::Kind;

namespace {

constexpr const char* lbk_kTag = "Backups";
constexpr const char* lbk_kStamp = "yyyyMMdd-hhmmss";
/// Copies made before a sync or a restore: this many of each stay.
constexpr int lbk_kKeepOthers = 3;
/// The first look comes when the start is over.
constexpr int lbk_kFirstLookMs = 3 * 60'000;
constexpr int lbk_kLookEveryMs = 60 * 60'000;

const char* lbk_suffix(LbkKind kind) {
    switch (kind) {
        case LbkKind::Daily:
            return "daily";
        case LbkKind::Manual:
            return "manual";
        case LbkKind::BeforeRestore:
            return "before-restore";
        case LbkKind::BeforeUpdate:
        case LbkKind::BeforeSync:
            break; // not named here
    }
    return "";
}

/// A new name in the backups folder: "fincept.20261228-104200.daily.db".
QString lbk_new_path(const QString& db_path, LbkKind kind, const QDateTime& made) {
    const QString stem = LocalBackups::folder(db_path) + QLatin1Char('/') + QFileInfo(db_path).completeBaseName() +
                         QLatin1Char('.') + made.toString(QLatin1String(lbk_kStamp));
    const QString tail = QLatin1Char('.') + QLatin1String(lbk_suffix(kind)) + QStringLiteral(".db");
    QString path = stem + tail;
    for (int n = 2; QFile::exists(path); ++n)
        path = stem + QLatin1Char('-') + QString::number(n) + tail;
    return path;
}

void lbk_look(const QString& dir, const QRegularExpression& name, LbkKind kind, QVector<LocalBackup>& out) {
    const auto files = QDir(dir).entryInfoList(QDir::Files | QDir::Hidden);
    for (const QFileInfo& f : files) {
        const auto m = name.match(f.fileName());
        if (!m.hasMatch())
            continue;
        LocalBackup b;
        b.path = f.absoluteFilePath();
        b.kind = kind;
        b.made = QDateTime::fromString(m.captured(1), QLatin1String(lbk_kStamp));
        if (!b.made.isValid())
            b.made = f.lastModified();
        b.bytes = f.size();
        out.append(b);
    }
}

/// A connection of its own to one file, gone at the end of the scope.
class LbkConnection {
  public:
    LbkConnection(const QString& path, bool read_only)
        : name_(QStringLiteral("fincept_backup_%1").arg(QUuid::createUuid().toString(QUuid::Id128))) {
        db_ = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name_);
        if (read_only) {
            // Immutable: a copy taken from a WAL database wants a side file otherwise.
            db_.setDatabaseName(QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString(QUrl::FullyEncoded) +
                                QStringLiteral("?immutable=1"));
            db_.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI"));
        } else {
            db_.setDatabaseName(path);
        }
        open_ = db_.open();
    }
    ~LbkConnection() {
        db_.close();
        db_ = QSqlDatabase();
        QSqlDatabase::removeDatabase(name_);
    }
    LbkConnection(const LbkConnection&) = delete;
    LbkConnection& operator=(const LbkConnection&) = delete;
    bool is_open() const { return open_; }
    QSqlDatabase& db() { return db_; }

  private:
    QString name_;
    QSqlDatabase db_;
    bool open_ = false;
};

/// Puts `from` where `to` is, in one step: at no moment there is no file.
bool lbk_replace(const QString& from, const QString& to) {
    std::error_code ec;
    std::filesystem::rename(std::filesystem::path(from.toStdU16String()), std::filesystem::path(to.toStdU16String()),
                            ec);
    return !ec;
}

/// Copies a file so that `to` is complete or not there. Backups are read-only to nobody.
bool lbk_copy(const QString& from, const QString& to) {
    const QString partial = to + QStringLiteral(".partial");
    QFile::remove(partial);
    if (!QFile::copy(from, partial) || QFileInfo(partial).size() != QFileInfo(from).size()) {
        QFile::remove(partial);
        return false;
    }
    QFile::setPermissions(partial, QFile::permissions(partial) | QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (lbk_replace(partial, to))
        return true;
    QFile::remove(partial);
    return false;
}

QString lbk_marker(const QString& db_path) {
    return LocalBackups::folder(db_path) + QStringLiteral("/restore-next");
}

QDateTime lbk_last_change(const QString& db_path) {
    QDateTime at = QFileInfo(db_path).lastModified();
    const QFileInfo wal(db_path + QStringLiteral("-wal"));
    if (wal.exists() && wal.size() > 0)
        at = std::max(at, wal.lastModified());
    return at;
}

/// A new copy of the live database, by the calling thread's own connection.
Result<QString> lbk_write(const QString& db_path, LbkKind kind) {
    if (!QDir().mkpath(LocalBackups::folder(db_path)))
        return Result<QString>::err(LocalBackups::tr("The folder %1 cannot be created")
                                        .arg(QDir::toNativeSeparators(LocalBackups::folder(db_path)))
                                        .toStdString());
    const QString path = lbk_new_path(db_path, kind, QDateTime::currentDateTime());
    QSqlDatabase db = Database::instance().connection();
    db::SqlErrorKind why = db::SqlErrorKind::None;
    if (db::backup_to(db, path, &why).is_err()) // it has logged the detail
        return Result<QString>::err(db::user_message(why == db::SqlErrorKind::None ? db::SqlErrorKind::Other : why,
                                                     LocalBackups::tr("The backup"))
                                        .toStdString());
    return Result<QString>::ok(path);
}

void lbk_tidy(const QString& db_path) {
    const auto old = LocalBackups::to_remove(LocalBackups::list(db_path));
    for (const QString& path : old) {
        if (path == LocalBackups::scheduled_restore(db_path))
            continue;
        if (QFile::remove(path))
            LOG_INFO(lbk_kTag, "Removed an old copy path=" + privacy::redact_home(path));
        else
            LOG_WARN(lbk_kTag, "An old copy could not be removed path=" + privacy::redact_home(path));
    }
}

} // namespace

// ── Files ────────────────────────────────────────────────────────────────────

QString LocalBackups::folder(const QString& db_path) {
    return QFileInfo(db_path).absolutePath() + QStringLiteral("/backups");
}

QVector<LocalBackup> LocalBackups::list(const QString& db_path) {
    const QFileInfo db(db_path);
    const QString base = QRegularExpression::escape(db.completeBaseName());
    const QString stamp = QStringLiteral("(\\d{8}-\\d{6})(?:-\\d+)?");
    QVector<LocalBackup> out;
    for (const LbkKind kind : {LbkKind::Daily, LbkKind::Manual, LbkKind::BeforeRestore})
        lbk_look(
            folder(db_path),
            QRegularExpression(QStringLiteral("^%1\\.%2\\.%3\\.db$").arg(base, stamp, QLatin1String(lbk_suffix(kind)))),
            kind, out);
    // MigrationRunner's and CloudSyncEngine's lie next to the database.
    lbk_look(
        db.absolutePath(),
        QRegularExpression(
            QStringLiteral("^%1\\.pre-v.*?(?:\\.%2)?\\.bak$").arg(QRegularExpression::escape(db.fileName()), stamp)),
        LbkKind::BeforeUpdate, out);
    lbk_look(db.absolutePath(), QRegularExpression(QStringLiteral("^%1-precloud-%2\\.db$").arg(base, stamp)),
             LbkKind::BeforeSync, out);
    std::stable_sort(out.begin(), out.end(),
                     [](const LocalBackup& a, const LocalBackup& b) { return a.made > b.made; });
    return out;
}

QStringList LocalBackups::to_remove(const QVector<LocalBackup>& all, qint64 daily_bytes) {
    QStringList out;
    QVector<LocalBackup> kept; // daily ones, newest first
    QSet<QDate> days;
    QSet<QPair<int, int>> weeks; // that have a copy which stays
    int weekly = 0, syncs = 0, restores = 0;
    for (const LocalBackup& b : all) {
        switch (b.kind) {
            case LbkKind::Manual:       // the user's
            case LbkKind::BeforeUpdate: // MigrationRunner looks after them
                break;
            case LbkKind::BeforeSync:
                if (++syncs > lbk_kKeepOthers)
                    out << b.path;
                break;
            case LbkKind::BeforeRestore:
                if (++restores > lbk_kKeepOthers)
                    out << b.path;
                break;
            case LbkKind::Daily: {
                const QDate day = b.made.date();
                int year = 0;
                const int week = day.weekNumber(&year);
                const bool of_day = !days.contains(day) && days.size() < kDays;
                const bool of_week = !of_day && weekly < kWeeks && !weeks.contains({year, week});
                if (!of_day && !of_week) {
                    out << b.path;
                    break;
                }
                days.insert(day);
                weeks.insert({year, week});
                weekly += of_week ? 1 : 0;
                kept.append(b);
                break;
            }
        }
    }
    qint64 total = 0;
    for (qsizetype i = 0; i < kept.size(); ++i) {
        total += kept.at(i).bytes;
        if (i >= 2 && total > daily_bytes)
            out << kept.at(i).path;
    }
    return out;
}

bool LocalBackups::is_due(const QVector<LocalBackup>& all, const QDateTime& now, const QDateTime& changed) {
    const auto last =
        std::find_if(all.cbegin(), all.cend(), [](const LocalBackup& b) { return b.kind == LbkKind::Daily; });
    if (last == all.cend())
        return true;
    // A clock that was set back must not stop the copies for weeks.
    return last->made.date() != now.date() && (!changed.isValid() || changed > last->made || last->made > now);
}

Result<void> LocalBackups::check(const QString& path) {
    const auto no = [](const QString& why) { return Result<void>::err(why.toStdString()); };
    if (!QFileInfo(path).isFile())
        return no(tr("There is no such file any more"));
    if (QFileInfo(path + QStringLiteral("-wal")).size() > 0) // the newest data is not in the file itself
        return no(tr("A terminal is still using it, or was not closed properly. Start and close that one first"));
    LbkConnection file(path, /*read_only=*/true);
    const QString foreign = tr("This is not a database of Fincept Terminal");
    if (!file.is_open())
        return no(foreign);
    MigrationRunner runner(file.db());
    const auto schema = runner.inspect();
    if (schema.is_err() || schema.value().state == SchemaState::Fresh)
        return no(foreign);
    if (schema.value().state == SchemaState::Newer)
        return no(tr("It was made by a newer version of the terminal (data version %1; this one reads up to %2)")
                      .arg(schema.value().current)
                      .arg(schema.value().target));
    if (schema.value().state == SchemaState::Incompatible)
        return no(tr("It was made by a different edition of the terminal"));
    if (db::quick_check(file.db()).is_err())
        return no(tr("The file is damaged"));
    return Result<void>::ok();
}

Result<void> LocalBackups::schedule_restore(const QString& db_path, const QString& backup) {
    QDir().mkpath(folder(db_path));
    QSaveFile marker(lbk_marker(db_path));
    if (!marker.open(QIODevice::WriteOnly) || marker.write(QFileInfo(backup).absoluteFilePath().toUtf8()) < 0 ||
        !marker.commit())
        return Result<void>::err(
            tr("The folder %1 cannot be written to").arg(QDir::toNativeSeparators(folder(db_path))).toStdString());
    return Result<void>::ok();
}

QString LocalBackups::scheduled_restore(const QString& db_path) {
    QFile marker(lbk_marker(db_path));
    return marker.open(QIODevice::ReadOnly) ? QString::fromUtf8(marker.readAll()).trimmed() : QString();
}

void LocalBackups::cancel_restore(const QString& db_path) {
    QFile::remove(lbk_marker(db_path));
}

Result<bool> LocalBackups::finish_restore(const QString& db_path) {
    const QString backup = scheduled_restore(db_path);
    if (backup.isEmpty())
        return Result<bool>::ok(false);
    const QString incoming = db_path + QStringLiteral(".restoring");
    // One try: a start must not end in the same message for ever.
    const auto give_up = [&](const QString& why) {
        QFile::remove(incoming);
        cancel_restore(db_path);
        LOG_ERROR(lbk_kTag, logf("Restore not done",
                                 {{"backup", privacy::redact_home(backup)}, {"reason", privacy::redact_text(why)}}));
        return Result<bool>::err(why.toStdString());
    };
    if (const auto good = check(backup); good.is_err())
        return give_up(QString::fromStdString(good.error()));
    if (!lbk_copy(backup, incoming))
        return give_up(tr("The backup cannot be copied. Is there enough free disk space?"));

    // What is there now, with what its -wal still holds. A database too damaged to be copied is moved
    // aside as it is.
    if (QFile::exists(db_path)) {
        QDir().mkpath(folder(db_path));
        db::SqlErrorKind why = db::SqlErrorKind::None;
        bool saved = false;
        {
            LbkConnection now(db_path, /*read_only=*/false);
            saved = db::backup_to(now.db(), lbk_new_path(db_path, LbkKind::BeforeRestore, QDateTime::currentDateTime()),
                                  &why)
                        .is_ok();
        }
        const bool damaged = why == db::SqlErrorKind::Corrupt || why == db::SqlErrorKind::NotADb;
        if (!saved && (!damaged || Database::quarantine_files(db_path).is_err()))
            return give_up(tr("What is there now cannot be saved first: %1")
                               .arg(db::user_message(why == db::SqlErrorKind::None ? db::SqlErrorKind::Other : why,
                                                     tr("The terminal database"))));
    }
    // SQLite would replay these into the restored file.
    for (const char* side : {"-wal", "-shm"}) {
        const QString path = db_path + QLatin1String(side);
        if (QFile::exists(path) && !QFile::remove(path))
            return give_up(tr("The database is in use by another program"));
    }
    if (!lbk_replace(incoming, db_path))
        return give_up(tr("The database is in use by another program"));
    cancel_restore(db_path);
    LOG_WARN(lbk_kTag, "Restored the database backup=" + privacy::redact_home(backup));
    return Result<bool>::ok(true);
}

// ── The running terminal ─────────────────────────────────────────────────────

LocalBackups& LocalBackups::instance() {
    static LocalBackups backups;
    return backups;
}

LocalBackups::LocalBackups() {
    timer_.setTimerType(Qt::VeryCoarseTimer);
    connect(&timer_, &QTimer::timeout, this, &LocalBackups::look_after_daily);
    connect(&job_, &QFutureWatcher<Outcome>::finished, this, [this]() {
        const Outcome out = job_.result();
        if (out.daily)
            daily_problem_ = out.message;
        emit changed();
        if (!out.daily)
            emit done(out.ok, out.message, out.path);
    });
}

bool LocalBackups::daily() const {
    const auto r = SettingsRepository::instance().get(QLatin1String(kDailySetting));
    return r.is_err() || r.value() != QLatin1String("0");
}

void LocalBackups::set_daily(bool on) {
    SettingsRepository::instance().set(QLatin1String(kDailySetting), on ? QStringLiteral("1") : QStringLiteral("0"),
                                       QStringLiteral("storage"));
    daily_problem_.clear();
    emit changed();
    if (on)
        look_after_daily();
}

void LocalBackups::start() {
    if (timer_.isActive())
        return;
    timer_.start(lbk_kFirstLookMs);
    // The worker uses the database: it must be done before that is closed.
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this]() {
        timer_.stop();
        if (job_.isRunning()) {
            LOG_INFO(lbk_kTag, "Waiting for a running backup before shutdown");
            job_.waitForFinished();
        }
    });
}

void LocalBackups::look_after_daily() {
    timer_.setInterval(lbk_kLookEveryMs);
    auto& database = Database::instance();
    if (!daily() || busy() || !database.is_open())
        return;
    const QString db_path = database.path();
    if (db_path.isEmpty() || db_path.startsWith(QLatin1Char(':')))
        return;
    if (database.journal_mode() != QLatin1String("wal")) {
        // Without a write-ahead log nothing can be saved while a copy is being written.
        const QString why = tr("The drive this profile lies on (a network drive, for example) does not let the "
                               "terminal work on while a backup is made. Use Back up now when you have a moment.");
        if (std::exchange(daily_problem_, why) != why)
            emit changed();
        return;
    }
    if (!is_due(list(db_path), QDateTime::currentDateTime(), lbk_last_change(db_path)))
        return;
    run([db_path]() {
        Outcome out;
        out.daily = true;
        const auto made = lbk_write(db_path, LbkKind::Daily);
        out.ok = made.is_ok();
        out.path = out.ok ? made.value() : QString();
        out.message = out.ok ? QString() : QString::fromStdString(made.error());
        if (out.ok)
            lbk_tidy(db_path);
        return out;
    });
}

bool LocalBackups::run(std::function<Outcome()> job) {
    if (busy() || QCoreApplication::closingDown())
        return false;
    job_.setFuture(QtConcurrent::run(std::move(job)));
    emit changed();
    return true;
}

bool LocalBackups::back_up_now() {
    const QString db_path = Database::instance().path();
    return !db_path.isEmpty() && run([db_path]() {
        const auto made = lbk_write(db_path, LbkKind::Manual);
        Outcome out;
        out.ok = made.is_ok();
        out.path = out.ok ? made.value() : QString();
        out.message = out.ok ? tr("Saved a copy of your data") : QString::fromStdString(made.error());
        return out;
    });
}

bool LocalBackups::export_copy(const QString& backup, const QString& target) {
    return run([backup, target]() {
        Outcome out;
        out.ok = lbk_copy(backup, target);
        out.path = target;
        out.message = out.ok ? tr("Saved to %1").arg(QDir::toNativeSeparators(target))
                             : tr("The copy could not be written to %1. Is there enough free space, and may you write "
                                  "there?")
                                   .arg(QDir::toNativeSeparators(QFileInfo(target).absolutePath()));
        return out;
    });
}

bool LocalBackups::bring_in(const QString& path) {
    const QString db_path = Database::instance().path();
    return !db_path.isEmpty() && run([db_path, path]() {
        Outcome out;
        if (const auto good = check(path); good.is_err()) {
            out.message = QString::fromStdString(good.error());
            return out;
        }
        static const QRegularExpression stamp(QStringLiteral("(\\d{8}-\\d{6})"));
        QDateTime made =
            QDateTime::fromString(stamp.match(QFileInfo(path).fileName()).captured(1), QLatin1String(lbk_kStamp));
        if (!made.isValid())
            made = QFileInfo(path).lastModified();
        QDir().mkpath(folder(db_path));
        out.path = lbk_new_path(db_path, LbkKind::Manual, made);
        out.ok = lbk_copy(path, out.path);
        out.message = out.ok ? QString() : tr("The file cannot be copied. Is there enough free disk space?");
        return out;
    });
}

bool LocalBackups::prepare_restore(const QString& backup) {
    const QString db_path = Database::instance().path();
    return !db_path.isEmpty() && run([db_path, backup]() {
        Outcome out;
        out.path = backup;
        auto r = check(backup);
        if (r.is_ok())
            r = schedule_restore(db_path, backup);
        out.ok = r.is_ok();
        out.message = out.ok ? QString() : QString::fromStdString(r.error());
        return out;
    });
}

Result<void> LocalBackups::remove(const QString& backup) {
    const QString db_path = Database::instance().path();
    const auto all = list(db_path);
    const bool ours =
        std::any_of(all.cbegin(), all.cend(), [&backup](const LocalBackup& b) { return b.path == backup; });
    if (!ours || !QFile::remove(backup))
        return Result<void>::err(tr("The file could not be deleted").toStdString());
    if (scheduled_restore(db_path) == backup)
        cancel_restore(db_path);
    LOG_INFO(lbk_kTag, "The user deleted a copy path=" + privacy::redact_home(backup));
    emit changed();
    return Result<void>::ok();
}

} // namespace fincept

#pragma once
// LocalBackups — copies of the terminal's database on this computer: one on every day it is used, one
// whenever the user wants, and those made before something risky (an update, the first cloud sync, a
// restore).
//
// They lie in "backups" next to the database. Of the daily ones the last seven days and four weeks
// stay, within a total size; what the user made is never removed by itself.
//
// A copy is written on a worker thread and is consistent while the terminal goes on (VACUUM INTO). A
// restore cannot happen under running code: schedule_restore() notes it, and finish_restore(), called
// at the next start before the database is opened, saves what is there now and puts the chosen copy in
// its place.

#include "core/result/Result.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <functional>

namespace fincept {

struct LocalBackup {
    enum class Kind {
        Daily,
        Manual, ///< made, or brought in from a file, by the user
        BeforeUpdate,
        BeforeSync,
        BeforeRestore,
    };
    QString path;
    Kind kind = Kind::Daily;
    QDateTime made;
    qint64 bytes = 0;
};

class LocalBackups : public QObject {
    Q_OBJECT
  public:
    static LocalBackups& instance();

    static constexpr const char* kDailySetting = "storage/daily_backups"; ///< "0" = off
    static constexpr int kDays = 7;
    static constexpr int kWeeks = 4;
    static constexpr qint64 kDailyBytes = 2LL * 1024 * 1024 * 1024;

    // ── Files. Any thread; `db_path` is the live database. ──
    /// Every copy there is, newest first.
    static QVector<LocalBackup> list(const QString& db_path);
    static QString folder(const QString& db_path);
    /// The copies that have had their time. Pure.
    static QStringList to_remove(const QVector<LocalBackup>& all, qint64 daily_bytes = kDailyBytes);
    /// Whether a daily copy is to be made: the first of its day, when something has changed. Pure.
    static bool is_due(const QVector<LocalBackup>& all, const QDateTime& now, const QDateTime& changed);
    /// Whether this terminal can start with `path`; the reason, for the user, when not. Reads the
    /// whole file: seconds for a large one.
    static Result<void> check(const QString& path);

    /// Start with `backup` next time.
    static Result<void> schedule_restore(const QString& db_path, const QString& backup);
    /// The copy the next start will use, or empty.
    static QString scheduled_restore(const QString& db_path);
    static void cancel_restore(const QString& db_path);
    /// The restore itself, if one is due. No connection to the database may be open. True: done, the
    /// former data is among the copies. False: nothing was due. An error, for the user: the database
    /// is as it was.
    static Result<bool> finish_restore(const QString& db_path);

    // ── The running terminal. GUI thread. ──
    /// Look after the daily copy from now on.
    void start();
    bool daily() const;
    void set_daily(bool on);
    /// Each of these ends in done(); refused (false) while another one runs.
    bool back_up_now();
    bool export_copy(const QString& backup, const QString& target);
    /// Check `path` and take it among the copies, as the user's own.
    bool bring_in(const QString& path);
    /// check(), then schedule_restore().
    bool prepare_restore(const QString& backup);
    Result<void> remove(const QString& backup);

    bool busy() const { return job_.isRunning(); }
    /// Why the last daily copy was not made, for the user; empty when all is well.
    QString daily_problem() const { return daily_problem_; }

  signals:
    /// The copies, busy(), daily() or the scheduled restore may have changed.
    void changed();
    /// `path`: the new copy, or the one prepared to be restored.
    void done(bool ok, const QString& message, const QString& path);

  private:
    LocalBackups();
    struct Outcome {
        bool ok = false;
        QString message;
        QString path;
        bool daily = false;
    };
    bool run(std::function<Outcome()> job);
    void look_after_daily();

    QTimer timer_;
    QFutureWatcher<Outcome> job_;
    QString daily_problem_;
};

} // namespace fincept

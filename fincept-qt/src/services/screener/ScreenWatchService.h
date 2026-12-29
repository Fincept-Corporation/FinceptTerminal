#pragma once
// ScreenWatchService — saved screens that report what is new, also while no Screener is open.
//
// A watched screen is run again on its schedule (after the close of its market, or every few
// hours while the terminal runs) through ScreenerService, and its matches are compared with those
// of the run before: what is new and what dropped out goes to the user's notifications. The
// Screener shows the same against what the user has seen (mark_seen).
//
// Only complete answers are compared. A screen with more than kMaxMatches matches, or one whose
// technical filters could not be checked on every match, says so instead: a company missing from
// a cut-off list has not dropped out of anything.
//
// GUI thread. One run at a time; a run that failed is tried again after a while.

#include "services/screener/ScreenWatchRules.h"
#include "services/screener/ScreenerService.h"
#include "storage/repositories/ResearchDeskRepository.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>

#include <optional>

class QTimer;

namespace fincept::services {

class ScreenWatchService : public QObject {
    Q_OBJECT
  public:
    /// Two pages of the source. A longer list is not something to be told about.
    static constexpr int kMaxMatches = 500;

    static ScreenWatchService& instance();

    /// Read the watched screens and follow their schedules. Idempotent, deferred to the event
    /// loop; called at launch.
    void start();

    struct Status {
        screen_watch::Schedule schedule;
        qint64 matches_at = 0;           ///< the last complete run, epoch s; 0 = none yet
        int matches = 0;                 ///< of that run
        screen_watch::Change since_seen; ///< against what the user has seen
        qint64 seen_at = 0;
        QString error;  ///< why the last run brought nothing; empty = it did
        QDateTime next; ///< UTC; invalid = not scheduled
        bool running = false;
    };
    /// Nothing when the screen has never been watched.
    std::optional<Status> status(const QString& name) const;

    /// Watch a saved screen, or stop. The first run follows at once.
    Result<void> set_schedule(const QString& name, const screen_watch::Schedule& schedule);
    /// What the screen holds now is known to the user.
    void mark_seen(const QString& name);

  signals:
    void changed(const QString& name);

  private:
    ScreenWatchService() = default;
    Q_DISABLE_COPY(ScreenWatchService)

    /// The run under way: the pages of one screen.
    struct Run {
        QString name;
        ScreenerQuery query;
        QString definition; ///< see definition_of()
        QString page_key;   ///< of the page asked for
        QDateTime since;    ///< when it began: every page is cut from an answer of this check
        screen_watch::Matches matches;
    };

    static QString definition_of(ScreenerQuery q);
    static QString key(const QString& name) { return name.toCaseFolded(); }
    /// The saved screen of that name, if it can be read.
    static std::optional<SavedScreen> saved(const QString& name);
    QDateTime next_for(const ScreenWatchRow& row, const QDateTime& now) const;

    void follow_saved_screens();
    void look_for_work();
    void begin(const ScreenWatchRow& row, const SavedScreen& screen);
    void on_page(const ScreenerResult& r);
    void on_failed(const QString& page_key, const QString& error);
    void finish();
    /// `again`: try soon, the source did not answer. Otherwise the answer cannot be compared, and
    /// the schedule goes on.
    void give_up(const QString& reason, bool again);
    void announce(const QString& name, const screen_watch::Change& change, qsizetype matches);
    void store(const ScreenWatchRow& row);

    QHash<QString, ScreenWatchRow> rows_; ///< key(name) → row
    std::optional<Run> run_;
    struct Retry {
        int failures = 0;
        QDateTime at;
    };
    QHash<QString, Retry> retry_; ///< key(name) → after a run without an answer
    QTimer* timer_ = nullptr;
};

} // namespace fincept::services

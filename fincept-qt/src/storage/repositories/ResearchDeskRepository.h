#pragma once
// ResearchDeskRepository — the user's watched screens, saved valuations and calendar reminders
// (migration v069). Small tables read and written on the main thread.
//
// On a database without the tables (opened before v069 was registered) every read is empty and
// every write is an error that says so.

#include "storage/repositories/BaseRepository.h"

#include <QString>
#include <QVector>

#include <optional>

namespace fincept {

struct ScreenWatchRow {
    QString name;                                ///< the saved screen's name
    QString mode = QStringLiteral("off");        ///< off | daily | hours
    int every_hours = 0;                         ///< mode "hours"
    QString query_key;                           ///< the definition the matches belong to
    QString matches_json = QStringLiteral("[]"); ///< of the last complete run
    qint64 matches_at = 0;                       ///< epoch s; 0 = no complete run yet
    QString seen_json = QStringLiteral("[]");    ///< the matches the user has seen
    qint64 seen_at = 0;
    qint64 last_run_at = 0;
    QString last_error; ///< of the last run; empty = it went well
};

struct ValuationRow {
    qint64 id = 0;
    QString symbol;
    QString company;
    QString name;
    QString note;
    qint64 created_at = 0; ///< epoch s
    QString method;        ///< fcfe | fcff | ddm | ri
    QString currency;      ///< of value_per_share
    std::optional<double> value_per_share;
    std::optional<double> price; ///< the quote then
    QString price_currency;
    std::optional<double> upside;
    QString inputs_json; ///< services/equity/SavedValuation.h
};

struct CalendarReminderRow {
    qint64 id = 0;
    QString kind;      ///< earnings | ex_dividend | dividend | ipo | split | economic
    QString event_key; ///< the event whatever its date
    QString symbol;
    QString title;
    QString event_date;  ///< ISO date
    qint64 event_at = 0; ///< epoch s; 0 = no time known
    int days_before = 1;
    bool standing = false; ///< told by the rule for the user's names, not made by hand
    qint64 created_at = 0;
    qint64 told_at = 0; ///< 0 = still to come
};

class ResearchDeskRepository : public BaseRepository<ScreenWatchRow> {
  public:
    static ResearchDeskRepository& instance();

    Result<QVector<ScreenWatchRow>> screen_watches() const;
    Result<void> save_screen_watch(const ScreenWatchRow& row);
    Result<void> remove_screen_watch(const QString& name);

    /// Of one symbol, newest first.
    Result<QVector<ValuationRow>> valuations(const QString& symbol) const;
    Result<qint64> add_valuation(const ValuationRow& row);
    Result<void> rename_valuation(qint64 id, const QString& name, const QString& note);
    Result<void> remove_valuation(qint64 id);

    /// Every reminder, the next event first.
    Result<QVector<CalendarReminderRow>> reminders() const;
    /// Insert, or replace the one for the same event, date and origin.
    Result<void> save_reminder(const CalendarReminderRow& row);
    Result<void> remove_reminder(qint64 id);
    /// Forget events before `iso_date`.
    Result<void> prune_reminders(const QString& iso_date);

  private:
    ResearchDeskRepository() = default;
    bool available() const;
    static Result<void> no_tables();
    mutable bool available_ = false;
};

} // namespace fincept

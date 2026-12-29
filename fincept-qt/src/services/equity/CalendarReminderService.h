// src/services/equity/CalendarReminderService.h
//
// Reminders before dated events: the ones the user set on an event, and the standing rule ("tell
// me a day before every earnings report of my names"). Started at launch, so they come whichever
// screen is open. A reminder is told once, in the morning, through NotificationService (the
// "Price Alerts" switch, like every market alert the user sets up) and a toast; one the terminal
// was closed for is told at the next start unless the event is over.
//
// The days of companies come from calendar:company:<symbol>, subscribed only for the companies
// a reminder or the rule needs. When a company moves its report, the reminder moves with it.
// GUI thread only. The rules are in CalendarReminderRules.h.
#pragma once

#include "core/result/Result.h"
#include "services/equity/CalendarReminderRules.h"
#include "storage/repositories/ResearchDeskRepository.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QVector>

#include <optional>

class QTimer;

namespace fincept::services::equity {

class CalendarReminderService : public QObject {
    Q_OBJECT
  public:
    static CalendarReminderService& instance();

    /// Load the reminders and begin to look, a while after launch. Idempotent.
    void start();
    /// Tell what is due now; the timer does this every minute.
    void look();

    const reminders::Standing& standing() const { return standing_; }
    Result<void> set_standing(const reminders::Standing& rule);

    /// How many days before `event` the user wants to be told; nullopt = no reminder set on it.
    std::optional<int> reminder(const CalendarItem& event) const;
    Result<void> set_reminder(const CalendarItem& event, int days_before);
    Result<void> remove_reminder(const CalendarItem& event);

  signals:
    void changed();

  private:
    CalendarReminderService() = default;
    void load();
    /// The user's holdings and watchlists, once they have been read.
    void read_names();
    /// Subscribe to the days of the companies that matter, and to no others.
    void follow_companies();
    void on_dates(const CompanyDates& dates);
    void tell(const QVector<CalendarItem>& events);
    int index_of(const CalendarItem& event, bool standing) const;
    Result<void> store(CalendarReminderRow row);

    QTimer* timer_ = nullptr;
    bool loaded_ = false;
    bool settled_ = false; ///< the launch is over: data may be asked for
    reminders::Standing standing_;
    QVector<CalendarReminderRow> rows_; ///< set by hand, and what the rule has told
    QVector<MyName> names_;
    QHash<QString, CompanyDates> dates_;
    QSet<QString> followed_;
    QSet<QString> told_; ///< this session, whether or not the database could take it down
};

} // namespace fincept::services::equity

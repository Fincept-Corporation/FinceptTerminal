#pragma once
// TEST STUB for tst_calendar_services: the reminders' table in memory, with its unique key.

#include "core/result/Result.h"

#include <QString>
#include <QVector>

namespace fincept {

struct CalendarReminderRow {
    qint64 id = 0;
    QString kind;
    QString event_key;
    QString symbol;
    QString title;
    QString event_date;
    qint64 event_at = 0;
    int days_before = 1;
    bool standing = false;
    qint64 created_at = 0;
    qint64 told_at = 0;
};

class ResearchDeskRepository {
  public:
    static ResearchDeskRepository& instance() {
        static ResearchDeskRepository r;
        return r;
    }
    Result<QVector<CalendarReminderRow>> reminders() const { return Result<QVector<CalendarReminderRow>>::ok(table); }
    Result<void> save_reminder(const CalendarReminderRow& row) {
        if (fail)
            return Result<void>::err("disk full");
        for (CalendarReminderRow& r : table)
            if (r.kind == row.kind && r.event_key == row.event_key && r.event_date == row.event_date &&
                r.standing == row.standing) {
                const qint64 id = r.id;
                r = row;
                r.id = id;
                return Result<void>::ok();
            }
        table.append(row);
        table.last().id = ++last_id;
        return Result<void>::ok();
    }
    Result<void> remove_reminder(qint64 id) {
        table.removeIf([id](const CalendarReminderRow& r) { return r.id == id; });
        return Result<void>::ok();
    }
    Result<void> prune_reminders(const QString& iso_date) {
        table.removeIf([&iso_date](const CalendarReminderRow& r) { return r.event_date < iso_date; });
        return Result<void>::ok();
    }

    QVector<CalendarReminderRow> table;
    qint64 last_id = 0;
    bool fail = false;
};

} // namespace fincept

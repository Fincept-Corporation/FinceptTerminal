// src/services/equity/CalendarReminderRules.h
//
// When a reminder is told, and which days of the user's names a standing rule asks for. Pure;
// unit-tested in tests/tst_names_calendar.cpp.
#pragma once

#include "services/equity/NamesCalendar.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QTime>

#include <algorithm>

namespace fincept::services::equity::reminders {

/// Reminders come in the morning, by this computer's clock.
constexpr int kMorningHour = 8;
constexpr int kMostDaysBefore = 30;

/// The moment from which the reminder is told. On the day itself an event of the early morning is
/// told an hour before it.
inline QDateTime told_from(const QDate& day, const QDateTime& at, int days_before) {
    const QDateTime morning(day.addDays(-days_before), QTime(kMorningHour, 0));
    if (days_before == 0 && at.isValid())
        return std::min(morning, at.toLocalTime().addSecs(-3600));
    return morning;
}

/// Whether to tell it now. Once the event is over a missed reminder stays untold: it would only be
/// old news.
inline bool is_due(const QDate& day, const QDateTime& at, int days_before, const QDateTime& now) {
    const QDateTime over = at.isValid() ? at.toLocalTime() : QDateTime(day.addDays(1), QTime(0, 0));
    return day.isValid() && now >= told_from(day, at, days_before) && now < over;
}

/// "today", "tomorrow", "in 5 days"
inline QString when_text(const QDate& day, const QDate& today) {
    const qint64 n = today.daysTo(day);
    if (n == 0)
        return QCoreApplication::translate("CalendarReminder", "today");
    if (n == 1)
        return QCoreApplication::translate("CalendarReminder", "tomorrow");
    if (n < 0)
        return QCoreApplication::translate("CalendarReminder", "%1 days ago").arg(-n);
    return QCoreApplication::translate("CalendarReminder", "in %1 days").arg(n);
}

/// "On the day", "1 day before", "5 days before"
inline QString before_text(int days_before) {
    if (days_before == 0)
        return QCoreApplication::translate("CalendarReminder", "On the day");
    if (days_before == 1)
        return QCoreApplication::translate("CalendarReminder", "1 day before");
    return QCoreApplication::translate("CalendarReminder", "%1 days before").arg(days_before);
}

/// "Remind me before every one of these for my names": off until the user asks for it.
struct Standing {
    bool earnings = false;
    int earnings_days = 1;
    bool ex_dividend = false;
    int ex_dividend_days = 1;
    QString scope; ///< NamesFilter::scope

    bool any() const { return earnings || ex_dividend; }
};

inline QJsonObject to_json(const Standing& s) {
    return {{QStringLiteral("earnings"), s.earnings},
            {QStringLiteral("earnings_days"), s.earnings_days},
            {QStringLiteral("ex_dividend"), s.ex_dividend},
            {QStringLiteral("ex_dividend_days"), s.ex_dividend_days},
            {QStringLiteral("scope"), s.scope}};
}

inline Standing standing_from(const QJsonObject& o) {
    Standing s;
    const auto days = [&o](const char* key) {
        return std::clamp(o.value(QLatin1String(key)).toInt(1), 0, kMostDaysBefore);
    };
    s.earnings = o.value(QLatin1String("earnings")).toBool();
    s.earnings_days = days("earnings_days");
    s.ex_dividend = o.value(QLatin1String("ex_dividend")).toBool();
    s.ex_dividend_days = days("ex_dividend_days");
    s.scope = o.value(QLatin1String("scope")).toString();
    return s;
}

/// Days of the user's names that the rule asks to be told about now.
inline QVector<CalendarItem> due_by_rule(const Standing& rule, const QVector<MyName>& names,
                                         const QHash<QString, CompanyDates>& dates, const QDateTime& now) {
    QVector<CalendarItem> out;
    NamesFilter filter;
    filter.scope = rule.scope;
    filter.earnings = rule.earnings;
    filter.ex_dividend = rule.ex_dividend;
    filter.dividend_paid = false;
    filter.days = 0;
    for (const NamesCalendarRow& r : names_calendar(names, dates, filter, now.date())) {
        const int before = r.kind == QLatin1String("earnings") ? rule.earnings_days : rule.ex_dividend_days;
        if (is_due(r.day, {}, before, now))
            out.append(calendar_item(r));
    }
    return out;
}

} // namespace fincept::services::equity::reminders

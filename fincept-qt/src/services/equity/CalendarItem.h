// src/services/equity/CalendarItem.h
//
// One dated event, whatever calendar it is from: what an export, a reminder and a report need of
// it. Pure; tests/tst_names_calendar.cpp.
#pragma once

#include <QByteArray>
#include <QDate>
#include <QDateTime>
#include <QString>
#include <QVector>

namespace fincept::services::equity {

struct CalendarItem {
    QString kind;   ///< earnings | ex_dividend | dividend | ipo | split | economic
    QString key;    ///< the event whatever its date: "AAPL", "US|CPI YoY"
    QDate day;      ///< its calendar day (for a company the exchange's)
    QDate last_day; ///< the end of a window; invalid = one day
    QDateTime at;   ///< the moment, when the source gives one
    QString symbol;
    QString title;   ///< "Apple Inc. (AAPL): earnings"
    QString details; ///< "Expected, not confirmed by the company"
};

/// "Earnings", "Ex-dividend", … for the user.
QString calendar_kind_name(const QString& kind);

/// For a spreadsheet: one line per event, dates in ISO form, moments in UTC.
QByteArray calendar_csv(const QVector<CalendarItem>& items);

/// For a calendar program (RFC 5545). An event without a moment is a whole day, a window runs to
/// its last day. The same event exported twice replaces itself (its UID does not change).
QByteArray calendar_ics(const QVector<CalendarItem>& items, const QDateTime& now);

} // namespace fincept::services::equity

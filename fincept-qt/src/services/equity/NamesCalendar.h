// src/services/equity/NamesCalendar.h
//
// The coming days of the companies the user holds or watches, as one list. Pure; unit-tested in
// tests/tst_names_calendar.cpp.
#pragma once

#include "services/equity/CalendarItem.h"
#include "services/equity/CompanyDates.h"

#include <QCoreApplication>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::equity {

/// A company of the user's: held, on one or more watchlists, or both.
struct MyName {
    QString symbol;
    bool held = false;
    QStringList list_ids;
};

struct NamesFilter {
    QString scope; ///< "" = all, "held", or a watchlist's id
    bool earnings = true;
    bool ex_dividend = true;
    bool dividend_paid = true;
    int days = 30; ///< from today on; 0 = every day known
};

struct NamesCalendarRow {
    MyName name;
    QString company;
    QString kind; ///< CalendarItem::kind
    QDate day;
    QDate last_day; ///< invalid = one day
    bool estimated = false;
    double dividend_yield_pct = std::numeric_limits<double>::quiet_NaN();
};

inline bool in_scope(const MyName& n, const QString& scope) {
    return scope.isEmpty() || (scope == QLatin1String("held") ? n.held : n.list_ids.contains(scope));
}

/// Holdings and watchlists merged into one list of names, in the order of `held`, then the lists.
inline QVector<MyName> merge_names(const QStringList& held, const QVector<QPair<QString, QStringList>>& lists) {
    QVector<MyName> out;
    QHash<QString, int> at;
    const auto entry = [&](const QString& symbol) -> MyName& {
        const QString key = symbol.trimmed().toUpper();
        const auto it = at.constFind(key);
        if (it != at.constEnd())
            return out[it.value()];
        at.insert(key, static_cast<int>(out.size()));
        out.append({key, false, {}});
        return out.last();
    };
    for (const QString& s : held)
        if (!s.trimmed().isEmpty())
            entry(s).held = true;
    for (const auto& [id, symbols] : lists)
        for (const QString& s : symbols)
            if (!s.trimmed().isEmpty())
                if (MyName& n = entry(s); !n.list_ids.contains(id))
                    n.list_ids.append(id);
    return out;
}

/// The days of `names` that pass the filter, the next one first; on one day the holdings come first.
inline QVector<NamesCalendarRow> names_calendar(const QVector<MyName>& names, const QHash<QString, CompanyDates>& dates,
                                                const NamesFilter& filter, const QDate& today) {
    QVector<NamesCalendarRow> out;
    for (const MyName& n : names) {
        const auto it = dates.constFind(n.symbol);
        if (it == dates.constEnd() || !in_scope(n, filter.scope))
            continue;
        const CompanyDates& d = it.value();
        const auto add = [&](const char* kind, const QDate& day, const QDate& last, bool estimated) {
            const QDate end = last.isValid() ? last : day;
            if (!day.isValid() || end < today || (filter.days > 0 && day > today.addDays(filter.days)))
                return;
            NamesCalendarRow r;
            r.name = n;
            r.company = d.name.isEmpty() ? n.symbol : d.name;
            r.kind = QLatin1String(kind);
            r.day = day;
            r.last_day = last;
            r.estimated = estimated;
            r.dividend_yield_pct = d.dividend_yield_pct;
            out.append(r);
        };
        if (filter.earnings)
            add("earnings", d.earnings, d.earnings_end, d.earnings_estimated);
        if (filter.ex_dividend)
            add("ex_dividend", d.ex_dividend, {}, false);
        if (filter.dividend_paid)
            add("dividend", d.dividend_paid, {}, false);
    }
    std::sort(out.begin(), out.end(), [](const NamesCalendarRow& a, const NamesCalendarRow& b) {
        if (a.day != b.day)
            return a.day < b.day;
        if (a.name.held != b.name.held)
            return a.name.held;
        return a.name.symbol != b.name.symbol ? a.name.symbol < b.name.symbol : a.kind < b.kind;
    });
    return out;
}

inline CalendarItem calendar_item(const NamesCalendarRow& r) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("NamesCalendar", text); };
    CalendarItem i;
    i.kind = r.kind;
    i.key = r.name.symbol;
    i.day = r.day;
    i.last_day = r.last_day;
    i.symbol = r.name.symbol;
    const QString who = r.company == r.name.symbol ? r.company : tr("%1 (%2)").arg(r.company, r.name.symbol);
    if (r.kind == QLatin1String("earnings")) {
        i.title = tr("%1: earnings").arg(who);
        i.details = r.last_day.isValid() ? tr("The company has not named the day yet: any day up to the last one given")
                    : r.estimated        ? tr("Expected day, not confirmed by the company")
                                         : tr("Day given by the company");
    } else if (r.kind == QLatin1String("ex_dividend")) {
        i.title = tr("%1: ex-dividend").arg(who);
        i.details = tr("Whoever buys from this day on does not get the coming dividend");
    } else {
        i.title = tr("%1: dividend paid").arg(who);
    }
    return i;
}

} // namespace fincept::services::equity

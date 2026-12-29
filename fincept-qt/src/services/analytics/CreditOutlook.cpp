#include "services/analytics/CreditOutlook.h"

#include <algorithm>
#include <cmath>

namespace fincept::services::analytics {

CreditOutlook credit_outlook(const QVector<CreditDay>& used, int window_days, double balance, const QDate& today,
                             const QDate& expires, const QVector<CreditUse>& services) {
    CreditOutlook out;
    QDate first;
    double week = 0;
    for (const CreditDay& d : used) {
        const qint64 ago = d.day.isValid() ? d.day.daysTo(today) : -1;
        if (ago < 0 || ago >= window_days || !(d.credits > 0))
            continue;
        ++out.used_days;
        out.total += d.credits;
        week += ago < 7 ? d.credits : 0;
        first = !first.isValid() || d.day < first ? d.day : first;
        if (d.credits > out.busiest.credits)
            out.busiest = d;
    }
    if (first.isValid())
        out.days = static_cast<int>(first.daysTo(today)) + 1;
    if (out.total > 0)
        out.busiest_share = out.busiest.credits / out.total;

    double all = 0;
    for (const CreditUse& s : services) {
        if (!(s.credits > 0))
            continue;
        all += s.credits;
        if (s.credits > out.largest.credits)
            out.largest = s;
    }
    if (all > 0)
        out.largest_share = out.largest.credits / all;

    if (expires.isValid() && expires >= today)
        out.days_to_expiry = static_cast<int>(today.daysTo(expires));
    if (out.days < kMinPaceDays || out.used_days < 2)
        return out;
    out.per_day = out.total / out.days;
    const double left = std::max(0.0, balance);
    out.days_left = left / out.per_day;
    if (out.days >= 14 && week > 0) {
        out.week_per_day = week / 7;
        out.week_days_left = left / out.week_per_day;
    }
    if (out.days_to_expiry >= 0)
        out.expiring = std::max(0.0, left - out.per_day * out.days_to_expiry);
    return out;
}

} // namespace fincept::services::analytics

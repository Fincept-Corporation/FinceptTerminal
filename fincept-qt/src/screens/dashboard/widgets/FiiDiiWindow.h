#pragma once
// FiiDiiWindow — the last sessions as the FII / DII tile shows them: one that is not stored keeps its
// place, empty, and the totals never reach across it. Qt Core only.

#include "services/options/FiiDiiMath.h"

#include <QDate>
#include <QString>
#include <QVector>

#include <algorithm>
#include <functional>
#include <limits>

namespace fincept::screens::widgets {

struct FiiDiiWindow {
    /// From the oldest stored session to the newest, ascending; NaN figures where one is missing.
    QVector<services::options::FiiDiiDay> days;
    QVector<QDate> missing;  ///< of all the sessions asked for, oldest first
    int summed = 0;          ///< the totals cover this many: the newest sessions, none of them missing
    double fii = 0, dii = 0; ///< crores
};

/// `rows` ascending by date, as published on fno:fii_dii:daily.
inline FiiDiiWindow fii_dii_window(const QVector<services::options::FiiDiiDay>& rows, int sessions,
                                   const std::function<bool(const QDate&)>& is_trading_day) {
    using services::options::fii_dii_sum;
    using services::options::FiiDiiDay;
    FiiDiiWindow w;
    const QDate newest = rows.isEmpty() ? QDate() : QDate::fromString(rows.last().date_iso, Qt::ISODate);
    if (!newest.isValid() || sessions <= 0)
        return w;
    // Weekends and holidays included, this always holds that many sessions.
    const auto all = fii_dii_sum(rows, newest.addDays(-(2 * sessions + 15)), sessions, is_trading_day);
    const auto unbroken =
        all.missing.isEmpty() ? all : fii_dii_sum(rows, all.missing.last().addDays(1), sessions, is_trading_day);
    w.missing = all.missing;
    w.summed = unbroken.sessions;
    w.fii = unbroken.fii;
    w.dii = unbroken.dii;

    w.days = rows.mid(rows.size() - (all.sessions - all.missing.size()));
    for (const QDate& d : all.missing) {
        FiiDiiDay gap;
        gap.date_iso = d.toString(Qt::ISODate);
        gap.fii_net = gap.dii_net = std::numeric_limits<double>::quiet_NaN();
        const auto at = std::lower_bound(w.days.begin(), w.days.end(), gap.date_iso,
                                         [](const FiiDiiDay& day, const QString& iso) { return day.date_iso < iso; });
        if (at != w.days.begin()) // before the first stored session there is nothing to show
            w.days.insert(at, gap);
    }
    return w;
}

} // namespace fincept::screens::widgets

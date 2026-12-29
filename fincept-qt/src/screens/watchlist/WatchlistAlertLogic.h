#pragma once
// WatchlistAlertLogic — small decisions about alerts that the watchlist screen and its alert
// dialog share. Pure (Qt Core): tests/tst_watchlist_alert_dialog.cpp.

#include "storage/repositories/WatchlistRepository.h"

#include <QLocale>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>

namespace fincept::screens::wl_alerts {

/// Decimals the level box needs so that opening an alert and saving it does not change its
/// level: the usual ones, or as many as the level has (0.0123 in a box of two would become 0.01).
inline int level_decimals(double level, int usual) {
    constexpr int kMostDecimals = 10;
    const QString exact = QString::number(level, 'f', QLocale::FloatingPointShortest);
    const qsizetype point = exact.indexOf(QLatin1Char('.'));
    const int used = point < 0 ? 0 : static_cast<int>(exact.size() - point - 1);
    return std::clamp(std::max(usual, used), 0, kMostDecimals);
}

/// Alerts of symbols that are on no list any more once `leaving` left theirs. `elsewhere` holds
/// the symbols of the other lists, in upper case. Empty when none of these alerts is on: what is
/// switched off does nothing without a list either.
inline QVector<WatchlistAlert> left_behind(const QVector<WatchlistAlert>& alerts, const QStringList& leaving,
                                           const QSet<QString>& elsewhere) {
    QVector<WatchlistAlert> out;
    bool any_on = false;
    for (const WatchlistAlert& a : alerts) {
        if (!leaving.contains(a.symbol, Qt::CaseInsensitive) || elsewhere.contains(a.symbol.toUpper()))
            continue;
        any_on = any_on || a.enabled;
        out.append(a);
    }
    return any_on ? out : QVector<WatchlistAlert>();
}

} // namespace fincept::screens::wl_alerts

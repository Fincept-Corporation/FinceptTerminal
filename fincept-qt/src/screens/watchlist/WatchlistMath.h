// src/screens/watchlist/WatchlistMath.h
//
// The figures behind the Watchlist's correlation matrix and its market map. Pure (Qt Core);
// unit-tested in tests/tst_watchlist_math.cpp.
#pragma once

#include "services/equity/EquityTechnicalMath.h"
#include "services/markets/MarketDataTypes.h"

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::screens {

namespace watchlist_math {

/// The log closes of a symbol by trading day, oldest first.
struct DailyLogs {
    QVector<qint64> day{}; ///< the exchange's own date, in days since 1970
    QVector<double> log_close{};
};

inline DailyLogs daily_logs(const QVector<services::HistoryPoint>& bars) {
    QVector<QPair<qint64, double>> closes;
    closes.reserve(bars.size());
    // A daily bar is stamped at its exchange's midnight: 23:00 UTC of the day before in Frankfurt.
    for (const auto& b : bars)
        if (b.timestamp > 0 && std::isfinite(b.close) && b.close > 0)
            closes.append({services::equity::tmath::daily_utc_midnight(b.timestamp) / 86400, std::log(b.close)});
    std::stable_sort(closes.begin(), closes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    DailyLogs out;
    for (const auto& c : std::as_const(closes)) {
        if (!out.day.isEmpty() && out.day.last() == c.first) {
            out.log_close.last() = c.second; // the running day sent twice: the later one
            continue;
        }
        out.day.append(c.first);
        out.log_close.append(c.second);
    }
    return out;
}

/// Pearson's correlation of the returns that end on or after `from_day`; NaN below `min_returns` of
/// them. Both are measured from one day that both traded to the next, so that they cover the same
/// time: a share's Monday return runs from Friday, and against it so does bitcoin's.
inline double correlation(const DailyLogs& a, const DailyLogs& b, qint64 from_day, int min_returns) {
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    int n = 0;
    for (int i = 0, j = 0, last_i = -1, last_j = -1; i < a.day.size() && j < b.day.size();) {
        if (a.day[i] != b.day[j]) {
            ++(a.day[i] < b.day[j] ? i : j);
            continue;
        }
        if (last_i >= 0 && a.day[i] >= from_day) {
            const double x = a.log_close[i] - a.log_close[last_i];
            const double y = b.log_close[j] - b.log_close[last_j];
            sx += x;
            sy += y;
            sxx += x * x;
            syy += y * y;
            sxy += x * y;
            ++n;
        }
        last_i = i++;
        last_j = j++;
    }
    const double vx = n > 0 ? sxx - sx * sx / n : 0;
    const double vy = n > 0 ? syy - sy * sy / n : 0;
    if (n < min_returns || !(vx > 0) || !(vy > 0))
        return std::numeric_limits<double>::quiet_NaN();
    return std::clamp((sxy - sx * sy / n) / std::sqrt(vx * vy), -1.0, 1.0);
}

} // namespace watchlist_math

/// Correlations of the symbols' daily log returns over the last `window_days` calendar days of the
/// latest bar. NaN: fewer than `min_returns` returns in common, or a price that never moved. 1 on
/// the diagonal of a symbol that has that many itself.
inline QVector<QVector<double>> watchlist_correlation(const QStringList& symbols,
                                                      const QHash<QString, QVector<services::HistoryPoint>>& series,
                                                      int window_days, int min_returns = 15) {
    const int n = static_cast<int>(symbols.size());
    QVector<watchlist_math::DailyLogs> logs;
    logs.reserve(n);
    qint64 last_day = 0;
    for (const QString& s : symbols) {
        logs.append(watchlist_math::daily_logs(series.value(s)));
        if (!logs.last().day.isEmpty())
            last_day = std::max(last_day, logs.last().day.last());
    }
    const qint64 from_day = last_day - window_days;
    QVector<QVector<double>> m(n, QVector<double>(n, std::numeric_limits<double>::quiet_NaN()));
    for (int i = 0; i < n; ++i)
        for (int j = i; j < n; ++j)
            m[i][j] = m[j][i] = watchlist_math::correlation(logs[i], logs[j], from_day, min_returns);
    return m;
}

/// A market cap and the currency it is in; NaN or 0 = none known.
struct MapCap {
    double cap = std::numeric_limits<double>::quiet_NaN();
    QString currency{};
};

struct MapSizes {
    QVector<double> weight{}; ///< one per cap; the smallest size where a cap cannot be compared
    int without_cap = 0;
    int without_rate = 0;
    QStringList currencies{}; ///< that have no exchange rate
};

/// Tile sizes from market caps in several currencies. `convert(cap, currency)` gives an optional:
/// the cap in one common currency. 40 trillion yen without a rate is not a size of 40 trillion.
template <typename Convert>
MapSizes map_sizes(const QVector<MapCap>& caps, Convert convert) {
    MapSizes out;
    QVector<int> unknown;
    double smallest = std::numeric_limits<double>::infinity();
    for (const MapCap& c : caps) {
        out.weight.append(1.0);
        const int at = static_cast<int>(out.weight.size()) - 1;
        if (!std::isfinite(c.cap) || c.cap <= 0) {
            ++out.without_cap;
            unknown.append(at);
        } else if (const auto common = convert(c.cap, c.currency); common && std::isfinite(*common) && *common > 0) {
            out.weight[at] = *common;
            smallest = std::min(smallest, *common);
        } else {
            ++out.without_rate;
            unknown.append(at);
            if (!c.currency.isEmpty() && !out.currencies.contains(c.currency))
                out.currencies.append(c.currency);
        }
    }
    if (std::isfinite(smallest))
        for (const int at : std::as_const(unknown))
            out.weight[at] = smallest;
    return out;
}

} // namespace fincept::screens

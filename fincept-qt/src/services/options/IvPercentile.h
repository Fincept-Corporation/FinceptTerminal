#pragma once
// IvPercentile — how today's at-the-money implied volatility ranks among earlier days.
//
// Volatility depends on the time to expiry: a weekly option two days from expiry and a
// monthly one with 25 days left are different things, and a history that mixes them ranks
// one against the other. Only days on which an option with a comparable time to expiry was
// recorded count.
//
// Header-only: tests/tst_option_chain_math.cpp covers it.

#include <QDate>
#include <QMap>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::options {

/// One day's last ATM IV of one expiry.
struct IvDay {
    QDate date;
    double days_left = 0; ///< from that day to the expiry, in days
    double atm_iv = 0;    ///< decimal
};

inline constexpr int kIvPercentileMinDays = 30;

/// Times to expiry close enough to compare: within a third, and never less than a day and a
/// half apart (weeklies would otherwise find almost no match in their last days).
inline bool comparable_expiries(double days_a, double days_b) {
    return std::abs(days_a - days_b) <= std::max(1.5, std::max(days_a, days_b) / 3.0);
}

/// The IV of each day before `today` whose time to expiry is comparable to `days_left`: one
/// per day, the closest one when several expiries were recorded.
inline QVector<double> comparable_ivs(const QVector<IvDay>& history, double days_left, const QDate& today) {
    QMap<QDate, IvDay> best;
    for (const IvDay& d : history) {
        if (!d.date.isValid() || d.date >= today || !(d.atm_iv > 0) || !comparable_expiries(d.days_left, days_left))
            continue;
        const auto it = best.constFind(d.date);
        if (it == best.constEnd() || std::abs(d.days_left - days_left) < std::abs(it->days_left - days_left))
            best.insert(d.date, d);
    }
    QVector<double> out;
    out.reserve(best.size());
    for (const IvDay& d : best)
        out.append(d.atm_iv);
    return out;
}

/// The share of `earlier` below `iv`, in percent; 0 without any.
inline double iv_percentile(const QVector<double>& earlier, double iv) {
    if (earlier.isEmpty())
        return 0;
    const auto below = std::count_if(earlier.cbegin(), earlier.cend(), [iv](double v) { return v < iv; });
    return 100.0 * double(below) / double(earlier.size());
}

} // namespace fincept::services::options

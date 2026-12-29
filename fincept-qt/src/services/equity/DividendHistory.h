// src/services/equity/DividendHistory.h
//
// A share's regular dividend, year for year. A calendar year can hold five payments of a quarterly
// dividend and the next one three, and a special payment is no raise: compared by calendar year they
// show growth and cuts that never happened, and a yield a quarter too high. So the special payments
// are set apart, and a year is counted back from a payment to the one a year earlier. Pure (Qt Core);
// unit-tested in tests/tst_dividend_history.cpp.
#pragma once

#include "services/equity/EquityResearchModels.h"

#include <QDate>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::equity::dividends {

/// A payment of more than this many times the usual one can be a special one.
inline constexpr double kSpecialTimes = 3.0;
/// The payments a rhythm is read from: those within a year and a half of a day.
inline constexpr int kAround = 550;
/// A payment this many days late or less is still on its way.
inline constexpr int kLate = 20;

struct Record {
    QVector<DividendEvent> regular; ///< oldest first
    QVector<DividendEvent> special;
};

namespace detail {

inline double median(QVector<double> v) {
    std::sort(v.begin(), v.end());
    const qsizetype n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/// The usual days between two payments around `day`; a year where there are not two.
inline double usual_gap(const QVector<DividendEvent>& paid, const QDate& day) {
    QVector<double> gaps;
    QDate before;
    for (const DividendEvent& d : paid) {
        if (qAbs(d.date.daysTo(day)) > kAround)
            continue;
        if (before.isValid())
            gaps.append(static_cast<double>(before.daysTo(d.date)));
        before = d.date;
    }
    return gaps.isEmpty() ? 365.0 : median(gaps);
}

} // namespace detail

/// Yahoo does not mark special dividends. One is taken for special when it is more than
/// kSpecialTimes the payments around it, was not paid at that time of the year before or after (a
/// final dividend can be five times the interim one), and either the next payment is back to normal
/// or it came out of turn: a raise is kept up and comes on the usual day.
inline Record split_specials(QVector<DividendEvent> paid) {
    paid.removeIf([](const DividendEvent& d) { return !d.date.isValid() || !(d.amount > 0.0); });
    std::stable_sort(paid.begin(), paid.end(),
                     [](const DividendEvent& a, const DividendEvent& b) { return a.date < b.date; });
    Record out;
    const int n = static_cast<int>(paid.size());
    for (int i = 0; i < n; ++i) {
        const DividendEvent& d = paid[i];
        QVector<DividendEvent> others;
        QVector<double> amounts;
        bool every_year = false;
        for (int k = 0; k < n; ++k) {
            const qint64 apart = qAbs(paid[k].date.daysTo(d.date));
            if (k == i || apart > kAround)
                continue;
            others.append(paid[k]);
            amounts.append(paid[k].amount);
            every_year = every_year || (qAbs(apart - 365) < 60 && paid[k].amount >= d.amount / 2.0);
        }
        bool special = false;
        if (amounts.size() >= 3 && !every_year && d.amount > kSpecialTimes * detail::median(amounts)) {
            const bool back_to_normal = i + 1 < n && paid[i + 1].amount <= d.amount / 2.0;
            const bool out_of_turn =
                i > 0 && static_cast<double>(paid[i - 1].date.daysTo(d.date)) < 0.6 * detail::usual_gap(others, d.date);
            special = back_to_normal || out_of_turn;
        }
        (special ? out.special : out.regular).append(d);
    }
    return out;
}

/// The year that ends with a payment begins after the one nearest to a year before: ex-dates move by
/// days, an annual one by months. Without a payment that near it is a year to the day.
inline QDate year_begin(const QVector<DividendEvent>& paid, const QDate& end) {
    const QDate year_before = end.addYears(-1);
    double nearest = detail::usual_gap(paid, end) / 2.0;
    QDate begin = year_before;
    for (const DividendEvent& d : paid) {
        const double off = static_cast<double>(qAbs(d.date.daysTo(year_before)));
        if (off < nearest) {
            nearest = off;
            begin = d.date;
        }
    }
    return begin;
}

/// The latest regular payment up to `day`; invalid = none.
inline QDate last_payment(const Record& r, const QDate& day) {
    QDate last;
    for (const DividendEvent& d : r.regular)
        if (d.date <= day)
            last = d.date;
    return last;
}

/// The regular dividends of the twelve months to `day`, never more of them than a year has.
inline double trailing(const Record& r, const QDate& day) {
    const QDate last = last_payment(r, day);
    if (!last.isValid())
        return 0.0;
    const QDate after = std::max(year_begin(r.regular, last), day.addYears(-1).addDays(-kLate));
    double sum = 0.0;
    for (const DividendEvent& d : r.regular)
        if (d.date > after && d.date <= last)
            sum += d.amount;
    return sum;
}

/// The regular dividend per year, oldest first; the last year ends with the latest payment up to
/// `day`. Empty when nothing was paid for a year. It goes back to a year without a payment, and
/// leaves out a first year that began midway.
inline QVector<double> yearly(const Record& r, const QDate& day) {
    QVector<double> out;
    QDate end = last_payment(r, day);
    if (!end.isValid() || end <= day.addYears(-1).addDays(-kLate))
        return out;
    for (int payments_after = 0;;) {
        const QDate begin = year_begin(r.regular, end);
        double sum = 0.0;
        int payments = 0;
        for (const DividendEvent& d : r.regular)
            if (d.date > begin && d.date <= end) {
                sum += d.amount;
                ++payments;
            }
        const bool first = r.regular.first().date > begin;
        if (payments == 0 || (first && payments < payments_after))
            break;
        out.prepend(sum);
        if (first)
            break;
        payments_after = payments;
        end = begin;
    }
    return out;
}

struct Streaks {
    int raised = 0; ///< years in a row, up to the latest, that paid more than the year before
    int kept = 0;   ///< years in a row that paid no less
};

inline Streaks streaks(const QVector<double>& years) {
    Streaks s;
    const int last = static_cast<int>(years.size()) - 1;
    while (last - s.raised > 0 && years[last - s.raised] > years[last - s.raised - 1] * 1.001)
        ++s.raised;
    while (last - s.kept > 0 && years[last - s.kept] >= years[last - s.kept - 1] * 0.999)
        ++s.kept;
    return s;
}

} // namespace fincept::services::equity::dividends

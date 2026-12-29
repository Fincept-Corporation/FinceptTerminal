#pragma once
// PriceSeries — a history row set as the analytics nodes read it: the closes, oldest first, and how
// much time one row stands for.
//
// Every yearly figure (volatility, Sharpe, annualised return) and every horizon in days used to take
// a row for one trading day. The volatility of 5-minute bars came out nine times too low that way,
// and weekly bars were annualised as if there were 252 of them in a year. Pure, any thread.

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QString>
#include <QTimeZone>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace fincept::workflow::price_series {

struct Interval {
    double bars_per_day = 1;    ///< rows in one trading day: 1 daily, 78 for 5-minute US bars, 0.2 weekly
    double days_per_year = 252; ///< trading days; 365 for a market that also trades at the weekend
    bool known = false;         ///< false: the rows carry no time and are taken as daily
    double bars_per_year() const { return bars_per_day * days_per_year; }
};

/// The calendar day (days since 1970) of a row. A daily row is stamped at midnight of its own exchange, which is
/// the evening before in UTC for every market east of London.
inline qint64 day_number(qint64 time, bool daily) {
    return (daily ? time + 13 * 3600 : time) / 86400;
}

/// Time of a row in epoch seconds: a number (seconds, or milliseconds) or an ISO date / time, which
/// counts as UTC when it names no offset.
inline std::optional<qint64> row_time(const QJsonObject& row) {
    for (const char* key : {"timestamp", "time", "date", "datetime", "Date"}) {
        const QJsonValue v = row.value(QLatin1String(key));
        if (v.isDouble() && v.toDouble() > 0)
            return static_cast<qint64>(v.toDouble() > 1e11 ? v.toDouble() / 1000.0 : v.toDouble());
        if (v.isString()) {
            const QString text = v.toString().trimmed();
            QDateTime t = QDateTime::fromString(text, Qt::ISODate);
            if (!t.isValid())
                t = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            if (t.isValid()) {
                if (t.timeSpec() == Qt::LocalTime)
                    t.setTimeZone(QTimeZone::utc());
                return t.toSecsSinceEpoch();
            }
        }
    }
    return std::nullopt;
}

/// How much time one row stands for, from the times of the rows (epoch seconds, ascending). Nothing
/// has to be known about the instrument: the length of its trading day shows in the data.
inline Interval interval_of(const QVector<qint64>& times) {
    constexpr qint64 kHour = 3600;
    constexpr qint64 kDay = 24 * kHour;
    QVector<qint64> gaps;
    for (qsizetype i = 1; i < times.size(); ++i) {
        if (times.at(i) > times.at(i - 1))
            gaps.append(times.at(i) - times.at(i - 1));
    }
    if (gaps.size() < 2)
        return {};
    QVector<qint64> sorted = gaps;
    std::sort(sorted.begin(), sorted.end());
    const qint64 step = sorted.at((sorted.size() - 1) / 2);

    Interval out;
    out.known = true;
    // Crypto trades every day: one row date in seven is a Saturday. (A stock market opens on one
    // once a year at most; FX and futures start on Sunday evening.)
    qsizetype dates = 0;
    qsizetype saturdays = 0;
    qint64 last_day = -1;
    for (const qint64 t : times) {
        const qint64 day = day_number(t, step >= 20 * kHour);
        if (day == last_day)
            continue;
        last_day = day;
        ++dates;
        if (day % 7 == 2) // day 0 of the epoch was a Thursday
            ++saturdays;
    }
    if (step < 4 * kDay && saturdays * 14 > dates)
        out.days_per_year = 365;

    if (step >= 20 * kHour) { // daily bars move by an hour when the clocks change
        if (step >= 4 * kDay)
            out.bars_per_day = 365.25 * kDay / static_cast<double>(step) / out.days_per_year;
        return out;
    }

    // Intraday: the rows of one session. A long gap is the night; a lunch break is shorter.
    const qint64 night = std::max(4 * kHour, 3 * step);
    struct Session {
        qsizetype bars = 1;
        qint64 first = 0;
        qint64 last = 0;
    };
    QVector<Session> sessions{{1, times.first(), times.first()}};
    for (qsizetype i = 1; i < times.size(); ++i) {
        if (times.at(i) <= sessions.last().last)
            continue; // the same time twice
        if (times.at(i) - sessions.last().last > night)
            sessions.append({1, times.at(i), times.at(i)});
        else
            sessions.last() = {sessions.last().bars + 1, sessions.last().first, times.at(i)};
    }
    const auto longest = *std::max_element(sessions.cbegin(), sessions.cend(), [](const Session& a, const Session& b) {
        return a.last - a.first < b.last - b.first;
    });
    if (longest.last - longest.first > 20 * kHour) { // trades around the clock
        out.bars_per_day =
            static_cast<double>(longest.bars - 1) * kDay / static_cast<double>(longest.last - longest.first);
        return out;
    }
    // The first and the last session may be cut off.
    QVector<qsizetype> sizes;
    const qsizetype cut = sessions.size() > 2 ? 1 : 0;
    for (qsizetype i = cut; i < sessions.size() - cut; ++i)
        sizes.append(sessions.at(i).bars);
    std::sort(sizes.begin(), sizes.end());
    out.bars_per_day = static_cast<double>(sizes.at(sizes.size() / 2));
    return out;
}

/// The same for rows that need not carry a price, such as a list of returns.
inline Interval interval_of_rows(const QJsonArray& rows) {
    QVector<qint64> times;
    for (const QJsonValue& v : rows) {
        const std::optional<qint64> t = row_time(v.toObject());
        if (!t)
            return {};
        times.append(*t);
    }
    std::sort(times.begin(), times.end());
    return interval_of(times);
}

struct Series {
    QVector<double> closes; ///< oldest first
    QVector<qint64> times;  ///< epoch seconds, one per close; empty when a row carries no time
    Interval interval;
};

/// The closes (close / Close / price) of a row set, or a bare list of prices. Rows without a price
/// are left out. Rows that all carry a time are put in time order: some sources list the newest
/// first, which turned every gain into a loss.
inline Series read(const QJsonValue& rows) {
    struct Row {
        qint64 time = 0;
        double close = 0;
    };
    QVector<Row> kept;
    bool timed = true;
    const QJsonArray all = rows.toArray();
    for (const QJsonValue& v : all) {
        Row r;
        if (v.isObject()) {
            const QJsonObject o = v.toObject();
            r.close =
                o.value(QLatin1String("close"))
                    .toDouble(o.value(QLatin1String("Close")).toDouble(o.value(QLatin1String("price")).toDouble(0)));
            const std::optional<qint64> t = row_time(o);
            timed = timed && t.has_value();
            r.time = t.value_or(0);
        } else {
            r.close = v.toDouble(0);
            timed = false;
        }
        if (r.close > 0)
            kept.append(r);
    }
    if (timed)
        std::stable_sort(kept.begin(), kept.end(), [](const Row& a, const Row& b) { return a.time < b.time; });

    Series out;
    for (const Row& r : std::as_const(kept)) {
        out.closes.append(r.close);
        if (timed)
            out.times.append(r.time);
    }
    out.interval = interval_of(out.times);
    return out;
}

/// The closes on the days (intraday: at the times) that all series have, so that the same place in each is the
/// same day. Nothing when one of them carries no times: they can only be lined up from the end.
inline std::optional<QVector<QVector<double>>> common_closes(const QVector<Series>& in) {
    QVector<QHash<qint64, double>> by_time(in.size());
    QMap<qint64, qsizetype> seen;
    for (qsizetype k = 0; k < in.size(); ++k) {
        const Series& s = in.at(k);
        if (s.times.isEmpty())
            return std::nullopt;
        const bool daily = !(s.interval.bars_per_day > 1);
        for (qsizetype i = 0; i < s.times.size(); ++i)
            by_time[k].insert(daily ? day_number(s.times.at(i), true) : s.times.at(i), s.closes.at(i));
        for (auto it = by_time.at(k).cbegin(); it != by_time.at(k).cend(); ++it)
            ++seen[it.key()];
    }
    QVector<QVector<double>> out(in.size());
    for (auto it = seen.cbegin(); it != seen.cend(); ++it)
        for (qsizetype k = 0; it.value() == in.size() && k < in.size(); ++k)
            out[k].append(by_time.at(k).value(it.key()));
    return out;
}

/// Yearly return in excess of a benchmark per unit of tracking error, from the days on which both
/// have a price. Nothing when they share fewer than 20 daily returns or move as one.
inline std::optional<double> information_ratio(const Series& asset, const Series& benchmark) {
    const auto day = [](qint64 t) { return day_number(t, true); };
    QHash<qint64, double> by_day;
    for (qsizetype i = 0; i < benchmark.times.size(); ++i)
        by_day.insert(day(benchmark.times.at(i)), benchmark.closes.at(i));
    QVector<qint64> days;
    QVector<double> active;
    double last_asset = 0;
    double last_benchmark = 0;
    for (qsizetype i = 0; i < asset.times.size(); ++i) {
        const auto b = by_day.constFind(day(asset.times.at(i)));
        if (b == by_day.cend() || (!days.isEmpty() && days.last() == day(asset.times.at(i)) * 86400))
            continue;
        if (!days.isEmpty())
            active.append(asset.closes.at(i) / last_asset - *b / last_benchmark);
        days.append(day(asset.times.at(i)) * 86400);
        last_asset = asset.closes.at(i);
        last_benchmark = *b;
    }
    if (active.size() < 20)
        return std::nullopt;
    double mean = 0;
    for (const double a : std::as_const(active))
        mean += a / static_cast<double>(active.size());
    double var = 0;
    for (const double a : std::as_const(active))
        var += (a - mean) * (a - mean) / static_cast<double>(active.size());
    if (!(var > 1e-18))
        return std::nullopt;
    return mean / std::sqrt(var) * std::sqrt(interval_of(days).bars_per_year());
}

} // namespace fincept::workflow::price_series

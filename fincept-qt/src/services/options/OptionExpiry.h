#pragma once
// OptionExpiry — the date in an option's expiry text, and how long the option has left.
//
// Every price, implied volatility and Greek of the F&O tab depends on the time to expiry.
// It runs to the moment trading in the contract ends, in fractions of a day: counted in
// whole days, an expiry-day option was priced as if it had a full day left, and a one-day
// option as if the morning and the afternoon were the same.
//
// Header-only: tests/tst_option_chain_math.cpp covers it.

#include "trading/instruments/InstrumentNormalize.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QTime>
#include <QTimeZone>

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>

namespace fincept::services::options {

/// Where an option expires. It decides when trading ends on the expiry date.
enum class ExpiryVenue {
    India, ///< NSE / BSE index and stock options: 15:30 IST
    US,    ///< US equity and ETF options: 16:00 New York
};

/// The date in an expiry text: "26-MAY-26", "26-May-2026", "26MAY26", "2026-05-26".
/// Two-digit years are in this century. Invalid when the text names no such day.
inline QDate parse_option_expiry(const QString& text) {
    return fincept::trading::norm::expiry_date(text);
}

/// The same series: expiry texts may differ in spelling ("26-MAY-26" / "2026-05-26").
/// Two texts without a date are the same only when they are equal.
inline bool same_expiry(const QString& a, const QString& b) {
    if (a == b)
        return true;
    const QDate da = parse_option_expiry(a);
    return da.isValid() && da == parse_option_expiry(b);
}

inline QTimeZone india_time_zone() {
    return QTimeZone(5 * 3600 + 30 * 60); // no daylight saving
}

/// The venue's own time: its trading days start and end in it.
inline QTimeZone expiry_time_zone(ExpiryVenue venue) {
    if (venue == ExpiryVenue::India)
        return india_time_zone();
    const QTimeZone new_york("America/New_York");
    // Without a time-zone database: standard time, at most an hour off in summer.
    return new_york.isValid() ? new_york : QTimeZone(-5 * 3600);
}

/// When trading in an option expiring on `date` ends, in UTC. Invalid without a date.
inline QDateTime option_expiry_moment(const QDate& date, ExpiryVenue venue) {
    if (!date.isValid())
        return {};
    const QTime end = venue == ExpiryVenue::US ? QTime(16, 0) : QTime(15, 30);
    return QDateTime(date, end, expiry_time_zone(venue)).toUTC();
}

/// Years (actual/365) from `now` to the end of trading, in fractions of a day; 0 once it is
/// over. No value when the text names no date: nothing may be priced then.
inline std::optional<double> option_years_left(const QString& expiry, ExpiryVenue venue, const QDateTime& now) {
    const QDateTime end = option_expiry_moment(parse_option_expiry(expiry), venue);
    if (!end.isValid() || !now.isValid())
        return std::nullopt;
    constexpr double kMsPerYear = 365.0 * 86'400'000.0;
    return std::max(0.0, static_cast<double>(now.msecsTo(end)) / kMsPerYear);
}

// ── Sessions ────────────────────────────────────────────────────────────────

/// A span of time, epoch seconds, both ends included.
struct SecondsSpan {
    qint64 from = 0;
    qint64 to = 0;
};

/// When trading in options opens, in the venue's own time.
inline QTime option_session_open(ExpiryVenue venue) {
    return venue == ExpiryVenue::US ? QTime(9, 30) : QTime(9, 15);
}

/// The day whose session the quotes at `now` belong to: today from the open on, else the
/// last trading day before. Invalid when no trading day is found within three weeks.
inline QDate option_session_date(const QDateTime& now, ExpiryVenue venue,
                                 const std::function<bool(QDate)>& is_trading_day) {
    const QDateTime local = now.toTimeZone(expiry_time_zone(venue));
    QDate day = local.date();
    if (local.time() < option_session_open(venue))
        day = day.addDays(-1);
    for (int i = 0; i < 21; ++i, day = day.addDays(-1)) {
        if (is_trading_day(day))
            return day;
    }
    return {};
}

/// When that session opened, UTC. Invalid without one.
inline QDateTime option_session_start(const QDateTime& now, ExpiryVenue venue,
                                      const std::function<bool(QDate)>& is_trading_day) {
    const QDate day = option_session_date(now, venue, is_trading_day);
    return day.isValid() ? QDateTime(day, option_session_open(venue), expiry_time_zone(venue)).toUTC() : QDateTime();
}

inline QDate india_session_date(const QDateTime& now, const std::function<bool(QDate)>& is_trading_day) {
    return option_session_date(now, ExpiryVenue::India, is_trading_day);
}

/// When a stored open-interest figure is the closing one of the session before the one the
/// quotes at `now` belong to: from its last five minutes to the next open. An earlier figure
/// of that day would turn half a day's build-up into "today's change". No value when the
/// calendar knows no such session.
inline std::optional<SecondsSpan> previous_close_span(const QDateTime& now,
                                                      const std::function<bool(QDate)>& is_trading_day) {
    const QDate session = india_session_date(now, is_trading_day);
    if (!session.isValid())
        return std::nullopt;
    QDate before = session.addDays(-1);
    int tries = 0;
    while (!is_trading_day(before)) {
        if (++tries > 21)
            return std::nullopt;
        before = before.addDays(-1);
    }
    return SecondsSpan{QDateTime(before, QTime(15, 25), india_time_zone()).toSecsSinceEpoch(),
                       option_session_start(now, ExpiryVenue::India, is_trading_day).toSecsSinceEpoch() - 1};
}

} // namespace fincept::services::options

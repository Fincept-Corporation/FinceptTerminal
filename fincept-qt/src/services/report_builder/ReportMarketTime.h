// src/services/report_builder/ReportMarketTime.h
//
// What a market timestamp means in a report: which day a price bar is, when its price is from,
// and whether a price block is out of date. Pure (Qt Core).
#pragma once

#include "core/market/MarketSessions.h"
#include "core/report/ReportBinding.h"
#include "services/equity/EquityTechnicalMath.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>

namespace fincept::services::report_time {

inline bool is_intraday(const QString& interval) {
    return interval.endsWith(QLatin1Char('m')) || interval.endsWith(QLatin1Char('h'));
}

/// The trading day of a daily (or longer) bar. Its stamp is midnight at the exchange: read in
/// the user's own time zone London's November bar is an evening in October in New York.
inline QDate bar_date(qint64 ts) {
    return QDateTime::fromSecsSinceEpoch(equity::tmath::daily_utc_midnight(ts), QTimeZone::UTC).date();
}

/// Category label of a bar on a chart covering `range`.
inline QString bar_label(qint64 ts, const QString& interval, const QString& range) {
    if (is_intraday(interval))
        return QDateTime::fromSecsSinceEpoch(ts).toString(QStringLiteral("d MMM HH:mm"));
    const bool years = range == QLatin1String("2y") || range == QLatin1String("5y") || range == QLatin1String("10y") ||
                       range == QLatin1String("max");
    return bar_date(ts).toString(years ? QStringLiteral("MMM yy") : QStringLiteral("d MMM"));
}

/// The same moment in every series of a chart: the trading day, so that bars of exchanges in
/// different time zones line up, or the instant for intraday bars.
inline QString bar_key(qint64 ts, const QString& interval) {
    return is_intraday(interval) ? QString::number(ts) : bar_date(ts).toString(QStringLiteral("yyyy-MM-dd"));
}

/// The chart's calendar x axis (config "dates"): a day, or the minute for intraday bars.
inline QString bar_iso(qint64 ts, const QString& interval) {
    return is_intraday(interval) ? QDateTime::fromSecsSinceEpoch(ts).toString(QStringLiteral("yyyy-MM-ddTHH:mm"))
                                 : bar_date(ts).toString(QStringLiteral("yyyy-MM-dd"));
}

/// When the price of a series' last bar is from. A bar that covers a day or more is stamped at
/// its start, but its close is the last trade in it: the end of the last session that has begun
/// by `now`, or `now` while that session runs.
inline QDateTime bar_price_time(const QString& symbol, qint64 ts, const QString& interval, const QDateTime& now) {
    namespace mkt = core::market;
    if (is_intraday(interval))
        return QDateTime::fromSecsSinceEpoch(ts);
    const QDate start = bar_date(ts);
    const QDate end = interval == QLatin1String("5d") || interval == QLatin1String("1wk") ? start.addDays(6)
                      : interval == QLatin1String("1mo") ? start.addMonths(1).addDays(-1)
                      : interval == QLatin1String("3mo") ? start.addMonths(3).addDays(-1)
                                                         : start;
    if (const mkt::Venue* venue = mkt::venue_for_symbol(symbol)) {
        for (QDate d = std::min(end, mkt::trading_date(*venue, now)); d >= start; d = d.addDays(-1)) {
            const mkt::DaySchedule s = mkt::day_schedule(*venue, d);
            if (s.trading && s.open_utc.isValid() && s.open_utc <= now)
                return std::min(now, s.close_utc);
        }
    }
    return QDateTime(start, QTime(0, 0)); // no calendar for it: the day is all that is known
}

/// A regular session of `venue` ran at some moment between `from` and `to`.
inline bool traded_between(const core::market::Venue& venue, const QDateTime& from, const QDateTime& to) {
    if (from >= to)
        return false;
    const QDate last = core::market::trading_date(venue, to).addDays(1);
    QDate d = core::market::trading_date(venue, from);
    if (venue.is_24x7() || d.daysTo(last) > 31) // no exchange is closed for a month
        return true;
    for (; d <= last; d = d.addDays(1)) {
        const core::market::DaySchedule s = core::market::day_schedule(venue, d);
        if (s.trading && s.open_utc < to && s.close_utc > from)
            return true;
    }
    return false;
}

/// A block older than its source allows (report::is_stale) that shows prices is out of date
/// only when one of its markets has traded since: over a night, a weekend or a holiday there is
/// no newer price to fetch. Blocks of other sources, and symbols of an unknown market, go by
/// age alone.
inline bool price_block_out_of_date(const report::Binding& b, const QStringList& symbols, const QDateTime& as_of,
                                    const QDateTime& now) {
    namespace src = report::source;
    const bool prices = b.source == QLatin1String(src::kQuote) || b.source == QLatin1String(src::kQuotes) ||
                        b.source == QLatin1String(src::kHistory) || b.source == QLatin1String(src::kInfo) ||
                        b.source == QLatin1String(src::kPeers);
    if (!prices || symbols.isEmpty() || !as_of.isValid())
        return true;
    // The last trade of a session is a little earlier than its close.
    const QDateTime from = as_of.addSecs(30 * 60);
    return std::any_of(symbols.cbegin(), symbols.cend(), [&](const QString& s) {
        const core::market::Venue* venue = core::market::venue_for_symbol(s.trimmed().toUpper());
        return !venue || traded_between(*venue, from, now);
    });
}

} // namespace fincept::services::report_time

#pragma once
// When a watchlist alert goes off: the decision WatchlistAlertService takes on
// every quote, kept apart from its database, hub and notifications so that it is
// tested on its own (tests/tst_watchlist_alert_rules.cpp). No state, Qt Core only.
//
// A price level ("at or above 180") goes off when it is reached, and again only
// after the price has been on the other side. "Up 3 % on the day", a volume
// spike or a new 52-week high is a statement about one trading session, so every
// session is judged afresh. A cross has to be seen: one side on a quote, the
// other side on the next.
//
// Sessions are the exchange's, not the user's calendar days. Friday's move is
// still Friday's on Saturday and on Monday before the open, and one New York
// session runs past midnight in Mumbai.

#include "core/market/MarketSessions.h"
#include "services/markets/MarketDataTypes.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QTimeZone>

namespace fincept::services::alert_rules {

/// A repeating alert stays quiet this long after it went off.
inline constexpr qint64 kCooldownS = 5 * 60;

enum class Kind { Level, Session, Cross };

inline Kind kind_of(const QString& key) {
    if (key == QLatin1String("price_above") || key == QLatin1String("price_below"))
        return Kind::Level;
    if (key == QLatin1String("ma_cross_above") || key == QLatin1String("ma_cross_below"))
        return Kind::Cross;
    return Kind::Session;
}

/// What the last quote an alert was judged on said. Default: none yet in this run.
struct Seen {
    bool known = false;
    bool met = false;  ///< its condition held
    QString session{}; ///< that quote's QuoteData::market_date
};

/// The quote belongs to an earlier session than one already judged: Yahoo fell
/// back to daily bars that lack the newest one. It says nothing new.
inline bool from_earlier_session(const Seen& seen, const QuoteData& q) {
    return !q.market_date.isEmpty() && q.market_date < seen.session; // both YYYY-MM-DD, or empty
}

/// The exchange's time zone, or the user's when the quote does not name one.
inline QTimeZone zone_of(const QuoteData& q) {
    const QTimeZone tz = q.exchange_timezone.isEmpty() ? QTimeZone() : QTimeZone(q.exchange_timezone.toUtf8());
    return tz.isValid() ? tz : QTimeZone::systemTimeZone();
}

/// When the trading session the quote's price belongs to began, UTC. Invalid when
/// the quote does not say which one it is.
inline QDateTime session_start(const QuoteData& q) {
    const QDate day = QDate::fromString(q.market_date, Qt::ISODate);
    if (!day.isValid())
        return {};
    if (const core::market::Venue* venue = core::market::venue_for_symbol(q.symbol, q.exchange)) {
        const QDateTime open = core::market::session_open_utc(*venue, day);
        if (open.isValid())
            return open;
    }
    return day.startOfDay(zone_of(q)).toUTC(); // a day the venue table does not have
}

/// An alert that went off at `fired` has already told about the session of `q`.
/// Without a session on the quote the user's calendar day has to do.
inline bool told_in_session(const QDateTime& fired, const QuoteData& q, const QDateTime& now) {
    if (!fired.isValid())
        return false;
    const QDateTime start = session_start(q);
    return start.isValid() ? fired >= start : fired.toLocalTime().date() == now.toLocalTime().date();
}

/// Whether an alert goes off on quote `q`: `met` = its condition holds, `seen` =
/// what the previous judged quote said, `last_fired` = when it last went off
/// (invalid = never), in this run or an earlier one.
inline bool goes_off(Kind kind, bool repeat, const QDateTime& last_fired, const Seen& seen, bool met,
                     const QuoteData& q, const QDateTime& now) {
    if (!met)
        return false;
    const bool new_session =
        kind == Kind::Session && !seen.session.isEmpty() && !q.market_date.isEmpty() && seen.session != q.market_date;
    if (seen.known && !new_session) {
        if (seen.met)
            return false; // it has held since the last quote
    } else if (kind == Kind::Cross) {
        return false; // already on this side when first seen
    } else if (repeat && told_in_session(last_fired, q, now)) {
        return false; // a restart must not tell it again
    }
    if (repeat && last_fired.isValid()) {
        const qint64 since = last_fired.secsTo(now);
        if (since >= 0 && since < kCooldownS)
            return false;
    }
    return true;
}

/// The day the quote's price belongs to when that is not today at the exchange
/// (a weekend, a holiday, before the open); invalid when it is, or is unknown.
inline QDate past_session_day(const QuoteData& q, const QDateTime& now) {
    const QDate day = QDate::fromString(q.market_date, Qt::ISODate);
    return day.isValid() && day < now.toTimeZone(zone_of(q)).date() ? day : QDate{};
}

} // namespace fincept::services::alert_rules

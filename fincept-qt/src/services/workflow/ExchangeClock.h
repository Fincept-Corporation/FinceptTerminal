#pragma once
// ExchangeClock.h — is an exchange open now, for the workflow nodes that ask (Trading Hours,
// Market Event, Market Hours Cron). One answer from the terminal's exchange calendar
// (core/market/MarketSessions): local hours with daylight saving, lunch breaks, half days and
// holidays, for every exchange the terminal knows. Qt Core only, any thread.

#include "core/market/MarketSessions.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <functional>

namespace fincept::workflow::exchange_clock {

/// The exchanges offered by the nodes: the two US ones first, then by country name.
inline QStringList options() {
    return {QStringLiteral("NYSE"),  QStringLiteral("NASDAQ"), QStringLiteral("LSE"),  QStringLiteral("TSE"),
            QStringLiteral("NSE"),   QStringLiteral("BSE"),    QStringLiteral("ASX"),  QStringLiteral("B3"),
            QStringLiteral("TSX"),   QStringLiteral("SSE"),    QStringLiteral("SZSE"), QStringLiteral("PARIS"),
            QStringLiteral("XETRA"), QStringLiteral("HKEX"),   QStringLiteral("IDX"),  QStringLiteral("MILAN"),
            QStringLiteral("MYX"),   QStringLiteral("MOEX"),   QStringLiteral("SGX"),  QStringLiteral("KRX"),
            QStringLiteral("BME"),   QStringLiteral("TWSE"),   QStringLiteral("TPEX"), QStringLiteral("ISTANBUL"),
            QStringLiteral("HOSE"),  QStringLiteral("HNX")};
}

struct Reading {
    bool known = false;            ///< false: no such exchange in the calendar
    QString state;                 ///< "regular", "pre_market", "lunch_break" or "closed"
    QString time_zone;             ///< IANA id
    QString local_time;            ///< "yyyy-MM-dd HH:mm" on the exchange's clock
    bool holidays_checked = false; ///< the calendar knows this year's holidays
    QString holiday;               ///< name of today's holiday, if it is one
};

inline QString state_text(core::market::SessionState s) {
    switch (s) {
        case core::market::SessionState::Open:
            return QStringLiteral("regular");
        case core::market::SessionState::Pre:
            return QStringLiteral("pre_market");
        case core::market::SessionState::Lunch:
            return QStringLiteral("lunch_break");
        default:
            return QStringLiteral("closed");
    }
}

inline Reading read(const QString& exchange, const QDateTime& utc) {
    Reading r;
    const core::market::Venue* v = core::market::venue_by_code(exchange);
    if (!v)
        return r;
    const core::market::SessionStatus s = core::market::session_status(*v, utc);
    r.known = true;
    r.state = state_text(s.state);
    r.time_zone = v->tz_id;
    r.local_time = s.venue_local_now.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    r.holidays_checked =
        core::market::holiday_coverage(*v, s.venue_local_now.date().year()) != core::market::HolidayCoverage::None;
    if (s.state == core::market::SessionState::Holiday)
        r.holiday = core::market::holiday_name(*v, s.venue_local_now.date());
    return r;
}

/// The next minute within `days` at which `due` holds on the exchange's clock while it is open
/// (from the pre-market on when `include_pre`); an invalid time when there is none.
inline QDateTime next_open_minute(const QString& exchange, const QDateTime& after_utc, bool include_pre, int days,
                                  const std::function<bool(const QDateTime&)>& due) {
    const core::market::Venue* v = core::market::venue_by_code(exchange);
    if (!v)
        return {};
    const QTimeZone tz = core::market::venue_timezone(*v);
    const QDate first = after_utc.toTimeZone(tz).date();
    for (int i = 0; i <= days; ++i) {
        const core::market::DaySchedule day = core::market::day_schedule(*v, first.addDays(i));
        if (!day.trading)
            continue;
        QDateTime t = include_pre ? day.pre_open_utc : day.open_utc;
        if (t <= after_utc)
            t = after_utc.addSecs(60 - after_utc.time().second());
        for (; t < day.close_utc; t = t.addSecs(60)) {
            if (day.lunch_start_utc.isValid() && t >= day.lunch_start_utc && t < day.lunch_end_utc)
                continue;
            const QDateTime local = t.toTimeZone(tz);
            if (due(local))
                return local;
        }
    }
    return {};
}

} // namespace fincept::workflow::exchange_clock

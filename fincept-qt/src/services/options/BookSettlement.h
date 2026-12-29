#pragma once
// BookSettlement — which price of the underlying an expired option of the position book settled at.
// Qt Core only.

#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cmath>
#include <functional>

namespace fincept::services::options::book {

struct DayClose {
    QDate date;
    double close = 0;
};

/// The last session of an option: its expiry date, or the session before when the exchange was closed then.
/// Invalid without a date, or when there was no session within a week.
inline QDate last_session(const QDate& expiry, const std::function<bool(const QDate&)>& is_trading_day) {
    for (int back = 0; expiry.isValid() && back < 7; ++back)
        if (is_trading_day(expiry.addDays(-back)))
            return expiry.addDays(-back);
    return {};
}

/// The close of `day`; 0 when the bars do not have it.
inline double close_on(const QVector<DayClose>& bars, const QDate& day) {
    for (const DayClose& b : bars)
        if (day.isValid() && b.date == day && std::isfinite(b.close) && b.close > 0)
            return b.close;
    return 0;
}

/// Whether options of this index (an underlying_key()) may settle in the morning of their last day, at a
/// special opening price that no daily bar has: VIX options always do, the monthly ones of the others on the
/// third Friday. Their weekly series settle at that day's close, and the two cannot be told apart here.
inline bool may_settle_in_the_morning(const QString& underlying_key, const QDate& expiry,
                                      const std::function<bool(const QDate&)>& is_trading_day) {
    static const QStringList kMonthly = {QStringLiteral("SPX"), QStringLiteral("NDX"),  QStringLiteral("RUT"),
                                         QStringLiteral("DJX"), QStringLiteral("MXEA"), QStringLiteral("MXEF")};
    if (underlying_key == QLatin1String("VIX"))
        return true;
    if (!expiry.isValid() || !kMonthly.contains(underlying_key))
        return false;
    const QDate first(expiry.year(), expiry.month(), 1);
    const QDate third_friday = first.addDays((Qt::Friday - first.dayOfWeek() + 7) % 7 + 14);
    return last_session(expiry, is_trading_day) == last_session(third_friday, is_trading_day);
}

} // namespace fincept::services::options::book

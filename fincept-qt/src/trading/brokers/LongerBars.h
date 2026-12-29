#pragma once
// LongerBars — weekly and monthly bars made of a broker's daily ones, for the many brokers that
// have none. Nothing is lost by it: a week is its days. Qt Core only; covered by
// tests/tst_broker_shoonya.cpp.

#include "trading/TradingTypes.h"
#include "trading/brokers/BrokerTokenUtil.h"

#include <QDateTime>
#include <QString>
#include <QVector>

#include <algorithm>

namespace fincept::trading {

/// The day the week (Monday; `size` "W") or the month ("M") of `day` begins with; `day` for "D".
/// Whoever asks for such bars asks for days from here on, or the first bar is a piece of one.
inline QDate first_day_of_bar(QDate day, const QString& size) {
    if (size == QLatin1String("W"))
        return day.addDays(1 - day.dayOfWeek());
    return size == QLatin1String("M") ? QDate(day.year(), day.month(), 1) : day;
}

/// `days` (daily bars, oldest first, one a day) as bars of `size` "D", "W" or "M". A bar's time is
/// midnight in India on its first day.
inline QVector<BrokerCandle> longer_bars(const QVector<BrokerCandle>& days, const QString& size) {
    QVector<BrokerCandle> bars;
    for (const BrokerCandle& day : days) {
        const QDate date = QDateTime::fromMSecsSinceEpoch(day.timestamp, ist_zone()).date();
        const int64_t start = QDateTime(first_day_of_bar(date, size), QTime(0, 0), ist_zone()).toMSecsSinceEpoch();
        if (bars.isEmpty() || bars.last().timestamp != start) {
            bars.append(day);
            bars.last().timestamp = start;
            continue;
        }
        BrokerCandle& bar = bars.last();
        bar.high = std::max(bar.high, day.high);
        bar.low = std::min(bar.low, day.low);
        bar.close = day.close;
        bar.volume += day.volume;
        bar.oi = day.oi;
    }
    return bars;
}

} // namespace fincept::trading

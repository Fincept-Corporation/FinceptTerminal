#pragma once
// BrokerBars — get_history() for the adapters of Indian brokers: the bar size and the time range as
// callers spell them, the pieces a broker answers them in, and bars it does not have put together
// from its smaller ones. Header-only, Qt Core only; covered by tests/tst_broker_angelone.cpp.

#include "trading/TradingTypes.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LongerBars.h"

#include <QDateTime>
#include <QHash>
#include <QRegularExpression>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::trading {

/// A bar size as minutes ("1" … "240"), "D", "W" or "M", from any spelling callers use: "5",
/// "5m", "1h", "1D", "1d", "1wk", "1mo". A month is a capital M. Empty if it is no bar size.
inline QString bar_size(const QString& resolution) {
    static const QHash<QString, QString> kLong{
        {"D", "D"},  {"d", "D"},   {"1D", "D"},   {"1d", "D"}, {"day", "D"}, {"W", "W"},   {"w", "W"},     {"1W", "W"},
        {"1w", "W"}, {"1wk", "W"}, {"week", "W"}, {"M", "M"},  {"1M", "M"},  {"1mo", "M"}, {"month", "M"},
    };
    const QString text = resolution.trimmed();
    if (const auto it = kLong.constFind(text); it != kLong.cend())
        return *it;
    static const QRegularExpression kMinutes(QStringLiteral("^(\\d{1,4})(m|min|h)?$"));
    const QRegularExpressionMatch match = kMinutes.match(text);
    const int minutes = match.captured(1).toInt() * (match.captured(2) == QLatin1String("h") ? 60 : 1);
    return minutes > 0 ? QString::number(minutes) : QString();
}

/// The refusal of a bar size the broker does not have: "Groww has no 2-hour bars."
inline QString no_such_bars(const QString& broker_name, const QString& resolution) {
    const QString size = bar_size(resolution);
    const int minutes = size.toInt();
    const QString what = size == QLatin1String("D")   ? QStringLiteral("daily")
                         : size == QLatin1String("W") ? QStringLiteral("weekly")
                         : size == QLatin1String("M") ? QStringLiteral("monthly")
                         : minutes <= 0               ? QLatin1Char('"') + resolution + QLatin1Char('"')
                         : minutes % 60 == 0          ? QStringLiteral("%1-hour").arg(minutes / 60)
                                                      : QStringLiteral("%1-minute").arg(minutes);
    return broker_name + QStringLiteral(" has no ") + what + QStringLiteral(" bars.");
}

struct BarRange {
    QDateTime from;
    QDateTime to;
};

/// The time between `from` and `to` ("2026-12-01" or "2026-12-01 09:15") on India's clock: whole
/// days, from the first minute to the last. A range that ends today ends now, so that the bar
/// still running is in it; "today" is the caller's, whose calendar may be a day off India's.
inline BarRange bar_range(const QString& from, const QString& to,
                          const QDateTime& now = QDateTime::currentDateTimeUtc()) {
    const auto at = [](const QString& text, QTime whole_day) {
        const QDate date = QDate::fromString(text.trimmed().left(10), Qt::ISODate);
        const QTime time = QTime::fromString(text.trimmed().mid(11, 5), QStringLiteral("HH:mm"));
        return QDateTime(date, time.isValid() ? time : whole_day, ist_zone());
    };
    const QDateTime here = now.toTimeZone(ist_zone());
    BarRange range{at(from, QTime(0, 0)), at(to, QTime(23, 59, 59))};
    if (!range.to.isValid() || range.to > here || range.to.date() >= now.toLocalTime().date())
        range.to = here;
    return range;
}

/// Asks for `range` in stretches of at most `days` days, oldest first: `fetch(from, to)` answers
/// with an error or nothing. The first error ends it, since bars with a hole in them, or without
/// the newest, would pass for a whole series.
template <typename Fetch>
QString for_each_stretch(const BarRange& range, int days, Fetch fetch) {
    if (!range.from.isValid())
        return QStringLiteral("The history has no start date.");
    for (QDateTime from = range.from; from < range.to; from = from.addDays(days)) {
        const QString error = fetch(from, std::min(from.addDays(days).addSecs(-60), range.to));
        if (!error.isEmpty())
            return error;
    }
    return {};
}

/// Oldest first, every time once.
inline void sort_bars(QVector<BrokerCandle>& bars) {
    std::stable_sort(bars.begin(), bars.end(),
                     [](const BrokerCandle& a, const BrokerCandle& b) { return a.timestamp < b.timestamp; });
    bars.erase(std::unique(bars.begin(), bars.end(),
                           [](const BrokerCandle& a, const BrokerCandle& b) { return a.timestamp == b.timestamp; }),
               bars.end());
}

/// Minutes after midnight in India at which a day on `exchange` starts: shares and what derives from
/// them at 9:15, commodities and currencies at 9:00.
inline int day_opens_at(const QString& exchange) {
    const bool shares = exchange.startsWith(QLatin1String("NSE")) || exchange.startsWith(QLatin1String("BSE")) ||
                        exchange == QLatin1String("NFO") || exchange == QLatin1String("BFO");
    return shares ? 9 * 60 + 15 : 9 * 60;
}

/// The start of the bar of `minutes` that `time` falls into, when the first of a day starts at `opens`.
inline QDateTime minute_bar_start(const QDateTime& time, int minutes, int opens) {
    const QDateTime here = time.toTimeZone(ist_zone());
    const int since_opening = here.time().msecsSinceStartOfDay() / 60'000 - opens;
    const int bars = static_cast<int>(std::floor(static_cast<double>(since_opening) / minutes));
    return QDateTime(here.date(), QTime(0, 0), ist_zone()).addSecs((opens + bars * minutes) * 60LL);
}

/// Bars of `minutes` made of smaller ones, oldest first.
inline QVector<BrokerCandle> wider_bars(const QVector<BrokerCandle>& small_bars, int minutes, int opens) {
    QVector<BrokerCandle> bars;
    for (const BrokerCandle& bar : small_bars) {
        const QDateTime time = QDateTime::fromMSecsSinceEpoch(bar.timestamp, ist_zone());
        const int64_t start = minute_bar_start(time, minutes, opens).toMSecsSinceEpoch();
        if (bars.isEmpty() || bars.last().timestamp != start) {
            bars.append(bar);
            bars.last().timestamp = start;
            continue;
        }
        BrokerCandle& wide = bars.last();
        wide.high = std::max(wide.high, bar.high);
        wide.low = std::min(wide.low, bar.low);
        wide.close = bar.close;
        wide.volume += bar.volume;
        wide.oi = bar.oi;
    }
    return bars;
}

/// Which bars to ask a broker for that has `sizes`, when `size` is wanted: just those, or the widest
/// it can be put together from. Empty: there are none.
inline QString bars_to_ask_for(const QString& size, const QHash<QString, int>& sizes) {
    if (sizes.contains(size))
        return size;
    const QString days = QStringLiteral("D");
    if ((size == QLatin1String("W") || size == QLatin1String("M")) && sizes.contains(days))
        return days;
    int widest = 0;
    for (auto it = sizes.cbegin(); it != sizes.cend(); ++it) {
        const int minutes = it.key().toInt();
        if (minutes > widest && minutes < size.toInt() && size.toInt() % minutes == 0)
            widest = minutes;
    }
    return widest > 0 ? QString::number(widest) : QString();
}

/// What a get_history() call asks for.
struct BarRequest {
    QString broker_name;
    QString resolution;
    QString from_date;
    QString to_date;
    QString exchange; // the instrument's, in our name
};

/// The bars `wanted`, oldest first. `sizes`: what the broker has ("1" … "240", "D", "W", "M"), and how
/// many days of it one request may ask for. `fetch(size, from, to, bars)` adds the broker's bars of
/// `size` to `bars` and returns an error or nothing.
template <typename Fetch>
ApiResponse<QVector<BrokerCandle>> fetch_bars(const BarRequest& wanted, const QHash<QString, int>& sizes, Fetch fetch) {
    const QString size = bar_size(wanted.resolution);
    const QString asked = bars_to_ask_for(size, sizes);
    if (asked.isEmpty())
        return {false, std::nullopt, no_such_bars(wanted.broker_name, wanted.resolution)};

    const int minutes = size.toInt(); // 0 for days and longer
    const int opens = day_opens_at(wanted.exchange);
    BarRange range = bar_range(wanted.from_date, wanted.to_date);
    if (asked != size && range.from.isValid()) { // from where the first bar starts, or it would be a piece of one
        const QDateTime midnight(first_day_of_bar(range.from.date(), size), QTime(0, 0), ist_zone());
        range.from = minutes > 0 ? std::max(midnight, minute_bar_start(range.from, minutes, opens)) : midnight;
    }

    QVector<BrokerCandle> bars;
    const QString error =
        for_each_stretch(range, sizes.value(asked), [&](const QDateTime& from, const QDateTime& to) -> QString {
            return fetch(asked, from, to, bars);
        });
    if (!error.isEmpty())
        return {false, std::nullopt, error};
    sort_bars(bars);
    if (asked == size)
        return {true, bars};
    return {true, minutes > 0 ? wider_bars(bars, minutes, opens) : longer_bars(bars, size)};
}

} // namespace fincept::trading

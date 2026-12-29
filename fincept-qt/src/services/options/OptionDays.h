#pragma once
// OptionDays — reads the replies of scripts/derivatives/option_history.py into stored days, with the volatility
// worked out exactly as for a chain on screen, and says which days are still missing.
//
// Pure; covered by tests/tst_iv_history.cpp.

#include "services/options/ChainMath.h"
#include "services/options/VolatilityMath.h"
#include "storage/repositories/IvHistoryRepository.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QTimeZone>
#include <QVector>

#include <functional>

namespace fincept::services::options::history {

/// The volatility index its exchange publishes for the options on an index, 30 days ahead.
struct PublishedVolatility {
    QString name;  ///< as it is known; empty = there is none for this underlying
    QString gauge; ///< Yahoo symbols: of the volatility index,
    QString index; ///< and of the index itself
};

inline PublishedVolatility published_volatility(const QString& underlying) {
    if (underlying == QLatin1String("NIFTY"))
        return {QStringLiteral("India VIX"), QStringLiteral("^INDIAVIX"), QStringLiteral("^NSEI")};
    if (underlying == QLatin1String("SPX") || underlying == QLatin1String("XSP"))
        return {QStringLiteral("Cboe VIX"), QStringLiteral("^VIX"), QStringLiteral("^GSPC")};
    if (underlying == QLatin1String("NDX"))
        return {QStringLiteral("Cboe VXN"), QStringLiteral("^VXN"), QStringLiteral("^NDX")};
    if (underlying == QLatin1String("DJX"))
        return {QStringLiteral("Cboe VXD"), QStringLiteral("^VXD"), QStringLiteral("^DJI")};
    return {};
}

struct Sessions {
    QVector<OptionDay> days;
    QVector<IvHistoryRow> by_expiry;
    int sessions = 0; ///< days that had one
};

/// Closing prices of whole sessions ("sessions" command). `rate`: decimal, as for the chains of this market.
inline Sessions read_sessions(const QJsonObject& reply, double rate) {
    constexpr double kComparedDays = 45; // what the percentile of one expiry looks back at
    Sessions out;
    const QString exchange = reply.value(QLatin1String("exchange")).toString();
    for (const auto& d : reply.value(QLatin1String("days")).toArray()) {
        const QString day = d.toObject().value(QLatin1String("date")).toString();
        const QDate date = QDate::fromString(day, Qt::ISODate);
        const QJsonArray names = d.toObject().value(QLatin1String("names")).toArray();
        if (!date.isValid() || names.isEmpty())
            continue;
        ++out.sessions;
        for (const auto& n : names) {
            const QJsonArray v = n.toArray(); // name, price, call and put volume, call and put interest, expiries
            if (v.size() < 7)
                continue;
            OptionDay row;
            row.exchange = exchange;
            row.underlying = v[0].toString();
            row.date_iso = day;
            row.spot = v[1].toDouble();
            row.call_volume = v[2].toDouble();
            row.put_volume = v[3].toDouble();
            row.call_oi = v[4].toDouble();
            row.put_oi = v[5].toDouble();
            QVector<volatility::TermPoint> term;
            for (const auto& e : v[6].toArray()) {
                const QJsonArray x = e.toArray(); // expiry, strike, call, put
                const QDate expiry = QDate::fromString(x[0].toString(), Qt::ISODate);
                const double days = double(date.daysTo(expiry)); // both at the close of trading
                if (!expiry.isValid() || days <= 0)
                    continue;
                const double strike = x[1].toDouble();
                const double call =
                    chain_math::value_leg(row.spot, strike, days / 365, rate, 0, true, x[2].toDouble()).iv;
                const double put =
                    chain_math::value_leg(row.spot, strike, days / 365, rate, 0, false, x[3].toDouble()).iv;
                if (!(call > 0) || !(put > 0))
                    continue;
                term.append({days, (call + put) / 2});
                if (days <= kComparedDays)
                    out.by_expiry.append({row.underlying, x[0].toString(), day, days, term.last().iv});
            }
            row.iv = volatility::constant_maturity_iv(term);
            out.days.append(row);
        }
    }
    return out;
}

/// The year of a US stock or ETF ("us" command): only days on which its exchange was open.
inline QVector<OptionDay> read_us(const QJsonObject& reply, const std::function<bool(QDate)>& is_trading_day) {
    QVector<OptionDay> out;
    for (const auto& r : reply.value(QLatin1String("rows")).toArray()) {
        const QJsonArray v = r.toArray(); // date, implied, realised or null
        const QDate date = QDate::fromString(v[0].toString(), Qt::ISODate);
        const double iv = v[1].toDouble();
        if (!date.isValid() || !(iv > 0) || !is_trading_day(date))
            continue;
        OptionDay row;
        row.exchange = QStringLiteral("US");
        row.underlying = reply.value(QLatin1String("symbol")).toString();
        row.date_iso = v[0].toString();
        row.iv = iv;
        if (v[2].isDouble())
            row.hv = v[2].toDouble();
        out.append(row);
    }
    return out;
}

/// The trading days from `from` to `to` that are not in `stored`, newest first.
inline QVector<QDate> missing_days(QDate from, QDate to, const QStringList& stored,
                                   const std::function<bool(QDate)>& is_trading_day) {
    const QSet<QString> have(stored.cbegin(), stored.cend());
    QVector<QDate> out;
    for (QDate d = to; from.isValid() && d >= from; d = d.addDays(-1)) {
        if (is_trading_day(d) && !have.contains(d.toString(Qt::ISODate)))
            out.append(d);
    }
    return out;
}

/// The days of a published volatility index next to those of its underlying (seconds and closing levels, by time).
inline QVector<OptionDay> read_gauge(const QVector<QPair<qint64, double>>& gauge,
                                     const QVector<QPair<qint64, double>>& index) {
    QHash<QString, double> levels;
    const auto day = [](qint64 seconds) { return QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC).date(); };
    for (const auto& [at, level] : index)
        levels.insert(day(at).toString(Qt::ISODate), level);
    QVector<OptionDay> out;
    for (const auto& [at, level] : gauge) {
        if (!(level > 0))
            continue;
        OptionDay row;
        row.date_iso = day(at).toString(Qt::ISODate);
        row.spot = levels.value(row.date_iso, OptionDay::kUnknown);
        row.iv = level / 100;
        out.append(row);
    }
    return out;
}

/// Fills in the realised volatility (of one month) where only closing prices are stored.
inline void add_realised(QVector<OptionDay>& days) {
    QVector<double> closes;
    closes.reserve(days.size());
    for (const OptionDay& d : days)
        closes.append(d.spot);
    for (int i = 0; i < days.size(); ++i) {
        if (std::isnan(days[i].hv))
            days[i].hv = volatility::realised_volatility(closes, i);
    }
}

} // namespace fincept::services::options::history

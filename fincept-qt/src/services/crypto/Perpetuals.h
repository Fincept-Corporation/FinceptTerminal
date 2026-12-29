#pragma once
// Perpetual contracts as their exchange reports them: what holding one costs (funding), how much is open and how
// much trades. One of them ("fetch_funding_rate") or all ("fetch_perpetuals") from scripts/exchange.

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::crypto {

/// A figure the exchange does not report is NaN (the time: 0), never zero.
struct Perpetual {
    static constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();
    QString symbol;          ///< "BTC/USDT:USDT"
    double price = kUnknown; ///< mark price, else the last trade
    double index = kUnknown;
    double change_pct = kUnknown;    ///< 24 h
    double funding = kUnknown;       ///< one payment as a fraction; positive = longs pay shorts
    double funding_hours = kUnknown; ///< from one payment to the next
    qint64 next_funding_ms = 0;
    double open_interest = kUnknown;       ///< coins
    double open_interest_value = kUnknown; ///< quote currency
    double volume = kUnknown;              ///< 24 h, quote currency

    /// Percent a year at this rate, not compounded; NaN when the exchange does not say how often it is paid.
    double funding_per_year() const { return funding * 100.0 * 365.0 * 24.0 / funding_hours; }
    /// Priced in a dollar of some kind (USD, USDT, USDC …), so that amounts compare.
    bool in_dollars() const { return symbol.section(QLatin1Char('/'), 1).contains(QLatin1String("USD")); }
};

inline Perpetual read_perpetual(const QJsonObject& o) {
    const auto number = [&o](const char* key) {
        const QJsonValue v = o.value(QLatin1String(key));
        return v.isDouble() ? v.toDouble() : Perpetual::kUnknown;
    };
    Perpetual p;
    p.symbol = o.value(QLatin1String("symbol")).toString();
    p.price = number("mark_price");
    p.index = number("index_price");
    p.change_pct = number("percentage");
    p.funding = number("funding_rate");
    p.funding_hours = number("funding_hours");
    p.next_funding_ms = o.value(QLatin1String("next_funding_timestamp")).toInteger();
    p.open_interest = number("open_interest");
    p.open_interest_value = number("open_interest_value");
    p.volume = number("quote_volume");
    return p;
}

/// All perpetuals of one exchange (hub topic crypto:perpetuals:<exchange>).
struct PerpetualList {
    QVector<Perpetual> rows;
    QStringList gaps; ///< what could not be read, one sentence each
    qint64 read_ms = 0;
    qint64 compared_with_ms = 0;           ///< when the terminal first read this exchange's open interest …
    QHash<QString, double> first_interest; ///< … and what it was then, in coins

    /// Change of the open interest since then, percent of coins (a price move alone changes nothing).
    double interest_change(const Perpetual& p) const {
        const double before = first_interest.value(p.symbol, Perpetual::kUnknown);
        return compared_with_ms < read_ms && before > 0.0 ? (p.open_interest / before - 1.0) * 100.0
                                                          : Perpetual::kUnknown;
    }
};

struct FundingMood {
    int longs_pay = 0;
    int shorts_pay = 0;
    double median_per_year = Perpetual::kUnknown;
};

inline FundingMood funding_mood(const QVector<Perpetual>& rows) {
    FundingMood mood;
    QVector<double> yearly;
    for (const Perpetual& p : rows) {
        mood.longs_pay += p.funding > 0.0;
        mood.shorts_pay += p.funding < 0.0;
        if (std::isfinite(p.funding_per_year()))
            yearly.append(p.funding_per_year());
    }
    if (yearly.isEmpty())
        return mood;
    std::sort(yearly.begin(), yearly.end());
    const qsizetype half = yearly.size() / 2;
    mood.median_per_year = yearly.size() % 2 ? yearly[half] : (yearly[half - 1] + yearly[half]) / 2.0;
    return mood;
}

} // namespace fincept::services::crypto

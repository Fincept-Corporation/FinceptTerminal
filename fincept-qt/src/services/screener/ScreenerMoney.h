// src/services/screener/ScreenerMoney.h
//
// Whose money a figure of a screen is in, and how figures in different ones are ranked. A price is in
// the listing's quote unit (pence), its market value and dividend in the major unit (pounds), its
// revenue, debt and earnings in the currency the company reports in: the depositary receipt of a
// Taiwanese company has a price in dollars and a revenue in Taiwan dollars. Pure (Qt Core);
// unit-tested in tests/tst_screener_money.cpp.
#pragma once

#include "services/screener/ScreenerTypes.h"

#include <QHash>
#include <QLatin1String>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cmath>
#include <limits>

namespace fincept::services::screener_money {

/// Units of the catalogue (scripts/screener_data.py) that are amounts of money.
inline bool is_money(const QString& unit) {
    return unit == QLatin1String("price") || unit == QLatin1String("mcap") || unit == QLatin1String("money") ||
           unit == QLatin1String("per_share") || unit == QLatin1String("listing_per_share");
}

/// The currency a figure of `row` in `unit` is in; empty when Yahoo does not say.
inline QString currency_of(const ScreenerRow& row, const QString& unit) {
    if (unit == QLatin1String("price"))
        return row.currency;
    if (unit == QLatin1String("mcap") || unit == QLatin1String("listing_per_share"))
        return row.market_cap_currency;
    if (unit == QLatin1String("money") || unit == QLatin1String("per_share"))
        return row.financial_currency;
    return {};
}

/// The currencies of one column.
struct Currencies {
    QStringList codes;    ///< each once, in order of appearance
    bool unknown = false; ///< a figure whose currency is not said
    bool operator==(const Currencies&) const = default;

    /// The one currency of every figure; empty when there are several, or none is known.
    QString only() const { return codes.size() == 1 && !unknown ? codes.first() : QString(); }
    /// Figures that cannot be ranked by their bare number.
    bool mixed() const { return codes.size() + (unknown ? 1 : 0) > 1; }
};

/// `value(row)`: the column's figure, NaN = missing (its currency then does not count).
template <typename Value>
Currencies currencies_of(const QVector<ScreenerRow>& rows, const QString& unit, Value value) {
    Currencies out;
    for (const ScreenerRow& r : rows) {
        if (std::isnan(value(r)))
            continue;
        const QString code = currency_of(r, unit);
        if (code.isEmpty())
            out.unknown = true;
        else if (!out.codes.contains(code))
            out.codes.append(code);
    }
    return out;
}

/// What a figure is ranked by: itself where the whole column is in one currency; else its worth in
/// one common currency (`rates`: of it per unit of each), NaN = last where that is not known.
inline double sort_value(double value, const QString& currency, const Currencies& column,
                         const QHash<QString, double>& rates) {
    if (std::isnan(value) || !column.mixed())
        return value;
    const auto rate = rates.constFind(currency);
    return currency.isEmpty() || rate == rates.constEnd() ? std::numeric_limits<double>::quiet_NaN()
                                                          : value * rate.value();
}

} // namespace fincept::services::screener_money

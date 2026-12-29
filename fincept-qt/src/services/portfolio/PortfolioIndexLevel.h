// src/services/portfolio/PortfolioIndexLevel.h
//
// The level of a custom index: the prices of its constituents now against those of the day it was
// created. Pure logic, no database and no clock, tested by tests/tst_custom_index_repo.cpp.
//
//   * A split changes the price and not what the shares are worth: it divides the price of the first
//     day as well. An index keeps the splits its recorded levels account for
//     (CustomIndexConstituent::splits). When another one becomes known, the levels recorded since
//     its date show a fall that never happened.
//   * "Price Weighted" holds one share of each constituent. Prices in several currencies are added up
//     in the portfolio's own, at the rates of the first day: like the other methods it measures
//     prices, not currencies.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioHistory.h"
#include "services/portfolio/PortfolioLots.h"
#include "storage/repositories/CustomIndexRepository.h"

#include <QDate>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::portfolio {

/// A split recorded in the ledger this many days from the market's ex-date is the same one.
constexpr qint64 kSameSplitDays = 5;

/// The market's splits, and those only the ledger has (recorded before the market data had them, say).
inline QVector<SplitFinding> all_splits(QVector<SplitFinding> market, const QVector<Transaction>& ledger) {
    const qsizetype listed = market.size();
    for (const auto& t : ledger) {
        const QDate day = ledger_row_date(t);
        const QString symbol = t.symbol.trimmed().toUpper();
        if (t.transaction_type.trimmed().toUpper() != txn::kSplit || !(t.quantity > 0) || !day.isValid())
            continue;
        const bool known = std::any_of(market.cbegin(), market.cbegin() + listed, [&](const SplitFinding& s) {
            return s.symbol == symbol && std::abs(s.date.daysTo(day)) <= kSameSplitDays;
        });
        if (!known)
            market.append({symbol, day, t.quantity, {}, 0});
    }
    return market;
}

/// The splits of `symbol` after the day `since`, oldest first, as "<date>|<new units per old unit>".
inline QStringList splits_since(const QVector<SplitFinding>& splits, const QString& symbol, const QDate& since) {
    QStringList out;
    for (const auto& s : splits)
        if (s.symbol == symbol.trimmed().toUpper() && since.isValid() && s.date > since)
            out.append(s.date.toString(Qt::ISODate) + QLatin1Char('|') + QString::number(s.factor, 'g', 12));
    out.sort();
    return out;
}

/// The first day whose recorded level is wrong when the splits it accounts for, `was`, really are
/// `is`. Invalid: none is.
inline QDate levels_wrong_from(QStringList was, const QStringList& is) {
    const QLatin1Char bar('|');
    auto date = [bar](const QString& split) { return QDate::fromString(split.section(bar, 0, 0), Qt::ISODate); };
    QStringList differ;
    for (const QString& split : is) {
        const auto same = std::find_if(was.cbegin(), was.cend(), [&](const QString& w) {
            return w.section(bar, 1) == split.section(bar, 1) &&
                   std::abs(date(w).daysTo(date(split))) <= kSameSplitDays;
        });
        if (same == was.cend())
            differ.append(split);
        else
            was.erase(same);
    }
    differ += was; // taken back
    return differ.isEmpty() ? QDate() : date(*std::min_element(differ.cbegin(), differ.cend()));
}

/// The level of `idx` at `prices` (by symbol, as quoted). NaN when a constituent has none, now or on
/// the first day: a level made up from old prices would be kept as if it were real.
inline double custom_index_level(const CustomIndex& idx, const QHash<QString, double>& prices) {
    const auto& parts = idx.constituents;
    if (parts.isEmpty())
        return idx.base_value;
    const bool by_price = idx.method == QLatin1String("Price Weighted");
    // An index from before the rates were kept goes on adding up the prices as they are.
    const bool converted = std::all_of(parts.cbegin(), parts.cend(), [](const auto& c) { return c.fx_at_create > 0; });
    double sum = 0, logs = 0, weighted = 0, weights = 0;
    for (const auto& c : parts) {
        double relative = prices.value(c.symbol, kAbsent) / c.price_at_create;
        for (const QString& split : c.splits)
            relative *= split.section(QLatin1Char('|'), 1).toDouble();
        if (!(relative > 0) || !std::isfinite(relative))
            return kAbsent;
        const double weight = by_price ? c.price_at_create * (converted ? c.fx_at_create : 1.0) : c.weight;
        sum += relative;
        logs += std::log(relative);
        if (weight > 0) {
            weighted += weight * relative;
            weights += weight;
        }
    }
    const double n = static_cast<double>(parts.size());
    if (idx.method == QLatin1String("Equal Weighted"))
        return sum / n * idx.base_value;
    if (idx.method == QLatin1String("Geometric Mean"))
        return std::exp(logs / n) * idx.base_value;
    // "Portfolio Weighted": a basket bought with the portfolio's weights of the first day and held.
    // Indices stored under the retired names (Market Cap Weighted, Float Adjusted, Fundamental
    // Weighted, Modified Market Cap, Factor Weighted, Risk Parity, Capped Weighted) were always this.
    return weights > 0 ? weighted / weights * idx.base_value : kAbsent;
}

} // namespace fincept::portfolio

#pragma once
// OwnBasket.h — a portfolio or a watchlist as one price series for the Quant Lab.
//
// A portfolio is taken as it is held today: fixed parts, put back to them every day. That is not
// what the account earned (it bought and sold), and the panel says so. Header-only (Qt Core);
// covered by tests/tst_own_basket.cpp.

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::quant {

struct BasketPart {
    QString symbol;
    double weight = 0; ///< in any unit; negative for a short position
};

/// The parts worth looking at: one per symbol, the largest first, at most `max_parts`. Parts without
/// a weight are dropped.
inline QVector<BasketPart> largest_parts(const QVector<BasketPart>& parts, int max_parts) {
    QVector<BasketPart> out;
    QHash<QString, int> at;
    for (const BasketPart& p : parts) {
        const QString symbol = p.symbol.trimmed().toUpper();
        if (symbol.isEmpty() || !std::isfinite(p.weight))
            continue;
        if (const auto it = at.constFind(symbol); it != at.cend())
            out[*it].weight += p.weight;
        else {
            at.insert(symbol, static_cast<int>(out.size()));
            out << BasketPart{symbol, p.weight};
        }
    }
    out.removeIf([](const BasketPart& p) { return p.weight == 0; });
    std::stable_sort(out.begin(), out.end(),
                     [](const BasketPart& a, const BasketPart& b) { return std::abs(a.weight) > std::abs(b.weight); });
    return out.mid(0, max_parts);
}

/// Share of `some` in `all`, 0 to 1, shorts counted by their size.
inline double weight_share(const QVector<BasketPart>& some, const QVector<BasketPart>& all) {
    const auto size = [](const QVector<BasketPart>& parts) {
        double s = 0;
        for (const BasketPart& p : parts)
            if (std::isfinite(p.weight))
                s += std::abs(p.weight);
        return s;
    };
    const double total = size(all);
    return total > 0 ? size(some) / total : 0.0;
}

constexpr double kBasketSmallPart = 0.05;  ///< a part up to this share can be left out …
constexpr double kBasketMostLeftOut = 0.2; ///< … while all that is left out stays below this one

/// The parts to go on with, given the number of days each has prices for (`days`, 0 = none). One day
/// without a price of one part is a day less for the whole basket, so a small part with less than
/// half of the longest history is left out. Nothing is dropped when that would cost more than
/// kBasketMostLeftOut of the weight — except parts without any price, which cannot stay.
inline QVector<BasketPart> parts_with_history(const QVector<BasketPart>& parts, const QHash<QString, int>& days) {
    int longest = 0;
    QVector<BasketPart> priced;
    for (const BasketPart& p : parts) {
        longest = std::max(longest, days.value(p.symbol));
        if (days.value(p.symbol) > 0)
            priced << p;
    }
    QVector<BasketPart> kept;
    for (const BasketPart& p : std::as_const(priced))
        if (2 * days.value(p.symbol) >= longest || weight_share({p}, parts) > kBasketSmallPart)
            kept << p;
    return 1.0 - weight_share(kept, parts) <= kBasketMostLeftOut ? kept : priced;
}

/// `parts` without those in `kept`.
inline QStringList left_out(const QVector<BasketPart>& parts, const QVector<BasketPart>& kept) {
    QStringList out;
    for (const BasketPart& p : parts)
        if (std::none_of(kept.begin(), kept.end(), [&p](const BasketPart& k) { return k.symbol == p.symbol; }))
            out << p.symbol;
    return out;
}

/// The basket day by day, from 100: each day earns Σ weight × return of the day, divided by Σ weight.
/// `closes`: per part, equally long, all above zero. Empty when they do not fit, when the weights add
/// up to nothing (longs and shorts that cancel out), or when a day loses everything.
inline QVector<double> basket_index(const QVector<QVector<double>>& closes, const QVector<BasketPart>& parts) {
    if (closes.isEmpty() || closes.size() != parts.size() || closes.first().isEmpty())
        return {};
    double total = 0, size = 0;
    for (const BasketPart& p : parts) {
        total += p.weight;
        size += std::abs(p.weight);
    }
    if (!(std::abs(total) > 0.05 * size))
        return {};
    const qsizetype days = closes.first().size();
    for (const QVector<double>& c : closes)
        if (c.size() != days || std::any_of(c.begin(), c.end(), [](double x) { return !(x > 0); }))
            return {};
    QVector<double> out{100.0};
    out.reserve(days);
    for (qsizetype t = 1; t < days; ++t) {
        double day = 0;
        for (qsizetype i = 0; i < closes.size(); ++i)
            day += parts[i].weight / total * (closes[i][t] / closes[i][t - 1] - 1.0);
        if (day <= -1.0)
            return {};
        out << out.last() * (1.0 + day);
    }
    return out;
}

} // namespace fincept::services::quant

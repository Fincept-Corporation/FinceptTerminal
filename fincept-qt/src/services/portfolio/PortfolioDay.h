// src/services/portfolio/PortfolioDay.h
//
// What moved a portfolio in the latest session: every holding's change as a part of the return of the whole
// book. Pure (Qt Core only), unit-tested by tests/tst_portfolio_day.cpp.
//
// A contribution is the holding's change in value over what all valued holdings were worth at the previous
// close, in percentage points, so that the contributions add up to PortfolioSummary::total_day_change_percent.
// They are about prices: what a holding's currency did against the base currency since then is not in
// them (the valuation converts both ends at today's rate), nor is cash.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::portfolio {

struct DayMover {
    QString symbol{};
    QString name{};
    double points = 0;     ///< percentage points of the book's return
    double amount = 0;     ///< base currency
    double move = kAbsent; ///< the holding's own move, percent
    double share = 0;      ///< its share of the book at the previous close, percent
};

struct BookDay {
    QVector<DayMover> movers{}; ///< best first; the ones that moved the book most when there are more than asked for
    int others = 0;             ///< holdings beyond those
    double others_points = 0;
    double points = kAbsent; ///< the book's return, percent: the sum of all of the above; NaN = nothing valued
    double amount = 0;       ///< the same in base currency
    int up = 0;
    int down = 0;
    int flat = 0;
    QString largest{}; ///< the holding that moved the book most, either way
    double largest_points = kAbsent;
    double carried = kAbsent; ///< its part of all movement, gains and losses alike, percent
    QStringList unpriced{};   ///< left out: no quote
    QStringList no_rate{};    ///< left out: no exchange rate to the base currency, "SYM (CCY)"
    int earlier = 0;          ///< valued holdings whose change is of an earlier session than the latest one
    bool foreign = false;     ///< some valued holding is in another currency than the base
    bool valid() const { return points == points; }
};
/// `rows`: how many lines there is room for, the one of the others included.
BookDay book_day(const PortfolioSummary& summary, int rows);

/// `summary` with the prices of `quotes` (by holding, with their fetched_at) where they are newer than its
/// own. Only what book_day() reads is worked out again, by the rules of value_portfolio() and at the
/// exchange rates of the summary; cost, P&L, weights and totals stay as they were valued.
PortfolioSummary with_quotes(PortfolioSummary summary, const QHash<QString, services::QuoteData>& quotes);

} // namespace fincept::portfolio

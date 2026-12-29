#pragma once
// AltInsights — what a book of private funds is worth per unit paid in, by strategy and by vintage,
// and how empty a property may stand before its owner has to add money.
//
// Pure (Qt Core only), unit-tested by tests/tst_alt_insights.cpp. It reads the results the tab has
// loaded: `private_markets.py book` and `real_estate_proforma.py proforma`.

#include <QJsonObject>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::alt {

inline constexpr double kNoAltFigure = std::numeric_limits<double>::quiet_NaN();

// ── Fund book ────────────────────────────────────────────────────────────────

/// Funds added up. Amounts are in the currency of the book.
struct FundGroup {
    QString key{}; ///< strategy as stored, or the vintage year; empty = not given
    int funds = 0;
    double paid_in = 0;
    double distributed = 0;
    double nav = 0;
    double paid_back() const { return paid_in > 0 ? distributed / paid_in : kNoAltFigure; }        ///< DPI
    double multiple() const { return paid_in > 0 ? (distributed + nav) / paid_in : kNoAltFigure; } ///< TVPI
    double gain() const { return distributed + nav - paid_in; }
};

/// The funds of one currency. Only funds with money paid in and a valuation are added up: a fund
/// without a NAV statement would otherwise count as worth nothing.
struct BookValue {
    QString currency{};
    FundGroup all;
    QVector<FundGroup> by_strategy; ///< most money paid in first
    QVector<FundGroup> by_vintage;  ///< oldest first, "not given" last
    int unvalued = 0;               ///< money paid in, no NAV statement: left out
    double unvalued_paid_in = 0;
    int not_called = 0; ///< nothing paid in yet
};
/// One entry per currency, in the order of the book. Currencies are never added together.
QVector<BookValue> book_value(const QJsonObject& book);

// ── Property ─────────────────────────────────────────────────────────────────

/// Shares of the potential income (rent and other income), in percent.
struct OccupancyYear {
    int year = 0;
    double planned = kNoAltFigure;
    double break_even = kNoAltFigure; ///< cash after debt service is zero; above 100 = not even when full
    double cash = kNoAltFigure;       ///< cash after debt service as planned
    double cushion() const { return planned - break_even; }
    /// How much of the income collected may be lost before the owner adds money, percent.
    double may_fall() const { return planned > 0 ? 100 * (1 - break_even / planned) : kNoAltFigure; }
};
struct OccupancyPlan {
    bool has_loan = false;
    QVector<OccupancyYear> years;
    int tightest = -1; ///< index of the year with the smallest cushion
};
/// The management fee follows the income collected; running costs, the capital reserve and the debt
/// service do not change with it.
OccupancyPlan occupancy_plan(const QJsonObject& proforma);

} // namespace fincept::services::alt

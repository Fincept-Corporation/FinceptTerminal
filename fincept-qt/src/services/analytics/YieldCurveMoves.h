#pragma once
// YieldCurveMoves — how a government yield curve has moved: today's curve against earlier days, its
// steepness through time and when it was inverted, and what kind of move the last weeks brought.
//
// Pure (Qt Core only), unit-tested by tests/tst_yield_curve_moves.cpp. Yields are PERCENT (4.25),
// differences are BASIS POINTS (1 bp = 0.01 percentage points). NaN (kNoYield) = not published.

#include <QDate>
#include <QJsonArray>
#include <QPointF>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::analytics {

inline constexpr double kNoYield = std::numeric_limits<double>::quiet_NaN();

struct CurveDay {
    QDate date{};
    QVector<double> yields{}; ///< one per tenor of the history
};
struct CurveHistory {
    QVector<double> years{};  ///< the tenors, ascending: 1 month = 1/12
    QVector<CurveDay> days{}; ///< ascending
    bool usable() const { return years.size() >= 4 && !days.isEmpty(); }
};
/// Rows such as {"date": "2026-12-24", "month_3": 4.31, "year_10": 4.12}, yields in percent.
CurveHistory curve_history(const QJsonArray& rows);

/// Index of a tenor, -1 = the curve does not have it.
int tenor_at(const CurveHistory& h, double years);
double yield_at(const CurveHistory& h, int day, double years);
/// The last day on or before `date`; -1 = the history starts later.
int day_on_or_before(const CurveHistory& h, const QDate& date);

// ── Steepness ────────────────────────────────────────────────────────────────

/// Yield of `long_years` less that of `short_years`, in bp; x = epoch ms (UTC) of the day.
QVector<QPointF> curve_spread(const CurveHistory& h, double long_years, double short_years);

struct SpreadReading {
    double now = kNoYield; ///< bp
    double low = kNoYield;
    double high = kNoYield;
    QDate low_day{};
    QDate high_day{};
    double rank = kNoYield; ///< percentile of today's among the days of the history, 0..100
    int days = 0;
    int inverted_days = 0; ///< days below zero
    bool inverted = false; ///< now
    QDate since{};         ///< first day of the present side of zero; invalid = all of the history
};
SpreadReading read_spread(const QVector<QPointF>& spread);

// ── A move of the curve ──────────────────────────────────────────────────────

struct CurveMove {
    enum class Kind {
        Unknown,
        Little, ///< neither end moved by 5 bp
        Up,     ///< both ends about as much
        Down,
        ShortFellMore, ///< steeper; in the market's words a bull steepening
        LongRoseMore,  ///< steeper; a bear steepening
        ShortRoseMore, ///< flatter; a bear flattening
        LongFellMore,  ///< flatter; a bull flattening
    };
    int from = -1; ///< days of the history
    int to = -1;
    QVector<double> change{};    ///< bp, one per tenor
    double short_end = kNoYield; ///< change of the 2-year yield, bp
    double long_end = kNoYield;  ///< change of the 10-year yield, bp
    Kind kind = Kind::Unknown;
};
CurveMove curve_move(const CurveHistory& h, int from, int to);

/// A fact about the curve, ready to be put into words; `weight` orders them, highest first.
struct CurveFact {
    enum class Kind {
        Inverted,  ///< a = 10-year less 2-year in bp, day = since when, n = inverted days of m
        Upright,   ///< the same; n > 0: it was inverted earlier in the history
        BillsPay,  ///< 3-month bills pay more than the 10-year: a = 10-year less 3-month in bp
        MonthMove, ///< the move of the last month: a = 2-year, b = 10-year, kind in `move`
        HighYield, ///< a = 10-year in percent, b = its percentile in the history
        LowYield,
        BestTenor, ///< a = the highest yield, n = its tenor (index)
    };
    Kind kind = Kind::Upright;
    double weight = 0;
    double a = kNoYield;
    double b = kNoYield;
    int n = 0;
    int m = 0;
    QDate day{};
    CurveMove::Kind move = CurveMove::Kind::Unknown;
};
QVector<CurveFact> curve_facts(const CurveHistory& h);

} // namespace fincept::services::analytics

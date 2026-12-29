#pragma once
// PriceBehaviour — how a share moves: how deep it falls and how long it takes to come back, whether
// it is calm or wild now against its own past, how often a day goes far, and at which prices the
// volume of the last year was done.
//
// Pure (Qt Core only), unit-tested by tests/tst_price_behaviour.cpp; the statistics themselves are in
// services/analytics (SeriesStats, MarketMicro). Units:
//   * prices as traded (adjusted for splits, dividends NOT counted), in the quote currency;
//   * time = epoch seconds at UTC midnight of the trading day, oldest first (tmath::normalize_daily);
//   * changes, falls and volatilities are FRACTIONS (0.2 = 20 %), falls <= 0, volatility annualised;
//     ranks are 0..100; durations are CALENDAR days.

#include "services/analytics/MarketMicro.h"
#include "services/analytics/SeriesStats.h"
#include "services/equity/EquityTechnicalMath.h"

#include <QVector>

#include <limits>

namespace fincept::services::equity {

/// One fall: from a high close to the low before that high was seen again.
struct PriceFall {
    qint64 high = 0;
    qint64 low = 0;
    qint64 regained = 0; ///< first close at the old high or above it; 0 = not yet
    double depth = 0;    ///< low ÷ high − 1
    int days_down = 0;   ///< high to low
    int days_back = 0;   ///< low to regained; while open: low to the last day
    bool open() const { return regained == 0; }
    int days() const { return days_down + days_back; }
};

struct PriceBehaviour {
    // The days looked at.
    int days = 0; ///< with a close
    qint64 from = 0;
    qint64 to = 0;
    double days_per_year = 252; ///< 365 for something that trades every day

    // Falls. The high may lie before the window; a fall counts when its low is inside or it is still open.
    QVector<qint64> time;     ///< of the window
    QVector<double> under;    ///< fall from the highest close until then, per day
    QVector<PriceFall> falls; ///< the five deepest, deepest first
    double now_under = std::numeric_limits<double>::quiet_NaN();
    double high = std::numeric_limits<double>::quiet_NaN(); ///< highest close on file
    qint64 high_time = 0;
    double under_rank = std::numeric_limits<double>::quiet_NaN(); ///< share of the days that were less deep, 0..100
    /// Falls of at least `least` (0.20, 0.10 or 0.05: the largest that happened five times, else the
    /// one with at least three); 0 falls = too few to speak of a habit.
    double least = std::numeric_limits<double>::quiet_NaN();
    int counted = 0;
    int still_open = 0;
    /// Half of them were made up within so many days of the high. An open fall counts as longer than
    /// all others; NaN = fewer than half were made up.
    double half_within = std::numeric_limits<double>::quiet_NaN();
    int longest = 0; ///< days under the high; of an open one until now

    // Volatility over 10, 20, 60, 120 and 250 days against every such stretch of the window.
    QVector<analytics::ConePoint> cone;

    // Daily changes, close to close.
    QVector<double> moves;
    analytics::TailRisk tail;
    qint64 worst_day = 0;

    // Volume by price over the last 365 days.
    QVector<double> year_close;
    qint64 year_from = 0;
    analytics::micro::VolumeProfile profile;
    double last = std::numeric_limits<double>::quiet_NaN(); ///< last close

    /// −1 below, 0 inside, +1 above the prices that hold 70 % of the volume; 0 without a profile.
    int against_value_area() const;
};

/// `years` back from the last day; 0 = all there is.
PriceBehaviour price_behaviour(const tmath::Bars& daily, int years);

/// One finding, ready to be put into words; `weight` orders them, highest first. One per figure.
struct PriceFact {
    enum class Kind {
        AtHigh,     ///< the last close is the highest on file
        BelowHigh,  ///< a = fall from the high, b = share of the days that were less deep (0..100)
        Recovery,   ///< n falls of at least a, m of them still open, b = days within which half were made up
        Calm,       ///< a = 20-day volatility, b = its rank against its own past
        Usual,      ///< same
        Wild,       ///< same
        Tail,       ///< a = one day in 20 is this bad or worse, b = one in 100 (NaN under 100 days)
        AboveValue, ///< a..b = the prices that hold 70 % of the year's volume
        InsideValue,
        BelowValue,
    };
    Kind kind = Kind::Usual;
    double weight = 0;
    double a = std::numeric_limits<double>::quiet_NaN();
    double b = std::numeric_limits<double>::quiet_NaN();
    int n = 0;
    int m = 0;
};
QVector<PriceFact> price_facts(const PriceBehaviour& p);

} // namespace fincept::services::equity

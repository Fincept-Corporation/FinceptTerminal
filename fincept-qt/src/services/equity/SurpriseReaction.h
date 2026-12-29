#pragma once
// SurpriseReaction — how the price answered the company's reports: the move around each report day
// against the surprise in the earnings, how often the two had the same direction and what chance alone
// would give, and how large such a move is beside any other two days.
//
// Pure (Qt Core only), unit-tested by tests/tst_surprise_reaction.cpp. Units: surprises in PERCENT of the
// estimate (as EarningsEvent has them), moves are FRACTIONS (0.05 = +5 %).
//   * A move runs from the close before the report day to the close after it: a report comes before the
//     opening or after the close, and the source does not say which.
//   * Only reports whose day is on file count. A day taken from the trading volume was picked for its
//     unusual trading, and every such report would look like a big one.

#include "services/equity/EquityTechnicalMath.h"

#include <QDate>
#include <QVector>

#include <limits>

namespace fincept::services::equity {

struct SurprisePoint {
    QDate day{};
    double surprise = std::numeric_limits<double>::quiet_NaN(); ///< percent
    double move = std::numeric_limits<double>::quiet_NaN();     ///< less the index's when `against_index`
};

struct SurpriseReaction {
    QVector<SurprisePoint> points; ///< oldest first
    bool against_index = false;    ///< every point has the index's move of the same days taken off
    int left_out = 0;              ///< with a surprise, but without a day on file
    /// Ends of a readable axis: a few surprises over a near-zero estimate lie far beyond it.
    double surprise_limit = 0;

    int beats = 0; ///< these four count the points where neither the surprise nor the move is zero
    int misses = 0;
    int beats_up = 0;
    int misses_down = 0;
    int counted() const { return beats + misses; }
    int same() const { return beats_up + misses_down; }
    double expected = std::numeric_limits<double>::quiet_NaN(); ///< same() if the two were unrelated
    /// How likely unrelated ones agree this often or more (Fisher's exact test), 0..1. NaN when all
    /// surprises or all moves have one direction: then nothing can be told.
    double chance = std::numeric_limits<double>::quiet_NaN();
    double after_beat = std::numeric_limits<double>::quiet_NaN(); ///< median move, from three on
    double after_miss = std::numeric_limits<double>::quiet_NaN();
    double typical = std::numeric_limits<double>::quiet_NaN();  ///< median size of these moves
    double ordinary = std::numeric_limits<double>::quiet_NaN(); ///< of any other two days since the first report
};

/// `index` may be empty. Bars stamped at UTC midnight, oldest first (tmath::normalize_daily).
SurpriseReaction surprise_reaction(const tmath::Bars& daily, const tmath::Bars& index,
                                   const QVector<EarningsEvent>& reports);

/// One finding, ready to be put into words; `weight` orders them, highest first. One per figure.
struct SurpriseFact {
    enum class Kind {
        Follows,   ///< the price went the way of the surprise more often than chance explains
        NoLink,    ///< it did not
        OneWay,    ///< every surprise had the same sign: n of m moves were up
        AfterBoth, ///< a = median move after a beat, b = after a miss
        AfterBeat, ///< a alone: fewer than three misses
        AfterMiss,
        Size, ///< a = usual size of a move around a report, b = of any other two days
    };
    Kind kind = Kind::NoLink;
    double weight = 0;
    double a = std::numeric_limits<double>::quiet_NaN();
    double b = std::numeric_limits<double>::quiet_NaN();
    int n = 0;
    int m = 0;
};
/// Nothing below eight reports: six coin tosses look like a pattern often enough.
QVector<SurpriseFact> surprise_facts(const SurpriseReaction& r);

} // namespace fincept::services::equity

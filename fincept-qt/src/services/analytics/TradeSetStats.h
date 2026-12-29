#pragma once
// TradeSetStats — what a set of closed trades proves: whether the edge could be luck, how much of
// the result hangs on a few trades, what a stop at every distance would have made of it, which
// exits and which side earn the money, and how much more cost it can carry.
//
// Pure (Qt Core only), unit-tested by tests/tst_trade_set_stats.cpp. Units: money in the account's
// currency; results, open results and stop distances in PERCENT of the entry value (−2.5 = 2.5 %
// lost); probabilities and rates as fractions; NaN = not known. Trades are in the order they were
// closed.

#include "services/analytics/SeriesStats.h"

#include <QString>
#include <QVector>

namespace fincept::services::analytics::trades {

struct TradeOutcome {
    double net = kNoStat;     ///< after all costs, money
    double percent = kNoStat; ///< the same in percent of the entry value
    double value = kNoStat;   ///< entry value, money
    double worst = kNoStat;   ///< worst open result while it ran, percent, <= 0
    double best = kNoStat;    ///< best one, >= 0
    double costs = kNoStat;   ///< money for both legs, >= 0
    int bars = -1;            ///< held; −1 = not known
    bool is_short = false;
    QString exit{}; ///< the engine's word for the exit: "stop_loss", "signal" …
};

// ── Edge or luck ─────────────────────────────────────────────────────────────

struct TradeEdge {
    int n = 0;
    int wins = 0;
    double total = kNoStat;         ///< money
    double average = kNoStat;       ///< percent per trade
    double average_error = kNoStat; ///< its standard error; from 2 trades on
    double average_win = kNoStat;   ///< percent
    double average_loss = kNoStat;  ///< percent, negative
    /// Of the results per trade; annualised with the trades of a year when `years` was given.
    SharpeEvidence sharpe;
    /// How often luck alone gives an average trade this good when the true average is zero: 0.05 = in 5
    /// of 100 cases. It is not the chance that there is an edge. NaN below 20 trades.
    double luck() const { return 1 - sharpe.above_zero; }
    /// Trades at this rate until luck alone does it in 5 of 100 cases.
    double trades_needed = kNoStat;
    double win_rate() const { return n > 0 ? double(wins) / n : kNoStat; }
    /// The win rate at which these average wins and losses cancel out.
    double win_rate_needed() const;
};
/// `years` = length of the period the trades come from; NaN or 0 = not known.
TradeEdge trade_edge(const QVector<TradeOutcome>& trades, double years);

// ── A few trades or many ─────────────────────────────────────────────────────

/// Total without the `count` best trades; NaN when that leaves fewer than one.
double total_without_best(const QVector<TradeOutcome>& trades, int count);
/// How many of the best trades it takes to use up the whole profit; 0 when there is no profit.
int trades_that_carry(const QVector<TradeOutcome>& trades);

// ── A stop at every distance ─────────────────────────────────────────────────

struct StopPoint {
    double distance = 0; ///< percent from the entry
    double total = 0;    ///< money, if every trade had been closed there
    int stopped = 0;     ///< trades it closes
    int winners = 0;     ///< of them, trades that ended with a profit
};
/// In-sample and kind to the stop: it is filled exactly at its price, never beyond it in a gap.
struct StopCurve {
    QVector<StopPoint> points; ///< ascending distances; empty with fewer than 10 usable trades
    int trades = 0;            ///< with a known worst result and entry value
    double actual = kNoStat;   ///< total of those as they were
    /// The point with the highest total among those that close at most half of the trades: one that
    /// closes more is another strategy, and lives in the noise around the entry. −1 = none.
    int best = -1;
    /// The strategy's own stop: trades it closed and its usual distance. Beyond it the curve knows
    /// nothing, those trades were already over.
    int own_stops = 0;
    double own_distance = kNoStat;
    /// The best distance of the first half of the trades, applied to the second half: what it adds
    /// there. The only part of this that is not hindsight. Needs 20 trades in each half.
    double checked_distance = kNoStat;
    double checked_gain = kNoStat;
};
StopCurve stop_curve(const QVector<TradeOutcome>& trades, int points = 60);
/// The same trades with a stop at one distance, money.
double total_with_stop(const QVector<TradeOutcome>& trades, double distance);

// ── Exits and sides ──────────────────────────────────────────────────────────

struct TradeGroup {
    QString key{};
    int n = 0;
    int wins = 0;
    double total = 0;         ///< money
    double average = kNoStat; ///< percent per trade
    double t = kNoStat;       ///< average / its error; from 5 trades on
    double win_rate() const { return n > 0 ? double(wins) / n : kNoStat; }
};
/// Largest total first.
QVector<TradeGroup> by_exit(const QVector<TradeOutcome>& trades);
/// "long" and "short", those that occur.
QVector<TradeGroup> by_side(const QVector<TradeOutcome>& trades);

// ── Costs ────────────────────────────────────────────────────────────────────

/// Round-trip costs in percent of the entry value.
struct CostRoom {
    double now = kNoStat;
    double break_even = kNoStat; ///< costs that use up the whole result; negative = it loses before any
    /// break_even / now; NaN without costs or without a gross profit.
    double times() const { return now > 0 && break_even > 0 ? break_even / now : kNoStat; }
};
CostRoom cost_room(const QVector<TradeOutcome>& trades);

// ── The course of a trade ────────────────────────────────────────────────────

struct TradeCourse {
    /// Median of final / best open result of the winners: how much of the way they keep.
    double kept = kNoStat;
    int losers = 0;                ///< with a known best result
    int were_ahead = 0;            ///< of them, once ahead by at least half an average win
    double ahead_by = kNoStat;     ///< that half, percent
    double bars_winners = kNoStat; ///< median bars held
    double bars_losers = kNoStat;
    /// 19 of 20 winners never were further below their entry than this, percent (positive); from 20
    /// winners on. And the share of the losers that went deeper.
    double winner_depth = kNoStat;
    double losers_deeper = kNoStat;
};
TradeCourse trade_course(const QVector<TradeOutcome>& trades);

// ── What is worth saying ─────────────────────────────────────────────────────

struct TradeFact {
    enum class Kind {
        TooFew,        ///< n trades, 20 needed
        EdgeLikely,    ///< a = how often luck alone gives an average this good, below 0.05
        EdgeUnproven,  ///< a = the same; b = trades needed
        LossLikely,    ///< a = how often luck alone gives an average this bad, below 0.05
        HangsOnFew,    ///< n = best trades that carry the whole profit; a = their share of all trades
        BroadBase,     ///< a = share of the profit left without the five best
        StopHoldsUp,   ///< a = distance from the first half; b = what it adds in the second, money
        StopHindsight, ///< a = best distance of all trades; b = what it adds; it failed the check
        StopHurts,     ///< no distance improves the total
        OwnStop,       ///< a = its usual distance; it closed n of m trades
        CostsTight,    ///< a = break-even costs; b = costs now
        LosesBeforeCosts,
        SideLoses,      ///< n = +1 longs / −1 shorts lose while the other side earns; a = their total
        ExitLoses,      ///< key; a = average percent; n = trades. Not said of stops.
        GivesBack,      ///< a = share of the best open result that winners keep
        LosersAhead,    ///< n of m losers were ahead by a percent
        LosersHeld,     ///< a = times as long as winners
        WinnersShallow, ///< a = depth 19 of 20 winners stay within; b = share of losers beyond it
    };
    Kind kind = Kind::TooFew;
    double weight = 0;
    double a = kNoStat;
    double b = kNoStat;
    int n = 0;
    int m = 0;
    QString key{};
};

struct TradeEvidence {
    TradeEdge edge;
    int carry = 0;
    double without_five = kNoStat;
    StopCurve stops;
    QVector<TradeGroup> exits;
    QVector<TradeGroup> sides;
    CostRoom costs;
    TradeCourse course;
};
TradeEvidence trade_evidence(const QVector<TradeOutcome>& trades, double years);
/// Heaviest first.
QVector<TradeFact> trade_facts(const TradeEvidence& e);

/// True for the engines' words for an exit at a stop ("stop_loss", "trailing_stop", "SL" …).
bool is_stop_exit(const QString& exit);

} // namespace fincept::services::analytics::trades

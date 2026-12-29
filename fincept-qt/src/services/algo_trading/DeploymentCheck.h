#pragma once
// DeploymentCheck — is a deployed strategy still behaving like its backtest? Its closed trades
// against the backtest's: win rate, average trade, how often it trades and what its fills cost, each
// with the range luck alone allows for this many trades. A small number of trades allows a wide
// range, and the backtest's own figures come from a limited number of trades too: both are in it.
//
// Pure (Qt Core only), unit-tested by tests/tst_deployment_check.cpp. Units: trade results in PERCENT
// of the entry value, slippage in basis points of the reference price (positive = worse), rates and
// `luck` as fractions, times epoch ms; NaN = not known.

#include "algo_engine/PerformanceMetrics.h"
#include "services/algo_trading/AlgoMonitorStore.h"

#include <QVector>

#include <cmath>
#include <limits>

namespace fincept::services::algo::check {

inline constexpr double kNoCheck = std::numeric_limits<double>::quiet_NaN();
/// Trades it takes before results are compared, in the deployment and in its backtest.
inline constexpr int kEnoughTrades = 10;

using ClosedTrade = fincept::algo::perf::ClosedTrade;
/// The closed trades as the whole page counts them (AlgoRoundTrips.h), oldest first, less those that
/// cannot be compared: the entry of the oldest is missing when only the newest fills were read.
QVector<ClosedTrade> closed_trades(const QVector<AlgoTradeRow>& fills, bool flat);

/// Average slippage of the fills that have a reference price.
struct Slippage {
    int fills = 0;
    double average = kNoCheck;
    double error = kNoCheck; ///< its standard error, from two fills on
};
Slippage slippage(const QVector<AlgoTradeRow>& fills);

/// What the strategy's saved backtest says.
struct BacktestRecord {
    int trades = 0;
    int wins = 0;
    double average = kNoCheck; ///< per trade; NaN = the saved summary does not have it
    double sd = kNoCheck;      ///< of the results per trade
    double days = kNoCheck;    ///< length of its period
};

/// One measure: where it stands, what the backtest had, and where 19 of 20 equally good strategies
/// would be after as many trades.
struct Measure {
    double now = kNoCheck;
    double expected = kNoCheck;
    double low = kNoCheck;
    double high = kNoCheck;
    /// How often luck alone gives a figure this far from the backtest's, in either direction, when
    /// nothing has changed.
    double luck = kNoCheck;
    bool known() const { return !std::isnan(luck); }
};
/// Win rates as fractions.
Measure check_wins(int wins, int trades, int backtest_wins, int backtest_trades);
Measure check_average(double average, int trades, const BacktestRecord& backtest);
/// Number of trades in `days`.
Measure check_pace(int trades, double days, const BacktestRecord& backtest);
/// Against the slippage the cost model assumed.
Measure check_slippage(const Slippage& slip, double assumed);

struct CheckInput {
    QVector<AlgoTradeRow> fills; ///< newest first
    bool flat = false;           ///< the deployment holds nothing now
    BacktestRecord backtest;
    double days = kNoCheck; ///< since the deployment started
    bool paper = true;      ///< paper fills replay the assumed slippage: nothing to measure
    double assumed_slippage = kNoCheck;
    /// The deployment trades what was backtested; false for an option on it: results per trade do not
    /// compare then, win rate and pace do.
    bool same_instrument = true;
};

struct CheckFact {
    enum class Kind {
        NoBacktest,
        TooFew,  ///< n closed trades, kEnoughTrades needed
        InLine,  ///< n measures, all within what luck allows
        WinsOff, ///< n = +1 better / −1 worse; a = now, b = expected, luck
        AverageOff,
        PaceOff,        ///< n = +1 more / −1 fewer trades; a = now, b = expected
        SlippageWorse,  ///< a = now, b = assumed
        PaperFills,     ///< slippage cannot be judged
        ThinBacktest,   ///< the backtest has only n trades: no yardstick for the average trade
        AverageMissing, ///< the saved backtest has no average trade
        OtherInstrument,
    };
    Kind kind = Kind::InLine;
    double weight = 0;
    double a = kNoCheck;
    double b = kNoCheck;
    double luck = kNoCheck;
    int n = 0;
};

struct DeploymentCheck {
    QVector<ClosedTrade> trips;
    int wins = 0;
    double average = kNoCheck;
    Slippage slip;
    Measure win_rate;
    Measure average_trade;
    Measure pace;
    Measure slippage_cost;
    int measures = 0; ///< known ones
    /// Several measures are several chances to look odd by luck: 0.05 / measures.
    double limit = 0.05;
    QVector<CheckFact> facts; ///< heaviest first
};
DeploymentCheck check_deployment(const CheckInput& in);

/// The band around the backtest's path after k trades: k × average ± z × spread, the uncertainty of the
/// average itself included. Percent.
double cone_width(int k, const BacktestRecord& backtest);

} // namespace fincept::services::algo::check

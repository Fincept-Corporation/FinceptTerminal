#pragma once
// TestedRules — a strategy of the Backtesting tab written as Algo Trading rules, so that what was
// tested can be paper traded. The rules decide on the same bars as the engine that tested them;
// tests/tst_tested_rules.cpp compares them bar by bar with the Python engines. A strategy that
// cannot be written that way is refused with the reason, never approximated.

#include "services/algo_trading/AlgoTradingTypes.h"
#include "services/backtesting/BacktestRequest.h"
#include "services/backtesting/BacktestResultModel.h"

#include <QString>
#include <QStringList>

namespace fincept::services::algo {

struct TestedRules {
    AlgoStrategy strategy;
    QString why_not;   ///< set when the rules cannot be written; `strategy` is empty then
    QStringList notes; ///< what the deployment does differently from the backtest, as sentences
};

/// Entry and exit rules of a strategy of `engine` with these parameters. False: not expressible.
bool rules_of_tested(const QString& engine, const QString& strategy_id, const QJsonObject& params, AlgoStrategy& out);

/// The whole deployment of a tested setup: rules, stops, size, costs.
TestedRules from_backtest(const backtest::BtSetup& setup);

/// The run's figures in the form of AlgoTradingService::backtest_summary, which the deployment is
/// later compared with. Empty without a closed trade.
QJsonObject summary_of_run(const backtest::BtRun& run, const backtest::BtSetup& setup);

} // namespace fincept::services::algo

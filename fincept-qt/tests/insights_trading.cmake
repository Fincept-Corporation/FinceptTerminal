# Unit tests of the trading tabs' insight panels. Included by tests/insights.cmake.

# src/services/analytics/FlowEvidence.{h,cpp} - Qt Core only: the tape of a session, whether the
# price follows the buyers and sellers, the record of the order book's signal, cost of an order.
fincept_add_test(tst_flow_evidence
    tst_flow_evidence.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/FlowEvidence.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/MarketMicro.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/analytics/TradeSetStats.{h,cpp} - Qt Core only: a set of closed trades - edge or
# luck, how much hangs on a few of them, a stop at every distance, exits, sides and room for costs.
fincept_add_test(tst_trade_set_stats
    tst_trade_set_stats.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/TradeSetStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/alpha_arena/ArenaEvidence.{h,cpp} - Qt Core only: a model's record against holding the
# same coins with the same costs, the error of its lead, fees and turnover.
fincept_add_test(tst_arena_evidence
    tst_arena_evidence.cpp
    "${PROJECT_SOURCE_DIR}/src/services/alpha_arena/ArenaEvidence.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/economics/TradeDependence.{h,cpp} - Qt Core only: how much of a country's trade hangs
# on few partners, and what changed since the year before.
fincept_add_test(tst_trade_dependence
    tst_trade_dependence.cpp
    "${PROJECT_SOURCE_DIR}/src/services/economics/TradeDependence.cpp")

# src/services/algo_trading/DeploymentCheck.{h,cpp} - Qt Core only: a deployment's closed trades
# against its backtest, each figure with the range luck allows for this many trades.
fincept_add_test(tst_deployment_check
    tst_deployment_check.cpp
    "${PROJECT_SOURCE_DIR}/src/services/algo_trading/DeploymentCheck.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

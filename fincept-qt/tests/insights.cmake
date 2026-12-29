# Unit tests of the insight panels' maths (src/services/analytics) and the widgets they draw with.
# Included by tests/CMakeLists.txt; fincept_add_test() and its rules are described there.

# src/services/analytics/SeriesStats.{h,cpp} - Qt Core only: order statistics, tail risk, drawdown
# episodes, rolling windows, correlation structure, volatility cone, lead / lag.
fincept_add_test(tst_series_stats
    tst_series_stats.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/analytics/MarketMicro.{h,cpp} - Qt Core only: the cost of an order from the visible
# book, depth and walls, buyers against sellers on the tape, volume by price.
fincept_add_test(tst_market_micro
    tst_market_micro.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/MarketMicro.cpp")

# src/services/portfolio/PortfolioDecisions.{h,cpp} - Qt Core only: the same money in the benchmark,
# the record of closed positions, what trimming a holding does to the book's volatility.
fincept_add_test(tst_portfolio_decisions
    tst_portfolio_decisions.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioDecisions.cpp")

# src/services/analytics/MarketInternals.{h,cpp} - Qt Core only: breadth, yearly ranges and group
# leadership of a list of quotes, and which of it is worth saying.
fincept_add_test(tst_market_internals
    tst_market_internals.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/MarketInternals.cpp")

# src/services/akshare/AkSnapshot.{h,cpp} - Qt Core only: which column of an AkShare table is what,
# breadth, money flow and who moves the list.
fincept_add_test(tst_ak_snapshot
    tst_ak_snapshot.cpp
    "${PROJECT_SOURCE_DIR}/src/services/akshare/AkSnapshot.cpp")

# src/screens/asia_markets/AsiaDatedSeries.{h,cpp} - Qt Core only: the histories inside an AkShare
# result.
fincept_add_test(tst_asia_dated_series
    tst_asia_dated_series.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/asia_markets/AsiaDatedSeries.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/akshare/AkSnapshot.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/analytics/YieldCurveMoves.{h,cpp} - Qt Core only: steepness, inversions and the kind of
# move of a government yield curve.
fincept_add_test(tst_yield_curve_moves
    tst_yield_curve_moves.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/YieldCurveMoves.cpp")

# src/ui/widgets/RunComparison.{h,cpp} - Qt Core only: what a change of the inputs did to the
# figures of a calculation.
fincept_add_test(tst_run_comparison
    tst_run_comparison.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/RunComparison.cpp")

# src/services/geopolitics/EventBrief.{h,cpp} - Qt Core only: a page of geopolitical events as a whole.
fincept_add_test(tst_event_brief
    tst_event_brief.cpp
    "${PROJECT_SOURCE_DIR}/src/services/geopolitics/EventBrief.cpp")

# src/services/analytics/CreditOutlook.{h,cpp} - Qt Core only: how long a credit balance lasts.
fincept_add_test(tst_credit_outlook
    tst_credit_outlook.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/CreditOutlook.cpp")

# src/screens/data_sources/TableSeries.h - header-only: the dated series of a result table.
fincept_add_test(tst_table_series
    tst_table_series.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# Suites of the single tabs, one list each.
file(GLOB _fincept_insight_lists CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/insights_*.cmake")
foreach(_list IN LISTS _fincept_insight_lists)
    include("${_list}")
endforeach()

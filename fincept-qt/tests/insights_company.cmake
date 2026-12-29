# Unit tests of the company insight panels' maths (src/services/equity). Included by insights.cmake.

# src/services/equity/GrowthSplit.h - header-only: how much each factor of a product added to its growth.
fincept_add_test(tst_growth_split
    tst_growth_split.cpp)

# src/services/equity/IncomeFlow.{h,cpp} - Qt Core only: an income statement as a flow from revenue to
# net income, the drivers of earnings per share, and which of it is worth saying.
fincept_add_test(tst_income_flow
    tst_income_flow.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/IncomeFlow.cpp")

# src/services/equity/PriceBehaviour.{h,cpp} - Qt Core only: falls and recoveries, volatility against
# its own past, the size of daily changes, volume by price of the last year.
fincept_add_test(tst_price_behaviour
    tst_price_behaviour.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/PriceBehaviour.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/MarketMicro.cpp")

# src/services/equity/FairValueRanges.{h,cpp} - Qt Core only: every estimate of a share's worth as a range
# on the price axis of its quote.
fincept_add_test(tst_fair_value_ranges
    tst_fair_value_ranges.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/FairValueRanges.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityValuationModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/equity/ReturnSources.{h,cpp} - Qt Core only: returns with and without dividends, and the
# price change split into earnings and multiple.
fincept_add_test(tst_return_sources
    tst_return_sources.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/ReturnSources.cpp")

# src/services/equity/SurpriseReaction.{h,cpp} - Qt Core only: the price around each report against the
# surprise in it, tested against chance.
fincept_add_test(tst_surprise_reaction
    tst_surprise_reaction.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/SurpriseReaction.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

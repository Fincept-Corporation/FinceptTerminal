# Unit tests of the maths behind the Markets, Watchlist, Screener and Dashboard insight panels.

# src/services/analytics/NormalDay.{h,cpp} - Qt Core only: a name's normal day, where its latest move ranks
# in its year, volume against an average day, distance from the yearly high and the worst fall.
fincept_add_test(tst_normal_day
    tst_normal_day.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/NormalDay.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/analytics/ListDynamics.{h,cpp} - Qt Core only: places against the list's median and their
# weekly trail, unusual moves, average correlation and its own year, closest pairs, what is worth saying.
fincept_add_test(tst_list_dynamics
    tst_list_dynamics.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/ListDynamics.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/NormalDay.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/markets/MarketPerformance.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/screener/ScreenMap.{h,cpp} - Qt Core only: the Screener's map: what a screen asks for, axes in
# one currency with their far-out figures at the edge, places among the results on every criterion.
fincept_add_test(tst_screen_map
    tst_screen_map.cpp
    "${PROJECT_SOURCE_DIR}/src/services/screener/ScreenMap.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/portfolio/PortfolioDay.{h,cpp} - Qt Core only: what each holding added to the book's return of
# the latest session, and the same from later quotes, checked against the valuation of the service.
fincept_add_test(tst_portfolio_day
    tst_portfolio_day.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioDay.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioValuation.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp")

# src/services/markets/CurrencyStrength.{h,cpp} - Qt Core only: every currency against all the others.
fincept_add_test(tst_currency_strength
    tst_currency_strength.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/CurrencyStrength.cpp")

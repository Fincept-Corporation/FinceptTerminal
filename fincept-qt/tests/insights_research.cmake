# Unit tests of the insight panels of the research tabs: News, Calendars, Relationship Map, M&A
# Analytics and Alt Investments. Included by insights.cmake.

# src/services/news/HeadlineReaction.{h,cpp} - Qt Core only: what the price did after each headline,
# and whether chance explains it. MarketSessions knows when a session ends.
fincept_add_test(tst_headline_reaction
    tst_headline_reaction.cpp
    "${PROJECT_SOURCE_DIR}/src/services/news/HeadlineReaction.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/equity/CalendarScore.{h,cpp} - Qt Core only: beats and misses of a page of the
# earnings calendar, economic releases against their consensus, revisions.
fincept_add_test(tst_calendar_score
    tst_calendar_score.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarScore.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/relationship_map/HolderFlows.{h,cpp} - Qt Core only: shares bought and sold by the
# holders on the list, insiders' open-market trades, the market's part of the year's move.
fincept_add_test(tst_holder_flows
    tst_holder_flows.cpp
    "${PROJECT_SOURCE_DIR}/src/services/relationship_map/HolderFlows.cpp")

# src/services/ma_analytics/DealInsights.{h,cpp} - Qt Core only: the parts of a buyout's gain,
# premium and EV / EBITDA paid by industry and year.
fincept_add_test(tst_deal_insights
    tst_deal_insights.cpp
    "${PROJECT_SOURCE_DIR}/src/services/ma_analytics/DealInsights.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/alt_investments/AltInsights.{h,cpp} - Qt Core only: the fund book per unit paid in by
# strategy and vintage, break-even occupancy of a property.
fincept_add_test(tst_alt_insights
    tst_alt_insights.cpp
    "${PROJECT_SOURCE_DIR}/src/services/alt_investments/AltInsights.cpp")

# src/services/analytics/TableCells.{h,cpp} and TableProfile.{h,cpp} - Qt Core only: numbers and dates
# as people write them, and what a table holds: kinds, holes, mistakes, keys, columns that belong
# together. SeriesLinks for the bounds of chance.
fincept_add_test(tst_table_cells
    tst_table_cells.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/TableCells.cpp")
fincept_add_test(tst_table_profile
    tst_table_profile.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/TableProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/TableCells.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesLinks.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

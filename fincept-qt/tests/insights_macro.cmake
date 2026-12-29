# Unit tests of the maths behind the Economics, DBnomics, Data Sources, Gov Data and Maritime insight
# panels. Included by tests/insights.cmake; fincept_add_test() is described in tests/CMakeLists.txt.

# src/services/analytics/SeriesContext.{h,cpp} - Qt Core only: one dated series against its own past,
# its heading, turning points, season, last step and age.
fincept_add_test(tst_series_context
    tst_series_context.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/screens/economics/panels/EconSeriesContext.h - header-only: an economics answer as dated series.
fincept_add_test(tst_econ_series_context
    tst_econ_series_context.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/screens/dbnomics/DbnSeriesContext.h - header-only: DBnomics series as dated series.
fincept_add_test(tst_dbn_series_context
    tst_dbn_series_context.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")
target_link_libraries(tst_dbn_series_context PRIVATE Qt6::Gui) # DBnomicsModels.h holds a QColor

# src/services/analytics/SeriesLinks.{h,cpp} - Qt Core only: correlation of changes at a common
# spacing, without the season, and which of two series moves first.
fincept_add_test(tst_series_links
    tst_series_links.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesLinks.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/economics/CountryGroups.{h,cpp} - Qt Core only: what in a list of countries is a group of
# them ("World", "Euro area"), in the names of every economics source.
fincept_add_test(tst_country_groups
    tst_country_groups.cpp
    "${PROJECT_SOURCE_DIR}/src/services/economics/CountryGroups.cpp")

# src/services/analytics/PeerComparison.{h,cpp} - Qt Core only: many series of one unit side by side: one
# common period, ranks then and now, and whether they are growing apart.
fincept_add_test(tst_peer_comparison
    tst_peer_comparison.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/PeerComparison.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/screens/economics/panels/EconComparable.{h,cpp} - Qt Core only: which countries or columns of an
# economics result can be put side by side.
fincept_add_test(tst_econ_comparable
    tst_econ_comparable.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconComparable.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/economics/CountryGroups.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/PeerComparison.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesContext.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

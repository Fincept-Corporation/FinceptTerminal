# Unit tests of the READ view of Surface Analytics. Included by tests/insights.cmake.

# src/services/analytics/GridReading.{h,cpp} - Qt Core only: where a grid of values is highest and
# steepest, how it runs along its axes, which axis matters, a cell that sticks out like a wrong number.
fincept_add_test(tst_grid_reading
    tst_grid_reading.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/GridReading.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/analytics/BasketDiversity.{h,cpp} - Qt Core only: how much a basket of names
# diversifies, from their daily returns.
fincept_add_test(tst_basket_diversity
    tst_basket_diversity.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/BasketDiversity.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/screens/surface_analytics/SurfaceReading.{h,cpp} - Qt Core only: which reading a surface gets
# (none off sample values), and the fetched yield surface for the yield curve page.
fincept_add_test(tst_surface_reading
    tst_surface_reading.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/surface_analytics/SurfaceReading.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/YieldCurveMoves.cpp")

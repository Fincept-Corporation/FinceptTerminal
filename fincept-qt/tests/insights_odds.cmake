# Maths of the insight panels in Prediction Markets, Derivatives and the Crypto Center.
# Included by tests/insights.cmake.

# src/services/prediction/PredictionEdge.{h,cpp} - Qt Core only: what an event's prices add up to, the
# chance at which a trade breaks even, the last trades in terms of one outcome, how concentrated the
# holders are.
fincept_add_test(tst_prediction_edge
    tst_prediction_edge.cpp
    "${PROJECT_SOURCE_DIR}/src/services/prediction/PredictionEdge.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/MarketMicro.cpp")

# src/services/options/ImpliedDistribution.{h,cpp} - Qt Core only: the chances one expiry's smile gives to
# every price at expiry, against a plain bell curve; checked on the recorded chain in tests/data/derivatives.
fincept_add_test(tst_implied_distribution
    tst_implied_distribution.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/ImpliedDistribution.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# src/services/options/StressSplit.{h,cpp} - Qt Core only: a stress result split into price, curvature,
# volatility, time, rates and what the Greeks leave unexplained.
fincept_add_test(tst_stress_split
    tst_stress_split.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/StressSplit.cpp")

# src/services/wallet/WalletInsight.{h,cpp} - Qt Core only: how a wallet is spread over its priced tokens, and
# which tokens came in and left over the recorded transactions.
fincept_add_test(tst_wallet_insight
    tst_wallet_insight.cpp
    "${PROJECT_SOURCE_DIR}/src/services/wallet/WalletInsight.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/wallet/WalletTypes.cpp")

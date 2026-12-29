# Insight panels of the portfolio, backtesting, AI quant lab and agent tabs: their maths.

# src/services/portfolio/DecisionFacts.{h,cpp} - Qt Core only: skill or luck, the falls of a book, and
# what the DECISIONS view says about it.
fincept_add_test(tst_decision_facts
    tst_decision_facts.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/DecisionFacts.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioDecisions.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/portfolio/BookFundamentals.{h,cpp} - Qt Core only: what the holdings own, how the money is
# spread over growth, margins and debt, how long it takes to sell.
fincept_add_test(tst_book_fundamentals
    tst_book_fundamentals.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/BookFundamentals.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/backtesting/RunEvidence.{h,cpp} - Qt Core only: what luck alone does to a backtest, and how
# different compared runs really are.
fincept_add_test(tst_run_evidence
    tst_run_evidence.cpp
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/RunEvidence.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/ai_quant_lab/SignalChurn.{h,cpp} - Qt Core only: how much of a signal's top group stays, what
# trading it costs; ViewShift.{h,cpp}: what Black-Litterman views changed.
fincept_add_test(tst_signal_churn
    tst_signal_churn.cpp
    "${PROJECT_SOURCE_DIR}/src/services/ai_quant_lab/SignalChurn.cpp")
fincept_add_test(tst_view_shift
    tst_view_shift.cpp
    "${PROJECT_SOURCE_DIR}/src/services/ai_quant_lab/ViewShift.cpp")

# src/services/agent_tasks/RunEconomics.{h,cpp} - Qt Core only: what agent runs cost and how often they
# succeed, dollars and credits apart.
fincept_add_test(tst_run_economics
    tst_run_economics.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/RunEconomics.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

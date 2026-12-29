# ── Fincept Terminal unit tests (Qt Test) ────────────────────────────────────
#
# Reached ONLY from the top-level CMakeLists.txt under `if(FINCEPT_BUILD_TESTS)`,
# which is OFF by default. Nothing in this file affects a normal build.
#
#   cmake -B build -DFINCEPT_BUILD_TESTS=ON ...
#   cmake --build build
#   ctest --test-dir build --output-on-failure          # add -C Release on MSVC
#
# ─────────────────────────────────────────────────────────────────────────────
# HARD RULE — read this before adding a target.
#
#   A test target lists the SPECIFIC sources it needs, explicitly, by path.
#
# Do NOT "solve" a missing symbol by refactoring the app into an OBJECT library
# and linking it here. The release/CI presets build with CMAKE_UNITY_BUILD=ON
# (batch size 20) while `win-dev` builds unity OFF, so any change to the main
# source list re-batches every file after it and can produce file-scope symbol
# redefinitions that appear ONLY on CI and never reproduce locally. See the
# "unity build" notes in ../CLAUDE.md.
#
# If a unit cannot be tested without dragging in half the application, that is a
# signal about the unit, not about this file: extract the pure logic into a small
# header (or a leaf .cpp) and test that. Do not grow the link line.
#
# Current cost of the whole suite: 6 executables, 9 translation units.
# ─────────────────────────────────────────────────────────────────────────────

# Qt Test ships with every Qt installation, so this adds no new dependency.
# _FINCEPT_QT_VER_ARGS is inherited from the parent scope so the version pin
# (6.8.3 EXACT by default) stays identical to the one the app is built against.
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS Test)
if(NOT Qt6Test_FOUND)
    message(FATAL_ERROR
        "FINCEPT_BUILD_TESTS=ON but the Qt6 Test module was not found.\n"
        "Qt Test ships with the standard Qt installer — re-run the Qt maintenance "
        "tool and make sure 'Qt Test' is selected for your kit, or configure with "
        "-DFINCEPT_BUILD_TESTS=OFF.")
endif()

# Windows has no rpath: a freshly built tst_*.exe cannot find Qt6Core.dll unless
# the Qt bin dir is on PATH. Resolve it once and inject it per-test below, so
# `ctest` works straight out of a fresh configure without anyone having to run
# windeployqt against the test binaries.
#
# Best-effort by design: if the Qt layout is unusual (distro split packages, no
# qmake shipped) we simply skip the injection rather than fail the configure —
# on those layouts Qt is on the loader path already.
set(_fincept_qt_bindir "")
set(_fincept_qt_libdir "")
if(TARGET Qt6::qmake)
    get_target_property(_fincept_qt_qmake Qt6::qmake IMPORTED_LOCATION)
    if(_fincept_qt_qmake AND EXISTS "${_fincept_qt_qmake}")
        get_filename_component(_fincept_qt_bindir "${_fincept_qt_qmake}" DIRECTORY)
        get_filename_component(_fincept_qt_prefix "${_fincept_qt_bindir}" DIRECTORY)
        set(_fincept_qt_libdir "${_fincept_qt_prefix}/lib")
    endif()
endif()
if(NOT _fincept_qt_bindir AND Qt6_DIR)
    # Qt6_DIR is <prefix>/lib/cmake/Qt6 for a standard installer layout.
    get_filename_component(_fincept_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
    if(EXISTS "${_fincept_qt_prefix}/bin")
        set(_fincept_qt_bindir "${_fincept_qt_prefix}/bin")
        set(_fincept_qt_libdir "${_fincept_qt_prefix}/lib")
    endif()
endif()

# fincept_add_test(<name> <source> [<extra sources>...])
#
# <name> must be tst_<unit>. Extra sources are the app .cpp files this unit
# genuinely needs — keep that list as short as it can possibly be.
function(fincept_add_test _name)
    add_executable(${_name} ${ARGN})

    # Qt6::Test pulls in Qt6::Core. Deliberately no Widgets/Network/Sql here:
    # a unit test that needs those is testing the wrong seam.
    target_link_libraries(${_name} PRIVATE Qt6::Test Qt6::Core)

    # Sources use project-root-relative includes ("trading/OrderValidator.h"),
    # matching target_include_directories(FinceptTerminal PRIVATE src).
    target_include_directories(${_name} PRIVATE "${PROJECT_SOURCE_DIR}/src")

    # The suites fill in only the fields a case is about; the application's own code is held to
    # -Wmissing-field-initializers in its own build.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        target_compile_options(${_name} PRIVATE -Wno-missing-field-initializers)
    endif()

    set_target_properties(${_name} PROPERTIES
        AUTOMOC ON            # Q_OBJECT test classes live in the .cpp (+ #include "<name>.moc")
        UNITY_BUILD OFF       # never batch test TUs, whatever the parent preset says
        FOLDER "tests")

    # NOTE: no install() rule, by design. Test executables must never ship in a
    # release artifact. They also land in ${CMAKE_CURRENT_BINARY_DIR} (build/tests/),
    # not next to FinceptTerminal.exe, so the installer's
    # install(DIRECTORY "$<TARGET_FILE_DIR:FinceptTerminal>/" ... FILES_MATCHING "*.dll")
    # rule cannot pick them up either.

    add_test(NAME ${_name} COMMAND ${_name})
    set_property(GLOBAL APPEND PROPERTY FINCEPT_TEST_TARGETS ${_name})

    if(WIN32 AND _fincept_qt_bindir)
        set_tests_properties(${_name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_fincept_qt_bindir}")
    elseif(UNIX AND NOT APPLE AND _fincept_qt_libdir)
        set_tests_properties(${_name} PROPERTIES
            ENVIRONMENT_MODIFICATION "LD_LIBRARY_PATH=path_list_prepend:${_fincept_qt_libdir}")
    endif()
endfunction()

# ── Suites ───────────────────────────────────────────────────────────────────

# src/trading/brokers/BrokerModifyFields.h — header-only, zero app sources.
fincept_add_test(tst_broker_modify_fields
    tst_broker_modify_fields.cpp)

# src/trading/exchanges/StreamFeedState.h — header-only: when an exchange's price stream counts
# as live, and which streamed price may fill a paper order.
fincept_add_test(tst_stream_feed_state
    tst_stream_feed_state.cpp)

# src/screens/crypto_trading/CryptoOrderListing.h + CryptoTicketMath.h (header-only): what an
# exchange's order lists leave out, how an order is worded, and the size a balance pays for.
fincept_add_test(tst_crypto_orders
    tst_crypto_orders.cpp)

# src/core/result/Result.h — header-only, zero app sources.
fincept_add_test(tst_result
    tst_result.cpp)

# src/trading/OrderValidator.{h,cpp} — the .cpp is the PURE half of the class
# (validation + risk rules) and includes only its own header, which includes only
# trading/TradingTypes.h (Qt Core types + plain structs, no .cpp of its own). The
# persistence / logging / account-snapshot shell lives in OrderRiskGate.cpp and is
# deliberately NOT listed here: it pulls in SettingsRepository -> QtSql and the
# Logger. (It once lived in OrderValidator.cpp, which made this suite unbuildable.)
fincept_add_test(tst_order_validator
    tst_order_validator.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/OrderValidator.cpp")

# src/trading/OrderApprovalRule.h — header-only, pure (Qt Core + TradingTypes.h): the
# approval decision UnifiedTrading makes from UnifiedOrder::source (source kind x
# approval mode x reduce-only verified x came-from-approval -> place / queue / refuse).
# No extra TU.
fincept_add_test(tst_order_approval_rule
    tst_order_approval_rule.cpp)

# src/algo_engine/IndicatorEngine.{h,cpp}: the .cpp includes only its own
# header, which includes only algo_engine/AlgoEngineTypes.h (Qt Core types +
# plain structs, no .cpp of its own). One extra TU, same shape as the validator
# suite above.
fincept_add_test(tst_indicator_engine
    tst_indicator_engine.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp")

# src/trading/MarketDataRequests.h — header-only, zero app sources. The
# latest-request-wins gate, failure-reason text and symbol matching behind
# AccountDataStream's chart / depth / tape fetches.
fincept_add_test(tst_market_data_requests
    tst_market_data_requests.cpp)

# src/screens/equity_trading/EquitySymbolMap.h — header-only, zero app sources
# (Qt Core only, despite living under screens/). Broker symbol -> Yahoo ticker and
# chart timeframe -> Yahoo history request for the Equity Trading public feed.
fincept_add_test(tst_equity_symbol_map
    tst_equity_symbol_map.cpp)

# src/screens/equity_trading/EquityLayoutPlan.h — header-only, zero app sources (Qt
# Core only): the Equity Trading screen's width classes / breakpoints (font-scaled),
# the per-class zone plan, splitter fitting and per-class restore.
fincept_add_test(tst_equity_layout_plan
    tst_equity_layout_plan.cpp)

# src/screens/equity_trading/EquitySingleInstance.h — header-only, zero app sources.
# Reproduces the shell re-entering a screen factory while the first build is being
# shown (two stacked Equity Trading screens) and checks that the second build is an
# inert twin. Offscreen widgets.
fincept_add_test(tst_equity_single_instance
    tst_equity_single_instance.cpp)
target_link_libraries(tst_equity_single_instance PRIVATE Qt6::Widgets)
set_tests_properties(tst_equity_single_instance PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/ui/formatting — central number / currency / date formatter. Qt Core only.
# FormatSettings.h is listed so AUTOMOC sees its Q_OBJECT.
fincept_add_test(tst_number_format
    tst_number_format.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# src/ui/formatting/ParseAmount.h — parse_amount(), the inverse of money() (implemented in
# NumberFormat.cpp): typed / printed amounts under every number and currency setting,
# and the round trip parse_amount(money(v, ccy), ccy) for every setting. Qt Core only.
fincept_add_test(tst_amount_parse
    tst_amount_parse.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# src/ui/formatting/AmountInput.h — the typed-field rules on parse_amount() used by the M&A deal
# dialog, the data grids' money columns and the option pricer's dividends: another currency refused
# (never converted), plain numbers, stored values written back so they read back under every locale.
fincept_add_test(tst_amount_input
    tst_amount_input.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# src/services/markets/FxRateMath — FX legs (fiat pairs, crypto / stablecoin
# "-USD"), crosses, minor units, staleness, injected rates (no hub). The
# currency table decides which codes are crypto.
fincept_add_test(tst_fx_rate_math
    tst_fx_rate_math.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/FxRateMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp")

# src/ui/formatting/FormatWidgets + the core/currency facade — repaint on a
# format change (models, cached-text widgets, bound labels / spin boxes). A
# widget test: links Qt Widgets, runs on the offscreen platform.
fincept_add_test(tst_format_refresh
    tst_format_refresh.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatWidgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/currency/CurrencyManager.h"
    "${PROJECT_SOURCE_DIR}/src/core/currency/CurrencyManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_format_refresh PRIVATE Qt6::Widgets)
set_tests_properties(tst_format_refresh PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/markets — quote/info reply parsing and the multi-horizon
# performance helper. Both are leaf TUs (Qt Core only).
fincept_add_test(tst_quote_parsing
    tst_quote_parsing.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/MarketDataParsing.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/markets/MarketPerformance.cpp")

# src/services/markets/{ProviderQuotes,MarketSources,QuoteFallbackRules} — what the data providers
# that stand in for Yahoo Finance are asked, what they answer, and which of it may be shown.
fincept_add_test(tst_provider_quotes
    tst_provider_quotes.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/ProviderQuotes.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/markets/MarketFallback — the search through brokers and data providers, over the real
# hub; tests/fallback_stubs stands in for the list of the hub's types.
fincept_add_test(tst_market_fallback
    tst_market_fallback.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/MarketFallback.h"
    "${PROJECT_SOURCE_DIR}/src/services/markets/MarketFallback.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/markets/ProviderQuotes.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_market_fallback PRIVATE Qt6::Widgets)
target_include_directories(tst_market_fallback BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fallback_stubs")

# src/services/markets/BarsFetchQueue.h (header-only) — chart data goes out in small requests,
# one at a time, behind the quotes.
fincept_add_test(tst_bars_fetch_queue
    tst_bars_fetch_queue.cpp)

# src/services/equity/DividendHistory.h (header-only) — the regular dividend by years of payments, the
# special ones set apart.
fincept_add_test(tst_dividend_history
    tst_dividend_history.cpp)

# src/services/equity/MultipleHistory.h (header-only) — a multiple of the past uses only what had been
# published by that day.
fincept_add_test(tst_multiple_history
    tst_multiple_history.cpp)

# src/services/equity/IncomeReadings.h (header-only) — which revenue a statement names, whether a bank's
# costs are complete, and which way a provision went.
fincept_add_test(tst_income_readings
    tst_income_readings.cpp)

# src/services/equity/ProfileReadings.h and ReportReactions.h (header-only) — what a profile's cash-flow
# figures allow to be said when one is missing or the company is a bank; moves around earnings reports.
fincept_add_test(tst_profile_readings
    tst_profile_readings.cpp)

# src/screens/watchlist/WatchlistMath.h (header-only) — correlations between the days two symbols
# both traded, and tile sizes from market caps in several currencies.
fincept_add_test(tst_watchlist_math
    tst_watchlist_math.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp")

# src/services/markets/WatchlistAlertRules.h (header-only) — when an alert goes off: once per
# trading session of the exchange, on a level reached, on a cross seen.
fincept_add_test(tst_watchlist_alert_rules
    tst_watchlist_alert_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/markets/WatchlistAlertService — over the real hub; tests/alert_stubs shadows the
# database, the notification and toast services and the market data service with small recorders.
fincept_add_test(tst_watchlist_alert_service
    tst_watchlist_alert_service.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/WatchlistAlertService.h"
    "${PROJECT_SOURCE_DIR}/src/services/markets/WatchlistAlertService.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_watchlist_alert_service PRIVATE Qt6::Widgets)
target_include_directories(tst_watchlist_alert_service BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/alert_stubs")

# src/screens/watchlist/WatchlistAlertDialog — the alerts of one symbol or of all, over the real
# alert service and hub; same stand-ins as above, and tests/stubs for the theme's settings.
fincept_add_test(tst_watchlist_alert_dialog
    tst_watchlist_alert_dialog.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/watchlist/WatchlistAlertDialog.h"
    "${PROJECT_SOURCE_DIR}/src/screens/watchlist/WatchlistAlertDialog.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/markets/WatchlistAlertService.h"
    "${PROJECT_SOURCE_DIR}/src/services/markets/WatchlistAlertService.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_watchlist_alert_dialog PRIVATE Qt6::Widgets)
target_include_directories(tst_watchlist_alert_dialog BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/alert_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_watchlist_alert_dialog PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/core/market — exchange sessions, calendars, instrument currency. The
# currency table is linked to cross-check core's minor-unit list against it.
fincept_add_test(tst_market_sessions
    tst_market_sessions.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp")

# src/core/market/MarketProfile — every region's defaults are local, country -> region, the
# user's country from the system, the store. Settings are the in-memory map of tests/stubs.
fincept_add_test(tst_market_profile
    tst_market_profile.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/Countries.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_market_profile BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/ui/widgets/CountryPicker — the first-run and Settings question for the user's country, as a
# real widget on the offscreen platform.
fincept_add_test(tst_country_picker
    tst_country_picker.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/CountryPicker.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/CountryPicker.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_country_picker PRIVATE Qt6::Widgets)
target_include_directories(tst_country_picker BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_country_picker PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/portfolio — ledger replay / tax lots and TWR / XIRR. Leaf TUs only.
fincept_add_test(tst_portfolio_lots
    tst_portfolio_lots.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioPerformance.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioPerformance — TWR / MWR over gaps, weekends and empty periods.
fincept_add_test(tst_portfolio_performance
    tst_portfolio_performance.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioPerformance.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioHistory.h (header-only) and the all-or-nothing writes of
# PortfolioRepository on a temp-file database through Database + the portfolio migrations.
fincept_add_test(tst_portfolio_history
    tst_portfolio_history.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/PortfolioRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SettingsRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/SyncOutbox.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/CloudSyncSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v006_portfolio_multi.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v019_sector_cache.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v022_portfolio_broker_link.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v055_portfolio_ledger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_portfolio_history PRIVATE Qt6::Sql)

# src/services/portfolio/PortfolioLedgerRules.h — header-only: uncovered sales, repeated imports, holdings lists.
fincept_add_test(tst_portfolio_ledger_rules
    tst_portfolio_ledger_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioBrokerQuotes.h — header-only: which holding a broker's quote belongs to.
fincept_add_test(tst_portfolio_broker_quotes
    tst_portfolio_broker_quotes.cpp)

# src/services/portfolio/PortfolioFxHistory.h — header-only: daily rates for ledger rows without one.
fincept_add_test(tst_portfolio_fx_history
    tst_portfolio_fx_history.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioTaxRules.h — header-only: tax years and holding periods.
fincept_add_test(tst_portfolio_tax_rules
    tst_portfolio_tax_rules.cpp)

# src/services/portfolio/PortfolioGoals.h — header-only: savings goals with a date.
fincept_add_test(tst_portfolio_goals
    tst_portfolio_goals.cpp)

# src/services/portfolio/PortfolioContribution.h — header-only: what each holding added over a period.
fincept_add_test(tst_portfolio_contribution
    tst_portfolio_contribution.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioCash.h — header-only: money a ledger spends without showing it coming in.
fincept_add_test(tst_portfolio_cash
    tst_portfolio_cash.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/portfolio/PortfolioRebalance.h — header-only: the trade list of an optimiser result.
fincept_add_test(tst_portfolio_rebalance
    tst_portfolio_rebalance.cpp)

# src/services/cloud/PortfolioCloud{Merge.h,Adapter} — the portfolio cloud sync against a cloud API in
# memory on a loopback server, with real databases; tests/portfolio_cloud_stubs stands in for the
# sign-in and the portfolio service.
fincept_add_test(tst_portfolio_cloud
    tst_portfolio_cloud.cpp
    "${PROJECT_SOURCE_DIR}/src/services/cloud/PortfolioCloudAdapter.h"
    "${PROJECT_SOURCE_DIR}/src/services/cloud/PortfolioCloudAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioValuation.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/network/cloud/CloudClient.h"
    "${PROJECT_SOURCE_DIR}/src/network/cloud/CloudClient.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/PortfolioRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SettingsRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/SyncMap.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/SyncOutbox.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/CloudSyncSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v006_portfolio_multi.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v019_sector_cache.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v022_portfolio_broker_link.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v037_cloud_sync.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v055_portfolio_ledger.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_portfolio_cloud PRIVATE Qt6::Sql Qt6::Network)
target_include_directories(tst_portfolio_cloud BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/portfolio_cloud_stubs")

# src/algo_engine — execution/cost model, performance metrics, session VWAP,
# position risk limits, scan signal direction. Leaf TUs only.
fincept_add_test(tst_algo_execution_model
    tst_algo_execution_model.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ExecutionModel.cpp")
# OrderSizing.h, PaperFillRules.h (header-only): the size of an entry, the price a paper order fills on.
fincept_add_test(tst_algo_order_sizing
    tst_algo_order_sizing.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ExecutionModel.cpp")
fincept_add_test(tst_algo_performance_metrics
    tst_algo_performance_metrics.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp")
# src/screens/algo_trading/DeploymentStatus.h (header-only): the state the dashboard shows.
fincept_add_test(tst_algo_deployment_status tst_algo_deployment_status.cpp)
# The deployments page itself (no engine behind it); tests/algo_view_stubs answers for exchange rates.
fincept_add_test(tst_algo_deployments_view
    tst_algo_deployments_view.cpp
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/algo_trading/AlgoTabKit.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/algo_trading/DeploymentsView.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/algo_trading/DeploymentCheckPanel.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/algo_trading/DeploymentCheck.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/FanChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/RangeRows.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/InsightList.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/command/CommandRegistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/events/EventBus.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/LanguageManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartAxisTicks.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartExport.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartKit.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/Sparkline.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TimeSeriesChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TsChartPaint.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatWidgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/tables/SparklineDelegate.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ChartStyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/FlowLayout.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KeySortProxy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KpiStrip.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/ScreenCommandBar.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/ScreenStatusBar.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/StatTile.cpp")
target_link_libraries(tst_algo_deployments_view PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_algo_deployments_view BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/algo_view_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_algo_deployments_view PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# src/services/algo_trading/AlgoRoundTrips.h (header-only): a deployment's stored fills as trades.
fincept_add_test(tst_algo_round_trips
    tst_algo_round_trips.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp")
fincept_add_test(tst_algo_session_vwap
    tst_algo_session_vwap.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp")
fincept_add_test(tst_algo_position_risk
    tst_algo_position_risk.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PositionManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
# CandleAggregator.h is listed so AUTOMOC sees its Q_OBJECT.
fincept_add_test(tst_algo_candle_aggregator
    tst_algo_candle_aggregator.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/CandleAggregator.h"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/CandleAggregator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/AlgoMarket.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
# src/algo_engine/AlgoMarket - which listing a symbol means at Yahoo and at a broker.
fincept_add_test(tst_algo_symbols
    tst_algo_symbols.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/AlgoMarket.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
# src/algo_engine/{RuleReport,ScanRules,SymbolScan}.h - header-only: what a scan evaluates, on how much
# history, and when it reports a match.
fincept_add_test(tst_algo_scan_rules
    tst_algo_scan_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/CandleAggregator.h"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/CandleAggregator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/AlgoMarket.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ConditionEvaluator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/algo_trading/AlgoRuleLogic.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
target_link_libraries(tst_algo_scan_rules PRIVATE Qt6::Gui)
# src/algo_engine/BookCheck.h - header-only: does the broker still hold a live deployment's position.
fincept_add_test(tst_algo_book_check
    tst_algo_book_check.cpp)
# src/algo_engine/UnansweredOrder.h - header-only: an order the broker never answered.
fincept_add_test(tst_algo_unanswered_order
    tst_algo_unanswered_order.cpp)
# src/algo_engine/BrokerFill.h - header-only: one order of a strategy that is several at the broker.
fincept_add_test(tst_algo_broker_fill
    tst_algo_broker_fill.cpp)
# src/algo_engine/fno: the contracts of an F&O strategy's leg rules (that one or none), the
# entry basket, and which broker answer belongs to which leg.
fincept_add_test(tst_algo_fno_legs
    tst_algo_fno_legs.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/fno/FnoExecution.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/fno/FnoLegResolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/fno/FnoAlgoTypes.cpp")
fincept_add_test(tst_algo_scan_signal
    tst_algo_scan_signal.cpp)

# src/services/algo_trading/AlgoRuleLogic — the Algo Builder's rule sentences, inline rule
# validation (the blank form's "Close > 0" placeholder never runs), blank-draft detection,
# rule-derived warm-up and the built-in templates. AlgoTradingTypes.h includes the theme
# header (a colour helper): Qt Gui headers only, no Gui code is called.
fincept_add_test(tst_algo_rule_logic
    tst_algo_rule_logic.cpp
    "${PROJECT_SOURCE_DIR}/src/services/algo_trading/AlgoRuleLogic.cpp")
target_link_libraries(tst_algo_rule_logic PRIVATE Qt6::Gui)

# src/algo_engine/ConditionEvaluator — three-valued rules: missing data never triggers an order,
# under a NOT either.
fincept_add_test(tst_algo_condition_evaluator
    tst_algo_condition_evaluator.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ConditionEvaluator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp")
target_link_libraries(tst_algo_condition_evaluator PRIVATE Qt6::Gui)

# src/algo_engine/BacktestEngine against an independent reference implementation of its fill
# model on deterministic synthetic bars (trades, equity, costs, Sharpe: daily bars x sqrt(252),
# intraday on trading-day closes). Engine leaf TUs + the logger; Qt Gui headers as above.
fincept_add_test(tst_algo_backtest_reference
    tst_algo_backtest_reference.cpp
    "${PROJECT_SOURCE_DIR}/src/algo_engine/BacktestEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ConditionEvaluator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ExecutionModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/PerformanceMetrics.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/AlgoEngineTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_algo_backtest_reference PRIVATE Qt6::Gui)

# src/services/algo_trading/TestedRules — a backtested strategy written as algo rules holds its position on
# the bars on which the Python engine that tested it did (tests/data/backtesting/tested_rules.json).
fincept_add_test(tst_tested_rules
    tst_tested_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/services/algo_trading/TestedRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestRequest.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestResultModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ConditionEvaluator.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/IndicatorEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/ExecutionModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/algo_engine/AlgoEngineTypes.cpp")
target_link_libraries(tst_tested_rules PRIVATE Qt6::Gui)
target_compile_definitions(tst_tested_rules PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/equity/NewsTone.h (header-only) — a company's headlines in another language than English
# are not scored, and count in no average.
fincept_add_test(tst_news_tone
    tst_news_tone.cpp
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsLanguage.cpp")

# src/services/news/NewsClusterService — stories: their time, order and momentum.
fincept_add_test(tst_news_clusters
    tst_news_clusters.cpp
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsClusterService.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsAnalytics.cpp")
target_link_libraries(tst_news_clusters PRIVATE Qt6::Network)

# src/services/news/NewsSignalDetector and NewsFeedReach.h — pure (Qt Core): when a category's hour is a
# spike.
fincept_add_test(tst_news_signals
    tst_news_signals.cpp
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsSignalDetector.cpp")

# src/services/news — language detection, ticker tagging, analytics maths.
fincept_add_test(tst_news_nlp
    tst_news_nlp.cpp
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsLanguage.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsTickerTagger.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsAnalytics.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# Relationship Map money / unit labels (quote currency, minor units, major-unit totals).
fincept_add_test(tst_relmap_format
    tst_relmap_format.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# Alpha Arena: why a harness model is or is not ready (reasons shown in the wizard).
fincept_add_test(tst_arena_model_readiness
    tst_arena_model_readiness.cpp
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessEligibility.cpp")

# src/services/news/NewsFeedParse.h — header-only, zero app sources. Feed
# parsing (RSS / RDF / Atom), publication times, the time policy and ordering.
fincept_add_test(tst_news_feed_parse
    tst_news_feed_parse.cpp)

# src/services/news/NewsClassify.h — header-only, zero app sources. Priority,
# market impact, event type and threat rules for one headline.
fincept_add_test(tst_news_classify
    tst_news_classify.cpp)

# src/services/news/NewsRuleMatch.h + NewsRuleEngine.h — header-only: word matching of
# keyword monitors and saved news alerts, and which articles fire them when.
fincept_add_test(tst_news_rules
    tst_news_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/equity/{CompanyDates,NamesCalendar,CalendarReminderRules}.h + CalendarItem — pure (Qt
# Core): the coming days of the user's names, when a reminder is told, the CSV and iCalendar files.
fincept_add_test(tst_names_calendar
    tst_names_calendar.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarItem.cpp")

# src/services/equity/{CompanyDatesService,CalendarReminderService} — over the real hub;
# tests/calendar_stubs and tests/news_rule_stubs shadow Python, the database, the user's names and
# the notification services (the names' header is listed for AUTOMOC).
fincept_add_test(tst_calendar_services
    tst_calendar_services.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/calendar_stubs/services/news/NewsSymbolDirectory.h"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CompanyDatesService.h"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CompanyDatesService.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarReminderService.h"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarReminderService.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarItem.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_calendar_services PRIVATE Qt6::Widgets)
target_include_directories(tst_calendar_services BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/calendar_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs"
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/screens/calendars/{NamesCalendarPanel,CalendarActionBar} — real widgets (offscreen) over the
# real hub and the real reminder service, with the same stubs.
fincept_add_test(tst_names_calendar_panel
    tst_names_calendar_panel.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/calendar_stubs/services/news/NewsSymbolDirectory.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/calendar_stubs/ui/widgets/EmptyState.h"
    "${PROJECT_SOURCE_DIR}/src/screens/calendars/NamesCalendarPanel.h"
    "${PROJECT_SOURCE_DIR}/src/screens/calendars/NamesCalendarPanel.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/calendars/CalendarActionBar.h"
    "${PROJECT_SOURCE_DIR}/src/screens/calendars/CalendarActionBar.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/calendars/CalendarUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarReminderService.h"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarReminderService.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/CalendarItem.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_names_calendar_panel PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_names_calendar_panel BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/calendar_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs"
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_names_calendar_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/equity/{SavedValuation,ValuationWorkbook} — pure (Qt Core): saved valuations, two of
# them compared, and the Excel sheet, whose formulas the spreadsheet screen's engine calculates.
fincept_add_test(tst_saved_valuation
    tst_saved_valuation.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/SavedValuation.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/ValuationWorkbook.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityValuationModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp")

# src/screens/equity_research/EquitySavedValuations with services/equity/ValuationLibrary — real
# widgets (offscreen); tests/saved_valuation_stubs shadows the database table and the research service.
fincept_add_test(tst_saved_valuations_panel
    tst_saved_valuations_panel.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/saved_valuation_stubs/services/equity/EquityResearchService.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquitySavedValuations.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquitySavedValuations.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/ValuationLibrary.h"
    "${PROJECT_SOURCE_DIR}/src/services/equity/ValuationLibrary.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/SavedValuation.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/ValuationWorkbook.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/ValuationWorkbook_Xlsx.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityValuationModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_saved_valuations_panel PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_saved_valuations_panel BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/saved_valuation_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_saved_valuations_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/equity_research/EquityStatementCompare — pure (Qt Core): two companies' statements side
# by side (periods paired by their ends, lines merged).
fincept_add_test(tst_equity_statement_compare
    tst_equity_statement_compare.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStatementCompare.cpp")

# src/screens/equity_research/EquityFinancialsCompare — the page itself (offscreen widgets);
# tests/fin_compare_stubs gives the exchange rate.
fincept_add_test(tst_equity_financials_compare
    tst_equity_financials_compare.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/fin_compare_stubs/services/markets/FxRateService.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFinancialsCompare.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFinancialsCompare.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/CatalogTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStatementCompare.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFinancialsCommon.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFinancialsAnalytics.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStatementModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_equity_financials_compare PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_equity_financials_compare BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/fin_compare_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_equity_financials_compare PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/equity_research/EquityReportSource + er_ui::report_table — what "Add to report" takes
# from a sub-tab (offscreen widgets; tests/report_source_stubs has the KPI tiles without charts).
fincept_add_test(tst_equity_report_source
    tst_equity_report_source.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/report_source_stubs/ui/widgets/KpiStrip.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityReportSource.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_equity_report_source PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_equity_report_source BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/report_source_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_equity_report_source PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/equity_research/EquityFilingReader — real widgets (offscreen); tests/filing_reader_stubs
# shadows the service that fetches the filings.
fincept_add_test(tst_filing_reader
    tst_filing_reader.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/filing_reader_stubs/services/equity/SecFilingsService.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFilingReader.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFilingReader.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_filing_reader PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_filing_reader BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/filing_reader_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_filing_reader PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/equity/FilingCompare.h — header-only: which earlier SEC filing one is compared with.
fincept_add_test(tst_filing_compare
    tst_filing_compare.cpp)

# src/services/screener/ScreenWatchRules.h — header-only: what changed in a watched saved screen
# and when it is run again, on the exchanges' own calendars.
fincept_add_test(tst_screen_watch_rules
    tst_screen_watch_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/screener/ScreenerMoney.h and src/screens/screener/ScreenerResultsModel — whose currency
# a screen's figures are in, and how a column in several is ranked.
fincept_add_test(tst_screener_money
    tst_screener_money.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/screener/ScreenerResultsModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/CatalogTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KeySortProxy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatWidgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/currency/CurrencyManager.h"
    "${PROJECT_SOURCE_DIR}/src/core/currency/CurrencyManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_screener_money PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_screener_money BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_screener_money PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/screener/ScreenerService — how old an answer may be; tests/screener_service_stubs
# shadows the Python runner, the event bus and the watchlists.
fincept_add_test(tst_screener_service
    tst_screener_service.cpp
    "${PROJECT_SOURCE_DIR}/src/services/screener/ScreenerService.h"
    "${PROJECT_SOURCE_DIR}/src/services/screener/ScreenerService.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_screener_service BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/screener_service_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/services/screener/ScreenWatchService — tests/screen_watch_stubs shadows the screener and the
# table, tests/news_rule_stubs the notification services.
fincept_add_test(tst_screen_watch_service
    tst_screen_watch_service.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/screen_watch_stubs/services/screener/ScreenerService.h"
    "${PROJECT_SOURCE_DIR}/src/services/screener/ScreenWatchService.h"
    "${PROJECT_SOURCE_DIR}/src/services/screener/ScreenWatchService.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_screen_watch_service BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/screen_watch_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs"
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/services/news/NewsRuleService — over the real hub; tests/news_rule_stubs shadows the
# database, the news, symbol and notification services (two of those headers are listed for AUTOMOC).
fincept_add_test(tst_news_rule_service
    tst_news_rule_service.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs/services/news/NewsMonitorService.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs/services/news/NewsSymbolDirectory.h"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsRuleService.h"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsRuleService.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/news/NewsTickerTagger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_news_rule_service PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_news_rule_service BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/news_rule_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/services/workflow/adapters/WorkflowDbPolicy.h (+ the SQL console guard it
# applies) — header-only, zero app sources. What the workflow Database node may run.
fincept_add_test(tst_workflow_db_policy
    tst_workflow_db_policy.cpp)

# src/services/workflow/adapters/TradingBridgeLogic.h — header-only, zero app sources. Which
# symbols are one instrument, what price a paper order may use, how a scale-in is cut up.
fincept_add_test(tst_workflow_bridge_logic
    tst_workflow_bridge_logic.cpp)

# src/services/workflow/OutputUnits.h and src/screens/node_editor/properties/ResultPresentation.h —
# header-only. What the workflow run log prints for each number of a node's output, and which line it
# draws above a list of rows. BacktestingTypes.h (the units of a backtest) names colours: Qt Gui.
fincept_add_test(tst_workflow_output_units
    tst_workflow_output_units.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")
target_link_libraries(tst_workflow_output_units PRIVATE Qt6::Gui)
target_compile_definitions(tst_workflow_output_units PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/workflow/nodes/PriceSeries.h — header-only, zero app sources. How many rows of a
# history make a trading day and a year, for the analytics nodes.
fincept_add_test(tst_workflow_price_series
    tst_workflow_price_series.cpp)

# src/services/workflow/nodes/OptionChainOutput.h — what the Options Chain node answers, on the
# recorded replies in tests/data/derivatives/.
fincept_add_test(tst_workflow_option_chain
    tst_workflow_option_chain.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# src/services/workflow/WorkflowGate — which data a connection carries, whether a node that
# moves money may act on it, what a size gate checks, and the wiring the editor warns about.
fincept_add_test(tst_workflow_gate
    tst_workflow_gate.cpp
    "${PROJECT_SOURCE_DIR}/src/services/workflow/WorkflowGate.cpp")

# src/services/connectors/ConnectorCatalog — connectors with worldwide data open on the user's own
# country; over the shipped catalogue, which is found from the source folder.
fincept_add_test(tst_connector_home
    tst_connector_home.cpp
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorCatalog.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorArgs.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
set_tests_properties(tst_connector_home PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")

# src/core/market/VenueRules — which orders an exchange takes and what a trade there costs: lots,
# price steps, daily limits, settlement, taxes and fees, against the exchanges' own examples.
fincept_add_test(tst_venue_rules
    tst_venue_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/VenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/workflow/ExchangeClock.h — whether an exchange is open, as the workflow nodes ask:
# every exchange they offer, holidays, lunch breaks, the next minute a schedule falls in a session.
fincept_add_test(tst_exchange_clock
    tst_exchange_clock.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/services/markets/ExchangeListingBook — the exchanges' own security lists: reading, folding, ranking.
fincept_add_test(tst_exchange_listings
    tst_exchange_listings.cpp
    "${PROJECT_SOURCE_DIR}/src/services/markets/ExchangeListingBook.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/VenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/core/i18n/MessageTexts: sentences of services and scripts, translated where they are shown.
fincept_add_test(tst_message_texts
    tst_message_texts.cpp
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp")

# src/services/equity/ExchangeFilings.h — reading the answers of scripts/exchange_filings.py.
fincept_add_test(tst_exchange_filings tst_exchange_filings.cpp)

# src/services/economics/CountryMacro — reading the answers of scripts/country_macro.py.
fincept_add_test(tst_country_macro
    tst_country_macro.cpp
    "${PROJECT_SOURCE_DIR}/src/services/economics/CountryMacro.cpp")

# src/services/workflow/WorkflowExecutor with scripted nodes: an order runs only when every gate
# in front of it let the data through. The suite defines its own NodeRegistry / AuditLogger
# members (the real ones pull in every service); AuditLogger.h includes a QtSql header.
fincept_add_test(tst_workflow_executor
    tst_workflow_executor.cpp
    "${PROJECT_SOURCE_DIR}/src/services/workflow/AuditLogger.h"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/WorkflowExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/WorkflowExecutor.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/WorkflowGate.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/ExpressionEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/Extensions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_workflow_executor PRIVATE Qt6::Sql)

# src/services/workflow/ExpressionEngine.{h,cpp} — lexer + recursive-descent AST
# parser/evaluator supporting ( ), !, + - * /, free function calls backed by
# Extensions, comparisons, && / ||, templates, and legacy path syntax.
fincept_add_test(tst_expression_engine
    tst_expression_engine.cpp
    "${PROJECT_SOURCE_DIR}/src/services/workflow/ExpressionEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/workflow/Extensions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")


# src/trading/instruments/InstrumentSearchSql.h — header-only, zero app sources.
# LIKE escaping and the indexed prefix range for the SQLite instrument search.
fincept_add_test(tst_instrument_search_sql
    tst_instrument_search_sql.cpp)

# src/services/agent_tasks — Chat Mode's run model (states, budgets, ids, JSON)
# and the cloud agent's SSE vocabulary mapped to run events. Leaf TUs (Qt Core only).
fincept_add_test(tst_agent_task_runs
    tst_agent_task_runs.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudSseMapping.cpp")

# src/services/agent_tasks — the multi-step executors (CloudPlanExecutor, plan
# parsing / prompts in RunPlanPrompts.h, LocalAgenticExecutor) driven by fake
# turns / a fake local engine through their seams (CloudTurnPort.h,
# LocalAgentPort.h). Both executor .cpp files are Qt Core only; their default
# (network / AgentService) constructors live in CloudTurnDriver.cpp and
# LocalAgentEngine.cpp, which are deliberately NOT listed. The Q_OBJECT headers
# are listed so AUTOMOC sees them.
fincept_add_test(tst_agent_task_executors
    tst_agent_task_executors.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/IRunExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudPlanExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/LocalAgenticExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudPlanExecutor.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/LocalAgenticExecutor.cpp")

# src/screens/chat_mode/RunViewLogic.h — header-only logic of Chat Mode's run views
# (tones, RUNS filter / order, run actions, activity pairing, composer prompt).
fincept_add_test(tst_chat_run_views
    tst_chat_run_views.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp")

# src/services/agent_tasks/ArtefactLogic.{h,cpp} (+ ReportHandoff.h's pure half) —
# run artefacts: markdown tables, CSV / Markdown / JSON forms, atomic writes,
# extraction from recorded runs, retention, tool-result shapes. Qt Core only.
fincept_add_test(tst_run_artefacts
    tst_run_artefacts.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/ArtefactLogic.cpp")

# src/services/agent_tasks/ScheduleLogic + RunTemplates — schedule occurrences
# across time zones / DST, missed runs, overlap, daily cap, relative dates, task
# templates, cost estimate and the working clock. Qt Core only.
fincept_add_test(tst_run_scheduling
    tst_run_scheduling.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/ScheduleLogic.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/RunTemplates.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_run_scheduling BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/screens/notes/NotesLogic.h — header-only, zero app sources. Tag / ticker
# lists, $CASHTAG extraction, search / views / sorting, templates and the
# Markdown export / import round trip behind the Notes screen.
fincept_add_test(tst_notes_logic
    tst_notes_logic.cpp)

# src/screens/notes/NotesBoardLogic.h (+ storage/repositories/NoteBoardTypes.h) —
# header-only, zero app sources. Board lanes / grouping / ordering, filters,
# manual order (ranks), drag-move rules, board JSON round trip, the v066
# migration's defaults for existing notes, command-field parsing.
fincept_add_test(tst_notes_board_logic
    tst_notes_board_logic.cpp)

# src/core/session/ScreenStatePolicy.h — header-only, zero app sources. Which
# stored copy of a panel's UI state a restore uses (newest wins) and the gate
# that keeps an older async write from landing on top of a newer one.
fincept_add_test(tst_screen_state_policy
    tst_screen_state_policy.cpp)

# src/ui/navigation/CommandMatch.h — header-only, zero app sources. How a
# command-bar query matches a screen (full titles with spaces, word prefixes).
fincept_add_test(tst_command_match
    tst_command_match.cpp)

# src/core/instrument — the symbol system's normaliser, venue / provider table and
# ranking (Qt Core only). All three read tests/data/symbol_vectors.json (located with
# QFINDTESTDATA next to the test sources; override with FINCEPT_SYMBOL_VECTORS), the
# vector file the backend's Python port of the normaliser runs too.
fincept_add_test(tst_symbol_input
    tst_symbol_input.cpp
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
fincept_add_test(tst_venue_symbols
    tst_venue_symbols.cpp
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
# src/screens/markets — the Markets screen's pure rules (MarketsLogic.h, header-only) and
# its column registry (MarketColumns.cpp): Qt Core + core::instrument only.
fincept_add_test(tst_markets_logic
    tst_markets_logic.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/markets/MarketColumns.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
# src/screens/code_editor — the notebook model (.ipynb read/write/migration, exports, outputs): Qt Core only.
fincept_add_test(tst_notebook_document
    tst_notebook_document.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/code_editor/NotebookDocument.cpp")
fincept_add_test(tst_instrument_rank
    tst_instrument_rank.cpp
    "${PROJECT_SOURCE_DIR}/src/core/instrument/InstrumentRank.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# The symbol system's local instrument index (WP2): migration v060, SymbolMasterRepository,
# the bundled seed and the async InstrumentIndex service, against temp-file SQLite
# databases (so this one suite links Qt Sql). Database / MigrationRunner / SqliteSupport /
# Logger are the storage layer the index runs on; v013 only provides ensure_news_fts(),
# which Database::open() calls (a no-op without the news tables). InstrumentIndex.h is
# listed so AUTOMOC sees its Q_OBJECT.
fincept_add_test(tst_symbol_master_repo
    tst_symbol_master_repo.cpp
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentIndex.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentIndex.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/SymbolSeed.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SymbolMasterRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v060_symbol_master.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/InstrumentRank.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
target_link_libraries(tst_symbol_master_repo PRIVATE Qt6::Sql)

# CustomIndexRepository::get_values: the most recent N levels, oldest first (it
# returned the oldest N), on a temp-file database through Database + migration v011;
# src/services/portfolio/PortfolioIndexLevel.h (header-only): the level of an index.
fincept_add_test(tst_custom_index_repo
    tst_custom_index_repo.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioLots.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/CustomIndexRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v011_custom_indices.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_custom_index_repo PRIVATE Qt6::Sql)

# Database transactions: a COMMIT that fails leaves nothing open behind it, on the main thread's
# connection and on a worker's, on a temp-file database.
fincept_add_test(tst_database_transactions
    tst_database_transactions.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_database_transactions PRIVATE Qt6::Sql)

# src/storage/LocalBackups — which copies of the database stay, what may be restored and how a restore
# at the next start goes, on temp-file databases with a two-version schema of the test's own.
fincept_add_test(tst_local_backups
    tst_local_backups.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/LocalBackups.h"
    "${PROJECT_SOURCE_DIR}/src/storage/LocalBackups.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SettingsRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/SyncOutbox.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sync/CloudSyncSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_local_backups PRIVATE Qt6::Sql Qt6::Concurrent)

# The symbol system's resolver service and backend-master sync (WP3): the REAL local index
# on a temp-file database (the storage list of tst_symbol_master_repo) plus fake backend /
# Yahoo sources, so no network and no Python. InstrumentResolverSources.cpp (HttpClient,
# PythonRunner) is deliberately NOT listed. Q_OBJECT headers listed for AUTOMOC.
fincept_add_test(tst_instrument_resolver
    tst_instrument_resolver.cpp
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolverIndex.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentSync.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentSync.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentIndex.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentIndex.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/SymbolSeed.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SymbolMasterRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v060_symbol_master.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/InstrumentRank.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
target_link_libraries(tst_instrument_resolver PRIVATE Qt6::Sql)

# The resolver's backend source: GET /symbols/search first, /market/search when it is not
# deployed (404, decided for the session) or failed (that request only), over a fake
# asynchronous HTTP function. InstrumentResolver.h listed for AUTOMOC.
fincept_add_test(tst_backend_symbol_search
    tst_backend_symbol_search.cpp
    "${PROJECT_SOURCE_DIR}/src/services/instruments/BackendSymbolSearch.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/InstrumentRank.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# The shared symbol picker (WP4): its keyboard model, row states, recents and sizes, as QTest
# key / mouse events against the real widget, with a private resolver over the in-memory seed.
# A widget test, so it links Qt Widgets and runs on the offscreen platform. The theme it draws
# with persists one setting through SettingsRepository; tests/stubs shadows that header with
# an in-memory map for THIS target only (the real repository needs the whole storage layer).
fincept_add_test(tst_symbol_search_box
    tst_symbol_search_box.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/symbol/SymbolSearchBox.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/symbol/SymbolSearchBox.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/symbol/SymbolPickerPopup.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.h"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/InstrumentResolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/instruments/SymbolSeed.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/InstrumentRank.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/Countries.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_symbol_search_box PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_symbol_search_box BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_symbol_search_box PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/harness — agent-harness detection over fake file systems
# (HarnessDetect.cpp), the adapters' command lines, launch spec, child
# environment and MCP registration forms, the stream parsers against the
# fixtures in data/harness/<id>/ (each with a .meta.json naming its source), and
# sign-in / model-list parsing. The adapters, parsers, detection, launch helpers
# and the coding_agents parsers / types / prompts they wrap are all Qt Core
# only; HarnessRegistry (settings, logger, processes) is NOT listed.
set(_fincept_harness_core_sources
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/AdapterSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/ClaudeAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/CodexAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/GrokAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/GeminiAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/CursorAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/CopilotAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/adapters/QwenAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/parsers/StreamParserSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/parsers/AcpUpdateParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/parsers/PlainTextParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/parsers/GeminiStreamParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/parsers/CursorStreamParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/coding_agents/AgentStreamParsers.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/coding_agents/CodingAgentTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/coding_agents/CodingAgentPrompts.cpp")
fincept_add_test(tst_harness_detect
    tst_harness_detect.cpp
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessDetect.cpp"
    ${_fincept_harness_core_sources})
fincept_add_test(tst_harness_commands
    tst_harness_commands.cpp
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessLaunch.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/ProcessTree.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/HostExec.cpp"
    ${_fincept_harness_core_sources})
fincept_add_test(tst_harness_parsers
    tst_harness_parsers.cpp
    ${_fincept_harness_core_sources})
fincept_add_test(tst_harness_auth_models
    tst_harness_auth_models.cpp
    ${_fincept_harness_core_sources})

# Terminal AI through a harness (WP6–WP8). All Qt Core only; nothing here runs a
# real CLI or model:
#   tst_model_router         — ModelRouter's rule + fallback decision and the
#                              eligibility rule (API-key auth only, consent,
#                              per-feature data switch), over hand-built states.
#   tst_harness_chat         — the per-call process runner against a FAKE CLI
#                              (the test re-runs itself with FINCEPT_FAKE_HARNESS
#                              and replays data/harness fixtures): stream mapping,
#                              cancel, timeouts, fallback before / after output,
#                              subscription session refused, process pool, chat argv.
#   tst_mcp_run_tokens       — run-scoped MCP tokens (header-only table); the
#                              live-server checks are in McpServerSelfTest.
#   tst_harness_arena_client — Alpha Arena harness client: schema, JSON extraction,
#                              result / timeout mapping (header-only logic).
#   tst_harness_run_executor — Chat Mode harness engine: event / plan mapping
#                              (header-only logic).
fincept_add_test(tst_model_router
    tst_model_router.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelRouter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessEligibility.cpp")
fincept_add_test(tst_harness_chat
    tst_harness_chat.cpp
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessChatRun.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessProcessPool.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessLaunch.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/ProcessTree.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/HostExec.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/harness/HarnessEligibility.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelRouter.cpp"
    ${_fincept_harness_core_sources})
fincept_add_test(tst_mcp_run_tokens
    tst_mcp_run_tokens.cpp)
# The external MCP server's protocol engine over a real loopback socket with a
# fake backend (handshake, errors, sessions, cancellation, deadlines, SSE,
# limits, shutdown, client profiles) and the stdio bridge script when Python is
# found (FINCEPT_TEST_PYTHON or PATH). Needs Qt Network (the engine is sockets).
fincept_add_test(tst_mcp_server_engine
    tst_mcp_server_engine.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/server/McpWire.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/McpClientProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/McpServerEngine.h"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/McpServerEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/McpServerSelfCheck.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/ApprovalPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/GeminiSchema.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS Network)
target_link_libraries(tst_mcp_server_engine PRIVATE Qt6::Network)
target_compile_definitions(tst_mcp_server_engine PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fincept_add_test(tst_harness_arena_client
    tst_harness_arena_client.cpp
    "${PROJECT_SOURCE_DIR}/src/services/alpha_arena/ArenaDecisionParser.cpp")
fincept_add_test(tst_harness_run_executor
    tst_harness_run_executor.cpp)

# Migration v061 (harness runs) and CodingAgentRepository on top of it: a v052-era
# file migrated through the real Database::open() path, old rows still load,
# an unknown harness id is kept verbatim, the new fields round-trip, v061 is
# idempotent and inspect() calls the result up to date. Temp-file + in-memory
# SQLite, so this one suite links Qt Sql (storage list as tst_symbol_master_repo;
# v013 only provides ensure_news_fts(), which Database::open() calls).
fincept_add_test(tst_harness_runs_repo
    tst_harness_runs_repo.cpp
    "${PROJECT_SOURCE_DIR}/src/services/coding_agents/CodingAgentRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/coding_agents/CodingAgentTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v052_coding_agents.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v061_harness_runs.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_harness_runs_repo PRIVATE Qt6::Sql)

# src/services/updater/UpdateManifest.cpp — the in-app updater's trust root:
# Ed25519 signature check of updates.json against the pinned key, strict
# version parsing / comparison and manifest parsing. Qt Core only; the
# signature check calls the orlp/ed25519 C library directly (the static
# fincept_ed25519 target the app already builds), not the wallet's
# Ed25519Verifier, which pulls in the Logger.
fincept_add_test(tst_update_manifest
    tst_update_manifest.cpp
    "${PROJECT_SOURCE_DIR}/src/services/updater/UpdateManifest.cpp")
target_link_libraries(tst_update_manifest PRIVATE fincept_ed25519)

# src/ui/widgets/AutoLoadPolicy + Requirements: the pure rules of the shared
# auto-load panes (staleness, input signatures, when a view auto-runs, the
# app-wide queue) and the requirement check over a fake environment. Both
# .cpp files are QtCore-only by design (the live environment and the widgets
# are in RequirementsLive.cpp / AutoLoadPane.cpp / AutoLoadGate.cpp).
fincept_add_test(tst_autoload_logic
    tst_autoload_logic.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp")

# src/ui/widgets/EmptyState.h: Spec equality (apply() of the spec already on screen is a no-op)
# and the remembered-spec rule it uses. Header-only — no EmptyState is built, no app sources;
# Qt6::Widgets only for the headers EmptyState.h includes.
fincept_add_test(tst_empty_state_spec
    tst_empty_state_spec.cpp)
target_link_libraries(tst_empty_state_spec PRIVATE Qt6::Widgets)

# ui::EmptyState keyboard order, offscreen: built unparented (before it joins a layout) with DETAILS,
# clickable detail rows, both actions and suggestion rows, then parented / shown / moved between
# windows — no "setTabOrder ... same window" warning, and the reading order holds. Real widget:
# the theme sources + SettingsRepository stub as tst_symbol_search_box.
fincept_add_test(tst_empty_state_tab_chain
    tst_empty_state_tab_chain.cpp
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_empty_state_tab_chain PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_empty_state_tab_chain BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_empty_state_tab_chain PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/ui/widgets/InputMemory.h: the pure rules of the shared input memory
# (input_memory_detail, header-inline, QtCore only); the signature comes from
# AutoLoadPolicy.cpp.
fincept_add_test(tst_input_memory
    tst_input_memory.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp")

# Economics results view, pure half (QtCore only; EconPanelBase runs it on a worker thread): column
# order and newest-first sort, stat cards (projections excluded, interleaved series without cards),
# sort by any column (blanks last), CSV text, and the min/max thinning of chart lines to the pixel
# width (first / last / every bucket extreme kept, zoom window at full resolution).
fincept_add_test(tst_econ_table_analysis
    tst_econ_table_analysis.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp")

# Answers of the central bank connectors (panels/CentralBankAnswer.h, header-inline, QtCore only): rows
# from every shape, plain names and units, the series the cards describe, the parts that failed.
fincept_add_test(tst_central_bank_answer
    tst_central_bank_answer.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp")

# China's statistics in words (panels/ChinaMacroAnswer.h) and the FRED Analytics groups as one table
# (panels/FredGroupAnswer.h), both header-inline: the column the cards describe, its unit, no relative
# change on top of a rate, no common axis for different units.
fincept_add_test(tst_china_macro_answer
    tst_china_macro_answer.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp")
fincept_add_test(tst_fred_group_answer
    tst_fred_group_answer.cpp)

# Rules without a home of their own suite: average speed of a fleet (FleetSpeed.h), which rows of a data
# source's table are one chart line (TableChart.h), which AkShare columns are moves (ResultColumns.h).
fincept_add_test(tst_macro_rules
    tst_macro_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/economics/panels/EconTableAnalysis.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp")

# src/services/relationship_map/RelationshipMapParse.{h,cpp} - Qt Core only: the relative-value verdict,
# open-market insider trades, returns of a share without a full year of prices.
fincept_add_test(tst_relmap_model
    tst_relmap_model.cpp
    "${PROJECT_SOURCE_DIR}/src/services/relationship_map/RelationshipMapParse.cpp")

# DBnomics answers into the model types: gaps, period order, labels, and where an outlook's projections
# start (by the edition or the day the data were fetched, not by today).
fincept_add_test(tst_dbnomics_decode
    tst_dbnomics_decode.cpp
    "${PROJECT_SOURCE_DIR}/src/services/dbnomics/DBnomicsDecode.cpp")
target_link_libraries(tst_dbnomics_decode PRIVATE Qt6::Gui) # DBnomicsModels.h holds a QColor

# Backtesting tab (QtCore only): the provider protocol (stderr progress lines, run outcome — a killed,
# cancelled or envelope-less process is never an empty success), the request the screen sends (exact provider
# keys, cost presets, fill timing, risk-free source, Monte Carlo / optimise / walk-forward settings, signature),
# and contract-v2 parsing with v1 fallbacks + the CSV / JSON export text, on the backend's real samples in
# tests/data/backtesting/ (copied from scripts/Analytics/backtesting/tests/data).
fincept_add_test(tst_backtest_protocol
    tst_backtest_protocol.cpp
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestRunProtocol.cpp")
# src/services/backtesting/BacktestBrokerData.h, bt_engine_bars() - inline: time stamps of a broker's bars.
fincept_add_test(tst_backtest_broker_bars
    tst_backtest_broker_bars.cpp)
fincept_add_test(tst_backtest_request
    tst_backtest_request.cpp
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestRequest.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
fincept_add_test(tst_backtest_result_model
    tst_backtest_result_model.cpp
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestResultModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/backtesting/BacktestExportText.cpp")

# src/ui/widgets/SensitivityGrid.h: the pure rules of the shared sensitivity grid (X2) — colour
# scale position (diverging around the base cell, sequential, direction), export text, axes.
fincept_add_test(tst_sensitivity_grid
    tst_sensitivity_grid.cpp)

# src/ui/charts/ChartRanges.h: the pure range rules of the painted charts (header-only, QtCore) —
# auto-range extent (FanChart fan + extra lines), time → bars for CandleChart::set_visible_range /
# add_band, the centred window for short spans and the candle view clamp.
fincept_add_test(tst_chart_ranges
    tst_chart_ranges.cpp)

# src/ui/charts/TsChartPanes.h: the pure pane rules of ui::TimeSeriesChart (header-only, QtCore) —
# slots of the shown panes, hide / remove refusal of the last shown pane, pane fallback, line width.
fincept_add_test(tst_ts_chart_panes
    tst_ts_chart_panes.cpp)

# src/ui/widgets/FlowLayoutGeometry.h: the pure geometry of ui::FlowLayout (header-only, QtCore) —
# wrapping, exact fit, clamping, skipped items, centred / right-to-left lines, vertical alignment.
fincept_add_test(tst_flow_layout
    tst_flow_layout.cpp)

# src/ui/widgets/FormGridMetrics.h (header-only, std only): compact-form field / span / form widths
# and the responsive inputs-beside-results breakpoint (Derivatives pricer).
fincept_add_test(tst_form_grid_metrics
    tst_form_grid_metrics.cpp)

# src/ui/widgets/KeySortProxy.cpp (QtCore only): typed sort keys (numbers, dates, collated strings),
# nulls and pinned rows last in both orders, text filter across chosen columns, host predicates.
fincept_add_test(tst_key_sort_proxy
    tst_key_sort_proxy.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KeySortProxy.cpp")

# Alternative Investments pure maths (header-only, QtCore): live-data prefill (Treasury yield at a
# maturity, nearest futures contract), private credit (yield, duration, expected loss, shocks) and
# allocation & liquidity (ladder, unfunded cover, denominator-effect stress).
fincept_add_test(tst_alt_live_math
    tst_alt_live_math.cpp)
fincept_add_test(tst_alt_credit_math
    tst_alt_credit_math.cpp)
fincept_add_test(tst_alt_allocation_math
    tst_alt_allocation_math.cpp)
# Due-diligence checklist templates: item ids unique and stable (saved statuses are keyed by id).
fincept_add_test(tst_alt_dd_templates
    tst_alt_dd_templates.cpp)
# M&A football field (src/screens/ma_analytics/MaFootballFieldMath.h, header-only): bridge from EV to
# per-share, LBO value band by interpolation, DCF grid range, rows that cannot be converted.
fincept_add_test(tst_ma_football_field
    tst_ma_football_field.cpp)

# src/screens/ma_analytics/MaResultFormat.cpp — units, chart columns and grid axes of M&A results.
fincept_add_test(tst_ma_result_format
    tst_ma_result_format.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/ma_analytics/MaResultFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# Derivatives tab maths (pure C++, std only): BSM Greeks to third order, Black-76, Bachelier,
# CRR binomial with discrete dividends, Barone-Adesi-Whaley, IV solvers, digitals, barriers,
# Asians, Kirk / Margrabe. Published reference values (Haug 2007, Hull) are cited in the test.
fincept_add_test(tst_deriv_pricing
    tst_deriv_pricing.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/ExoticPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# Derivatives analytics: SVI fit + arbitrage checks, strategy / scenario maths, par-curve
# bootstrap, and the chain / curve parsers on the recorded fixtures in tests/data/derivatives/.
fincept_add_test(tst_deriv_analytics
    tst_deriv_analytics.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/StrategyMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/ScenarioMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# src/services/options/ExchangeOptions — options and futures outside the US and India
# (scripts/derivatives/exchange_options.py): parsing, whose exchange a symbol belongs to, expiry times.
fincept_add_test(tst_exchange_options
    tst_exchange_options.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/ExchangeOptions.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# F&O chain: time to 15:30 IST of the expiry day, IV and Greeks of a whole chain, live ticks,
# the previous session's open interest, IV percentile (ChainMath, OptionExpiry.h, IvPercentile.h).
fincept_add_test(tst_option_chain_math
    tst_option_chain_math.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/ChainMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp")

# src/services/options/VolatilityMath.h: expected move, skew, IV rank, gamma of the open contracts.
fincept_add_test(tst_volatility_math
    tst_volatility_math.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/ChainMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp")

# Orders on Kalshi / Polymarket: accepted, refused or unknown, and nothing leaves while one is unknown.
fincept_add_test(tst_prediction_orders
    tst_prediction_orders.cpp
    "${PROJECT_SOURCE_DIR}/src/services/prediction/PredictionExchangeAdapter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/prediction/PredictionExchangeAdapter.h")

# src/services/prediction/MarketFigures.h: totals of a book, its middle, the likeliest question of an event.
fincept_add_test(tst_prediction_figures tst_prediction_figures.cpp)

# NSE's daily FII / DII figures and their sums over sessions.
fincept_add_test(tst_fii_dii tst_fii_dii.cpp)

# The sessions the dashboard's FII / DII tile shows and adds up.
fincept_add_test(tst_fii_dii_window tst_fii_dii_window.cpp)

# src/screens/dashboard/widgets/WorkingOrderPrice.h — the price a resting order waits for.
fincept_add_test(tst_working_order_price
    tst_working_order_price.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp")

# src/core/layout/PanelContents.h — which contents a layout gives its panels.
fincept_add_test(tst_panel_contents
    tst_panel_contents.cpp
    "${PROJECT_SOURCE_DIR}/src/core/layout/LayoutTypes.cpp")

# Whether a swap transaction built by a third party does what the user typed.
fincept_add_test(tst_swap_check
    tst_swap_check.cpp
    "${PROJECT_SOURCE_DIR}/src/services/wallet/SwapCheck.cpp")

# services/wallet/WalletWorth.h — pure: the one total of a wallet.
fincept_add_test(tst_wallet_worth
    tst_wallet_worth.cpp
    "${PROJECT_SOURCE_DIR}/src/services/wallet/WalletTypes.cpp")

# Local volatility, market width and implied dividends of an option chain (ChainSurfaces).
fincept_add_test(tst_chain_surfaces
    tst_chain_surfaces.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/ChainSurfaces.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# src/screens/surface_analytics/SurfaceScale.h — pure: colour scale, decimals and strike labels of the surfaces.
fincept_add_test(tst_surface_scale
    tst_surface_scale.cpp)

# F&O Builder: which chain row a leg is, payoff to the leg's own expiry, breakevens and bounds
# over all prices, probability of profit, position Greeks (StrategyAnalytics on StrategyMath).
fincept_add_test(tst_strategy_analytics
    tst_strategy_analytics.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/StrategyAnalytics.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/StrategyMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/ChainMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp")

# IV history: migration v073 (per expiry; wrong rows of v028's table deleted, twice in a row).
fincept_add_test(tst_iv_history
    tst_iv_history.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/ChainMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/IvHistoryRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v028_iv_history.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v073_iv_history_expiry.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_iv_history PRIVATE Qt6::Sql)

# Derivatives credit (D8): piecewise-constant hazard bootstrap of a CDS spread curve, risky
# annuity, upfront <-> running spread, CS01 / recovery01 / jump-to-default; Hull and O'Kane
# reference values recomputed independently (cited in the test).
fincept_add_test(tst_deriv_credit
    tst_deriv_credit.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/CreditMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# Derivatives position book (D7): migration v065 (applied twice; inspect() up to date on a
# temp file), DerivBookRepository on an in-memory database, the legs JSON codec and the book
# valuation / aggregation (BookMath) on the recorded chain and curve fixtures. Links Qt Sql
# (storage list as tst_harness_runs_repo minus Database.cpp: the repository takes a connection).
fincept_add_test(tst_deriv_book
    tst_deriv_book.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/BookMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/DerivBookRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v065_deriv_book.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_deriv_book PRIVATE Qt6::Sql)

# What the accounts hold in the derivatives book: HeldMapping.h (rows to positions, when a contract ends) and
# BookMath on the accounts' own prices, moved prices and the payoff of an underlying.
fincept_add_test(tst_held_contracts
    tst_held_contracts.cpp
    "${PROJECT_SOURCE_DIR}/src/services/options/BookMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/DerivMarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/VolSurface.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/RatesMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionModels.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/options/OptionPricing.cpp")

# Report Builder core (all header-only, Qt Core): block builders from a send-to-report
# payload, data bindings and their JSON round trip (old .fincept files / `reports` rows
# still load), the incremental layout planner, the export chunking rules and the
# library's document operations (rename, duplicate, the closed-report append queue).
fincept_add_test(tst_report_builder_core
    tst_report_builder_core.cpp)

# Report Builder renderer: in-place replace / insert / remove of a block inside a section
# document equals a full rebuild (the page view's incremental re-layout), around tables,
# lists and stats blocks; long sections paginate per page setup; the cover page, numbered
# headings, {{variables}} (marked on screen only), formatted tables and charts as fixed-size
# text objects. Needs Qt Gui (text layout; charts are painted with QPainter — no QtCharts);
# AppPaths comes from a two-function stub.
fincept_add_test(tst_report_renderer
    tst_report_renderer.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/report_builder/ReportRenderer.h"
    "${PROJECT_SOURCE_DIR}/src/screens/report_builder/ReportRenderer.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/report_builder/ReportChartObject.h"
    "${PROJECT_SOURCE_DIR}/src/screens/report_builder/ReportChartObject.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportChartCache.h"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportChartCache.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportChartRenderer.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportAssets.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartAxisTicks.cpp"
    report_stubs/AppPathsStub.cpp)
target_link_libraries(tst_report_renderer PRIVATE Qt6::Widgets)
set_tests_properties(tst_report_renderer PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Report Builder second stage, pure core (header-only, Qt Core): formatted tables (column
# formats, totals, colour scales, JSON round trips, old tables unchanged), {{variables}} and
# the numbered outline, scheduled-regeneration maths (due / missed / on start), stale-save
# revisions, document JSON compatibility, chart specs.
fincept_add_test(tst_report_builder_features
    tst_report_builder_features.cpp)

# src/services/report_builder/ReportExportMarks.h — header-only, pure (Qt Core): watermark,
# confidentiality line, header and footer in the web page and Markdown exports.
fincept_add_test(tst_report_export_marks
    tst_report_export_marks.cpp)
# ReportTheme / QColor live in Qt Gui.
target_link_libraries(tst_report_export_marks PRIVATE Qt6::Gui)

# src/services/report_builder/ReportMarketTime.h — header-only, pure (Qt Core): the trading day
# and time of a report's price bars, and when a price block is out of date (market hours).
fincept_add_test(tst_report_market_time
    tst_report_market_time.cpp
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp")

# Report Builder "Economic calendar" source (services/report_builder/ReportEconCalendar.h): the
# recipe and its {{date}} / period variables, recorded data_economic_calendar connector envelopes
# (no network, no Python), the per-day call plan, table / list / empty / failed states, and the
# Weekly Market Wrap template. Qt Core only.
fincept_add_test(tst_report_econ_calendar
    tst_report_econ_calendar.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/SourceError.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorEnvelope.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportBuilderTemplates.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_report_econ_calendar BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# Report Builder worker-thread exports: ZIP writer, .odt writer, Markdown writer (Qt Core + zlib).
fincept_add_test(tst_report_export_formats
    tst_report_export_formats.cpp
    "${PROJECT_SOURCE_DIR}/src/core/report/ReportZipWriter.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/report/ReportOdtWriter.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/report/ReportMarkdownWriter.cpp")
if(WIN32)
    target_link_libraries(tst_report_export_formats PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_report_export_formats PRIVATE ZLIB::ZLIB)
endif()

# src/services/report_builder/ReportDocxWriter — the Word export (Qt Gui for its Markdown reader): every
# part well-formed and in the order of Word's schema, marks on every page, lists, links, pictures.
fincept_add_test(tst_report_docx
    tst_report_docx.cpp
    "${PROJECT_SOURCE_DIR}/src/core/report/ReportZipWriter.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportDocxWriter.cpp")
target_link_libraries(tst_report_docx PRIVATE Qt6::Gui)
if(WIN32)
    target_link_libraries(tst_report_docx PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_report_docx PRIVATE ZLIB::ZLIB)
endif()
set_tests_properties(tst_report_docx PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/report_builder/ReportWorkbook — the Excel export as cells (Qt Gui for its Markdown reader):
# numbers with their formats, a sheet for every table and chart. SheetNames.h: Excel's rules.
fincept_add_test(tst_report_workbook
    tst_report_workbook.cpp
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportWorkbook.cpp")
target_link_libraries(tst_report_workbook PRIVATE Qt6::Gui)
set_tests_properties(tst_report_workbook PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/excel/CsvText — pure: the spreadsheet's .csv reader and writer (unchanged records keep
# their exact bytes). src/screens/excel/SafeFileWrite — replacing a document all or nothing.
fincept_add_test(tst_csv_text
    tst_csv_text.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/excel/CsvText.cpp")
fincept_add_test(tst_safe_file_write
    tst_safe_file_write.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SafeFileWrite.cpp")

# src/screens/excel/FormulaEngine — dates in formulas, against Excel's own results.
fincept_add_test(tst_formula_engine
    tst_formula_engine.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp")

# src/services/equity/TechnicalIndicators — RSI and on-balance volume from their definitions.
fincept_add_test(tst_technical_indicators
    tst_technical_indicators.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/TechnicalIndicators.cpp")

# src/screens/excel/Xlsx*.{h,cpp} — pure (Qt Core + zlib): the spreadsheet's workbook reader and
# its in-place writer, which changes single cells and leaves every other byte of the file alone.
fincept_add_test(tst_xlsx_file
    tst_xlsx_file.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormula.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxPatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxReader.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxSheetXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxZip.cpp")
if(WIN32)
    target_link_libraries(tst_xlsx_file PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_xlsx_file PRIVATE ZLIB::ZLIB)
endif()

# src/screens/excel/SpreadsheetFile, SheetRecovery, FilePlaces — pure (Qt Core + zlib): opening a
# spreadsheet, what a save would write and leave out, and its recovery copy.
fincept_add_test(tst_spreadsheet_file
    tst_spreadsheet_file.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/excel/CsvText.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SheetRecovery.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SpreadsheetFile.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormula.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxPatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxReader.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxSheetXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxZip.cpp")
if(WIN32)
    target_link_libraries(tst_spreadsheet_file PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_spreadsheet_file PRIVATE ZLIB::ZLIB)
endif()

# The spreadsheet itself: the grid's undo, and the screen's saving, closing and recovery with real
# widgets, dialogs and files. tests/stubs/spreadsheet shadows the state database, the File Manager,
# the app folders and the search box for this target only.
fincept_add_test(tst_spreadsheet_screen
    tst_spreadsheet_screen.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/common/RecoveryDialog.h"
    "${PROJECT_SOURCE_DIR}/src/screens/common/RecoveryDialog.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/common/RecoveryStore.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/ExcelScreen.h"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/ExcelScreen.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/ExcelScreen_Files.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SpreadsheetWidget.h"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SpreadsheetWidget.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/CsvText.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SafeFileWrite.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SheetRecovery.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SpreadsheetFile.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormula.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxPatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxReader.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxSheetXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxZip.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_spreadsheet_screen PRIVATE Qt6::Widgets Qt6::Concurrent)
if(WIN32)
    target_link_libraries(tst_spreadsheet_screen PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_spreadsheet_screen PRIVATE ZLIB::ZLIB)
endif()
target_include_directories(tst_spreadsheet_screen BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/spreadsheet" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_spreadsheet_screen PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/common/RecoveryStore.{h,cpp} — pure: copies of documents with unsaved changes.
fincept_add_test(tst_recovery_store
    tst_recovery_store.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/common/RecoveryStore.cpp")

# src/screens/dashboard/canvas/GridLayoutCodec.{h,cpp} — pure: a dashboard layout as text and back.
fincept_add_test(tst_grid_layout_codec
    tst_grid_layout_codec.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/dashboard/canvas/GridLayoutCodec.cpp")

# What a dashboard starts with, stores and refuses to store, and its named layouts.
# tests/stubs/dashboard shadows the parts around the grid, the hub and the settings table.
fincept_add_test(tst_dashboard_screen
    tst_dashboard_screen.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/dashboard/DashboardParts.h"
    "${PROJECT_SOURCE_DIR}/src/screens/dashboard/DashboardScreen.h"
    "${PROJECT_SOURCE_DIR}/src/screens/dashboard/DashboardScreen.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/dashboard/canvas/GridLayoutCodec.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/NotificationService.h"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/NotificationService.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_dashboard_screen PRIVATE Qt6::Widgets)
target_include_directories(tst_dashboard_screen BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/dashboard" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_dashboard_screen PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# A set of market panels as JSON and as the settings row (tests/stubs/markets_store shadows the
# settings table and the built-in symbol lists).
fincept_add_test(tst_market_panel_store
    tst_market_panel_store.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/markets/MarketPanelStore.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/markets/MarketColumns.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/Countries.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_market_panel_store BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/markets_store")

# src/ui/formatting/FormatSettingsPanel, its time zone and clock (offscreen).
fincept_add_test(tst_format_settings_panel
    tst_format_settings_panel.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettingsPanel.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettingsPanel.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyOverrideModel.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyOverrideModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatWidgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_format_settings_panel PRIVATE Qt6::Widgets)
target_include_directories(tst_format_settings_panel BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_format_settings_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/settings/PythonEnvSection: the state it shows and when its buttons may be used, over
# the setup manager of tests/stubs/python_env (offscreen; the test program plays uv).
fincept_add_test(tst_python_env_section
    tst_python_env_section.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/python_env/python/PythonSetupManager.h"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/settings/PythonEnvSection.h"
    "${PROJECT_SOURCE_DIR}/src/screens/settings/PythonEnvSection.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_python_env_section PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_python_env_section BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/python_env" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_python_env_section PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/ui/charts/ChartDrawings.{h,cpp} — pure: saved chart drawings on other bars, a change on one
# chart against the saved set, the zone and decimals of the trading chart's axes.
fincept_add_test(tst_chart_drawings
    tst_chart_drawings.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartDrawings.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# src/ui/charts/ChartIndicators.{h,cpp} — pure: the VWAP of a session and its bands.
fincept_add_test(tst_chart_indicators
    tst_chart_indicators.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartIndicators.cpp")

# src/ui/charts/ChartDrawingStore — the drawings of an instrument over a restart, over the settings
# table of tests/stubs/markets_store.
fincept_add_test(tst_chart_drawing_store
    tst_chart_drawing_store.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartDrawingStore.h"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartDrawingStore.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartDrawings.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/SymbolInput.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/instrument/VenueSymbols.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")
target_include_directories(tst_chart_drawing_store BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/markets_store")

# resources/charts/klinechart.html and its chart library in a JavaScript engine, without a browser
# (tests/stubs/chart_page/browser.js). Qt Qml comes with every Qt installation; without it the page
# is not tested.
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS Qml)
if(Qt6Qml_FOUND)
    fincept_add_test(tst_chart_page
        tst_chart_page.cpp)
    target_link_libraries(tst_chart_page PRIVATE Qt6::Qml)
    target_compile_definitions(tst_chart_page PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
endif()

# src/ui/notifications/PopupQueue.h — pure: which pop-up messages show, wait and leave, and where.
fincept_add_test(tst_popup_queue
    tst_popup_queue.cpp)

# What the user sees of a notification: pop-ups, the bell of the status bar and its list, over the
# real notification history. tests/stubs/notifications_ui shadows the main window, the lock and the
# language manager.
fincept_add_test(tst_notifications_ui
    tst_notifications_ui.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/notifications_ui/app/WindowFrame.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/notifications_ui/core/i18n/LanguageManager.h"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/window/WindowRegistry.h"
    "${PROJECT_SOURCE_DIR}/src/core/window/WindowRegistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/notifications/NotificationService.h"
    "${PROJECT_SOURCE_DIR}/src/services/notifications/NotificationOutbox.h"
    "${PROJECT_SOURCE_DIR}/src/services/notifications/NotificationOutbox.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/DesktopNotifier.h"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/DesktopNotifier.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/NotificationService.h"
    "${PROJECT_SOURCE_DIR}/src/ui/notifications/NotificationService.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifBell.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifBell.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifPanel.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifPanel.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifToast.h"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/NotifToast.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_notifications_ui PRIVATE Qt6::Widgets)
target_include_directories(tst_notifications_ui BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs/notifications_ui" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_notifications_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/services/report_builder/ReportChartRenderer — Report Builder charts drawn with QPainter
# (QImage / PNG / vector PDF) from core/report/ReportChartSpec.h: axis ranges, tick maths,
# series / legend, bins, dual axis, deterministic pixels and cache keys. Qt Gui; offscreen.
fincept_add_test(tst_report_chart
    tst_report_chart.cpp
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportChartRenderer.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartAxisTicks.cpp")
target_link_libraries(tst_report_chart PRIVATE Qt6::Gui)
set_tests_properties(tst_report_chart PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Report Builder AI drafting (RB-7): facts from data blocks, the prompt, the invented-number
# check, the paragraph diff / partial accept, and the proposal session over a FAKE model
# backend (nothing reaches LlmService). Logger linked as tst_logger does.
fincept_add_test(tst_report_ai_draft
    tst_report_ai_draft.cpp
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportAiSession.h"
    "${PROJECT_SOURCE_DIR}/src/services/report_builder/ReportAiSession.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# The `report` MCP core tool's handlers over a fake backend: reads answer at once, every
# write asks for approval with an exact description and changes nothing when refused,
# arguments are validated, results capped. Widgets only for the approval request header.
fincept_add_test(tst_report_tool
    tst_report_tool.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/core/ReportTool.cpp")
target_link_libraries(tst_report_tool PRIVATE Qt6::Widgets)

# The `python` MCP tool's run policy (src/mcp/core/PythonScriptPolicy.cpp): orders ask as kind order,
# LIVE, naming the venue the script sends them straight to; other asking scripts are kind code; a
# PAPER run refuses both; credentials never reach the approval dialog. QtCore only.
fincept_add_test(tst_python_script_policy
    tst_python_script_policy.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/core/PythonScriptPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/ApprovalPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# The ui_* MCP tool catalogue (schemas, descriptions, byte budgets, strict-client rules) and the
# argument validator every tool call goes through. QtCore only.
fincept_add_test(tst_mcp_ui_catalog
    tst_mcp_ui_catalog.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/core/CoreToolCatalog.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/SchemaValidator.cpp")

# The MCP UI engine (src/mcp/core/Ui*.cpp) on real widgets, offscreen; the terminal is replaced by
# tests/stubs/mcp_ui_host_fake.cpp (UiHost.h + the approval prompt). Refs, editors, tables, batches,
# waits, modal dialogs, approvals / the one-order-step rule, secrets, snapshots, budgets, error codes.
fincept_add_test(tst_mcp_ui_engine
    tst_mcp_ui_engine.cpp
    stubs/mcp_ui_host_fake.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiRefs.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiItemViews.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiWeb.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiObserve.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiAct.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/server/ApprovalPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiActTarget.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiActEdit.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiActRisk.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiActWeb.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiActDiff.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiRisk.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/ResultStore.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/agent/AgentActionScope.cpp")
# UiWeb.cpp drives QWebEngineView pages, so the engine suite needs WebEngine too.
target_link_libraries(tst_mcp_ui_engine PRIVATE Qt6::Widgets Qt6::Charts Qt6::Concurrent
    Qt6::WebEngineCore Qt6::WebEngineWidgets)
set_tests_properties(tst_mcp_ui_engine PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/mcp/core/ScreenReadout.cpp — a screen as text for the chat: the engine's walk over the fake host.
fincept_add_test(tst_screen_readout
    tst_screen_readout.cpp
    stubs/mcp_ui_host_fake.cpp
    "${PROJECT_SOURCE_DIR}/src/mcp/core/ScreenReadout.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiModel.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiRefs.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiItemViews.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/core/UiWeb.cpp"
    "${PROJECT_SOURCE_DIR}/src/mcp/ResultStore.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_screen_readout PRIVATE Qt6::Widgets Qt6::Charts Qt6::WebEngineCore Qt6::WebEngineWidgets)
set_tests_properties(tst_screen_readout PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Data Sources / Data Mapping v2: the tabular model, the connector envelope (fincept_connector.py
# contract), the text-format parsers and error classes; the mapping engine (casts, dates, periods,
# per-cell errors, legacy conversion); per-type driver plans, post-processing and AWS SigV4. QtCore only.
fincept_add_test(tst_data_sources_core
    tst_data_sources_core.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/SourceError.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TableParsers.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorEnvelope.cpp")
fincept_add_test(tst_data_mapping_engine
    tst_data_mapping_engine.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/SourceError.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TableParsers.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_mapping/MappingSpec.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_mapping/MappingEngine.cpp")
fincept_add_test(tst_data_source_drivers
    tst_data_source_drivers.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TabularData.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/SourceError.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/TableParsers.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/ConnectionProfiles.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/RequestSigning.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/ConnectorRegistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/RelationalDatabases.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/NoSqlDatabases.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/TimeSeriesDatabases.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/FileSources.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/ApiStreaming.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/CloudStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/MarketData.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/SearchWarehouse.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/AlternativeData.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/data_sources/connectors/OpenBanking.cpp")
# Catalogue connector input forms: args hints / typed params -> fields -> argument lists. QtCore only.
fincept_add_test(tst_connector_args
    tst_connector_args.cpp
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorArgs.cpp")
# Connection export / import file: secrets left out or encrypted with a passphrase (PBKDF2 +
# AES-256-GCM), wrong passphrase and tampering rejected, version-1 files read.
fincept_add_test(tst_connection_transfer
    tst_connection_transfer.cpp
    "${PROJECT_SOURCE_DIR}/src/services/data_sources/ConnectionTransfer.cpp")
target_link_libraries(tst_connection_transfer PRIVATE OpenSSL::Crypto)

# ── Core hardening (privacy, SQL logging, secure storage, keys, dock state) ──

# src/core/privacy/LogRedact.h — forwarders to the logger's redaction, which
# Logger.cpp defines.
fincept_add_test(tst_log_redact
    tst_log_redact.cpp
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# src/app/DockStateFilter.h — header-only, zero app sources.
fincept_add_test(tst_dock_state_filter
    tst_dock_state_filter.cpp)
# src/app/DockInstanceGuard.h — header-only, zero app sources: one screen per dock
# id (build / join / defer, which duplicate survives, nav.switch_screen payload).
fincept_add_test(tst_dock_instance_guard
    tst_dock_instance_guard.cpp)

# db::statement_summary (the statement name Database writes into failure /
# slow-query log lines): SqliteSupport.cpp + the logger it logs through.
fincept_add_test(tst_sql_statement_summary
    tst_sql_statement_summary.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_sql_statement_summary PRIVATE Qt6::Sql)

# SecureStorage facade over a FAKE backend + the wrapped-key rule. The test
# supplies make_default_secret_backend(): SecureStorageSqlite.cpp (SQLite,
# OpenSSL, DPAPI) is deliberately not listed.
fincept_add_test(tst_secure_storage
    tst_secure_storage.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# src/storage/secure/SecretMigration.h (write -> read back -> compare -> only then
# delete the old copy; every branch) + SecureStorage::store_verified over a FAKE backend.
fincept_add_test(tst_secret_migration
    tst_secret_migration.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# Callers of SecureStorage::read() over the same fake backend: connector key
# presence (Unreadable, never "missing"), the Data Sources -> env-key bridge (no
# write over an unreadable slot), ui::check_requirements ("Could not read secure
# storage — RETRY") and the MCP server's bearer-token rule (McpTokenPolicy.h,
# header-only: never re-minted after a failed read).
fincept_add_test(tst_secure_read_callers
    tst_secure_read_callers.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorCatalog.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorArgs.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/connectors/ConnectorCredentialBridge.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp")

# Call sites that must not treat a secure-storage read ERROR as "missing":
# the prediction credential store over the same fake backend.
fincept_add_test(tst_secure_read_sites
    tst_secure_read_sites.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/prediction/PredictionCredentialStore.cpp")

# PinManager over the fake SecureStorage backend (the test also stubs
# SecurityAuditLog). PinManager derives keys with OpenSSL's PBKDF2 and falls back
# to QPasswordDigestor (Qt Network); PinManager.h listed for AUTOMOC.
fincept_add_test(tst_pin_manager_storage
    tst_pin_manager_storage.cpp
    "${PROJECT_SOURCE_DIR}/src/auth/PinManager.h"
    "${PROJECT_SOURCE_DIR}/src/auth/PinManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/secure/SecureStorage.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_pin_manager_storage PRIVATE Qt6::Concurrent Qt6::Network OpenSSL::Crypto)

# src/core/process/ProcessTree — a real child tree (the test re-runs itself as
# the child and grandchild): kill_tree reaches the grandchild, release_tree
# leaves it running, a deleted QProcess reaps it (Windows kill-on-close).
fincept_add_test(tst_process_tree
    tst_process_tree.cpp
    "${PROJECT_SOURCE_DIR}/src/core/process/ProcessTree.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/HostExec.cpp")

# src/python/PythonRunner.h, namespace stream_detail (header-inline, QtCore only): which
# channel reaches the stream callback (RunOptions::stream_stdout) and the line splitter.
# No app sources: PythonRunner.cpp itself is deliberately NOT linked.
fincept_add_test(tst_python_stream_lines
    tst_python_stream_lines.cpp)

# src/python/PythonRunLanes.h (header-only) — long Python runs leave a slot to the short ones.
fincept_add_test(tst_python_run_lanes
    tst_python_run_lanes.cpp)

# src/python/PythonRunner with real processes: the test re-runs itself as the interpreter, and
# tests/runner_stubs shadows the setup manager (its header is listed for AUTOMOC), the credential
# store, the yfinance daemon and the usage reporter. Slots, lanes, cancel, start failure, quit.
fincept_add_test(tst_python_runner
    tst_python_runner.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/runner_stubs/python/PythonSetupManager.h"
    "${PROJECT_SOURCE_DIR}/src/python/PythonRunner.h"
    "${PROJECT_SOURCE_DIR}/src/python/PythonRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/ProcessTree.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/HostExec.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_python_runner PRIVATE Qt6::Concurrent)
target_include_directories(tst_python_runner BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runner_stubs")
target_compile_definitions(tst_python_runner PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/python/PythonSetupManager_Repair.cpp — checking and renewing the installed Python
# environments, with the real installer pipeline. Copies of the test itself play `uv` and the
# interpreters, in a data folder per test; nothing is downloaded. tests/repair_stubs replaces the
# data folder, the toasts and the usage reporter.
fincept_add_test(tst_python_env_repair
    tst_python_env_repair.cpp
    "${PROJECT_SOURCE_DIR}/src/python/PythonSetupManager.h"
    "${PROJECT_SOURCE_DIR}/src/python/PythonSetupManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/python/PythonSetupManager_Repair.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/net/ProxyConfig.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/ProxyConfig.cpp"
    "${PROJECT_SOURCE_DIR}/src/python/PythonEnvRepair.cpp"
    "${PROJECT_SOURCE_DIR}/src/python/PythonEnvRelocation.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/ProcessTree.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/process/HostExec.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_python_env_repair PRIVATE Qt6::Concurrent Qt6::Network)
target_include_directories(tst_python_env_repair BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/repair_stubs")

# src/ui/theme/FontSizeText.h — font sizes written with the clamped-offset
# marker and rewritten across base sizes (9→24→9, 24→9→24, any chain), plus Qt's
# own stylesheet / HTML parsers reading the marker as whitespace (offscreen).
fincept_add_test(tst_font_size_text
    tst_font_size_text.cpp)
target_link_libraries(tst_font_size_text PRIVATE Qt6::Widgets)
set_tests_properties(tst_font_size_text PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/ui/navigation/KeyRouting — the routing rule and the application router
# against real QShortcut / QAction / widgets (offscreen platform).
fincept_add_test(tst_key_routing
    tst_key_routing.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/navigation/KeyRouting.cpp")
target_link_libraries(tst_key_routing PRIVATE Qt6::Widgets)
set_tests_properties(tst_key_routing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/core/logging — the logger core (Logger.cpp is the whole unit; LogFields.h,
# LogRedact.h are its headers): fields, redaction, repeat suppression, rate limits,
# transitions, the audit sink, the bounded queue, retention and level overrides.
fincept_add_test(tst_logger
    tst_logger.cpp
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# Edition co-existence (community edition beside the separate private build).
# src/core/config/EditionIdentity.h + EditionNames.h — header-only: every derived
# name differs from the private build's, single-instance sockets are per edition
# and per OS user, temp / screenshot names escape the private uninstaller's sweeps.
fincept_add_test(tst_edition_identity
    tst_edition_identity.cpp)
# The same values the app is built with (CMakeLists.txt "Edition identity").
target_compile_definitions(tst_edition_identity PRIVATE
    FINCEPT_EDITION_ID="${FINCEPT_EDITION_ID}"
    FINCEPT_EDITION_DATA_DIR_NAME="${FINCEPT_EDITION_DATA_DIR_NAME}"
    FINCEPT_EDITION_SETTINGS_ORG="${FINCEPT_EDITION_SETTINGS_ORG}"
    FINCEPT_EDITION_SETTINGS_APP="${FINCEPT_EDITION_SETTINGS_APP}"
    FINCEPT_EDITION_DESKTOP_ID="${FINCEPT_EDITION_DESKTOP_ID}"
    FINCEPT_EDITION_FLATPAK_ID="${FINCEPT_EDITION_FLATPAK_ID}"
    FINCEPT_EDITION_BUNDLE_ID="${FINCEPT_EDITION_BUNDLE_ID}"
    FINCEPT_EDITION_LINUX_PACKAGE="${FINCEPT_EDITION_LINUX_PACKAGE}"
    FINCEPT_EDITION_LINUX_PREFIX="${FINCEPT_EDITION_LINUX_PREFIX}"
    FINCEPT_EDITION_TEMP_PREFIX="${FINCEPT_EDITION_TEMP_PREFIX}"
    FINCEPT_EDITION_MCP_SERVER_NAME="${FINCEPT_EDITION_MCP_SERVER_NAME}")
# src/app/EditionRootDecision — whether the com.fincept.terminal folder may be
# adopted, on fake folder trees (fingerprints, links, databases, read-only).
fincept_add_test(tst_edition_root_decision
    tst_edition_root_decision.cpp
    "${PROJECT_SOURCE_DIR}/src/app/EditionRootDecision.cpp")
# Source scan: no new literal of a name shared with the private build in src/ or
# scripts/ (allow-list inside the test).
fincept_add_test(tst_edition_source_guard
    tst_edition_source_guard.cpp)
target_compile_definitions(tst_edition_source_guard PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# Source guard: every order / money / account control stays marked for AI agents
# (fincept_agent_risk — src/core/agent/AgentRiskMarkers.h). Pinned by file + expression + kind.
fincept_add_test(tst_agent_risk_marker_guard
    tst_agent_risk_marker_guard.cpp)
target_compile_definitions(tst_agent_risk_marker_guard PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/network/http/HttpOffThread.h — header-only, QtCore only: HttpClient's large-body
# path (get_large / post_large). Parse classification as get() reports it, the parse off
# the calling thread, delivery on the context's thread, none once the context is gone.
fincept_add_test(tst_http_off_thread
    tst_http_off_thread.cpp)

# src/network/http/HttpClient.{h,cpp} — the opt-in forms of the write verbs, end to end on a
# loopback socket (no outside network): put_large / patch_large / del_large send what the
# plain verb sends and answer what it answers, on the context's thread, never once the
# context is gone; post_raw / put_raw / patch_raw / del_raw hand a 2xx body over as it
# arrived ("ok", 204 empty); the 401 session re-send and the auth / credit / IP-block
# signals. HttpClient's two telemetry calls (ClientInfo, UsageReporter) are stubbed in the
# test. Needs Qt Network.
fincept_add_test(tst_http_client_forms
    tst_http_client_forms.cpp
    "${PROJECT_SOURCE_DIR}/src/network/http/HttpClient.h"
    "${PROJECT_SOURCE_DIR}/src/network/http/HttpClient.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS Network)
target_link_libraries(tst_http_client_forms PRIVATE Qt6::Network)

# src/network/http/FreshConnections.h — header-only: new connections after an outage or a sleep,
# while requests under way still end. Loopback only.
fincept_add_test(tst_fresh_connections
    tst_fresh_connections.cpp
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp")
target_link_libraries(tst_fresh_connections PRIVATE Qt6::Network)

# src/network/websocket/WsReconnectPolicy.h — header-only, pure (Qt Core): the waits between
# the attempts to re-open a dropped socket, and which handshake refusals end them.
fincept_add_test(tst_ws_reconnect_policy
    tst_ws_reconnect_policy.cpp)

# src/network/websocket/WebSocketClient.{h,cpp} against a loopback server that refuses, hangs
# up, never answers or dies silently (no outside network). Needs Qt WebSockets, which the app
# treats as optional too.
if(Qt6WebSockets_FOUND)
    fincept_add_test(tst_websocket_client
        tst_websocket_client.cpp
        "${PROJECT_SOURCE_DIR}/src/network/websocket/WebSocketClient.h"
        "${PROJECT_SOURCE_DIR}/src/network/websocket/WebSocketClient.cpp"
        "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
        "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp"
        "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
    target_link_libraries(tst_websocket_client PRIVATE Qt6::Network Qt6::WebSockets)
    target_compile_definitions(tst_websocket_client PRIVATE HAS_QT_WEBSOCKETS)
endif()

# src/core/crash/CrashHandler — the test runs itself again to crash for real, and reads what is left.
fincept_add_test(tst_crash_handler
    tst_crash_handler.cpp
    "${PROJECT_SOURCE_DIR}/src/core/crash/CrashHandler.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# src/core/diagnostics/DiagnosticsBundle — what goes into a support file and, above all, what does not
# (Qt Core + zlib).
fincept_add_test(tst_diagnostics_bundle
    tst_diagnostics_bundle.cpp
    "${PROJECT_SOURCE_DIR}/src/core/diagnostics/DiagnosticsBundle.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/report/ReportZipWriter.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
if(WIN32)
    target_link_libraries(tst_diagnostics_bundle PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_diagnostics_bundle PRIVATE ZLIB::ZLIB)
endif()

# src/core/net/ProxyConfig — the way to the internet: a local server plays the proxy for Qt's requests
# and WebSockets, and a copy of the test looks at the environment it was started with.
fincept_add_test(tst_proxy_config
    tst_proxy_config.cpp
    "${PROJECT_SOURCE_DIR}/src/core/net/ProxyConfig.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/ProxyConfig.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_proxy_config PRIVATE Qt6::Network Qt6::WebSockets Qt6::Concurrent)

# src/storage/Retention and the shrinking files of SqliteSupport — which records go and which stay, on a
# temp-file database.
fincept_add_test(tst_retention
    tst_retention.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/Retention.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_retention PRIVATE Qt6::Sql)

# src/core/HealthRules.h — header-only, pure: what the terminal tells about its data, and what it offers.
fincept_add_test(tst_health_rules
    tst_health_rules.cpp)

# src/core/net/NetworkWatch.{h,cpp} — Qt Core only: when the terminal is offline, since when, and
# when everybody is told to try again.
fincept_add_test(tst_network_watch
    tst_network_watch.cpp
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
    "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp")

# src/datahub/DataHub.{h,cpp} — a producer's error and a producer that never answers reach
# subscribers the same way, once. Widgets only because the hub asks owners whether they are shown.
fincept_add_test(tst_datahub_failures
    tst_datahub_failures.cpp
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.h"
    "${PROJECT_SOURCE_DIR}/src/datahub/DataHub.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_datahub_failures PRIVATE Qt6::Widgets)

# src/trading/PaperBookSymbol.h — header-only, pure (Qt Core): which paper-book row a symbol
# means (bare or "EXCH:SYM"), the one rule UnifiedTrading's close_position and
# place_smart_order (a workflow flatten on a local-paper account) find a position with.
fincept_add_test(tst_paper_book_symbol
    tst_paper_book_symbol.cpp)

# src/app/StartupPrewarm.h — header-only: the start-up pre-warm names free topics only
# (nothing that costs credits runs automatically), and main.cpp still filters through it.
fincept_add_test(tst_startup_prewarm
    tst_startup_prewarm.cpp)
target_compile_definitions(tst_startup_prewarm PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/notifications/providers/DeliveryOutcome.{h,cpp} — pure (Qt Core): delivered /
# failed(reason) from HTTP status, Content-Type and body for every notification provider (2xx is
# delivered whatever the body — Slack "ok", Discord 204 — plus each service's error-in-200
# convention); reasons scrubbed with log_scrub() (Logger.cpp).
fincept_add_test(tst_notification_delivery
    tst_notification_delivery.cpp
    "${PROJECT_SOURCE_DIR}/src/services/notifications/providers/DeliveryOutcome.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# src/services/notifications/NotificationOutbox.{h,cpp} — the notification history and the
# deliveries still owed: repeated attempts, rate limits, a terminal that closes in between.
fincept_add_test(tst_notification_outbox
    tst_notification_outbox.cpp
    "${PROJECT_SOURCE_DIR}/src/services/notifications/NotificationOutbox.h"
    "${PROJECT_SOURCE_DIR}/src/services/notifications/NotificationOutbox.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")

# src/services/quantlib/QuantLibMarketFields.h and src/screens/quantlib/QuantLibMarketText.h —
# header-only: the inputs of a QuantLib request the market can fill: which fields, with what,
# when not, and what is said about it.
fincept_add_test(tst_quantlib_market_fields
    tst_quantlib_market_fields.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")

# src/services/llm/LlmCost.h and src/screens/ai_chat/AiChatCost.h — header-only: what the
# requests to a model cost at its provider's list price (the price file the agents' budget
# reads, and the cases its Python test reads), added up per chat and day, and in words.
fincept_add_test(tst_llm_cost
    tst_llm_cost.cpp
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")
target_compile_definitions(tst_llm_cost PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/llm/ModelListParse.{h,cpp} — pure (Qt Core): a provider's model-list answer
# (OpenAI, Anthropic, OpenRouter-sized, Ollama, Gemini, Fincept) -> the sorted ids, as
# LlmService::fetch_models() runs it on a worker, and the output caps it states.
fincept_add_test(tst_model_list_parse
    tst_model_list_parse.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelListParse.cpp")

# src/services/llm/ModelCatalog.{h,cpp} — pure (Qt Core): a model's output cap is known or
# unknown, never guessed, and the output limit each provider's request is sent with.
fincept_add_test(tst_model_catalog
    tst_model_catalog.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelCatalog.cpp")
target_compile_definitions(tst_model_catalog PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/llm/ProviderCatalog.{h,cpp} — pure (Qt Core): the table of model providers, where a
# request goes for every form of address, and which header carries the key.
fincept_add_test(tst_provider_catalog
    tst_provider_catalog.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/ProviderCatalog.cpp")

# src/services/llm/LlmToolGate.h — header-only, pure (Qt Core + McpTypes.h): a reply runs only
# the tools its request was offered; an unknown name is refused, quoted tool markup is no call.
fincept_add_test(tst_llm_tool_gate
    tst_llm_tool_gate.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/LlmContentExtractors.cpp")

# src/services/llm/LlmReplyEnd.h + LlmHistoryBudget.h — header-only, pure (Qt Core): the stop
# field of each API and what the user is told about a cut-off reply; which turns of a long chat
# are sent and whether a request fits a local model's context.
fincept_add_test(tst_llm_reply_end
    tst_llm_reply_end.cpp)

# src/services/agent_tasks/LocalAgentPort.h — header-only (Qt Core): how a local task's budget
# reads, above all when its dollars are not known. With the executor that counts a run's tokens.
fincept_add_test(tst_agent_budget_text
    tst_agent_budget_text.cpp
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/IRunExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/LocalAgenticExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/LocalAgenticExecutor.cpp")

# src/services/agents/AgentStreamText.h — header-only (Qt Core): the text of a streaming agent
# run survives the trip through the line protocol (paths, LaTeX, spaces, other scripts).
fincept_add_test(tst_agent_stream_text
    tst_agent_stream_text.cpp)
target_compile_definitions(tst_agent_stream_text PRIVATE FINCEPT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# src/services/ai_quant_lab/QuantScriptCall.h — header-only (Qt Core): a Quant Lab module's
# parameters go to its script on stdin, never on the length-limited command line.
fincept_add_test(tst_quant_script_call
    tst_quant_script_call.cpp)

# src/screens/ai_quant_lab/QuantResultLogic.h — header-only (Qt Core): puts and calls in the money,
# and when a lead over a baseline may be called one.
fincept_add_test(tst_quant_result_logic
    tst_quant_result_logic.cpp)

# src/services/ai_quant_lab/SeriesCsv.cpp — the user's CSV files as series for the Quant Lab (Qt Core).
fincept_add_test(tst_series_csv
    tst_series_csv.cpp
    "${PROJECT_SOURCE_DIR}/src/services/ai_quant_lab/SeriesCsv.cpp")

# src/services/ai_quant_lab/ResultTables.h — header-only (Qt Core): a result as figures and tables.
fincept_add_test(tst_result_tables
    tst_result_tables.cpp)

# src/services/ai_quant_lab/OwnBasket.h — header-only (Qt Core): a portfolio as one series.
fincept_add_test(tst_own_basket
    tst_own_basket.cpp)

# src/screens/agent_config/AgentRunListLogic.h — header-only (Qt Core): the cost of a run whose
# model has no known price, dollars next to credits, working time without the waits.
fincept_add_test(tst_agent_run_list
    tst_agent_run_list.cpp)

# src/services/llm/OwnDataTable.h — header-only (Qt Core): the user's portfolio / watchlist as a
# table for an AI model: totals, gaps, dates, and what does not fit.
fincept_add_test(tst_own_data_table
    tst_own_data_table.cpp)

# src/services/llm/ChatMedia.h — PDFs and pictures of a chat: which model gets them how, and the
# parts of a request in each provider's own form.
fincept_add_test(tst_chat_media
    tst_chat_media.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelCatalog.cpp")

# src/screens/ai_chat/AiChatWire.cpp — Qt Core only: a user turn with its attachments as the text
# that is sent and stored, and back again.
fincept_add_test(tst_ai_chat_wire
    tst_ai_chat_wire.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/ai_chat/AiChatWire.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelCatalog.cpp")

# src/services/alpha_arena/ArenaAccounting.h — header-only (Qt Core): what an arena account is
# worth, with and without current prices, and the equity an ended competition is ranked on.
fincept_add_test(tst_arena_accounting
    tst_arena_accounting.cpp)

# src/services/alpha_arena/ArenaMetrics.h — the leaderboard's return, drawdown and Sharpe per round.
fincept_add_test(tst_arena_metrics
    tst_arena_metrics.cpp
    "${PROJECT_SOURCE_DIR}/src/services/analytics/SeriesStats.cpp")

# src/services/agent_tasks — a cloud message is charged each time the server takes it: the real
# CloudTurnDriver and both cloud executors after an app quit, a gateway error and a lost bill.
# tests/cloud_turn_stubs shadows the chat service, the network client (listed for AUTOMOC) and the
# run service.
fincept_add_test(tst_cloud_turn_resume
    tst_cloud_turn_resume.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/cloud_turn_stubs/services/agent_tasks/CloudAgentClient.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/IRunExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudPlanExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudPlanExecutor.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudSseMapping.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudTurnDriver.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudTurnExecutor.h"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/CloudTurnExecutor.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/agent_tasks/TaskRunTypes.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_cloud_turn_resume BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/cloud_turn_stubs")

# src/services/alpha_arena/ArenaReply.h — header-only (Qt Core): one arena decision request and
# its reply — time and length limits, the thinking of a model, replies that were cut off.
fincept_add_test(tst_arena_reply
    tst_arena_reply.cpp
    "${PROJECT_SOURCE_DIR}/src/services/llm/LlmContentExtractors.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/llm/ModelCatalog.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/alpha_arena/ArenaDecisionParser.cpp")

# src/services/equity/{AsTradedBars,LiveQuoteOverlay,PerShareBasis}.h (header-only) and the
# implied price / country premium of EquityValuationModels.cpp — pure (Qt Core): the units and
# the share behind the research figures.
fincept_add_test(tst_equity_price_basis
    tst_equity_price_basis.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityValuationModels.cpp")

# src/services/equity/SectorBenchmark and EquityTechnicalMath — a share against its sector (of the real
# market profiles; tests/stubs answers for the settings), the seasons of its price, the market's move
# over the same days.
fincept_add_test(tst_equity_strength
    tst_equity_strength.cpp
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/SectorBenchmark.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.h"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketProfile.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_include_directories(tst_equity_strength BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")

# src/screens/equity_research/EquityStrengthPanel — with the real charts (offscreen widgets).
fincept_add_test(tst_equity_strength_panel
    tst_equity_strength_panel.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStrengthPanel.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStrengthPanel.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.h"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityResearchUi.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/equity/EquityTechnicalMath.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/BarChart.h"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/BarChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TimeSeriesChart.h"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TimeSeriesChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TsChartPaint.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartKit.h"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartKit.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartAxisTicks.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartExport.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ChartStyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.h"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_equity_strength_panel PRIVATE Qt6::Widgets Qt6::Concurrent)
target_include_directories(tst_equity_strength_panel BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_equity_strength_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/screens/equity_research/EquityFinancialsAnalytics.{h,cpp} — pure (Qt Core): every ratio,
# growth, structure, waterfall / cash bridge, KPI and score (Piotroski, Altman Z / Z'', Beneish)
# of the Financials tab against hand-computed fixtures (industrial annual / quarterly / TTM, bank,
# loss-maker, sparse filing). EquityStatementModel.cpp builds the period columns (Qt Core only).
fincept_add_test(tst_equity_financials_analytics
    tst_equity_financials_analytics.cpp
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityFinancialsAnalytics.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/equity_research/EquityStatementModel.cpp")

# src/trading/brokers/tickerall/TickerAllSymbols.h — pure (Qt Core): MT5/TickerAll
# symbol normalization, per-account venue derivation, exchange inference, and
# account-scoped symbol gating (Issue #418).
fincept_add_test(tst_tickerall_symbols
    tst_tickerall_symbols.cpp)

# src/trading/instruments: every broker's instrument list on real rows. Whatever the broker, a
# contract comes out with the same symbol, strike, expiry, type and tick. The suite defines
# http_get_blocking() itself, so nothing here touches the network. zlib: gzip and zip lists.
fincept_add_test(tst_broker_lists
    tst_broker_lists.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentDecompress.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentSources.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/SymbolResolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/AngelOneInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/DhanInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/FyersInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/GrowwInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/IciciInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/ZerodhaInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/AliceBlueInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/FivePaisaInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/FlattradeInstrumentSource.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/KotakInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/MotilalInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/NorenSymbolParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/PaytmInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/SamcoInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/ShoonyaInstrumentSource.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/TradejiniInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/UpstoxInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/parsers/XtsInstrumentParser.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
if(WIN32)
    target_link_libraries(tst_broker_lists PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_broker_lists PRIVATE ZLIB::ZLIB)
endif()

# InstrumentResolve.h (which listing a symbol string means), InstrumentListAge.h (is a stored
# list still today's) and QuoteTime.h — header-only (Qt Core).
fincept_add_test(tst_broker_listing
    tst_broker_listing.cpp)

# src/trading/QuotePollPlan.h (header-only) — which prices are polled, and when.
fincept_add_test(tst_quote_poll_plan
    tst_quote_poll_plan.cpp)

# src/trading/AccountDataStream — over a fake broker; tests/stream_stubs shadows the account
# manager, the broker registry and chart history, tests/broker_stubs the instrument lists.
fincept_add_test(tst_account_data_stream
    tst_account_data_stream.cpp
    broker_stubs/trading/instruments/InstrumentService.h
    "${PROJECT_SOURCE_DIR}/src/trading/AccountDataStream.h"
    "${PROJECT_SOURCE_DIR}/src/trading/AccountDataStream.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_account_data_stream PRIVATE Qt6::Concurrent)
target_include_directories(tst_account_data_stream BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/stream_stubs"
                                                                   "${CMAKE_CURRENT_SOURCE_DIR}/broker_stubs")

# src/trading/brokers/MarketProtection.h (header-only) — a market order as a limit order.
fincept_add_test(tst_market_protection
    tst_market_protection.cpp)

# src/trading/brokers/<id>: one adapter against canned answers (tests/broker_stubs/BrokerTestKit.h).
# Extra arguments are the adapter's sources.
function(fincept_add_broker_test name)
    fincept_add_test(${name}
        ${name}.cpp
        broker_stubs/trading/instruments/InstrumentService.h
        "${PROJECT_SOURCE_DIR}/src/trading/brokers/BrokerHttp.cpp"
        "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.h"
        "${PROJECT_SOURCE_DIR}/src/core/net/NetworkWatch.cpp"
        "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
        ${ARGN})
    target_link_libraries(${name} PRIVATE Qt6::Network)
    target_include_directories(${name} BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/broker_stubs")
endfunction()

# src/trading/TradeSizing.h (header-only): quantity from the risk one takes.
fincept_add_test(tst_trade_sizing
    tst_trade_sizing.cpp)

# src/trading/PortfolioMerge.h (header-only): what several accounts hold, as one list and one total.
fincept_add_test(tst_portfolio_merge
    tst_portfolio_merge.cpp)

# src/trading/ExitPlan.h (header-only): how a position is protected with a stop and a target.
fincept_add_test(tst_exit_plan
    tst_exit_plan.cpp)

# src/trading/ExitPlans.cpp: stops and targets carried out at a scripted broker (exit_stubs/), and in
# the real paper engine on a temp-file database.
fincept_add_test(tst_exit_plans
    tst_exit_plans.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/exit_stubs/trading/OrderWatch.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/broker_stubs/trading/instruments/InstrumentService.h"
    "${PROJECT_SOURCE_DIR}/src/trading/ExitPlans.h"
    "${PROJECT_SOURCE_DIR}/src/trading/ExitPlans.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/ExitPlans_Broker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/ExitPlans_Paper.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/PaperTrading.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/PaperVenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/VenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/OrderMatcher.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/events/EventBus.h"
    "${PROJECT_SOURCE_DIR}/src/core/events/EventBus.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/ExitPlanRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/PaperTradingRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v001_initial.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v016_broker_accounts.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v040_paper_trading_realism.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v068_paper_gtt.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v075_trading_desk.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp")
target_include_directories(tst_exit_plans BEFORE PRIVATE exit_stubs broker_stubs)
target_link_libraries(tst_exit_plans PRIVATE Qt6::Sql Qt6::Concurrent)

# src/trading/PaperVenueRules: the exchange's lots, price steps, limits, T+1 and costs in the paper account.
fincept_add_test(tst_paper_venue_rules
    tst_paper_venue_rules.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/PaperVenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/VenueRules.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/trading/OrderEvents.h (header-only): what changed between two looks at an order book.
fincept_add_test(tst_order_events
    tst_order_events.cpp)

# src/trading/charges — what an order costs besides its price; a contract's name taken apart.
fincept_add_test(tst_trade_charges
    tst_trade_charges.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp")

# src/services/trade_journal — fills told apart, the trades they make and what those add up to;
# fills out of brokers' answers, files and the paper engine.
fincept_add_test(tst_journal_trades
    tst_journal_trades.cpp
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalKeys.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalTrades.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp")
fincept_add_test(tst_journal_stats
    tst_journal_stats.cpp
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalTrades.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp")
fincept_add_test(tst_journal_execution
    tst_journal_execution.cpp
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalExecution.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalTrades.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp")
fincept_add_test(tst_journal_files
    tst_journal_files.cpp
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalFiles.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalFills.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalKeys.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalTrades.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp")

# NewsArticleRepository and migrations v058 / v069 on a temp-file database: the round trip of an article, and
# one without a publication time.
fincept_add_test(tst_news_article_repo
    tst_news_article_repo.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/NewsArticleRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v058_news_analytics.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v069_research_desk.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_news_article_repo PRIVATE Qt6::Sql Qt6::Network)

# TradeJournalRepository and migration v077 on a temp-file database.
fincept_add_test(tst_trade_journal_repo
    tst_trade_journal_repo.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/TradeJournalRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v077_trade_journal.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_trade_journal_repo PRIVATE Qt6::Sql)

# The Trade Journal end to end: TradeJournalService, the screen and its dialogs, on a temp-file
# database. tests/journal_stubs stands in for accounts, brokers, instrument lists and paper engine.
fincept_add_test(tst_trade_journal_screen
    tst_trade_journal_screen.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/journal_stubs/trading/AccountManager.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/journal_stubs/trading/OrderWatch.h"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/MessageTexts.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/trade_journal/JournalKit.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/trade_journal/JournalTradesView.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/trade_journal/JournalCharts.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/trade_journal/JournalDialogs.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/trade_journal/TradeJournalScreen.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalExecution.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalFiles.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalFills.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalKeys.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalStats.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/JournalTrades.cpp"
    "${PROJECT_SOURCE_DIR}/src/services/trade_journal/TradeJournalService.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/SentOrderRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/repositories/TradeJournalRepository.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/Database.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v013_news_articles.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v075_trading_desk.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v077_trade_journal.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/BrokeragePlans.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/charges/TradeCharges.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/command/CommandRegistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/events/EventBus.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/i18n/LanguageManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/CsvText.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/FormulaEngine.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/SpreadsheetFile.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxFormula.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxPatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxReader.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxSheetXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxXml.cpp"
    "${PROJECT_SOURCE_DIR}/src/screens/excel/XlsxZip.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/BarChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartAxisTicks.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartExport.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/ChartKit.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/HeatmapGrid.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/Sparkline.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TimeSeriesChart.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/charts/TsChartPaint.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/DateFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatWidgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/NumberFormat.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ChartStyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/Theme.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeManager.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemePalettes.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/theme/ThemeRestyle.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/AutoLoadPolicy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/EmptyState.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KeySortProxy.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/KpiStrip.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/LoadingSkeleton.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/Requirements.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/ScreenCommandBar.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/ScreenStatusBar.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/widgets/StatTile.cpp")
target_link_libraries(tst_trade_journal_screen PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Sql)
if(WIN32)
    target_link_libraries(tst_trade_journal_screen PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(tst_trade_journal_screen PRIVATE ZLIB::ZLIB)
endif()
target_include_directories(tst_trade_journal_screen BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/journal_stubs" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
set_tests_properties(tst_trade_journal_screen PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# src/trading/SmartOrderEngine: bringing a position to a target size.
fincept_add_broker_test(tst_smart_orders "${PROJECT_SOURCE_DIR}/src/trading/SmartOrderEngine.cpp")

# src/services/options/StrategyOrders.cpp: the legs of an option strategy as orders, their margin and outcome.
fincept_add_broker_test(tst_strategy_orders "${PROJECT_SOURCE_DIR}/src/services/options/StrategyOrders.cpp")

fincept_add_broker_test(tst_broker_http)

fincept_add_broker_test(tst_broker_shoonya
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/NorenBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/shoonya/ShoonyaBroker.cpp")
fincept_add_broker_test(tst_broker_flattrade
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/NorenBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/flattrade/FlattradeBroker.cpp")
fincept_add_broker_test(tst_broker_iifl "${PROJECT_SOURCE_DIR}/src/trading/brokers/iifl/IIFLBroker.cpp")
fincept_add_broker_test(tst_broker_fivepaisa
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/fivepaisa/FivePaisaBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_motilal
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/motilal/MotilalBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_zerodha
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/zerodha/ZerodhaBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/zerodha/ZerodhaAutoLogin.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_kotak
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/kotak/KotakBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_angelone
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/angelone/AngelOneBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_groww
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/groww/GrowwBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_icicidirect
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/icicidirect/IciciDirectBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
fincept_add_broker_test(tst_broker_aliceblue
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/aliceblue/AliceBlueBroker.cpp")
fincept_add_broker_test(tst_broker_samco
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/samco/SamcoBroker.cpp")
fincept_add_broker_test(tst_broker_paytm
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/paytm/PaytmBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp")
fincept_add_broker_test(tst_broker_tradejini
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/tradejini/TradejiniBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_dhan
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/dhan/DhanBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_upstox
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/upstox/UpstoxBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/crypto/Totp.cpp")
fincept_add_broker_test(tst_broker_fyers
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/fyers/FyersBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/instruments/InstrumentNormalize.cpp")
fincept_add_broker_test(tst_broker_alpaca "${PROJECT_SOURCE_DIR}/src/trading/brokers/alpaca/AlpacaBroker.cpp")
fincept_add_broker_test(tst_broker_metaapi "${PROJECT_SOURCE_DIR}/src/trading/brokers/metaapi/MetaApiBroker.cpp")
fincept_add_broker_test(tst_broker_tradier "${PROJECT_SOURCE_DIR}/src/trading/brokers/tradier/TradierBroker.cpp")
fincept_add_broker_test(tst_broker_ibkr
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/ibkr/IBKRBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")
fincept_add_broker_test(tst_broker_tickerall "${PROJECT_SOURCE_DIR}/src/trading/brokers/tickerall/TickerAllBroker.cpp")
fincept_add_broker_test(tst_broker_saxo
    "${PROJECT_SOURCE_DIR}/src/trading/brokers/saxo/SaxoBankBroker.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/trading/websocket: the brokers' message layouts, and what every live feed shares.
fincept_add_test(tst_broker_feeds
    tst_broker_feeds.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.h"
    "${PROJECT_SOURCE_DIR}/src/trading/websocket/BrokerWebSocketBase.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp")

# src/trading/exchanges/hyperliquid/HyperliquidSigner.{h,cpp} — OpenSSL 3+
# EVP_PKEY secp256k1 ECDSA signing, EIP-712 digest, low-s, recovery id v,
# and known-vector checks (RFC 6979 deterministic nonce on OpenSSL 3.2+).
fincept_add_test(tst_hyperliquid_signer
    tst_hyperliquid_signer.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/exchanges/hyperliquid/HyperliquidSigner.cpp"
    "${PROJECT_SOURCE_DIR}/src/trading/exchanges/hyperliquid/Keccak256.cpp")
target_link_libraries(tst_hyperliquid_signer PRIVATE OpenSSL::Crypto)

# src/services/portfolio/PortfolioValuation.{h,cpp} — multi-currency cost FX basis
fincept_add_test(tst_portfolio_valuation
    tst_portfolio_valuation.cpp
    "${PROJECT_SOURCE_DIR}/src/services/portfolio/PortfolioValuation.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/InstrumentCurrency.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/market/MarketSessions.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.h"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/FormatSettings.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/formatting/CurrencyTable.cpp")

# src/trading/LatencyTracker.{h,cpp} + v067_order_latency.cpp — background SQLite
# batch persistence, WAL + busy_timeout, ORDER-forever / DATA-auto-purge retention,
# restart reload, and concurrent producers.
fincept_add_test(tst_latency_tracker
    tst_latency_tracker.cpp
    "${PROJECT_SOURCE_DIR}/src/trading/LatencyTracker.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v067_order_latency.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_latency_tracker PRIVATE Qt6::Sql)

# src/storage/sqlite/migrations/v068_paper_gtt.cpp — schema & idempotency tests
fincept_add_test(tst_paper_gtt
    tst_paper_gtt.cpp
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/v068_paper_gtt.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/migrations/MigrationRunner.cpp"
    "${PROJECT_SOURCE_DIR}/src/storage/sqlite/SqliteSupport.cpp"
    "${PROJECT_SOURCE_DIR}/src/core/logging/Logger.cpp")
target_link_libraries(tst_paper_gtt PRIVATE Qt6::Sql)

# Insight panels: their maths and the widgets they draw with.
include("${CMAKE_CURRENT_SOURCE_DIR}/insights.cmake")

# One target that builds every suite and nothing of the app:
#   cmake --build <build> --target fincept_unit_tests && ctest --test-dir <build>
# (CI uses this, so a new suite is picked up without touching the workflow.)
get_property(_fincept_test_targets GLOBAL PROPERTY FINCEPT_TEST_TARGETS)
add_custom_target(fincept_unit_tests DEPENDS ${_fincept_test_targets})
set_target_properties(fincept_unit_tests PROPERTIES FOLDER "tests")
list(JOIN _fincept_test_targets ", " _fincept_test_list)
message(STATUS "Fincept tests (target fincept_unit_tests): ${_fincept_test_list}")

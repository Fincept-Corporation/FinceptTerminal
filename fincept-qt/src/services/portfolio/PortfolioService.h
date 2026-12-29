// src/services/portfolio/PortfolioService.h
#pragma once
#include "python/PythonRunner.h"
#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataService.h"
#include "services/portfolio/PortfolioAllocation.h"
#include "services/portfolio/PortfolioAnalyticsService.h"
#include "services/portfolio/PortfolioCash.h"
#include "services/portfolio/PortfolioFxHistory.h"
#include "services/portfolio/PortfolioHistory.h"
#include "services/portfolio/PortfolioLedgerRules.h"
#include "services/portfolio/PortfolioLots.h"
#include "services/portfolio/PortfolioTaxRules.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <optional>

namespace fincept::portfolio {
enum class CostFxBasis; // services/portfolio/PortfolioValuation.h
}

namespace fincept::services {

/// Singleton service managing portfolio data, live quotes, and computed metrics.
/// Screens connect to signals — never call DB or market data directly.
///
/// Valuation is in each portfolio's BASE currency (Portfolio::currency): every
/// holding is converted at the spot rate (FxRateService) from the currency its
/// quote reports, minor units handled. See PortfolioValuation.h for the rules and
/// PortfolioSummary::complete for the incomplete state.
class PortfolioService : public QObject {
    Q_OBJECT
  public:
    static PortfolioService& instance();

    // ── Portfolio CRUD ───────────────────────────────────────────────────────
    void load_portfolios();
    /// `broker_account_id` links the new portfolio to a broker account so
    /// PortfolioService routes live quotes via that broker instead of yfinance.
    /// Empty for manual / JSON imports — yfinance fallback applies.
    void create_portfolio(const QString& name, const QString& owner, const QString& currency,
                          const QString& description = {}, const QString& broker_account_id = {});
    void delete_portfolio(const QString& id);

    /// Analytics settings (v055). `benchmark`: '' = default for the base currency,
    /// one Yahoo symbol, or a blend "SPY:60,AGG:40". `risk_free_override`: annual
    /// fraction, nullopt = automatic. `lot_method`: FIFO / LIFO / HIFO / AVERAGE /
    /// SPECIFIC. `long_term`: the user's rule for long-term gains. Returns false (and emits
    /// operation_failed) on invalid input. Emits portfolio_settings_changed and invalidates
    /// every cache.
    bool update_portfolio_settings(const QString& id, const QString& benchmark,
                                   std::optional<double> risk_free_override, bool track_cash, const QString& lot_method,
                                   const portfolio::HoldingRule& long_term);

    /// How the unrealised P&L of open holdings is shown in every portfolio: against their cost at
    /// the purchase days' FX rates, or at today's. Tax lots, realised gains, reports and stored
    /// daily values always use the purchase days' rates.
    static portfolio::CostFxBasis cost_fx_basis();
    /// Keeps the choice and has every portfolio valued again. False (operation_failed for
    /// `portfolio_id`) when it could not be saved.
    bool set_cost_fx_basis(const QString& portfolio_id, portfolio::CostFxBasis basis);

    /// The tax year and the long-term rule of a portfolio: what the user picked, else the
    /// assumed ones (TaxRules::*_chosen says which). GUI thread.
    portfolio::TaxRules tax_rules(const QString& portfolio_id);
    /// Keeps the first day of the tax year. It only sorts gains into years: nothing is recomputed.
    void set_tax_year_start(const QString& portfolio_id, int month, int day);
    /// Purchases (transaction ids) that stand for a position taken over from a list of holdings:
    /// their real date is not known.
    QSet<QString> undated_purchases(const QString& portfolio_id);

    // ── Summary (assets + live quotes) ───────────────────────────────────────
    void load_summary(const QString& portfolio_id);
    void refresh_summary(const QString& portfolio_id); // invalidates cache first

    // ── Asset operations ─────────────────────────────────────────────────────
    /// `broker_symbol`+`exchange` are stored alongside the canonical
    /// yfinance-format `symbol` so broker quote calls can use the native
    /// pair. Both empty for manual / JSON imports. `date` is the trade date
    /// (YYYY-MM-DD or ISO date-time; empty = now). Returns false (and records
    /// nothing) on a non-positive quantity/price or a database error.
    /// The price is in the instrument's quoted units (pence for "VOD.L").
    bool add_asset(const QString& portfolio_id, const QString& symbol, double qty, double price,
                   const QString& date = {}, const QString& broker_symbol = {}, const QString& exchange = {});
    /// Records a SELL and reduces (or closes) the position. Refuses — returning
    /// false and recording nothing — when the symbol is not held or @p qty
    /// exceeds the quantity held.
    bool sell_asset(const QString& portfolio_id, const QString& symbol, double qty, double price,
                    const QString& date = {});

    /// Any ledger row (see namespace portfolio::txn for each type's conventions),
    /// with fees, taxes, currency and trade-date FX. BUY / SELL / SPLIT also update
    /// the stored position, in the same database transaction. A SELL of more than is
    /// held, today or on its own date, is refused; a DIVIDEND with quantity <= 0
    /// gets the quantity held at the start of its date (the ex-date) from the ledger.
    /// `t.portfolio_id` is required; `t.id` is ignored. Returns false (and emits
    /// operation_failed) when rejected. `broker_symbol` / `exchange` as for add_asset().
    bool record_transaction(const portfolio::Transaction& t, const QString& broker_symbol = {},
                            const QString& exchange = {});
    /// SPLIT convenience: `factor` = new units per old unit (2 = 2-for-1, 0.1 = 1-for-10).
    bool record_split(const QString& portfolio_id, const QString& symbol, double factor, const QString& date,
                      const QString& notes = {});

    /// Every symbol held in any portfolio (canonical yfinance form), de-duplicated.
    /// Reads the repository only — no service state — so it is safe on a worker
    /// thread (the News screen uses it to flag holdings in the feed).
    static QStringList held_symbols();

    // ── Transactions ─────────────────────────────────────────────────────────
    void load_transactions(const QString& portfolio_id, int limit = 50);
    /// Full ledger, newest first (local SQLite read — for exports/edits).
    QVector<portfolio::Transaction> ledger(const QString& portfolio_id) const;
    /// Edits a ledger row and re-derives that symbol's position from the
    /// ledger, so holdings and history can no longer disagree. Refused, like the
    /// deletion of a row, when a sale would be left with fewer units than it sold.
    bool update_transaction(const QString& portfolio_id, const QString& id, double qty, double price,
                            const QString& date, const QString& notes = {});
    /// Edits the v055 cost fields of a row (fees, taxes, currency, trade FX, lot id).
    bool update_transaction_costs(const QString& portfolio_id, const QString& id, double fees, double taxes,
                                  const QString& currency, double fx_rate, const QString& lot_id = {});
    bool delete_transaction(const QString& id, const QString& portfolio_id);

    /// Replays the ledger: open tax lots, realised gains (short / long term), cash
    /// balances, income, fees and external flows, in the base currency. `method` /
    /// `long_term` default to the portfolio's settings. Synchronous SQLite read +
    /// pure computation (milliseconds for thousands of rows).
    portfolio::LedgerResult replay_ledger(const QString& portfolio_id,
                                          std::optional<portfolio::LotMethod> method = std::nullopt,
                                          std::optional<portfolio::HoldingRule> long_term = std::nullopt);

    /// The cash the ledger leaves, whether or not it is tracked, and the money it spends without
    /// showing it coming in. Reads like replay_ledger().
    portfolio::CashReview cash_review(const QString& portfolio_id);
    /// Records that money as deposits, each dated on the day it was needed. False (and
    /// operation_failed) when they could not be stored: then none was.
    bool record_missing_deposits(const QString& portfolio_id);

    // ── Dividend ──────────────────────────────────────────────────────────────
    /// `qty` is used only when the ledger cannot tell the quantity held at the start
    /// of `date` (the ex-date): when it can, the ledger quantity is recorded instead
    /// (the dialog used to pass today's holding). `total` is ignored (qty × amount).
    bool record_dividend(const QString& portfolio_id, const QString& symbol, double qty, double amount_per_share,
                         double total, const QString& date = {}, const QString& notes = {});

    // ── Market analytics (one Python call) ────────────────────────────────────
    /// Downloads every holding + its currency's FX pair + the benchmark + the
    /// risk-free series in ONE threaded call (scripts/portfolio_metrics.py) and
    /// derives, in the BASE currency: correlation matrix, benchmark history,
    /// risk-free rate, ex-ante risk at current weights, VaR / CVaR (historical,
    /// parametric, Monte Carlo) at `opts`, and per-holding marginal / component VaR.
    /// Cached per (portfolio, day, holdings, benchmark, options). Emits
    /// market_analytics_loaded().
    void fetch_market_analytics(const portfolio::PortfolioSummary& summary, bool force = false,
                                const portfolio::RiskOptions& opts = {});
    /// Last analytics delivered for @p portfolio_id (empty portfolio_id if none).
    portfolio::MarketAnalytics last_market_analytics(const QString& portfolio_id) const;

    /// Before/after risk of moving the book to `target_weights_pct` (symbol -> % of
    /// the valued total; symbols not in the book may be added; omitted = 0).
    /// Callback (main thread): data = {"before": {...}, "after": {...}, "delta": {...},
    /// "weights": {...}, "warnings": [...]} — see scripts/portfolio_metrics.py what_if.
    /// The returned request carries the id echoed in AnalyticsResult::request_id and
    /// the token that cancels the run (the callback then reports `cancelled`).
    AnalyticsRequest what_if(const portfolio::PortfolioSummary& summary,
                             const QHash<QString, double>& target_weights_pct, AnalyticsCallback cb,
                             const portfolio::RiskOptions& opts = {});

    /// Historical-window replay: the CURRENT book (weights, base currency) through
    /// the market moves of [start, end] (YYYY-MM-DD). Callback data =
    /// {"return", "pnl_fraction", "max_drawdown", "coverage", "holdings": {SYM: {"return",
    /// "price_return", "contribution"}}, "missing": [...], "benchmark_return", ...}. Every return
    /// counts dividends as reinvested, except `price_return`: what the price alone did, for a caller
    /// that adds the booked dividends itself. Cancellable as what_if().
    AnalyticsRequest historical_stress(const portfolio::PortfolioSummary& summary, const QString& start,
                                       const QString& end, AnalyticsCallback cb);

    /// True while a market-analytics run (fetch_market_analytics) is in flight for
    /// @p portfolio_id — views show "loading" only then, never for a book that has
    /// nothing to download.
    bool market_analytics_pending(const QString& portfolio_id) const {
        return analytics_inflight_.contains(portfolio_id);
    }

    /// Default benchmark for a base currency: a total-return (dividend-adjusted)
    /// ETF of the home market where Yahoo has one with history, else a price index,
    /// else ACWI (global, converted into the base currency). Covers every currency
    /// the create dialog offers.
    static QString default_benchmark_for_currency(const QString& currency);
    /// True when the default benchmark of `currency` is total-return.
    static bool default_benchmark_is_total_return(const QString& currency);
    /// Benchmark spec effectively used for `p` (its own setting or the default).
    static QString benchmark_for(const portfolio::Portfolio& p);
    /// Parses "SPY" / "SPY:60,AGG:40" into normalised fractional weights; empty on error.
    static QVector<QPair<QString, double>> parse_benchmark(const QString& spec);

    /// Trailing trading days behind the holdings correlation matrix.
    static constexpr int kCorrelationWindowDays = 63;

    /// Context for PortfolioAnalyticsService calls so every script uses the same
    /// base currency, quoted currencies, benchmark, calendar and risk-free rate:
    /// {"base_currency", "currencies": {SYM: "GBp"}, "benchmark", "periods_per_year",
    ///  "risk_free_rate" (absent when unknown), "risk_free_known"}.
    QJsonObject analytics_context(const portfolio::PortfolioSummary& summary) const;
    /// Trading days per year of the calendar venue of `p`'s benchmark (≈252 NYSE,
    /// 245 TSE, 365 crypto ...), and that venue's id.
    static double periods_per_year_for(const portfolio::Portfolio& p, QString* calendar_id = nullptr);

    struct RiskFree {
        double rate = 0;  ///< annual fraction
        QString source;   ///< human-readable
        bool known = false; ///< false: no rate for this currency and no override (0 % used)
    };
    /// Risk-free rate for `p`: its override, else the last value fetched for its base
    /// currency (USD ^IRX; EUR €STR — ECB; GBP SONIA — BoE; CAD CORRA — BoC;
    /// CHF SARON — SNB), else unknown.
    RiskFree risk_free_for(const portfolio::Portfolio& p) const;

    /// Rate / source of the portfolio whose summary was built last (legacy accessors).
    double risk_free_rate() const { return rf_rate_; }
    QString risk_free_source() const { return rf_source_; }

    // ── Metrics ──────────────────────────────────────────────────────────────
    /// Realised (TWR / MWR / benchmark-relative) metrics over `window`, merged with
    /// the ex-ante figures of the last analytics run. The ledger / NAV history are
    /// read and the statistics computed on a worker thread; metrics_computed fires
    /// on the main thread. A newer request for the same portfolio supersedes an
    /// older one still running.
    void compute_metrics(const portfolio::PortfolioSummary& summary,
                         portfolio::PerfWindow window = portfolio::PerfWindow::All);

    /// TWR of `snapshots` (NAV in the portfolio's base currency; the portfolio is
    /// the snapshots' portfolio_id). Every ledger flow is converted into the base at
    /// its own recorded rate, else the daily rate of its date (the service's FX
    /// history cache); when that date's rate is not known yet, at today's spot rate
    /// — and its currency is listed in `approx_currencies`: the series is then
    /// approximate and the view should say so, like PortfolioSummary::fx_stale. A
    /// flow with no rate at all leaves its period unmeasured (TwrPoint::valid
    /// false) — never 1:1. Empty series when the portfolio cannot be read. GUI
    /// thread (reads the FX caches). Prefer compute_metrics().
    static QVector<portfolio::TwrPoint> build_twr_series(const QVector<portfolio::PortfolioSnapshot>& snapshots,
                                                         const QVector<portfolio::Transaction>& transactions);
    static QVector<portfolio::TwrPoint> build_twr_series(const QVector<portfolio::PortfolioSnapshot>& snapshots,
                                                         const QVector<portfolio::Transaction>& transactions,
                                                         QStringList* approx_currencies);

    // ── Allocation ───────────────────────────────────────────────────────────
    /// Allocation by sector, industry, asset class, country, region, currency,
    /// exchange and market-cap bucket, plus concentration (HHI, effective N, top-N),
    /// from the summary and the `market:info:<SYM>` cache. Symbols whose info is not
    /// cached yet are requested; allocation_updated(portfolio_id) fires as they land.
    portfolio::AllocationReport allocation(const portfolio::PortfolioSummary& summary);
    /// The `market:info:<SYM>` fundamentals cached by allocation() (52-week range,
    /// dividend rate / yield, ex-dividend date, ...). nullopt until they have landed —
    /// call allocation() first; allocation_updated fires as they arrive.
    std::optional<InfoData> cached_info(const QString& symbol) const {
        const auto it = info_cache_.constFind(symbol);
        if (it == info_cache_.constEnd())
            return std::nullopt;
        return *it;
    }

    // ── Import / Export ──────────────────────────────────────────────────────
    void export_csv(const QString& portfolio_id, const QString& file_path);
    void export_json(const QString& portfolio_id, const QString& file_path);
    /// Accepts the terminal's export format ({portfolio_name, transactions[]})
    /// AND the holdings-snapshot shape ({name, holdings[]}). The whole file is
    /// validated before anything is written; a rejected file reports every
    /// problem found (row-by-row) instead of a generic "unsupported format".
    /// Merging adds only what the portfolio does not have yet (PortfolioLedgerRules.h):
    /// the same file imported again changes nothing. `source` says whose holdings a
    /// holdings snapshot shows; Unknown answers with ImportResult::overlap when the
    /// portfolio holds some of them with other figures. Emits import_complete().
    void import_json(const QString& file_path, portfolio::ImportMode mode, const QString& merge_target_id = {},
                     portfolio::HoldingsSource source = portfolio::HoldingsSource::Unknown);

    /// Record the positions of a list (a broker account). New ones become purchases as of
    /// today unless their date is known; for symbols held already see HoldingsSource. All
    /// of it is stored, or nothing.
    portfolio::HoldingsImport import_holdings(const QString& portfolio_id, const QVector<portfolio::HoldingRow>& rows,
                                              portfolio::HoldingsSource source = portfolio::HoldingsSource::Unknown);

    // ── Snapshots (performance history) ─────────────────────────────────────
    /// `days` <= 0 loads the whole history. Rows that no longer describe the book
    /// (PortfolioHistory.h) are left out.
    void load_snapshots(const QString& portfolio_id, int days = 365);

    /// Rebuild the daily NAVs when that is due: never done, a session has closed
    /// since, or the ledger, the base currency or the cash setting changed. Otherwise,
    /// while a rebuild runs, and for a while after a failed one, nothing happens.
    /// Runs after every valuation, so days on which the terminal was closed fill in
    /// and a value stored during a session becomes that day's close.
    void ensure_history(const QString& portfolio_id) { replay_history(portfolio_id, /*force=*/false); }

    /// The same, now and whether or not it is due (the user asked). Replays the ledger
    /// over split-adjusted-back (raw) closes, daily FX closes and recorded splits /
    /// dividends / cash (scripts/portfolio_metrics.py nav_replay) and stores one row per
    /// trading day, in one transaction. A day on which a held position has no price
    /// keeps what is stored; a row of a day on which nothing was held is removed.
    /// Emits history_backfilled(portfolio_id, changed rows).
    void backfill_history(const QString& portfolio_id, const QString& = {}) {
        replay_history(portfolio_id, /*force=*/true);
    }

    /// Splits in the market data that the ledger does not account for: the holding (kind
    /// "missing"), or part of its purchases ("mixed"), is in old units, or the recorded
    /// factor differs ("factor"). As of the last rebuild; GUI thread.
    QVector<portfolio::SplitFinding> split_findings(const QString& portfolio_id) {
        return history_state(portfolio_id).splits;
    }
    /// The user's answer to a finding: the quantity is right as it is (a "missing" split is
    /// already included in it). The history is rebuilt accordingly. To record the split
    /// instead, call record_split().
    void settle_split(const QString& portfolio_id, const portfolio::SplitFinding& finding);

    // ── Cache control ────────────────────────────────────────────────────────
    void invalidate_cache(const QString& portfolio_id);

    // ── Cloud sync (services/cloud/PortfolioCloudAdapter) ────────────────────
    /// What the ledger does not hold about a position.
    struct AssetHint {
        QString broker_symbol;
        QString exchange;
        QString sector;
    };
    /// Moves the positions of `symbols` by what a sync has just written to the ledger, which was
    /// `before` until then. For use in the same PortfolioRepository::atomically() block.
    Result<void> positions_from_ledger(const QString& portfolio_id, const QStringList& symbols,
                                       const QVector<portfolio::Transaction>& before,
                                       const QHash<QString, AssetHint>& hints) {
        return reconcile_positions(portfolio_id, symbols, before, hints);
    }
    /// What a sync has done to a portfolio. The rows were accepted where they were entered; here they
    /// are not checked again, but the stored history, the caches and the open views must follow.
    struct SyncedRows {
        QVector<portfolio::Transaction> added;
        QVector<QPair<portfolio::Transaction, portfolio::Transaction>> changed; ///< before, after
        QVector<portfolio::Transaction> removed;
        QStringList in_kind;         ///< of the added ones, those that stand for a position taken over
        bool fields_changed = false; ///< the portfolio is new here, or has another name, currency …
    };
    /// After that block was committed.
    void ledger_synced(const QString& portfolio_id, const SyncedRows& rows);
    /// The stored daily values that still describe the book, oldest first; `days` <= 0: all.
    QVector<portfolio::PortfolioSnapshot> daily_values(const QString& portfolio_id, int days = 0);
    /// Stores daily values another device computed from the same ledger.
    Result<void> add_daily_values(const QString& portfolio_id, const QVector<portfolio::PortfolioSnapshot>& rows);

    // ── Storage failures ─────────────────────────────────────────────────────
    /// Translated, user-facing text for a failed database call: `action` (what the
    /// user tried, already translated) followed by what it means. A missing table /
    /// column or an unreadable file is reported as "this profile's database cannot
    /// be read by this build"; the raw driver message is never part of the text.
    static QString storage_failure_text(const QString& action, const QString& raw_error);
    /// True when `raw_error` means the database does not have this build's schema
    /// (missing table / column, not a database, malformed file).
    static bool is_schema_failure(const QString& raw_error);
    /// The raw reason behind the operation_failed signal being delivered now (empty
    /// for a validation refusal). Read it from a slot connected to operation_failed.
    QString last_failure_details() const { return last_failure_details_; }
    /// The portfolio list could not be read (load_portfolios); empty when it could.
    QString load_failure_message() const { return load_failure_message_; }
    QString load_failure_details() const { return load_failure_details_; }

    /// Base units per ONE major unit of `ccy` on `date` from the cached daily FX history
    /// the ledger replay uses (forward-filled at most 5 days); nullopt when not loaded.
    /// GUI thread only. Lets views convert rows exactly as the summary does.
    std::optional<double> fx_on(const QString& ccy, const QString& base, const QDate& date) const {
        return historical_fx(ccy, base, date);
    }

  signals:
    void portfolios_loaded(QVector<portfolio::Portfolio> portfolios);
    /// The portfolio list could not be read: `message` is translated and user-facing
    /// (storage_failure_text), `details` the raw database reason.
    void portfolios_load_failed(QString message, QString details);
    void portfolio_created(portfolio::Portfolio portfolio);
    void portfolio_deleted(QString id);
    void portfolio_settings_changed(QString id);

    void summary_loaded(portfolio::PortfolioSummary summary);
    void summary_error(QString portfolio_id, QString error);

    void transactions_loaded(QVector<portfolio::Transaction> transactions);

    /// metrics.portfolio_id / metrics.window identify the request.
    void metrics_computed(portfolio::ComputedMetrics metrics);
    void snapshots_loaded(QString portfolio_id, QVector<portfolio::PortfolioSnapshot> snapshots);

    void asset_added(QString portfolio_id);
    void asset_sold(QString portfolio_id);
    /// A ledger row was added, edited or deleted and the affected position re-derived.
    void ledger_changed(QString portfolio_id);
    /// A user-initiated write was refused or failed (over-sell, bad input, DB
    /// error). Previously these were log-only and the action looked ignored.
    void operation_failed(QString portfolio_id, QString message);

    void export_complete(QString file_path);
    void export_failed(QString file_path, QString error);
    void import_complete(portfolio::ImportResult result);

    void market_analytics_loaded(QString portfolio_id, bool ok, QString error);

    /// Fired when a history rebuild finishes. point_count is the number of stored
    /// days that changed (0 when none did, or on failure).
    void history_backfilled(QString portfolio_id, int point_count);
    /// split_findings() changed.
    void split_findings_changed(QString portfolio_id);
    /// Daily exchange rates arrived: figures worked out with fx_on() or replay_ledger() may
    /// have been without them.
    void fx_history_loaded();

    /// market:info for some holdings arrived — call allocation() again.
    void allocation_updated(QString portfolio_id);

  private:
    PortfolioService();

    /// emit operation_failed with `details` (raw reason, may be empty) readable
    /// through last_failure_details() while the signal is delivered.
    void fail(const QString& portfolio_id, const QString& message, const QString& details = {});
    /// fail() for a failed repository call: storage_failure_text(action, raw) + raw as details.
    void fail_storage(const QString& portfolio_id, const QString& action, const std::string& raw);

    /// What a summary is built from.
    struct SummaryJob {
        QString portfolio_id;
        QVector<portfolio::PortfolioAsset> assets;
        portfolio::Portfolio portfolio;
        quint64 revision = 0;             ///< ledger_revision_ when the holdings were read
        QHash<QString, QuoteData> quotes; ///< by the asset's canonical (yfinance) symbol
    };
    /// The holdings were traded while their quotes were on the way: starts over with the new ones.
    bool restart_if_outdated(const SummaryJob& job);

    /// Quotes from the linked broker when there is one; false: ask the market-data service.
    bool try_broker_quotes(const SummaryJob& job);
    /// Asks the market-data service for every holding without a price, then finalize_summary().
    void complete_quotes(const SummaryJob& job);
    /// All quotes are in: read and replay the ledger on a worker, then finish_summary().
    void finalize_summary(const SummaryJob& job);
    /// On the GUI thread: value the book, cache / snapshot it, emit summary_loaded.
    void finish_summary(const SummaryJob& job, const portfolio::LedgerOptions& opt,
                        const QVector<portfolio::Transaction>& txns, const portfolio::LedgerResult& ledger);
    QHash<QString, quint64> summary_seq_; ///< latest finalize_summary request per portfolio

    /// Persist the level of `day` (YYYY-MM-DD) for every custom index built on this portfolio
    /// (PortfolioIndexLevel.h). A split that has become known since corrects what was recorded.
    void record_custom_index_values(const portfolio::PortfolioSummary& summary,
                                    const QVector<portfolio::Transaction>& ledger, const QString& day);

    void publish_market_analytics(const portfolio::MarketAnalytics& a);

    /// Load the last known-good risk-free rates from settings (once per process).
    void ensure_risk_free_loaded() const;

    /// Rows to store together, ids and entry times set.
    struct LedgerBatch {
        QVector<portfolio::Transaction> rows;
        QStringList in_kind;             ///< ids of BUYs that stand for a position taken over
        QHash<QString, AssetHint> hints; ///< by symbol
    };
    /// Re-derive the positions of `symbols` (quantity + average cost incl. fees) from the
    /// ledger, which was `before` until now. Only where the ledger explained the position
    /// before the change; otherwise the quantity delta is applied so positions that
    /// pre-date their transactions survive. Like store_rows(), for use in atomically().
    Result<void> reconcile_positions(const QString& portfolio_id, const QStringList& symbols,
                                     const QVector<portfolio::Transaction>& before,
                                     const QHash<QString, AssetHint>& hints = {});
    Result<void> store_rows(const QString& portfolio_id, const LedgerBatch& batch,
                            const QVector<portfolio::Transaction>& before);
    /// After store_rows() was committed: history marks, caches, sectors.
    void rows_stored(const QString& portfolio_id, const LedgerBatch& batch);
    /// What to tell the user after an import into a book that tracks cash, when its purchases cost
    /// more than was ever paid in (translated); empty when there is nothing to tell.
    QString cash_shortfall_note(const QString& portfolio_id);
    /// Why the ledger must not go from `before` to `after` (translated), empty when it may: a sale
    /// of `symbol` would exceed the units held on its date. `held`: the stored position.
    static QString uncovered_sale_text(const QString& symbol, double held,
                                       const QVector<portfolio::Transaction>& before,
                                       const QVector<portfolio::Transaction>& after);
    static double stored_quantity(const QString& portfolio_id, const QString& symbol);
    /// The purchases a list of holdings makes in a portfolio with these assets and this ledger, and
    /// in `out` the counts and texts for everything else.
    static LedgerBatch holdings_batch(const QString& portfolio_id, const QVector<portfolio::Transaction>& listed,
                                      const QVector<portfolio::PortfolioAsset>& assets,
                                      const QVector<portfolio::Transaction>& ledger, portfolio::HoldingsSource source,
                                      portfolio::HoldingsImport& out);

    /// Base per 1 major unit of `ccy` on `date` from the cached daily history
    /// (forward-filled at most 5 days).
    std::optional<double> historical_fx(const QString& ccy, const QString& base, const QDate& date) const;
    /// Ask FxRateService for the daily rates in `needs` (by currency) that are not loaded yet.
    void request_fx_history(const QHash<QString, portfolio::FxSpan>& needs, const QString& base);
    /// Ledger options for `p` (method, tax rules, base, historical FX lookup).
    portfolio::LedgerOptions ledger_options(const portfolio::Portfolio& p,
                                            const QHash<QString, QString>& quote_ccy = {});
    portfolio::TaxRules tax_rules_of(const portfolio::Portfolio& p);
    /// What the user has not picked, as the tax office of the home country has it.
    static portfolio::TaxRules with_home_tax_rules(portfolio::TaxRules rules);
    bool save_tax_rules(const QString& portfolio_id, const portfolio::TaxRules& rules);
    QHash<QString, portfolio::TaxRules> tax_rules_; ///< read from the settings once

    // ── Summary cache (P11) ──────────────────────────────────────────────────
    struct CachedSummary {
        portfolio::PortfolioSummary summary;
        qint64 timestamp = 0;
    };
    QHash<QString, CachedSummary> summary_cache_;
    QMutex cache_mutex_;
    static constexpr int kCacheTtlSec = 300; // 5 minutes

    /// Inputs of a summary that was incomplete for want of FX (spot or history):
    /// re-valued without a new quote fetch when the rates land.
    struct PendingValuation {
        SummaryJob job;
        QStringList waiting_spot; ///< major currencies without a spot rate to base
        bool waiting_history = false; ///< a daily FX history request is in flight
    };
    /// Re-value the pending summaries whose missing rates have arrived.
    void revalue_pending(bool history_arrived);
    QHash<QString, PendingValuation> fx_pending_;
    bool fx_refresh_scheduled_ = false;

    QString last_failure_details_;  ///< see last_failure_details()
    QString load_failure_message_;  ///< see load_failure_message()
    QString load_failure_details_;

    QHash<QString, portfolio::FxHistorySeries> fx_history_; ///< "CCY>BASE" -> daily closes
    QSet<QString> fx_history_requested_;                    ///< asked for, not answered yet

    // ── Risk-free rates (annual fraction) by base currency ──────────────────
    mutable QHash<QString, QPair<double, QString>> rf_by_ccy_; // ccy -> (rate, source)
    mutable bool rf_loaded_ = false;
    double rf_rate_ = 0;
    QString rf_source_;

    // ── Market analytics cache (P11) ─────────────────────────────────────────
    struct AnalyticsCacheEntry {
        QString key; // portfolio|date|benchmark|options|sorted holdings
        qint64 timestamp = 0;
        portfolio::MarketAnalytics data;
    };
    QHash<QString, AnalyticsCacheEntry> analytics_cache_; // portfolio_id → last result
    QHash<QString, QString> analytics_inflight_;          // portfolio_id → key being fetched
    static constexpr int kAnalyticsTtlSec = 30 * 60;

    // ── Metrics jobs ─────────────────────────────────────────────────────────
    QHash<QString, quint64> metrics_seq_; // portfolio_id|window -> latest request id

    // ── Allocation info ──────────────────────────────────────────────────────
    QHash<QString, InfoData> info_cache_;     // symbol -> fundamentals (from market:info)
    QSet<QString> info_subscribed_;
    QHash<QString, QSet<QString>> info_waiters_; // symbol -> portfolio ids waiting for it

    // ── Sector-resolved refresh debounce ─────────────────────────────────────
    QSet<QString> sector_refresh_pending_;

    // ── NAV history (PortfolioHistory.h) ─────────────────────────────────────
    /// Read from the settings once per process; the reference is short-lived (hash value).
    portfolio::HistoryState& history_state(const QString& portfolio_id);
    void save_history_state(const QString& portfolio_id);
    /// A ledger row was changed from `was` to `is` (null: it is new / deleted). Stored NAVs from the
    /// earlier of its dates on are out of date until they are rewritten; the rebuild is scheduled.
    void note_ledger_change(const QString& portfolio_id, const portfolio::Transaction* was,
                            const portfolio::Transaction* is);
    /// Many new rows; `in_kind`: see HistoryState.
    void note_rows_added(const QString& portfolio_id, const QVector<portfolio::Transaction>& rows,
                         const QStringList& in_kind);
    /// NAVs are stored in `p`'s base currency and cash setting from now on.
    void note_history_basis(const portfolio::Portfolio& p);
    /// ensure_history() shortly; collapses a burst of ledger changes into one rebuild.
    void schedule_history_replay(const QString& portfolio_id);
    void replay_history(const QString& portfolio_id, bool force);
    void finish_history_replay(const QString& portfolio_id, quint64 revision, const QString& started,
                               const QDate& last_close, const QDateTime& close_utc, const AnalyticsResult& r);
    /// What the reader of the figures must know about the stored history. `gaps`: holdings the
    /// ledger does not explain; `left_out`: stored days that no longer describe the book.
    QStringList history_notes(const QString& portfolio_id, const QVector<portfolio::LedgerGap>& gaps, int left_out);

    QHash<QString, portfolio::HistoryState> history_state_;
    QSet<QString> history_unreadable_;        ///< state could not be read: never written over
    QHash<QString, quint64> ledger_revision_; ///< counts changes of holdings and settings, to notice one meanwhile
    QSet<QString> history_running_;
    QHash<QString, QDateTime> history_retry_at_; ///< no automatic attempt before this time
    QSet<QString> replay_pending_;
};

} // namespace fincept::services

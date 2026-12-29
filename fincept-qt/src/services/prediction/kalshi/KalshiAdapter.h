#pragma once

#include "services/prediction/PredictionExchangeAdapter.h"
#include "services/prediction/kalshi/KalshiCredentials.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <memory>

namespace fincept::services::prediction::kalshi_ns {

class KalshiRestClient;
class KalshiWsClient;

/// Kalshi exchange adapter.
///
/// Owns its own REST client + WS client (unlike Polymarket which wraps
/// existing global singletons). Kalshi has no global singletons today —
/// this class IS the singleton-of-concerns for the Kalshi integration.
///
/// Phase 4 implements public read endpoints. Phase 7 wires RSA-PSS signed
/// trading methods via a Python bridge (py `cryptography` package).
class KalshiAdapter : public fincept::services::prediction::PredictionExchangeAdapter {
    Q_OBJECT
  public:
    explicit KalshiAdapter(QObject* parent = nullptr);
    ~KalshiAdapter() override;

    // Identity
    QString id() const override;
    QString display_name() const override;
    fincept::services::prediction::ExchangeCapabilities capabilities() const override;

    // Read
    void list_markets(const QString& category, const QString& sort_by, int limit, int offset) override;
    void list_events(const QString& category, const QString& sort_by, int limit, int offset) override;
    void search(const QString& query, int limit) override;
    void list_tags() override;
    void fetch_market(const fincept::services::prediction::MarketKey& key) override;
    void fetch_event(const fincept::services::prediction::MarketKey& key) override;
    void fetch_order_book(const QString& asset_id) override;
    void fetch_price_history(const QString& asset_id, const QString& interval, int fidelity) override;
    void fetch_recent_trades(const fincept::services::prediction::MarketKey& key, int limit) override;
    void fetch_trading_fee(const fincept::services::prediction::PredictionMarket& market) override;

    // WebSocket
    void subscribe_market(const QStringList& asset_ids) override;
    void unsubscribe_market(const QStringList& asset_ids) override;
    bool is_ws_connected() const override;

    // Auth / trading (Phase 7 — stubs here)
    bool has_credentials() const override;
    QString account_label() const override;
    void fetch_balance() override;
    void fetch_positions() override;
    void fetch_open_orders() override;
    void fetch_user_activity(int limit) override;
    void cancel_order(const QString& order_id) override;
    void cancel_all_for_market(const fincept::services::prediction::MarketKey& key, const QString& asset_id) override;

    void ensure_registered_with_hub() override;

    // Credential injection (Phase 5 will wire this via the account dialog).
    void set_credentials(const KalshiCredentials& creds);

    // ── Kalshi-specific public reads (pass through to REST client) ──────

    /// GET /exchange/status + /exchange/schedule. Results arrive on the
    /// exchange_* signals below.
    void fetch_exchange_status();
    void fetch_exchange_schedule();
    /// GET /markets/candlesticks (batch). Results arrive on batch_candles_ready.
    void fetch_batch_candles(const QStringList& tickers, int period_interval_min, qint64 start_ts, qint64 end_ts);
    /// GET /series/{series_ticker}. Result arrives on series_detail_ready.
    /// Cached per ticker — repeat calls are free.
    void fetch_series_detail(const QString& series_ticker);
    /// Lookup a cached series fee config without refetching. Returns an
    /// empty object if we haven't fetched this series yet.
    QJsonObject cached_series(const QString& series_ticker) const;
    /// GET /events?status=<status> (e.g. "settled" / "closed"). list_events() is hard-wired
    /// to status=open, so the SETTLED view had no way to show settled events. Results arrive
    /// on events_ready.
    void list_events_by_status(const QString& status, const QString& category, int limit);
    /// GET /historical/markets / candlesticks / trades.
    void fetch_historical_markets(const QString& series_ticker = QString(), int limit = 100,
                                  const QString& cursor = QString());
    void fetch_historical_candles(const QString& ticker, int period_interval_min, qint64 start_ts, qint64 end_ts);
    void fetch_historical_trades(const QString& ticker = QString(), int limit = 100, const QString& cursor = QString());

    // ── Kalshi-specific trading (pass through to Python bridge) ─────────

    /// A new limit price for a resting order: price_cents 1-99, of `side` ("yes" or "no").
    /// Result arrives on order_amended.
    void amend_order(const QString& order_id, const QString& side, int price_cents);
    /// GET /portfolio/orders/{order_id}. Result arrives on single_order_ready.
    void fetch_order(const QString& order_id);
    /// Cancels many orders in one request. Result arrives on orders_batch_cancelled.
    void cancel_orders_batch(const QStringList& order_ids);

    // ── Kalshi-specific account history (signed, Python bridge) ─────────
    // One page per call; an empty `cursor` asks for the first page. Rows arrive
    // on account_history_ready, normalised to flat maps (keys listed in the
    // .cpp); a failure arrives on error_occurred with the ctx returned by
    // history_ctx(kind).

    /// GET /portfolio/settlements — settlements still in Kalshi's live data set.
    void fetch_settlements(const QString& cursor = QString(), int limit = 100);
    /// GET /historical/fills — fills Kalshi has archived out of /portfolio/fills.
    void fetch_historical_fills(const QString& cursor = QString(), int limit = 200);
    /// GET /historical/orders — orders Kalshi has archived out of /portfolio/orders.
    void fetch_historical_orders(const QString& cursor = QString(), int limit = 200);

    /// History kinds, as carried by account_history_ready.
    static QString history_settlements() { return QStringLiteral("settlements"); }
    static QString history_fills() { return QStringLiteral("fills"); }
    static QString history_orders() { return QStringLiteral("orders"); }
    /// error_occurred ctx used by the fetch for `kind`.
    static QString history_ctx(const QString& kind);

  signals:
    // Kalshi-specific extensions (not on the base adapter interface).
    // Consumers cast to KalshiAdapter* to connect.
    void ws_trade_received(const fincept::services::prediction::PredictionTrade& trade);
    void ws_market_lifecycle_changed(const QString& ticker, const QString& status);

    void exchange_status_ready(const QJsonObject& status);
    void exchange_schedule_ready(const QJsonObject& schedule);
    void batch_candles_ready(const QHash<QString, fincept::services::prediction::PriceHistory>& histories);
    void series_detail_ready(const QString& series_ticker, const QJsonObject& series);

    void historical_markets_ready(const QVector<fincept::services::prediction::PredictionMarket>& markets,
                                  const QString& next_cursor);
    void historical_candles_ready(const fincept::services::prediction::PriceHistory& history, const QString& ticker);
    void historical_trades_ready(const QVector<fincept::services::prediction::PredictionTrade>& trades,
                                 const QString& next_cursor);

    void order_amended(const QString& order_id, bool ok, const QString& error);
    void single_order_ready(const fincept::services::prediction::OpenOrder& order);
    /// `order_ids` are the cancelled ones; `ok` = none was left out, else `error` says how many and why.
    void orders_batch_cancelled(const QStringList& order_ids, bool ok, const QString& error);

    /// One page of account history. `kind` is history_settlements() /
    /// history_fills() / history_orders(); `request_cursor` is the cursor the page
    /// was asked for (empty = first page), so a consumer can tell a fresh load
    /// from "load more"; an empty `next_cursor` means there are no more pages.
    void account_history_ready(const QString& kind, const QVariantList& rows, const QString& request_cursor,
                               const QString& next_cursor);

  protected:
    void send_order(const fincept::services::prediction::OrderRequest& req) override;
    void find_order(const fincept::services::prediction::PendingOrder& order,
                    std::function<void(const fincept::services::prediction::OrderLookup&)> done) override;
    QString new_client_order_id(const fincept::services::prediction::OrderRequest& req) const override;
    QString account_key() const override;

  private:
    void run_history(const QString& kind, const QString& command, const QString& cursor, int limit);
    void wire();
    void stub_unsupported(const QString& ctx);

    /// A failed command: what to tell the user, the bridge's reply (may be empty), and for place_order
    /// whether the order had left.
    using FailureHandler = std::function<void(const QString& message, const QJsonObject& reply, bool sending)>;
    /// Run a command against prediction_kalshi.py with the stored creds
    /// merged into `extra`. Invokes `on_ok` with the parsed JSON on
    /// success, `on_fail` on failure (without one, error_occurred() is emitted).
    void run_py(const QString& command, const QJsonObject& extra, std::function<void(const QJsonObject&)> on_ok,
                const QString& ctx, FailureHandler on_fail = {});
    QJsonObject creds_to_json() const;

    /// Kalshi asset IDs look like "TICKER:yes" / "TICKER:no". Split into
    /// (ticker, side). Returns ("", "") if malformed.
    static std::pair<QString, QString> split_asset_id(const QString& asset_id);

    std::unique_ptr<KalshiRestClient> rest_;
    std::unique_ptr<KalshiWsClient> ws_;
    KalshiCredentials creds_;
    bool hub_registered_ = false;

    /// Harvest the per-market facts later calls need (series ticker, open time)
    /// from any market the REST client returns.
    void remember_market(const fincept::services::prediction::PredictionMarket& m);

    // Tracks the last-requested price-history asset id so REST callbacks
    // can attach it to the emitted PriceHistory (Kalshi REST only returns
    // YES-side candles; a ":no" request is converted to 1 − YES).
    QString last_history_asset_id_;

    // Sequence number of the latest search(); replies of an older search are
    // dropped. Searches use callback-style REST calls, never markets_ready.
    int search_seq_ = 0;

    // Market ticker → series_ticker cache populated from markets_ready /
    // events_ready. Used by fetch_price_history to build the
    // /series/{s}/markets/{t}/candlesticks path without string heuristics.
    QHash<QString, QString> series_by_market_;

    // Market ticker → open_time (unix seconds). Start of the ALL chart range.
    QHash<QString, qint64> open_ts_by_market_;

    // Order id → market ticker, of every order listed or placed. A cancel has to name the
    // market: without it Kalshi may look for the order on another matching engine.
    QHash<QString, QString> ticker_by_order_;

    // The market whose fee was asked for last: its event is read first (it may have its own fees),
    // then, if it has none, its series.
    fincept::services::prediction::PredictionMarket fee_market_;
    QString fee_series_;

    // Cached /series/{ticker} responses. Keyed by series ticker. Populated
    // via fetch_series_detail; repeat fetches hit the cache.
    QHash<QString, QJsonObject> series_cache_;
};

} // namespace fincept::services::prediction::kalshi_ns

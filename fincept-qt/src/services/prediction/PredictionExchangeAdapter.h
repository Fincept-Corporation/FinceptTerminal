#pragma once

#include "services/prediction/PredictionTypes.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include <functional>
#include <optional>

namespace fincept::services::prediction {

/// Abstract base for every prediction-market exchange integration.
///
/// One instance per exchange exists for the lifetime of the process, owned
/// by PredictionExchangeRegistry. Adapters encapsulate REST, WebSocket,
/// type mapping, credential storage, and DataHub producer registration.
///
/// Lifecycle:
///   * UI calls list_markets/list_events/search/... and listens for the
///     matching *_ready signals. Calls are async; a single inflight
///     generation is enough for the browse panel (results arrive in order
///     the adapter decides).
///   * subscribe_market(asset_ids) triggers WS streaming. Price/orderbook
///     updates flow via DataHub topics AND the ws_*_updated signals.
///   * Authenticated methods no-op + emit error() if has_credentials() is
///     false. Screens must inspect has_credentials() before showing the
///     order ticket / portfolio panel.
class PredictionExchangeAdapter : public QObject {
    Q_OBJECT
  public:
    explicit PredictionExchangeAdapter(QObject* parent = nullptr) : QObject(parent) {}
    ~PredictionExchangeAdapter() override = default;

    // ── Identity ─────────────────────────────────────────────────────────

    virtual QString id() const = 0;           // "polymarket" | "kalshi"
    virtual QString display_name() const = 0; // "Polymarket", "Kalshi"
    virtual ExchangeCapabilities capabilities() const = 0;

    // ── Public / unsigned endpoints ──────────────────────────────────────

    virtual void list_markets(const QString& category, const QString& sort_by, int limit, int offset) = 0;
    virtual void list_events(const QString& category, const QString& sort_by, int limit, int offset) = 0;
    virtual void search(const QString& query, int limit) = 0;
    virtual void list_tags() = 0;
    virtual void fetch_market(const MarketKey& key) = 0;
    virtual void fetch_event(const MarketKey& key) = 0;
    virtual void fetch_order_book(const QString& asset_id) = 0;
    virtual void fetch_price_history(const QString& asset_id, const QString& interval, int fidelity) = 0;
    virtual void fetch_recent_trades(const MarketKey& key, int limit) = 0;

    /// What `market` charges for a trade; arrives on trading_fee_ready.
    virtual void fetch_trading_fee(const PredictionMarket& market) { emit trading_fee_ready(market.key.market_id, {}); }

    /// Optional — adapters without this endpoint may emit a "not supported"
    /// error() and return. Default impl is a no-op.
    virtual void fetch_top_holders(const MarketKey& key, int limit) {
        Q_UNUSED(key);
        Q_UNUSED(limit);
    }
    virtual void fetch_leaderboard(int limit) { Q_UNUSED(limit); }

    // ── Real-time (WebSocket) ────────────────────────────────────────────

    virtual void subscribe_market(const QStringList& asset_ids) = 0;
    virtual void unsubscribe_market(const QStringList& asset_ids) = 0;
    virtual bool is_ws_connected() const = 0;

    // ── Authenticated / trading ──────────────────────────────────────────

    virtual bool has_credentials() const = 0;
    virtual QString account_label() const = 0; // e.g. truncated wallet address
    virtual void fetch_balance() = 0;
    virtual void fetch_positions() = 0;
    virtual void fetch_open_orders() = 0;
    virtual void fetch_user_activity(int limit) = 0;
    virtual void cancel_order(const QString& order_id) = 0;
    virtual void cancel_all_for_market(const MarketKey& key, const QString& asset_id) = 0;

    // ── Orders ───────────────────────────────────────────────────────────
    // One at a time. An order without an answer (time-out, lost connection) may be at the
    // exchange, so it is never sent again: it is looked up, and until that settles it no other
    // order leaves. This state is the adapter's, not a screen's: closing the panel or choosing
    // another market does not arm the ticket again.

    /// Sends the order. order_placed tells what became of it; after OrderOutcome::Unknown it is
    /// emitted a second time when the look-up has found out. Refused while pending_order() is set.
    void place_order(const OrderRequest& req);
    /// The order that left and has not been answered for, if there is one.
    const std::optional<PendingOrder>& pending_order() const { return pending_; }
    /// Asks the exchange for the unconfirmed order again.
    void check_pending_order();
    /// The user has looked at the exchange and says that the unconfirmed order is not there.
    void dismiss_pending_order();

    /// Where the pending order is kept while the terminal is closed: one text, empty when there is none.
    struct OrderMemory {
        std::function<QString()> load;
        std::function<void(const QString&)> save;
    };
    /// From here on the pending order is kept in `memory`. One that is in it already was sent in an earlier run
    /// and never answered for: it comes back unconfirmed, and check_pending_order() looks it up.
    void use_memory(OrderMemory memory);

    // ── Hub registration ─────────────────────────────────────────────────

    /// Register this adapter's producers (WS + REST) with DataHub and
    /// install topic policies. Idempotent. Called from main.cpp once
    /// per adapter.
    virtual void ensure_registered_with_hub() = 0;

  signals:
    // Read
    void markets_ready(const QVector<fincept::services::prediction::PredictionMarket>& markets);
    void events_ready(const QVector<fincept::services::prediction::PredictionEvent>& events);
    void search_results_ready(const QVector<fincept::services::prediction::PredictionMarket>& markets,
                              const QVector<fincept::services::prediction::PredictionEvent>& events);
    void tags_ready(const QStringList& tags);
    void market_detail_ready(const fincept::services::prediction::PredictionMarket& market);
    void event_detail_ready(const fincept::services::prediction::PredictionEvent& event);
    void order_book_ready(const fincept::services::prediction::PredictionOrderBook& book);
    void price_history_ready(const fincept::services::prediction::PriceHistory& history);
    void recent_trades_ready(const QVector<fincept::services::prediction::PredictionTrade>& trades);
    void trading_fee_ready(const QString& market_id, const fincept::services::prediction::TradingFee& fee);
    void top_holders_ready(const QVariantList& holders);
    void leaderboard_ready(const QVariantList& entries);

    // WebSocket
    void ws_price_updated(const QString& asset_id, double price);
    void ws_orderbook_updated(const QString& asset_id, const fincept::services::prediction::PredictionOrderBook& book);
    void ws_connection_changed(bool connected);

    // Account / trading
    void credentials_changed(); // emitted when user adds/removes a credential set
    void balance_ready(const fincept::services::prediction::AccountBalance& balance);
    void positions_ready(const QVector<fincept::services::prediction::PredictionPosition>& positions);
    void open_orders_ready(const QVector<fincept::services::prediction::OpenOrder>& orders);
    void order_placed(const fincept::services::prediction::OrderResult& result);
    void pending_order_changed();
    void order_cancelled(const QString& order_id, bool ok, const QString& error_message);
    void account_activity_ready(const QVariantList& activities);

    void error_occurred(const QString& context, const QString& message);

  protected:
    /// Sends `req` (its client_order_id is set) and calls finish_order exactly once.
    virtual void send_order(const OrderRequest& req) = 0;
    /// Asks the exchange for `order` and calls `done` exactly once.
    virtual void find_order(const PendingOrder& order, std::function<void(const OrderLookup&)> done) = 0;
    /// An id for a new order; the exchange returns it with the order.
    virtual QString new_client_order_id(const OrderRequest& req) const;
    /// Tells accounts apart: an order can only be looked up in the account that sent it. Never logged.
    virtual QString account_key() const = 0;
    void finish_order(OrderResult result);

    /// How long to wait before each look-up: exchanges list an order a little after they took it.
    QVector<int> lookup_delays_ms_{3000, 7000, 15000};

  private:
    void look_up(int attempt);
    void settle(OrderResult result);
    void set_unconfirmed(const QString& reason);
    void remember();
    QString account_hash() const;

    std::optional<PendingOrder> pending_;
    QString pending_account_; ///< account_hash() of the account that sent it
    OrderMemory memory_;
    quint64 lookup_seq_ = 0; ///< a late answer to an earlier look-up is dropped
};

} // namespace fincept::services::prediction

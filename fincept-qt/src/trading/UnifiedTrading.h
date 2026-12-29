#pragma once
// Unified Trading — routes orders to live broker or paper trading engine

#include "trading/BrokerAccount.h"
#include "trading/BrokerRegistry.h"
#include "trading/TradingTypes.h"

#include <QObject>

#include <functional>
#include <optional>

namespace fincept::trading {

class ActionCenter;

/// "This thread is executing an order a person approved in the Action Center."
/// UnifiedTrading's approval gate (trading/OrderApprovalRule.h) lets such an order
/// through instead of queueing it a second time. Only ActionCenter can create one
/// (private constructor, friend; not copyable), so no screen, service, workflow or
/// script outside src/trading can claim an approval it does not have. Thread-local:
/// it covers the synchronous call it wraps on the creating thread — the
/// place_order / place_basket_orders / place_split_orders ENTRY, where the gate runs —
/// and nothing that runs later or elsewhere.
class ApprovedOrderScope {
  public:
    ~ApprovedOrderScope();
    ApprovedOrderScope(const ApprovedOrderScope&) = delete;
    ApprovedOrderScope& operator=(const ApprovedOrderScope&) = delete;
    /// True while a scope is open on the calling thread.
    static bool active();

  private:
    friend class ActionCenter;
    ApprovedOrderScope();
};

class UnifiedTrading : public QObject {
    Q_OBJECT
  public:
    static UnifiedTrading& instance();

    // True when `account_id` is in PAPER mode AND that PAPER mode runs on the broker's own
    // paper venue (e.g. Alpaca paper-api) instead of the local pt_* simulator: the broker
    // offers native paper and the account's stored credentials are positively its paper
    // environment (IBroker::is_paper_environment). Every order/cancel/modify/close below
    // follows this same decision, and the UI mode tag stays "paper".
    // Fails CLOSED: live keys, an unidentifiable environment or a broker that has not opted
    // in all answer false and keep the local simulator, so a "paper" ticket can never reach a
    // real exchange. Reads credentials from secure storage — call from user-action paths,
    // not per tick.
    bool uses_native_paper(const QString& account_id) const;

    /// `message` of a success is what the user should know about the order, mostly nothing. A stop and
    /// target (UnifiedOrder::stop_loss / take_profit) go out with the entry where the broker takes
    /// them, else they follow when it has filled (ExitPlans).
    /// What a person sends (source "ticket") is cut up when the exchange does not take so much in one
    /// order; `order_id` is the first one's then, and `message` says how many went out.
    UnifiedOrderResponse place_order(const QString& account_id, const UnifiedOrder& order);
    /// The most the exchange takes of this instrument in one order, in whole lots; 0 = no limit known.
    static double largest_order(const QString& symbol, const QString& exchange);
    UnifiedOrderResponse cancel_order(const QString& account_id, const QString& order_id);

    /// `order_id` of the answer is the order's id from now on: some venues replace the order.
    /// BLOCKING (broker round-trips): call from a worker.
    UnifiedOrderResponse change_order(const QString& account_id, const QString& order_id, const OrderEdit& edit);

    /// Trigger orders (GTT): they wait at the broker, or in the simulator of a paper account, until
    /// the price reaches a trigger. Validated, risk-checked and audited like every order. `source` as
    /// UnifiedOrder::source. BLOCKING for a broker account: call from a worker.
    GttPlaceResponse place_gtt(const QString& account_id, const GttOrder& order, const QString& source = {});
    ApiResponse<GttOrder> modify_gtt(const QString& account_id, const QString& gtt_id, const GttOrder& order,
                                     const QString& source = QStringLiteral("ticket"));
    ApiResponse<QJsonObject> cancel_gtt(const QString& account_id, const QString& gtt_id);
    ApiResponse<QVector<GttOrder>> list_gtts(const QString& account_id);

    /// The broker's order book right now. Broker accounts only. BLOCKING: call from a worker.
    ApiResponse<QVector<BrokerOrderInfo>> order_book(const QString& account_id);

    /// What the broker says is held of an instrument right now, negative for a short. For a delivery
    /// product that includes the holdings. Broker accounts only. BLOCKING: call from a worker.
    ApiResponse<double> quantity_held(const QString& account_id, const QString& symbol, const QString& exchange,
                                      const QString& product);

    // Broadcast order to multiple accounts simultaneously
    // Each account gets an independent order — different credentials, different fills.
    // Returns one result per account. Safe to call from background thread.
    struct BroadcastResult {
        QString account_id;
        QString display_name;
        UnifiedOrderResponse response;
    };
    QVector<BroadcastResult> broadcast_order(const QStringList& account_ids, const UnifiedOrder& order);

    // --- Phase 1: Bulk operations (OpenAlgo bridge) ---
    /// The stops and targets of open positions (ExitPlans) stay: they go with their position.
    ApiResponse<CancelAllResult> cancel_all_orders(const QString& account_id);
    /// Close positions as they are at the broker right now, shorts first.
    enum class Positions {
        All,
        NotDelivery, ///< what is carried as delivery stays
    };
    ApiResponse<CloseAllResult> close_all_positions(const QString& account_id, Positions which = Positions::All);
    // Close one whole position (opposite side, reduce-only by construction) — no approval
    // gate. Its own stop and target (ExitPlans) are taken back first, and put back when the
    // broker refuses the close. `exchange` / `product_type` empty = whichever there is.
    // `source`: who asked (UnifiedOrder::source format, e.g. workflow_exit:<id>),
    // written to the close's audit lines; empty = not stated.
    ApiResponse<OrderPlaceResponse> close_position(const QString& account_id, const QString& symbol,
                                                   const QString& exchange, const QString& product_type = {},
                                                   const QString& source = {});
    // Exit a DELIVERY holding (demat stock), not a position. close_position() only scans
    // the broker's positions book, which never contains demat holdings, so it answers
    // "Position not found" for them on every broker that keeps the two books apart.
    // Broker-routed accounts: re-reads the broker's holdings book, refuses when the
    // holding is gone, short, or now smaller than `quantity` (the amount the user saw and
    // confirmed), then sends exactly one SELL / MARKET / Delivery order for `quantity`
    // on `exchange` through place_order() (validation, risk gate, idempotency stamp).
    // `exchange` must be non-empty. Local paper accounts: delegates to the simulator's
    // close_position(..., "CNC"). BLOCKING (broker round-trips): call from a worker.
    ApiResponse<OrderPlaceResponse> close_holding(const QString& account_id, const QString& symbol,
                                                  const QString& exchange, double quantity);
    ApiResponse<SmartOrderResult> place_smart_order(const QString& account_id, const SmartOrder& order);
    ApiResponse<QVector<BrokerQuote>> get_multi_quotes(const QString& account_id,
                                                       const QVector<QPair<QString, QString>>& symbols);
    ApiResponse<MarketDepth> get_market_depth(const QString& account_id, const QString& symbol,
                                              const QString& exchange);

    // --- Basket & Split orders ---
    // Both run asynchronously on a background thread (orders are placed
    // sequentially in batches/chunks with sleeps between) and deliver their
    // result back on the caller's thread via the supplied callback.
    void place_basket_orders(const QString& account_id, const BasketOrderRequest& basket,
                             std::function<void(const BasketOrderResult&)> callback);
    void place_split_orders(const QString& account_id, const SplitOrderRequest& request,
                            std::function<void(const SplitOrderResult&)> callback);

    // --- Basket unwind (partial-failure recovery) ---
    // A multi-leg basket is NOT atomic: legs go out one by one, so a failure part
    // way leaves the placed legs as naked exposure (e.g. the short leg of a spread
    // without its hedge). unwind_basket_legs() undoes the legs that were placed:
    // for each successful leg it reads the broker's order book (truth, not our
    // request), cancels any unfilled remainder, re-reads the book, then sends an
    // opposite-side MARKET order for exactly the FILLED quantity in the same
    // product, through place_order() (validation + risk gate + rate limit).
    // Never reverses a leg whose fill it cannot verify — it reports it instead.
    // `source`: provenance of the reversal orders (UnifiedOrder::source format, e.g.
    // algo_exit:<deployment id> — then the approval rule applies to them as to any exit);
    // empty = not stated. BLOCKING (broker round-trips): call from a worker thread.
    struct UnwindLegResult {
        QString symbol;
        QString order_id;
        bool ok = false;
        QString action; // what was done, e.g. "cancelled remainder; reversed 50"
        QString error;
    };
    QVector<UnwindLegResult> unwind_basket_legs(const QString& account_id,
                                                const QVector<BasketOrderResult::OrderResult>& legs,
                                                const QString& source = {});

    UnifiedTrading(const UnifiedTrading&) = delete;
    UnifiedTrading& operator=(const UnifiedTrading&) = delete;

  private:
    UnifiedTrading() = default;

    /// Send one order that has passed the checks, to the simulator or the broker: audited, paced to
    /// the broker's rate limit, timed, its stop and target attached. Any thread.
    /// `closes`: how much of it closes an older position; not given = looked up.
    UnifiedOrderResponse send(const BrokerAccount& account, const UnifiedOrder& order,
                              std::optional<double> closes = std::nullopt);
    UnifiedOrderResponse send_in_pieces(const BrokerAccount& account, const UnifiedOrder& order,
                                        const QVector<double>& pieces);
    UnifiedOrderResponse send_to_simulator(const BrokerAccount& account, const UnifiedOrder& order);
    UnifiedOrderResponse send_to_broker(const BrokerAccount& account, const UnifiedOrder& order,
                                        std::optional<double> closes);
};

} // namespace fincept::trading

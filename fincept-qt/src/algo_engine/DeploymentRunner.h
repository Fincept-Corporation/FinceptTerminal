// src/algo_engine/DeploymentRunner.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/BookCheck.h"
#include "algo_engine/CandleAggregator.h"
#include "algo_engine/ExecutionModel.h"
#include "algo_engine/OrderSizing.h"
#include "algo_engine/PaperFillRules.h"
#include "algo_engine/PositionManager.h"
#include "algo_engine/RiskLimits.h"
#include "algo_engine/fno/FnoDataBridge.h"
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QDate>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace fincept::core::market {
struct Venue;
}

namespace fincept::algo {

class DeploymentRunner : public QObject {
    Q_OBJECT
  public:
    explicit DeploymentRunner(const fincept::services::algo::AlgoDeployment& deployment,
                              const fincept::services::algo::AlgoStrategy& strategy, QObject* parent = nullptr);
    ~DeploymentRunner() override;

    /// `paused` = the user had paused it before the terminal closed: it starts paused.
    void set_start_paused(bool paused) { start_paused_ = paused; }
    void start();
    void pause();
    void resume();
    /// The user's stop: ends the deployment for good. While a live order is still on its way the
    /// runner stays (status "stopping") until the broker says what became of it, so that the
    /// fill is recorded; then it reports "stopped".
    void stop();
    /// End with the process: everything is saved and the deployment stays 'running' in the
    /// database, so the next start goes on with it. Never reports a stop.
    void shutdown();
    bool is_running() const { return running_.load(); }
    bool is_paused() const { return paused_.load(); }
    QString deployment_id() const { return deployment_.id; }
    /// Immutable after construction - safe to read from any thread.
    const fincept::services::algo::AlgoDeployment& deployment() const { return deployment_; }

    /// Kill switch, callable from ANY thread: from this moment the runner emits no
    /// further order signal (entries, exits, stop-loss/take-profit), even if the
    /// engine thread has not yet processed the queued stop(). AlgoEngine sets it
    /// first on every stop so a busy or hung engine thread cannot keep trading.
    void request_stop() { stop_flag_->store(true); }
    bool stop_requested() const { return stop_flag_->load(); }
    /// The same flag for work that may outlive the runner (an order waiting for its turn).
    std::shared_ptr<const std::atomic<bool>> stop_flag() const { return stop_flag_; }

    // Set the GUI-thread FnoDataBridge so F&O runners can request chain snapshots
    // and pin their legs. Called from AlgoEngine::start_deployment on the calling
    // thread before the runner is moved to the engine thread. Consumption is P3.3.
    void set_fno_bridge(fincept::algo::fno::FnoDataBridge* bridge) { fno_bridge_ = bridge; }

    AlgoMetrics metrics() const;
    AlgoPosition position() const;

    /// What this deployment holds, contract by contract, and what it is just about to
    /// (engine thread).
    QVector<book::Claim> claims() const;
    /// PAPER, booked in the paper account `portfolio_id`: what this deployment holds of it (engine
    /// thread).
    std::optional<book::Claim> paper_claim(const QString& portfolio_id) const;
    /// The order that is on its way, if any (engine thread).
    struct InFlight {
        AlgoOrderSignal signal;
        int64_t submitted_ms = 0;
    };
    std::optional<InFlight> in_flight() const;
    /// The broker's book was read on behalf of an exit that is about to be sent. True when the
    /// exit may go out; otherwise it is taken back and the reason reported (engine thread).
    bool on_exit_book(const book::Verdict& verdict);

    /// Error toast, from any thread.
    static void post_alert(const QString& message);

  signals:
    void trade_executed(const fincept::algo::AlgoTradeRecord& trade);
    void metrics_updated(const QString& deployment_id, const fincept::algo::AlgoMetrics& metrics);
    void status_changed(const QString& deployment_id, const QString& status);
    void order_requested(const fincept::algo::AlgoOrderSignal& signal);
    void error_occurred(const QString& deployment_id, const QString& error);
    // Real-time snapshot for the Dashboard (LTP, P&L, position, per-condition status).
    void live_update(const QString& deployment_id, const fincept::algo::AlgoLiveSnapshot& snap);
    // Result of request_flatten(): `flat` = no position is open any more (closed
    // through the normal exit path, or there was none).
    void flatten_finished(const QString& deployment_id, bool flat, const QString& detail);
    // Requests to the engine, which owns the way to the broker:
    // compare the open position with the broker's book → on_book_checked(),
    void book_check_requested(const QString& deployment_id);
    // look up an order whose outcome is not known → on_order_filled / rejected / unconfirmed.
    // An empty id: the broker never answered the order (see on_order_unanswered),
    void fill_check_requested(const QString& deployment_id, const QString& broker_order_id);
    // find out what became of an approval request from before a restart → on_approval_resolved,
    void approval_check_requested(const QString& deployment_id, const QString& approval_id);
    // take an approval request back that nobody has answered yet.
    void approval_withdrawn(const QString& approval_id, const QString& reason);

  public slots:
    // PAPER: the simulator accepted the order. It fills on the NEXT quote — the
    // next bar's open for a bar strategy, as in the backtest — at that price moved
    // adversely by the cost model's slippage, with the model's fees deducted.
    void on_paper_order_accepted(const QString& sim_order_id);
    // Close the open position (equity or F&O basket) through the normal exit path —
    // emit_order_signal → AlgoEngine::execute_order, i.e. paper simulation or the
    // live broker with its approval queue and fill confirmation — then report
    // flatten_finished. No new entries are taken meanwhile. Engine thread.
    void request_flatten();
    // A CONFIRMED fill (paper simulation, or the broker order book reporting the
    // order complete). fill_price <= 0 / fill_qty <= 0 fall back to the signal's
    // reference price / quantity. `known_fees` = what was charged for it; below 0 it is
    // worked out from the cost model.
    void on_order_filled(const QString& broker_order_id, double fill_price, double fill_qty, double known_fees = -1);
    void on_order_rejected(const QString& broker_order_id, const QString& reason);
    // The order in flight was never sent (the deployment is being stopped).
    void on_order_not_sent(const QString& reason);
    // LIVE: the order was sent and no usable answer came back: the broker may have it or not.
    // It stays in flight until the engine has looked for it in the broker's order book
    // (UnansweredOrder.h) → on_order_rejected (it never arrived) or on_order_unconfirmed.
    void on_order_unanswered(const QString& detail);
    // The broker's book, compared with everything this deployment holds.
    void on_book_checked(const fincept::algo::book::Verdict& verdict);
    // LIVE: the broker ACCEPTED the order (acceptance is not a fill). The order
    // stays in flight — no position is recorded — until the engine's order-book
    // check reports it filled (on_order_filled), dead (on_order_rejected) or
    // unknown (on_order_unconfirmed). `note`: what the user should know about how it was
    // sent ("Sent as a limit order at ..."), if anything.
    void on_order_accepted(const QString& broker_order_id, const QString& note = {});
    // LIVE: an order of only `quantity` is on its way: what the approval queue takes at once.
    void on_order_size(double quantity);
    // LIVE: accepted, but only for `quantity`; `what` tells the user what became of the rest.
    void on_order_sent_in_part(const QString& broker_order_id, double quantity, const QString& what);
    // LIVE: the fill could not be confirmed (order still open / missing / book
    // unreadable after the bounded check). Fail safe: no position is recorded and
    // the deployment latches — it places NO further order (entry, exit or
    // stop-loss) until the user stops it and checks the broker.
    void on_order_unconfirmed(const QString& broker_order_id, const QString& detail);
    // Semi-Auto approval gate (ActionCenter). The engine calls the first when it
    // parks the in-flight order in the approval queue instead of sending it, and
    // the second when the user approves or rejects it. The in-flight guard is
    // held throughout, so a deployment cannot stack duplicate approval requests
    // while one is waiting on a human.
    void on_order_queued_for_approval(const QString& approval_id);
    void on_approval_resolved(const QString& approval_id, bool approved, const QString& broker_order_id,
                              const QString& detail);
    // Multi-leg F&O basket fills (P3.4). One call per leg from AlgoEngine::execute_basket.
    // Fills accumulate; once every leg of the in-flight basket is accounted for, an
    // entry records the basket position (record_entry_legs) and an exit realizes it
    // (record_exit_legs). If any leg was rejected on entry the basket is abandoned
    // (the engine has already rolled back the filled legs at the broker).
    void on_leg_filled(int leg_index, const fincept::algo::AlgoOrderLeg& leg, double fill_price, double fill_qty);
    void on_leg_rejected(int leg_index, const QString& reason);

  private slots:
    void on_candle_closed(const fincept::algo::OhlcvCandle& candle);
    void on_tick_data(const QVariant& data);
    void on_heartbeat();
    // F&O: feeds the underlying's spot from the option-chain snapshot whenever the
    // broker quote feed on the underlying is silent (index underlyings such as
    // NIFTY are not resolvable on every broker's account quote stream).
    void on_fno_spot_poll();

  private:
    struct PendingOrder {
        QString broker_order_id;
        AlgoOrderSignal signal;
        int64_t submitted_ms = 0;
        // Set when the order was parked in the Semi-Auto approval queue instead of
        // being sent. approval_id is ActionCenter's pending id; it keys the
        // approve/reject callback back to this exact order.
        bool awaiting_approval = false;
        QString approval_id;
        // LIVE: accepted by the broker, fill confirmation pending (never purged
        // as a "lost ack" — the engine's bounded order-book check resolves it).
        bool awaiting_fill = false;
        // LIVE: fill could not be confirmed — held (blocks every order) until a later
        // look at the order book settles it or the user stops the deployment.
        bool unconfirmed = false;
        // LIVE: sent, but the broker never answered: there is no order id to ask for.
        bool unanswered = false;
        bool basket = false; // several legs (they are not saved with the state)
        // PAPER: accepted by the simulator, fills on the next quote.
        bool paper_working = false;

        bool is_live() const { return signal.mode == QLatin1String("live"); }
        bool is_entry() const { return signal.reason == QLatin1String("entry_signal"); }
    };

    bool is_live() const { return deployment_.is_live(); }
    void stop_timers_and_feed();
    void finish_stop();
    QString stop_wait_message() const;
    // True while a live order's outcome is still open and may yet be reported.
    bool order_in_flight() const;
    // Can the broker's order book still tell what became of this order?
    bool can_be_looked_up(const PendingOrder& order) const;
    // Every path that ends an order comes through here last.
    void after_order_settled();
    // The new trading day starts from the position's last value: before the first price of the
    // day is applied, on whichever of a quote and the heartbeat comes first.
    void roll_day_if_needed();
    // ── Prices ──
    // A paper deployment without a broker lives on the terminal's public prices.
    bool uses_public_prices() const;
    // Where the prices come from, for the user.
    QString price_source() const;
    using BarsCallback =
        std::function<void(bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of_ms, const QString& error)>;
    // Reads the last `lookback_days` of bars; `done` runs on the engine thread while this lives.
    void fetch_bars(int lookback_days, BarsCallback done);
    void request_history();
    // `as_of_ms`: how far the bars reach (FetchedBars::as_of_ms).
    void on_history(bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of_ms, const QString& error);
    // Public prices come every 30 seconds: a bar made of them lacks the extremes in between and
    // most of the volume. The provider's own bar replaces it before the rules see it.
    void refine_bars();
    void on_bars_refined(bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of_ms);
    // The session of the feed's exchange, for paper orders and for how long prices are missing.
    paper_fill::Session session(int64_t now_ms) const;
    // A usable price arrived.
    void on_price_seen(int64_t now_ms);
    // What holds the deployment back right now; tells the user when it changes.
    void update_hold(int64_t now_ms);
    void set_hold(AlgoHold hold, const QString& reason);
    // ── Orders and the broker's book ──
    void ask_for_book_check(int64_t now_ms);
    // Ends the order in flight without any effect on the position.
    std::optional<PendingOrder> take_order(const QString& broker_order_id);
    // An exit was decided but the position (or part of it) is still open: send it again.
    void retry_open_exit();
    // No order leaves any more until the difference is settled; `reason` is for the user.
    void block_orders(const QString& reason);
    void unblock_orders();
    QString book_difference_text(const book::Verdict& verdict) const;
    void adopt_broker_quantity(const book::Verdict& verdict);
    // F&O: the contracts of the open basket have stopped trading.
    void settle_expired_basket(int64_t now_ms);
    // ── Saved state (algo_deployment_state) ──
    QJsonObject state_json() const;
    bool save_state();
    // A fill with everything that follows from it, in one database transaction.
    void save_fill(const QVector<AlgoTradeRecord>& trades);
    bool restore_saved_state();
    void restore_legacy_state();
    void check_orders_after_restart();
    // The rules on the newest closed bar; a daily bar is evaluated once, across restarts.
    void evaluate_closed_bars();
    void evaluate_missed_daily_bar();
    // Closed bars plus the forming one, whose close is the live price.
    bool update_live_window();
    // Symbol whose price drives the deployment: the traded symbol for equity, the
    // UNDERLYING for F&O (an F&O deployment carries no single symbol).
    QString feed_symbol() const;
    /// Where feed_symbol() is listed: the deployment's exchange, or the cash exchange behind its
    /// derivatives segment (NFO → NSE). RELIANCE has other prices on BSE than on NSE.
    QString feed_exchange() const;
    bool is_fno() const;
    // Expiry whose chain the runner reads: the open basket's expiry, else the
    // strategy's expiry rule resolved against today's expiry list.
    QString fno_chain_expiry();
    // The chain an F&O entry takes its contracts and prices from; without rows, and `why`,
    // while there is none of the last minutes.
    fincept::services::options::OptionChain entry_chain(QString* why);
    // Best current price for an activity snapshot.
    double current_mark() const;
    // Surfaces a rejected order on the Dashboard card + error stream; alerts after
    // repeated EXIT rejections (the position is still open).
    void report_rejection(bool was_exit, const QString& what, const QString& reason);
    // Live market data: subscribe to the shared per-account quote feed via
    // DataStreamManager (the same feed the Equity watchlist uses). Quotes arrive
    // on the engine thread via on_tick_data(). No private broker polling — one
    // connection per (account, symbol) is shared across all consumers.
    void start_market_data();
    void stop_market_data();
    // Evaluates entry/exit each tick (live timeframe only). A crossing is measured from the
    // window of the tick before, so it is found tick to tick and not only bar to bar.
    void evaluate_live();
    // Pushes the real-time snapshot (LTP, P&L, position, per-condition status) to
    // the Dashboard, throttled. `note` is a short activity line; `kind` files it in the
    // deployment's log (empty = read it from the note).
    void emit_live_snapshot(double price, const QString& note, const QString& kind = {});
    // `previous` = the window of the tick before (per-tick mode), else null.
    void evaluate_entry(const QVector<OhlcvCandle>& candles, const QVector<OhlcvCandle>* previous = nullptr);
    // An entry signal that cannot become an order: told once per distinct reason, or a per-tick
    // strategy would fill the log with it.
    void refuse_entry(const QString& why);
    // Units of the next entry at `price`, by the deployment's sizing rule; 0 = not even one lot.
    double entry_units(double price) const;
    void evaluate_exit(const QVector<OhlcvCandle>& candles, const QVector<OhlcvCandle>* previous = nullptr);
    // Builds the exit order for the open position (equity side/qty or the F&O
    // basket's closing legs). False when nothing is open.
    bool build_exit_signal(const QString& reason, double ref_price, AlgoOrderSignal& out);
    // The deployment's extra entry limits (trades per day, entry window, regular
    // session only, flatten in progress). Only ever BLOCKS entries; `why` = reason.
    bool entry_gates_allow(QString* why) const;
    // Fills a paper order waiting for its next quote (see on_paper_order_accepted), if this one
    // is a price of the running session.
    void fill_waiting_paper_order(double price, int64_t quote_ms);
    // Fills it at `price` whatever the hour, in the paper account too when it is booked there.
    void fill_paper_order(double price);
    bool paper_order_waits() const;
    int64_t paper_wait_limit_ms() const;
    // Does an order placed at `placed_ms`, which this start found waiting, still wait rightly?
    bool paper_order_still_due(int64_t placed_ms) const;
    // PAPER, booked in a paper account: the account is right about what is held. Takes over what
    // was closed there by hand or at the end of the session.
    void follow_paper_account(int64_t now_ms);
    // Commission + taxes of a fill per the cost model (paper: what the simulator
    // charges; live: an ESTIMATE — brokers do not report fees with the fill).
    double estimate_fees(const QString& side, double qty, double price) const;
    // ATR(14) of the closed bars (slippage scaling); NaN when not enough bars.
    double recent_atr() const;
    // Every entry + exit leaf evaluated on `candles` (full details, stable rows).
    QVector<AlgoConditionStatus> condition_rows(const QVector<OhlcvCandle>& candles,
                                                const QVector<OhlcvCandle>* previous = nullptr) const;
    // Exchange trading date of now, also as yyyymmdd — daily-limit rollover, expiries.
    QDate exchange_today() const;
    int today_key() const;
    // Realized + unrealized P&L into algo_equity_snapshots (throttled unless forced).
    void persist_equity_snapshot(bool force);
    // One line into algo_events (signal / order / fill / reject / risk / info).
    void log_event(const QString& kind, const QString& message);
    void emit_order_signal(const AlgoOrderSignal& signal);
    bool persist_trade(const AlgoTradeRecord& trade);
    bool persist_metrics();
    // True when the runner holds an open position of EITHER kind — a single-symbol
    // equity position or a multi-leg F&O basket. Entry/exit routing must treat a
    // basket as "in position" or it would keep re-entering (has_position() alone
    // only sees the single-symbol path).
    bool in_position() const;
    // Persist / clear the open F&O basket on the algo_deployments row, where the rest of the
    // terminal reads it (resolved_legs_json + resolved_expiry).
    void persist_resolved_legs();
    void clear_resolved_legs();
    // Continue the open position, risk state and orders of the last session (no-op for a
    // fresh deploy — no row yet).
    void restore_state_from_db();
    void update_deployment_status(const QString& status, const QString& message = {});

    fincept::services::algo::AlgoDeployment deployment_;
    fincept::services::algo::AlgoStrategy strategy_;
    Timeframe timeframe_;
    fincept::algo::fno::FnoDataBridge* fno_bridge_ = nullptr; // not owned; lives on main thread
    QString resolved_expiry_; // F&O: expiry chosen at entry; used to key the chain snapshot for leg marks

    std::unique_ptr<CandleAggregator> aggregator_;
    std::unique_ptr<PositionManager> position_mgr_;

    const fincept::core::market::Venue* venue_ = nullptr; // exchange calendar of the feed symbol
    CostModel cost_model_;          // paper fill realism + estimated live fees
    OrderSizing sizing_;            // how large an entry is
    DeploymentRiskLimits limits_;   // extra (more conservative) entry / drawdown limits
    QVector<AlgoConditionStatus> cond_rows_; // last closed-bar evaluation (bar strategies)
    int64_t cond_rows_ms_ = 0;
    int64_t last_equity_snap_ms_ = 0;
    double last_equity_snap_value_ = 0;
    bool flatten_pending_ = false;  // request_flatten() in progress
    int64_t flatten_started_ms_ = 0;
    // request_flatten() was called: the stop follows, from another thread. Until it is here a rule
    // that still holds must not enter again. Never reset.
    bool leaving_ = false;
    QString last_gate_note_;        // last entry-gate refusal (de-dupes the activity line)

    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::shared_ptr<std::atomic<bool>> stop_flag_ = std::make_shared<std::atomic<bool>>(false);
    bool start_paused_ = false;
    bool stopping_ = false; // stop() is waiting for the order in flight
    QTimer* heartbeat_timer_ = nullptr;
    bool first_tick_logged_ = false; // log the first live quote once, for trackability

    // Prices: when the last usable one arrived, and what is told when none does.
    int64_t started_ms_ = 0;
    int64_t last_price_ms_ = 0;       // when it arrived; 0 = none since the start
    int64_t last_price_stamp_ms_ = 0; // its own time
    int64_t last_leg_marks_ms_ = 0;   // F&O: every open leg had a fresh price
    int64_t feed_opened_ms_ = 0;

    int64_t no_price_alert_ms_ = 0; // last alert about missing prices
    AlgoHold hold_ = AlgoHold::None;
    QString hold_reason_;

    // Warm-up history. Quotes and the stop-loss do not wait for it, the rules do.
    bool history_pending_ = false;
    int64_t history_asked_ms_ = 0;
    int64_t history_retry_ms_ = 0; // 0 = no retry due
    int history_failures_ = 0;
    QString history_error_;
    int last_eval_day_ = 0;       // exchange date of the last daily bar the rules have seen
    bool refine_pending_ = false; // a closed bar waits for the provider's version of it
    int64_t refine_asked_ms_ = 0;
    bool paper_wait_told_ = false; // the user knows what the paper order in flight waits for

    // Per-tick mode: the window of this tick and of the one before.
    QVector<OhlcvCandle> live_window_;
    QVector<OhlcvCandle> prev_live_window_;

    // The broker's book against this deployment's position.
    book::Watch book_watch_;
    int64_t book_next_ms_ = 0;        // next check is due
    bool adopt_on_next_book_ = false; // RESUME after a difference: go on with what the broker holds
    QString blocked_reason_;          // not empty: no order of any kind is sent
    QString open_exit_reason_;        // an exit was decided and is not done yet
    int64_t reject_backoff_ms_ = 0;
    int64_t fill_recheck_ms_ = 0;    // unconfirmed order: next look at the order book
    QString unconfirmed_text_;       // what the user is told about it
    bool live_mode_ = false;         // timeframe == "live" → evaluate per tick
    int64_t last_emit_ms_ = 0;       // throttle for live_update emission
    double last_tick_price_ = 0;     // price of the last tick
    int64_t last_reject_ms_ = 0;     // when the last order was rejected (retry back-off)
    int consecutive_exit_rejects_ = 0; // exit/stop-loss rejections in a row (alert threshold)
    // Latched when a LIVE order's fill could not be confirmed: no further order of
    // any kind leaves this runner (see on_order_unconfirmed) until the order book says
    // what became of it. Survives a restart.
    bool fill_unconfirmed_ = false;
    QString last_entry_block_; // last "entry refused" reason (de-dupes the note)

    // F&O spot-from-chain feed (see on_fno_spot_poll).
    QTimer* fno_spot_timer_ = nullptr;
    qint64 last_chain_spot_ts_ = 0;  // chain timestamp_ms last fed as a tick
    int64_t last_feed_tick_ms_ = 0;  // last quote from the broker quote feed
    QString spot_expiry_;            // cached rule-resolved expiry ...
    QDate spot_expiry_day_;          // ... and the day it was resolved for

    // Finalize the in-flight multi-leg basket once every leg has reported a
    // fill or rejection (called from on_leg_filled / on_leg_rejected).
    void finalize_basket_if_complete();

    QVector<PendingOrder> pending_orders_;

    // In-flight multi-leg basket accumulator (only one order is in flight at a
    // time — see the guard in emit_order_signal). Entry fills become open leg
    // positions; rejections are counted so a partial entry records nothing.
    QVector<AlgoLegPosition> basket_fills_;
    QVector<AlgoTradeRecord> basket_trades_; // one row per filled leg, written with the basket
    int basket_rejected_ = 0;
};

} // namespace fincept::algo

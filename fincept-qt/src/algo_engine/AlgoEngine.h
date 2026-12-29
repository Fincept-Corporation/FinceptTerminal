// src/algo_engine/AlgoEngine.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/DeploymentRunner.h"
#include "algo_engine/fno/FnoDataBridge.h"
#include "services/algo_trading/AlgoTradingTypes.h"
#include "trading/TradingTypes.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <functional>

namespace fincept::algo::fno {
struct LegBasket;
}

namespace fincept::algo {

/// Outcome of stopping one deployment (stop_deployment / stop_all_live).
struct AlgoStopResult {
    QString deployment_id;
    QString strategy_name;
    QString symbol;
    QString mode;            // paper | live
    bool runner_found = false;  // a runner was active in this process
    bool orders_blocked = false; // kill flag set: the runner can emit no further order
    bool db_marked_stopped = false; // will not auto-resume after a restart
    QString note;
};

class AlgoEngine : public QObject {
    Q_OBJECT
  public:
    static AlgoEngine& instance();

    /// `strategy` is stored with the deployment: it goes on with these rules after a restart,
    /// whatever is changed in the strategy meanwhile.
    /// False: not started, error_occurred says why.
    bool start_deployment(const fincept::services::algo::AlgoDeployment& deployment,
                          const fincept::services::algo::AlgoStrategy& strategy, bool paused = false);
    /// Stop a deployment - idempotent and safe from any state:
    ///  1. the runner's kill flag is set immediately (no further order signals,
    ///     even if the engine thread is busy or hung),
    ///  2. the DB row is marked 'stopped' right away so it never auto-resumes,
    ///  3. the runner's own stop() is queued for orderly cleanup, and
    ///  4. a watchdog on the GUI thread verifies within kStopConfirmMs that the
    ///     runner acknowledged; if not, the market-data feed is closed, the runner
    ///     is force-detached and error_occurred reports it honestly.
    /// With a live order on its way the runner acknowledges with "stopping" and stays until the
    /// broker has said what became of it: the fill is recorded, nothing new is sent.
    /// A deployment with no runner in this process (stale/errored row) is just
    /// marked stopped. Call from the GUI thread.
    AlgoStopResult stop_deployment(const QString& deployment_id);
    /// Stop every LIVE deployment (running/starting/error/crashed rows and any live
    /// runner) through stop_deployment(). Used by the Action Center kill switch so
    /// an algo cannot re-enter right after the account was squared off. GUI thread.
    QVector<AlgoStopResult> stop_all_live(const QString& reason);
    /// Close the deployment's open position first — through the runner's normal
    /// exit path (paper simulation, or the live broker with the Semi-Auto approval
    /// queue and fill confirmation) — then stop it exactly like stop_deployment().
    /// The stop follows whatever the outcome; a failed close is reported through
    /// error_occurred. Without a running runner it is a plain stop. GUI thread.
    void flatten_and_stop(const QString& deployment_id);
    /// Pause: the runner stops evaluating rules AND protective exits (quotes are
    /// dropped) until resume_deployment(), across restarts too.
    void pause_deployment(const QString& deployment_id);
    /// Resume; also clears a daily-loss or max-drawdown halt, and after a difference with the
    /// broker's book goes on with what the broker holds (an explicit human decision).
    void resume_deployment(const QString& deployment_id);
    // Permanently delete a deployment and all its rows (deployments, metrics, state,
    // heartbeat, order signals, trades). A runner is stopped first and its rows go once it has
    // written its last ones. Then refreshes the deployment list. This is what the Dashboard's
    // REMOVE invokes.
    void remove_deployment(const QString& deployment_id);
    void stop_all();

    bool is_running(const QString& deployment_id) const;
    QStringList active_deployment_ids() const;
    /// The live deployments that run, for the user: "Momentum · RELIANCE".
    QStringList live_names() const;
    AlgoMetrics metrics(const QString& deployment_id) const;
    int active_count() const;
    /// The last snapshot of every running deployment: a screen opened later starts from these
    /// instead of waiting for the next change.
    QHash<QString, AlgoLiveSnapshot> live_snapshots() const;

    void list_deployments();
    void recover_orphaned();
    /// The rules a deployment trades (or traded): those it was started with, whatever became of the
    /// strategy since. Its id is empty when neither is left.
    fincept::services::algo::AlgoStrategy strategy_of(const QString& deployment_id, const QString& strategy_id);
    // True if a running/starting deployment with the same strategy+symbol+mode+side
    // already exists — used to confirm before deploying an exact duplicate.
    bool has_active_duplicate(const QString& strategy_id, const QString& symbol, const QString& mode,
                              const QString& entry_side) const;

    /// What the other paper deployments hold in the paper account `portfolio_id` (engine thread).
    QVector<book::Claim> paper_claims_beside(const DeploymentRunner& runner, const QString& portfolio_id) const;

    // GUI-thread bridge for option-chain data. Created before moveToThread so it
    // stays on the main thread. Accessible to callers that need to check its state
    // from the main thread (e.g. the F&O Algo deploy dialog).
    fincept::algo::fno::FnoDataBridge* fno_bridge() const { return fno_bridge_; }

  signals:
    void deployment_started(const QString& deployment_id);
    void deployment_stopped(const QString& deployment_id);
    void deployment_crashed(const QString& deployment_id, const QString& reason);
    /// Runner lifecycle state: running | paused | stopping | stopped.
    void deployment_state_changed(const QString& deployment_id, const QString& status);
    void deployments_loaded(QVector<fincept::services::algo::AlgoDeployment> deployments);
    void trade_executed(const fincept::algo::AlgoTradeRecord& trade);
    void metrics_updated(const QString& deployment_id, const fincept::algo::AlgoMetrics& metrics);
    void error_occurred(const QString& deployment_id, const QString& error);
    // Real-time per-tick snapshot relayed from each runner to the Dashboard.
    void live_update(const QString& deployment_id, const fincept::algo::AlgoLiveSnapshot& snap);

  private slots:
    void on_order_requested(const fincept::algo::AlgoOrderSignal& signal);
    // Semi-Auto approval outcomes from ActionCenter, routed back to the runner
    // that raised the order so its in-flight guard and position bookkeeping stay
    // correct. Both are no-ops for pending ids this engine did not queue.
    void on_approval_approved(const QString& pending_id, const QString& broker_order_id);
    void on_approval_rejected(const QString& pending_id, const QString& reason);
    // Requests of a runner (see its signals of the same names).
    void on_book_check_requested(const QString& deployment_id);
    void on_fill_check_requested(const QString& deployment_id, const QString& broker_order_id);
    void on_approval_check_requested(const QString& deployment_id, const QString& approval_id);
    void on_approval_withdrawn(const QString& approval_id, const QString& reason);

  private:
    AlgoEngine();
    ~AlgoEngine() override;
    Q_DISABLE_COPY(AlgoEngine)

    // The process ends: every runner saves its state and sends nothing more; all of them go on
    // at the next start. Waits for it, briefly.
    void save_and_halt();
    DeploymentRunner* runner_for(const QString& deployment_id) const;
    void execute_order(const AlgoOrderSignal& signal);
    // A live order on its way to the broker: approval queue or placement, then fill confirmation.
    void send_live_order(const QString& deployment_id, const QString& account_id,
                         const fincept::trading::UnifiedOrder& order);
    // The same order as it went out: in several when the exchange does not take so much in one.
    struct SentOrder;
    static SentOrder send_order(const QString& account_id, const fincept::trading::UnifiedOrder& order,
                                const std::atomic<bool>& stopped);
    void on_order_sent(const QString& deployment_id, const QString& account_id, double asked, const SentOrder& sent);
    void order_queued_for_approval(const QString& deployment_id, const QString& account_id, const QString& approval_id);
    // The broker never answered the order in flight: is it in its order book? (UnansweredOrder.h)
    void find_unanswered_order(const QString& deployment_id);
    // The broker's positions (and holdings), read off this thread.
    struct BookReading;
    static BookReading read_broker_book(const QString& account_id, bool with_holdings);
    // `runner`'s claims against a reading, after those of the account's other deployments.
    book::Verdict compare_with_book(const DeploymentRunner& runner, const BookReading& reading) const;
    bool account_holds_delivery(const QString& account_id) const;
    // Runs `send` if the broker's book, read now, shows that this deployment's exit closes what
    // is really held: an exit must never open the opposite position.
    void with_verified_exit(const QString& deployment_id, const QString& account_id, std::function<void()> send);
    void delete_deployment_rows(const QString& deployment_id);
    AlgoStopResult stop_deployment_impl(const QString& deployment_id, const QString& note);
    /// UPDATE algo_deployments SET status='stopped' (note -> error_message when non-empty).
    bool mark_stopped_in_db(const QString& deployment_id, const QString& note);
    /// GUI-thread watchdog: did the runner acknowledge the stop?
    void verify_stop(const QString& deployment_id);
    // Multi-leg F&O basket execution (P3.4). Dispatched from execute_order when
    // signal.legs is non-empty. Paper (signal.mode != "live") routes every leg to
    // the deployment's paper portfolio via pt_place_order — NEVER the broker, even
    // on a live account (the safety gate). Live (signal.mode == "live" only) sends
    // a broker basket and rolls back filled legs if any leg fails on entry.
    void execute_basket(const AlgoOrderSignal& signal);
    // The basket goes nowhere: tells the runner and the user.
    void reject_basket(const QString& deployment_id, int leg_count, const QString& why);
    // LIVE fill confirmation. Broker ACCEPTANCE is not a fill: these read the
    // broker's order book (bounded poll on the blocking pool) and only then tell
    // the runner filled (avg price / filled qty) / rejected / unconfirmed.
    // `broker_order_id` may name several orders (BrokerFill.h). `attempts` 0 = as long as a fresh
    // order may take.
    void confirm_fill(const QString& deployment_id, const QString& account_id, const QString& broker_order_id,
                      int attempts = 0);
    // Basket variant: every accepted leg must be confirmed filled for its full
    // quantity; otherwise an ENTRY is unwound through UnifiedTrading's verified
    // unwind (reverses only filled quantity) and an unverifiable state latches
    // the runner (no further orders).
    void confirm_basket(const QString& deployment_id, const QString& account_id, bool is_entry,
                        const QVector<AlgoOrderLeg>& legs, const fno::LegBasket& basket,
                        const fincept::trading::BasketOrderResult& placed);
    // Resolve the paper portfolio for a basket: the signal's paper_portfolio_id,
    // else the deployment account's, else a reused/created "F&O Paper" portfolio.
    QString resolve_paper_portfolio_id(const AlgoOrderSignal& signal);
    // Writes the deployment row to algo_deployments so the Dashboard (which reads
    // that table) can see it. Without this the runner starts in memory only and
    // the deploy is invisible to the UI.
    bool persist_deployment(const fincept::services::algo::AlgoDeployment& deployment);
    // Loads a full AlgoStrategy (incl. parsed entry/exit conditions) from the
    // algo_strategies table — used to resume deployments that have no stored strategy yet.
    fincept::services::algo::AlgoStrategy load_strategy(const QString& strategy_id);

    QThread engine_thread_;
    mutable QMutex mutex_;
    QHash<QString, DeploymentRunner*> runners_;
    // Deployments with a stop in flight (watchdog armed). Guarded by mutex_.
    QSet<QString> stopping_;
    // Stopped, but waiting for the outcome of a live order. Guarded by mutex_.
    QSet<QString> settling_;
    // To be deleted once their runner has stopped. Guarded by mutex_.
    QSet<QString> remove_when_stopped_;
    // Last snapshot per running deployment. Guarded by mutex_.
    QHash<QString, AlgoLiveSnapshot> snapshots_;
    // Accounts whose book is being read: one reading serves all their deployments. Engine thread.
    QSet<QString> book_reads_;
    // ActionCenter pending id → deployment id, for orders this engine parked in
    // the Semi-Auto approval queue. Guarded by mutex_.
    QHash<QString, QString> approvals_;
    fincept::algo::fno::FnoDataBridge* fno_bridge_ = nullptr;
};

} // namespace fincept::algo

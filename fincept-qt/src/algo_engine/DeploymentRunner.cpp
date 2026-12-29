// src/algo_engine/DeploymentRunner.cpp
#include "algo_engine/DeploymentRunner.h"

#include "algo_engine/AlgoEngine.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/AlgoProduct.h"
#include "algo_engine/CandleDataFetcher.h"
#include "algo_engine/ConditionEvaluator.h"
#include "algo_engine/DeploymentStateStore.h"
#include "algo_engine/IndicatorEngine.h"
#include "algo_engine/PaperBook.h"
#include "algo_engine/PublicQuoteFeed.h"
#include "algo_engine/RuleReport.h"
#include "algo_engine/fno/FnoExecution.h"
#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "datahub/DataHub.h"
#include "services/options/OptionChainService.h"
#include "storage/sqlite/Database.h"

using fincept::Database;
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/BrokerInterface.h"
#include "trading/BrokerRegistry.h"
#include "trading/BrokerTopic.h"
#include "trading/DataStreamManager.h"
#include "trading/PaperMarkService.h"
#include "trading/TradingTypes.h"
#include "ui/notifications/NotificationService.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <QVariant>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::algo {

// Minimum gap between a rejected order and the next order attempt (see emit_order_signal).
static constexpr int64_t kRunnerRejectBackoffMs = 5000;
// The same while the exchange is closed: it refuses every order until it opens, and a quote
// feed that repeats the last price all night must not turn that into an order every 5 s.
static constexpr int64_t kRunnerClosedBackoffMs = 5LL * 60000;
// The same after a person declined the order in the Action Center.
static constexpr int64_t kRunnerDeclinedBackoffMs = 5LL * 60000;
// A paper order waits this long for its next quote before it expires unfilled. The hours the
// exchange is closed do not count.
static constexpr int64_t kRunnerPaperWaitMs = 15LL * 60000;
// The same on public prices, whose first one of a session may come a quarter of an hour late.
static constexpr int64_t kRunnerPublicPaperWaitMs = 40LL * 60000;
// STOP with an open paper position: without a new price it is closed at the last one after this.
static constexpr int64_t kRunnerPaperFlattenMs = 45000;
// Equity snapshots: at most one per interval (plus one per fill).
static constexpr int64_t kRunnerEquitySnapMs = 60000;
// request_flatten() gives up (and reports) after this long without a flat book.
static constexpr int64_t kRunnerFlattenLimitMs = 3LL * 60000;
// stop() waits this long for the outcome of a live order that is on its way.
static constexpr int kRunnerStopWaitMs = 6 * 60000;
// Silence of the price feed while the exchange is open: after this long the deployment says
// that it cannot check anything, ...
static constexpr int64_t kRunnerNoPriceMs = 60000;
// (public prices come every 30 seconds, and one of them may fail)
static constexpr int64_t kRunnerPublicNoPriceMs = 3LL * 60000;
// Option contracts get their prices with the chain, which a broker that is asked contract by
// contract has only every few minutes.
static constexpr int64_t kRunnerChainMaxAgeMs = 3LL * 60000;
// ... with a position open it alerts the user (a quiet symbol may pause for a minute or two), ...
static constexpr int64_t kRunnerNoPriceAlertMs = 3LL * 60000;
static constexpr int64_t kRunnerPublicNoPriceAlertMs = 10LL * 60000;
// ... at most this often, ...
static constexpr int64_t kRunnerNoPriceAlertGapMs = 60LL * 60000;
// ... and it opens the feed again every so often: the broker may have reconnected.
static constexpr int64_t kRunnerFeedRetryMs = 60000;
// The rules wait this long for the price history before they go on with the live bars.
static constexpr int64_t kRunnerHistoryWaitMs = 90000;
// A failed history download is tried again after 1, 2, 4, 8, then every 15 minutes.
static constexpr int64_t kRunnerHistoryRetryMs = 60000;
static constexpr int64_t kRunnerHistoryRetryMaxMs = 15LL * 60000;
// A late feed has the last bars of a session only this long after its close.
static constexpr int64_t kRunnerLateFeedMs = 20LL * 60000;
// The rules do not wait longer than this for the provider's version of a closed bar.
static constexpr int64_t kRunnerRefineWaitMs = 30000;
// An open live position is compared with the broker's book this often, ...
static constexpr int64_t kRunnerBookEveryMs = 60000;
// ... and again after this when a reading did not settle the question.
static constexpr int64_t kRunnerBookAgainMs = 6000;
static constexpr int64_t kRunnerBookUnreadableMs = 30000;
// An order whose fill could not be confirmed is looked up again this often.
static constexpr int64_t kRunnerFillRecheckMs = 60000;
// Expired contracts: the closing price of the underlying is waited for this long.
static constexpr int64_t kRunnerSettleAfterMs = 2LL * 60000;
static constexpr int64_t kRunnerSettleGiveUpMs = 30LL * 60000;
// Bars the rules need before they are evaluated.
static constexpr int kRunnerMinBars = 20;

DeploymentRunner::DeploymentRunner(const services::algo::AlgoDeployment& deployment,
                                   const services::algo::AlgoStrategy& strategy, QObject* parent)
    : QObject(parent),
      deployment_(deployment),
      strategy_(strategy),
      timeframe_(timeframe_from_string(deployment.timeframe.isEmpty() ? strategy.timeframe : deployment.timeframe)) {

    // "live" timeframe → evaluate entry/exit on every quote (tick), not on candle
    // close. (timeframe_ itself falls back to M5 for aggregation/warm-up history.)
    const QString tf_str = deployment.timeframe.isEmpty() ? strategy.timeframe : deployment.timeframe;
    live_mode_ = (tf_str.compare(QStringLiteral("live"), Qt::CaseInsensitive) == 0);

    // Exchange calendar of the feed symbol: session-aligned live bars, the exchange
    // trading date for the daily-loss rollover, entry-window checks.
    venue_ = algo_venue(feed_symbol(), deployment.exchange);
    // Without a model of its own the exchange's usual costs, which its backtest was charged too.
    cost_model_ =
        execution::model_or_default(deployment.cost_model.isEmpty() ? strategy.cost_model : deployment.cost_model,
                                    venue_country_of(venue_), timeframe_ != Timeframe::D1);
    limits_ = DeploymentRiskLimits::from_json(deployment.risk_limits);
    sizing_ = OrderSizing::from_risk_limits(deployment.risk_limits);

    // Capacity 500 so long indicators (SMA200) + a crossover lookback fit.
    // F&O deployments carry no single symbol: their conditions run on the
    // underlying's bars (feed_symbol()).
    aggregator_ = std::make_unique<CandleAggregator>(feed_symbol(), timeframe_, 500, this, venue_);
    connect(aggregator_.get(), &CandleAggregator::candle_closed, this, &DeploymentRunner::on_candle_closed);

    position_mgr_ = std::make_unique<PositionManager>(deployment.id, strategy.stop_loss, strategy.take_profit,
                                                      strategy.trailing_stop, deployment.max_order_value,
                                                      deployment.max_daily_loss);
    position_mgr_->set_max_drawdown_limit(limits_.max_drawdown);

    heartbeat_timer_ = new QTimer(this);
    heartbeat_timer_->setInterval(5000);
    connect(heartbeat_timer_, &QTimer::timeout, this, &DeploymentRunner::on_heartbeat);

    if (is_fno()) {
        fno_spot_timer_ = new QTimer(this);
        fno_spot_timer_->setInterval(2000);
        connect(fno_spot_timer_, &QTimer::timeout, this, &DeploymentRunner::on_fno_spot_poll);
    }
}

QString DeploymentRunner::feed_symbol() const {
    const QString sym = deployment_.symbol.trimmed();
    if (!sym.isEmpty())
        return sym;
    return deployment_.underlying.trimmed();
}

QString DeploymentRunner::feed_exchange() const {
    return is_fno() && venue_ ? venue_->id : deployment_.exchange;
}

bool DeploymentRunner::is_fno() const {
    return deployment_.instrument_type != QLatin1String("equity");
}

bool DeploymentRunner::uses_public_prices() const {
    return fincept::trading::is_builtin_paper_account(deployment_.broker_account_id);
}

QString DeploymentRunner::price_source() const {
    return uses_public_prices() ? tr("the public price feed") : deployment_.broker_id;
}

paper_fill::Session DeploymentRunner::session(int64_t now) const {
    paper_fill::Session s;
    s.open = regular_session_open(venue_, now);
    if (!venue_ || venue_->is_24x7())
        return s;
    namespace mkt = fincept::core::market;
    const QDateTime now_utc = QDateTime::fromMSecsSinceEpoch(now, QTimeZone::UTC);
    const auto schedule = mkt::day_schedule(*venue_, mkt::trading_date(*venue_, now_utc));
    if (schedule.open_utc.isValid())
        s.open_ms = schedule.open_utc.toMSecsSinceEpoch();
    if (schedule.lunch_end_utc.isValid() && now_utc >= schedule.lunch_end_utc)
        s.open_ms = schedule.lunch_end_utc.toMSecsSinceEpoch();
    return s;
}

double DeploymentRunner::current_mark() const {
    if (last_tick_price_ > 0)
        return last_tick_price_;
    return position_mgr_->metrics().current_price;
}

QDate DeploymentRunner::exchange_today() const {
    return venue_ ? fincept::core::market::trading_date(*venue_, QDateTime::currentDateTimeUtc())
                  : QDate::currentDate();
}

QString DeploymentRunner::fno_chain_expiry() {
    if (!resolved_expiry_.isEmpty() && (position_mgr_->has_legs() || !pending_orders_.isEmpty()))
        return resolved_expiry_; // open / in-flight basket: keep marking its own series
    // Friday's session in Mumbai begins on Thursday evening in New York: by the local date
    // the contracts that expired on Thursday would still be the nearest ones.
    const QDate today = exchange_today();
    if (!spot_expiry_.isEmpty() && spot_expiry_day_ == today)
        return spot_expiry_;
    QString exp_mode = QStringLiteral("WEEKLY");
    QString exp_val;
    const auto rules = fincept::algo::fno::fno_legs_from_json(strategy_.legs);
    if (!rules.isEmpty()) {
        exp_mode = rules.first().expiry_mode.toUpper();
        exp_val = rules.first().expiry_value;
    }
    spot_expiry_ = fincept::algo::fno::resolve_expiry(
        exp_mode, exp_val,
        fincept::services::options::OptionChainService::instance().list_expiries(deployment_.broker_id,
                                                                                  deployment_.underlying),
        today);
    spot_expiry_day_ = spot_expiry_.isEmpty() ? QDate() : today;
    return spot_expiry_;
}

fincept::services::options::OptionChain DeploymentRunner::entry_chain(QString* why) {
    const QString expiry = fno_chain_expiry();
    if (expiry.isEmpty()) {
        *why = tr("no expiry of %1 matches the strategy's expiry rule (expiry list not loaded?)")
                   .arg(deployment_.underlying);
        return {};
    }
    if (const QDate day = fincept::algo::fno::expiry_date(expiry); day.isValid() && day < exchange_today()) {
        *why = tr("the strategy's expiry %1 has passed").arg(expiry);
        return {};
    }
    fno_bridge_->ensure_chain(deployment_.broker_id, deployment_.underlying, expiry);
    const auto chain = fno_bridge_->snapshot(deployment_.broker_id, deployment_.underlying, expiry);
    if (chain.rows.isEmpty()) {
        *why = tr("the %1 %2 option chain is not loaded yet").arg(deployment_.underlying, expiry);
        return {};
    }
    // Yesterday evening's chain has yesterday's prices and at-the-money strike.
    if (QDateTime::currentMSecsSinceEpoch() - chain.timestamp_ms > kRunnerChainMaxAgeMs) {
        *why = tr("the %1 %2 option chain has no current prices").arg(deployment_.underlying, expiry);
        return {};
    }
    return chain;
}

void DeploymentRunner::on_fno_spot_poll() {
    if (!running_.load() || paused_.load() || stop_requested() || !fno_bridge_)
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    // A live broker quote on the underlying wins while it is flowing; the chain
    // spot only fills in when that feed is silent.
    if (last_feed_tick_ms_ > 0 && now - last_feed_tick_ms_ < 10000)
        return;
    const QString expiry = fno_chain_expiry();
    if (expiry.isEmpty())
        return; // expiry list not loaded yet — update_hold() reports a lasting gap
    fno_bridge_->ensure_chain(deployment_.broker_id, deployment_.underlying, expiry);
    const auto chain = fno_bridge_->snapshot(deployment_.broker_id, deployment_.underlying, expiry);
    // Feed only a NEW and RECENT chain: re-feeding an old snapshot would hide a
    // dead data source (see update_hold).
    if (chain.spot <= 0 || chain.timestamp_ms <= last_chain_spot_ts_ || now - chain.timestamp_ms > 30000)
        return;
    last_chain_spot_ts_ = chain.timestamp_ms;
    fincept::trading::BrokerQuote q;
    q.symbol = deployment_.underlying;
    q.ltp = chain.spot;
    q.timestamp = now;
    on_tick_data(QVariant::fromValue(q));
}

DeploymentRunner::~DeploymentRunner() {
    // Detach every listener first: nothing may act on an object mid-destruction.
    QObject::disconnect(this, nullptr, nullptr, nullptr);
    shutdown();
}

void DeploymentRunner::start() {
    if (running_.load() || stop_requested())
        return; // a stop raced ahead of the queued start

    running_ = true;
    paused_ = start_paused_;
    started_ms_ = QDateTime::currentMSecsSinceEpoch();

    // Resume any open position + cumulative metrics persisted before a restart.
    restore_state_from_db();
    // Daily limits belong to the EXCHANGE trading day (not the machine's local date).
    position_mgr_->reset_daily_if_new_day(today_key());
    // Bars close on time even when the next tick is late (quiet market).
    aggregator_->start_close_timer();

    // Quotes first: the stop-loss of a restored position must not wait for the history, which
    // a broker may take minutes to answer, or never. The rules do wait for it.
    start_market_data();
    request_history();
    if (!is_live() && !is_fno())
        paper_book::prefetch_fx(paper_book::row_of(deployment_));

    heartbeat_timer_->start();
    if (fno_spot_timer_)
        fno_spot_timer_->start();

    update_deployment_status(QStringLiteral("running"));
    emit status_changed(deployment_.id, paused_.load() ? QStringLiteral("paused") : QStringLiteral("running"));
    LOG_INFO("AlgoEngine",
             QString("Deployment %1 started: %2 on %3").arg(deployment_.id, strategy_.name, feed_symbol()));

    check_orders_after_restart();
    // Anything may have happened to the position while the terminal was closed.
    if (is_live() && in_position())
        ask_for_book_check(started_ms_);
    update_hold(started_ms_);
    save_state();
}

void DeploymentRunner::fetch_bars(int lookback, BarsCallback done) {
    auto* app = QCoreApplication::instance();
    if (!app)
        return;
    const DataSource src =
        uses_public_prices() || deployment_.broker_id.isEmpty() ? DataSource::YFinance : DataSource::Auto;
    QPointer<DeploymentRunner> self = this;
    // The fetcher, the broker history behind it and their caches belong to the GUI thread. The
    // answer returns on the engine thread, the only one on which this runner is deleted.
    QMetaObject::invokeMethod(
        app,
        [self, tf = timeframe_to_string(timeframe_), lookback, src, symbol = feed_symbol(),
         broker = deployment_.broker_id, account = deployment_.broker_account_id, exchange = feed_exchange(),
         done = std::move(done)]() {
            // Never another listing of the same name: HAL on the NSE is Hindustan Aeronautics,
            // HAL in New York is Halliburton.
            CandleDataFetcher::instance().fetch(
                symbol, tf, lookback, src, broker, account,
                [self, done](bool ok, const FetchedBars& bars, const QString& err) {
                    QMetaObject::invokeMethod(
                        &AlgoEngine::instance(),
                        [self, done, ok, candles = bars.candles, as_of = bars.as_of_ms, err]() {
                            if (self)
                                done(ok, candles, as_of, err);
                        },
                        Qt::QueuedConnection);
                },
                exchange, /*this_listing_only=*/true);
        },
        Qt::QueuedConnection);
}

// Warm the aggregator with historical candles, so indicators are valid immediately. Without
// this the buffer starts empty and the strategy can't trigger until hundreds of live bars
// accumulate.
void DeploymentRunner::request_history() {
    history_pending_ = true;
    history_asked_ms_ = QDateTime::currentMSecsSinceEpoch();
    history_retry_ms_ = 0;
    fetch_bars(services::algo::algo_default_lookback_days(timeframe_to_string(timeframe_)),
               [this](bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of, const QString& err) {
                   on_history(ok, candles, as_of, err);
               });
}

void DeploymentRunner::refine_bars() {
    refine_pending_ = true;
    refine_asked_ms_ = QDateTime::currentMSecsSinceEpoch();
    // Enough to reach back over a weekend and a holiday; the older bars stay as they are.
    const int days = timeframe_ == Timeframe::D1 ? 20 : timeframe_seconds(timeframe_) >= 3600 ? 10 : 5;
    fetch_bars(days, [this](bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of, const QString&) {
        on_bars_refined(ok, candles, as_of);
    });
}

void DeploymentRunner::on_bars_refined(bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of_ms) {
    if (!refine_pending_)
        return; // took too long: the rules have gone on without it
    refine_pending_ = false;
    if (!running_.load())
        return;
    if (ok)
        aggregator_->refine_from(candles, as_of_ms);
    if (!live_mode_ && !paused_.load() && !stop_requested())
        evaluate_closed_bars();
}

void DeploymentRunner::on_history(bool ok, const QVector<OhlcvCandle>& candles, int64_t as_of_ms,
                                  const QString& error) {
    if (!running_.load())
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    history_pending_ = false;
    if (ok && !candles.isEmpty()) {
        aggregator_->warm_from(candles, as_of_ms);
        history_error_.clear();
        history_failures_ = 0;
        history_retry_ms_ = 0;
        // Read just after the close, a late feed does not have the end of the session yet, and
        // tomorrow's first price would find a gap where the last bar should be.
        if (uses_public_prices() && !regular_session_open(venue_, now) &&
            regular_session_open(venue_, now - kRunnerLateFeedMs))
            history_retry_ms_ = now + kRunnerLateFeedMs;
        LOG_INFO("AlgoEngine",
                 QString("Deployment %1 warmed with %2 historical candles").arg(deployment_.id).arg(candles.size()));
    } else {
        history_error_ = error.isEmpty() ? QStringLiteral("no data") : error;
        ++history_failures_;
        history_retry_ms_ =
            now + std::min(kRunnerHistoryRetryMs << std::min(history_failures_ - 1, 4), kRunnerHistoryRetryMaxMs);
        LOG_WARN("AlgoEngine", QString("Deployment %1 backfill failed (%2) — trying again; live bars only until then")
                                   .arg(deployment_.id, history_error_));
        if (history_failures_ == 1)
            emit_live_snapshot(current_mark(),
                               tr("The price history could not be loaded (%1). It is tried again; until then the rules "
                                  "only know the bars since the start.")
                                   .arg(history_error_),
                               QStringLiteral("info"));
    }
    cond_rows_.clear(); // the rule status is worked out again on the bars there are now
    update_hold(now);
}

void DeploymentRunner::pause() {
    if (!running_.load())
        return;
    paused_ = true;
    // The DB status column is deliberately left as 'running': recover_orphaned() resumes the
    // deployment after a restart, paused as it was (algo_deployment_state.paused).
    deployment_state::save_paused(deployment_.id, true);
    emit status_changed(deployment_.id, QStringLiteral("paused"));
    log_event(QStringLiteral("info"), QStringLiteral("Paused — rules, stop-loss and take-profit are not monitored"));
    LOG_INFO("AlgoEngine", QString("Deployment %1 paused").arg(deployment_.id));
    update_hold(QDateTime::currentMSecsSinceEpoch());
}

void DeploymentRunner::resume() {
    if (!running_.load())
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    paused_ = false;
    deployment_state::save_paused(deployment_.id, false);
    // No quotes are taken while paused: silence counts from here.
    started_ms_ = now;
    // A resume is an explicit human decision to restart a halted deployment, so it
    // also clears the daily-loss halt (which is otherwise only cleared by the day
    // rollover in on_heartbeat). Without this, resume() cannot actually resume the
    // one case that needs it. Logged at WARN because it grants a fresh daily loss
    // budget for the remainder of the day.
    if (position_mgr_->is_paused()) {
        const QString why = position_mgr_->metrics().halt_reason;
        // Clears the daily-loss latch AND a max-drawdown halt (re-basing its peak).
        position_mgr_->clear_halts();
        LOG_WARN("AlgoEngine", QString("Deployment %1: manual resume cleared the %2 halt — daily P&L reset to 0 for "
                                       "the rest of the day, drawdown measured from here")
                                   .arg(deployment_.id, why.isEmpty() ? QStringLiteral("risk") : why));
        log_event(QStringLiteral("risk"), QStringLiteral("Manual resume cleared the %1 halt").arg(why));
    }
    emit status_changed(deployment_.id, QStringLiteral("running"));
    log_event(QStringLiteral("info"), QStringLiteral("Resumed"));
    LOG_INFO("AlgoEngine", QString("Deployment %1 resumed").arg(deployment_.id));
    // The position may have been closed elsewhere meanwhile. After a difference with the
    // broker's book a resume means: go on with what the broker holds.
    if (is_live() && in_position()) {
        adopt_on_next_book_ = !blocked_reason_.isEmpty();
        ask_for_book_check(now);
    } else {
        unblock_orders();
    }
    save_state();
    update_hold(now);
}

void DeploymentRunner::stop_timers_and_feed() {
    heartbeat_timer_->stop();
    if (fno_spot_timer_)
        fno_spot_timer_->stop();
    aggregator_->stop_close_timer();
    stop_market_data();
}

void DeploymentRunner::stop() {
    if (!running_.load())
        return;

    running_ = false;
    paused_ = false;
    stop_timers_and_feed();
    if (flatten_pending_) {
        flatten_pending_ = false;
        emit flatten_finished(deployment_.id, !in_position(), QStringLiteral("stopped"));
    }
    // Simulated orders end here. A live one that the broker may have is a position in the
    // making: stay until its outcome is known, or nobody would record the fill.
    for (int i = pending_orders_.size() - 1; i >= 0; --i)
        if (!pending_orders_[i].is_live())
            pending_orders_.removeAt(i);
    if (!order_in_flight()) {
        finish_stop();
        return;
    }
    stopping_ = true;
    for (const auto& p : std::as_const(pending_orders_))
        if (p.awaiting_approval)
            emit approval_withdrawn(p.approval_id, QStringLiteral("The deployment was stopped — nothing was sent"));
    persist_metrics();
    save_state();
    // Shown should the terminal close before the outcome is known; finish_stop() takes it back.
    update_deployment_status(QStringLiteral("stopped"), stop_wait_message());
    log_event(QStringLiteral("info"), QStringLiteral("Stopping — waiting for the outcome of the order on its way"));
    LOG_INFO("AlgoEngine",
             QString("Deployment %1 stopping: waiting for the outcome of the order in flight").arg(deployment_.id));
    QTimer::singleShot(kRunnerStopWaitMs, this, [this]() {
        if (stopping_)
            finish_stop();
    });
    emit status_changed(deployment_.id, QStringLiteral("stopping"));
}

QString DeploymentRunner::stop_wait_message() const {
    return tr("Stopped while an order was still on its way: check its outcome at the broker.");
}

void DeploymentRunner::finish_stop() {
    const bool waited = stopping_;
    stopping_ = false;
    persist_metrics();
    save_state();
    persist_equity_snapshot(true);
    log_event(QStringLiteral("info"), in_position() ? QStringLiteral("Stopped with a position still open")
                                                    : QStringLiteral("Stopped"));
    update_deployment_status(QStringLiteral("stopped"));
    if (waited && pending_orders_.isEmpty()) {
        // The outcome is known and recorded: take the warning of stop() back.
        QSqlQuery q(Database::instance().connection());
        q.prepare(QStringLiteral("UPDATE algo_deployments SET error_message = '' WHERE id = ? AND error_message = ?"));
        q.addBindValue(deployment_.id);
        q.addBindValue(stop_wait_message());
        if (!q.exec())
            LOG_WARN("AlgoEngine", logf("Deployment message could not be cleared",
                                        {{"deployment", deployment_.id}, {"error", q.lastError().text()}}));
    }
    emit status_changed(deployment_.id, QStringLiteral("stopped"));
    LOG_INFO("AlgoEngine", QString("Deployment %1 stopped").arg(deployment_.id));
}

void DeploymentRunner::shutdown() {
    if (!running_.load() && !stopping_)
        return;
    running_ = false;
    stopping_ = false;
    stop_timers_and_feed();
    persist_metrics();
    save_state();
    LOG_INFO("AlgoEngine", QString("Deployment %1 saved; it goes on at the next start").arg(deployment_.id));
}

bool DeploymentRunner::order_in_flight() const {
    return std::any_of(pending_orders_.cbegin(), pending_orders_.cend(),
                       [](const PendingOrder& p) { return p.is_live() && !p.unconfirmed; });
}

void DeploymentRunner::after_order_settled() {
    if (stopping_ && !order_in_flight())
        finish_stop();
}

void DeploymentRunner::start_market_data() {
    feed_opened_ms_ = QDateTime::currentMSecsSinceEpoch();
    if (deployment_.broker_id.isEmpty() || deployment_.broker_account_id.isEmpty()) {
        LOG_WARN("AlgoEngine", QString("Deployment %1: no broker account attached — cannot source live "
                                       "market data (deploy again and pick a connected broker).")
                                   .arg(deployment_.id));
        return;
    }
    const QString sym = feed_symbol();
    if (sym.isEmpty()) {
        LOG_WARN("AlgoEngine", QString("Deployment %1: no symbol/underlying to source prices for").arg(deployment_.id));
        return;
    }
    LOG_INFO("AlgoEngine",
             QString("Deployment %1: subscribing to shared %2 feed on '%3'").arg(deployment_.id, sym, deployment_.broker_id));
    // Subscribe to the shared per-account quote feed. The symbol joins the account
    // stream (WS tick or fast REST poll), is published to broker:<id>:<acct>:quote:
    // <symbol>, and each quote is delivered here on the engine thread via
    // on_tick_data — the same entry point a WS tick used. One connection per
    // (account, symbol) is shared across the Equity watchlist and every algo.
    // F&O: this is the UNDERLYING; on_fno_spot_poll() supplies the chain's spot
    // whenever this feed is silent (e.g. an index the account stream cannot resolve).
    QPointer<DeploymentRunner> self = this;
    const auto on_quote = [self](const trading::BrokerQuote& q) {
        if (!self || !self->running_.load())
            return;
        if (q.ltp > 0 && !self->paused_.load())
            self->last_feed_tick_ms_ = QDateTime::currentMSecsSinceEpoch();
        self->on_tick_data(QVariant::fromValue(q));
    };
    if (uses_public_prices()) {
        const QString ticker = yahoo_symbol_for(sym, feed_exchange());
        if (ticker.isEmpty())
            LOG_WARN("AlgoEngine", QString("Deployment %1: there are no public prices of %2 on %3")
                                       .arg(deployment_.id, sym, deployment_.exchange));
        else
            PublicQuoteFeed::instance().open(this, QStringLiteral("algo:") + deployment_.id, ticker, on_quote);
        return;
    }
    trading::DataStreamManager::instance().open_quote_feed(
        this, QStringLiteral("algo:") + deployment_.id, deployment_.broker_account_id, sym, on_quote, feed_exchange());

    // F&O basket reattached across a restart: re-establish the chain stream and
    // re-pin the open legs so their LTPs flow for live marking. (On a fresh deploy
    // legs aren't open yet — evaluate_entry does the ensure_chain + pin at entry.)
    if (deployment_.instrument_type != QLatin1String("equity") && fno_bridge_ && position_mgr_->has_legs()) {
        fno_bridge_->ensure_chain(deployment_.broker_id, deployment_.underlying, resolved_expiry_);
        QStringList syms;
        for (const auto& l : position_mgr_->legs())
            syms << l.symbol;
        fno_bridge_->pin_legs(deployment_.broker_id, deployment_.underlying, resolved_expiry_, syms);
        LOG_INFO("AlgoEngine",
                 QString("Deployment %1: re-pinned %2 reattached F&O legs").arg(deployment_.id).arg(syms.size()));
    }
}

void DeploymentRunner::stop_market_data() {
    if (uses_public_prices()) {
        PublicQuoteFeed::instance().close(QStringLiteral("algo:") + deployment_.id);
        return;
    }
    trading::DataStreamManager::instance().close_quote_feed(QStringLiteral("algo:") + deployment_.id,
                                                            deployment_.broker_account_id);
}

void DeploymentRunner::on_tick_data(const QVariant& data) {
    if (!running_.load() || stop_requested())
        return;
    // Paused: no quote is looked at - but a position that is being closed before a stop needs one.
    if (paused_.load() && !flatten_pending_)
        return;

    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    double price = 0;
    double volume = 0;
    int64_t timestamp = now;

    if (data.canConvert<fincept::trading::BrokerQuote>()) {
        auto quote = data.value<fincept::trading::BrokerQuote>();
        price = quote.ltp;
        volume = quote.volume;
        timestamp = quote.timestamp > 0 ? quote.timestamp : timestamp;
    } else if (data.canConvert<QVariantMap>()) {
        auto map = data.toMap();
        price = map.value("ltp", map.value("price")).toDouble();
        volume = map.value("volume").toDouble();
    } else {
        return;
    }

    if (!(price > 0))
        return;
    // Friday's last trade on Monday morning, or a time in another unit: neither a bar nor an
    // order may come of it, and it does not count as a price either.
    if (!quote_time_usable(timestamp, now)) {
        LOG_WARN_RL("AlgoEngine", QStringLiteral("quote_time:") + deployment_.id, 600000,
                    logf("Quote ignored, its time is more than a day off",
                         {{"deployment", deployment_.id}, {"symbol", feed_symbol()}, {"quote_ms", timestamp}}));
        return;
    }
    // The new day starts from the position's value of the day before, so before this price.
    roll_day_if_needed();
    last_price_stamp_ms_ = timestamp;

    if (!first_tick_logged_) {
        first_tick_logged_ = true;
        LOG_INFO("AlgoEngine", QString("Deployment %1: receiving live quotes (%2 = %3) from '%4'")
                                   .arg(deployment_.id, feed_symbol())
                                   .arg(price)
                                   .arg(deployment_.broker_id));
    }

    // PAPER: an order accepted by the simulator fills on this (the next) quote —
    // the next bar's open for a bar strategy, like the backtest — before anything
    // else reacts to the new price.
    fill_waiting_paper_order(price, timestamp);

    // ── F&O multi-leg basket: mark each leg from the chain snapshot, then run
    // basket risk (SL/TP/trailing). The single-symbol update_price() must be
    // SKIPPED here — it writes the single-position unrealized P&L (0 for a
    // basket) over the basket marks. ───────────────────────────────────────────
    const bool fno_basket =
        deployment_.instrument_type != QLatin1String("equity") && fno_bridge_ && position_mgr_->has_legs();
    if (fno_basket) {
        const auto chain = fno_bridge_->snapshot(deployment_.broker_id, deployment_.underlying, resolved_expiry_);
        const auto legs = position_mgr_->legs();
        const auto marks = fincept::algo::fno::leg_marks_from_chain(legs, chain);
        for (auto it = marks.constBegin(); it != marks.constEnd(); ++it)
            position_mgr_->update_leg_price(it.key(), it.value());
        // The stop of a basket is only as good as the prices of its legs.
        if (std::all_of(legs.cbegin(), legs.cend(),
                        [&marks](const AlgoLegPosition& leg) { return marks.contains(leg.symbol); }))
            last_leg_marks_ms_ = std::max<int64_t>(last_leg_marks_ms_, chain.timestamp_ms);

        auto risk_signal = position_mgr_->check_risk(price); // basket branch ignores price
        if (risk_signal) {
            risk_signal->account_id = deployment_.broker_account_id;
            risk_signal->symbol = deployment_.underlying;
            risk_signal->exchange = deployment_.exchange;
            risk_signal->product_type = deployment_.product_type;
            risk_signal->legs = fincept::algo::fno::build_exit_legs(position_mgr_->legs());
            emit_order_signal(*risk_signal);
        }
    } else {
        position_mgr_->update_price(price);

        auto risk_signal = position_mgr_->check_risk(price);
        if (risk_signal) {
            risk_signal->account_id = deployment_.broker_account_id;
            risk_signal->symbol = deployment_.symbol;
            risk_signal->exchange = deployment_.exchange;
            risk_signal->product_type = deployment_.product_type;
            risk_signal->price = price; // current market price for the simulated/real exit
            emit_order_signal(*risk_signal);
        }
    }
    last_tick_price_ = price;
    on_price_seen(now);
    // An exit that was refused, or filled in part, is not over.
    retry_open_exit();

    aggregator_->on_tick(price, volume, timestamp, now);

    // Live timeframe: evaluate entry/exit on every tick against the live price.
    if (live_mode_)
        evaluate_live();
    else
        evaluate_missed_daily_bar();

    // Always push a real-time snapshot to the Dashboard (throttled inside).
    emit_live_snapshot(price, QString());
}

void DeploymentRunner::roll_day_if_needed() {
    // The day is the EXCHANGE's trading date (MarketSessions), not the machine's local date:
    // an NSE deployment run from New York rolled over mid-session.
    if (!position_mgr_->reset_daily_if_new_day(today_key()))
        return;
    LOG_INFO(
        "AlgoEngine",
        QString("Deployment %1: new trading day — daily P&L and the daily-loss halt were reset").arg(deployment_.id));
    emit_live_snapshot(current_mark(), QStringLiteral("New trading day — daily loss limit reset"));
}

void DeploymentRunner::on_price_seen(int64_t now) {
    last_price_ms_ = now;
    if (hold_ == AlgoHold::NoPrice)
        update_hold(now);
}

bool DeploymentRunner::update_live_window() {
    const auto forming = aggregator_->forming_candle();
    if (!forming)
        return false;
    // Whole bars only, the last one with what it has so far - its volume included. (Every quote
    // used to be a bar of its own without any volume, which no volume rule survived.)
    QVector<OhlcvCandle> window = aggregator_->closed_candles();
    window.append(*forming);
    prev_live_window_ = std::exchange(live_window_, window);
    return live_window_.size() >= 2;
}

void DeploymentRunner::evaluate_live() {
    // The rules are for the regular session, like the bars and the backtest: some brokers
    // repeat the last price all night.
    if (!regular_session_open(venue_, QDateTime::currentMSecsSinceEpoch()) || !update_live_window())
        return;
    if (position_mgr_->is_paused() || history_pending_)
        return;
    if (in_position())
        evaluate_exit(live_window_, &prev_live_window_);
    else if (!leaving_)
        evaluate_entry(live_window_, &prev_live_window_);
}

bool DeploymentRunner::in_position() const {
    return position_mgr_->has_position() || position_mgr_->has_legs();
}

void DeploymentRunner::emit_live_snapshot(double price, const QString& note, const QString& note_kind) {
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    // Throttle the periodic stream to ~1/s; event notes (fills, signals) bypass it.
    if (note.isEmpty() && now - last_emit_ms_ < 1000)
        return;
    last_emit_ms_ = now;

    AlgoLiveSnapshot snap;
    snap.deployment_id = deployment_.id;
    snap.current_price = price;
    snap.last_update_ms = last_price_ms_; // the age shown is the age of the price
    snap.hold = hold_;
    snap.hold_reason = hold_reason_;
    snap.resume_unblocks = hold_ == AlgoHold::Blocked && !fill_unconfirmed_;
    auto m = position_mgr_->metrics();
    m.current_price = price;
    snap.metrics = m;
    snap.note = note;

    // Condition rows show what the ENGINE decided on. A live strategy evaluates
    // every tick on the live window; a bar strategy evaluates on the close of a
    // bar, so its rows are that evaluation (re-computing them per tick on a window
    // with synthetic tick bars showed values the engine never acted on).
    if (live_mode_) {
        snap.conditions = condition_rows(live_window_, &prev_live_window_);
        snap.conditions_as_of_ms = last_price_ms_;
    } else {
        if (cond_rows_.isEmpty()) {
            const auto closed = aggregator_->closed_candles();
            if (closed.size() >= 2) {
                cond_rows_ = condition_rows(closed);
                cond_rows_ms_ = closed.last().close_time;
            }
        }
        snap.conditions = cond_rows_;
        snap.conditions_as_of_ms = cond_rows_ms_;
    }

    if (!note.isEmpty()) {
        const QString kind = !note_kind.isEmpty()                     ? note_kind
                             : note.contains(QLatin1String("REJECT")) ? QStringLiteral("reject")
                             : note.contains(QLatin1String("FILLED")) || note.contains(QLatin1String("filled"))
                                 ? QStringLiteral("fill")
                             : note.contains(QLatin1String("LIMIT")) || note.contains(QLatin1String("UNCONFIRMED"))
                                 ? QStringLiteral("risk")
                             : note.contains(QLatin1String("@ MARKET")) ? QStringLiteral("signal")
                                                                        : QStringLiteral("info");
        log_event(kind, note);
    }

    emit live_update(deployment_.id, snap);
}

QVector<AlgoConditionStatus> DeploymentRunner::condition_rows(const QVector<OhlcvCandle>& candles,
                                                              const QVector<OhlcvCandle>* previous) const {
    QVector<AlgoConditionStatus> rows;
    if (candles.size() < 2)
        return rows;
    auto add_rows = [&](const QJsonArray& conds, const QString& logic, const QString& section) {
        if (conds.isEmpty())
            return;
        // full_details: list EVERY condition with its met flag — the short-circuited
        // form showed only the rules up to the first failing one, so rows appeared
        // and vanished between ticks.
        const auto res = ConditionEvaluator::evaluate_group(conds, logic, candles, /*full_details*/ true, previous);
        const auto leaves = report::rule_leaves(conds);
        for (int i = 0; i < res.details.size() && i < leaves.size(); ++i) {
            const auto& d = res.details[i];
            AlgoConditionStatus cs;
            cs.label = report::leaf_text(leaves[i], d.negated);
            cs.section = section;
            cs.op = d.op;
            cs.computed = d.computed_value;
            cs.target = d.target_value;
            cs.met = report::holds(d);
            cs.negated = d.negated;
            cs.unknown = d.unknown;
            cs.why = d.error;
            rows.append(cs);
        }
    };
    add_rows(strategy_.entry_conditions, strategy_.entry_logic, QStringLiteral("entry"));
    add_rows(strategy_.exit_conditions, strategy_.exit_logic, QStringLiteral("exit"));
    return rows;
}

void DeploymentRunner::on_candle_closed(const OhlcvCandle& /*candle*/) {
    if (!running_.load() || paused_.load() || stop_requested())
        return;
    if (uses_public_prices()) {
        refine_bars(); // and then the rules
        return;
    }
    if (live_mode_)
        return; // live mode evaluates per tick in on_tick_data
    evaluate_closed_bars();
}

// A daily bar is complete at the close, but its order can only be filled at the next open. A
// terminal started (or restarted) in between has the bar from the history, where nothing
// evaluates it: do that once, when the first price of an open session arrives.
void DeploymentRunner::evaluate_missed_daily_bar() {
    if (timeframe_ != Timeframe::D1 || history_pending_ || refine_pending_ ||
        aggregator_->last_closed_date() <= last_eval_day_)
        return;
    if (!regular_session_open(venue_, QDateTime::currentMSecsSinceEpoch()))
        return;
    // Once means once: without the chain an entry would be refused, and the day be gone.
    if (QString why; is_fno() && fno_bridge_ && !in_position() && entry_chain(&why).rows.isEmpty())
        return;
    evaluate_closed_bars();
}

void DeploymentRunner::evaluate_closed_bars() {
    if (position_mgr_->is_paused() || history_pending_)
        return;
    const auto candles = aggregator_->closed_candles();
    if (candles.size() < kRunnerMinBars)
        return;
    if (timeframe_ == Timeframe::D1) {
        const int day = candles.last().session_date;
        if (day <= last_eval_day_)
            return;
        // Saved before any order leaves: a restart must not evaluate the same day again.
        last_eval_day_ = day;
        save_state();
    }

    // The rows the Dashboard shows are THIS evaluation (both groups, every leaf).
    cond_rows_ = condition_rows(candles);
    cond_rows_ms_ = candles.last().close_time;

    if (in_position()) {
        evaluate_exit(candles);
    } else if (!leaving_) {
        evaluate_entry(candles);
    }

    auto m = position_mgr_->metrics();
    m.last_signal_time = QDateTime::currentMSecsSinceEpoch();
    emit metrics_updated(deployment_.id, m);
    emit_live_snapshot(current_mark(), QString());
}

void DeploymentRunner::evaluate_entry(const QVector<OhlcvCandle>& candles, const QVector<OhlcvCandle>* previous) {
    auto result =
        ConditionEvaluator::evaluate_group(strategy_.entry_conditions, strategy_.entry_logic, candles, false, previous);

    if (!result.triggered)
        return;

    // Deployment risk limits (trades per day, entry window, regular session only):
    // they can only REFUSE an entry. Reported once per distinct reason.
    {
        QString why;
        if (!entry_gates_allow(&why)) {
            if (why != last_gate_note_) {
                last_gate_note_ = why;
                LOG_INFO("AlgoEngine", QString("Deployment %1: entry signal not taken — %2").arg(deployment_.id, why));
                emit_live_snapshot(current_mark(), QStringLiteral("Entry signal not taken — %1").arg(why));
            }
            return;
        }
        last_gate_note_.clear();
    }

    AlgoOrderSignal signal;
    signal.deployment_id = deployment_.id;
    signal.account_id = deployment_.broker_account_id;
    signal.exchange = deployment_.exchange;
    signal.product_type = deployment_.product_type;
    signal.order_type = "MARKET";
    signal.price = candles.last().close; // fill reference for paper sim / P&L
    signal.reason = "entry_signal";

    // ── F&O multi-leg branch ────────────────────────────────────────────────
    // Resolve expiry rule + chain snapshot + leg contracts, then emit a multi-
    // leg order basket. The equity single-symbol path below is left untouched.
    if (deployment_.instrument_type != QLatin1String("equity") && fno_bridge_) {
        // Refused whole, never a partial basket.
        // The expiry comes from the first leg's rule (single-expiry v1).
        QString no_chain;
        const auto chain = entry_chain(&no_chain);
        if (chain.rows.isEmpty()) {
            refuse_entry(no_chain);
            return;
        }
        QString leg_error;
        auto legs = fincept::algo::fno::resolve_entry_legs(chain, strategy_.legs, &leg_error);

        if (legs.isEmpty()) {
            refuse_entry(leg_error);
            return;
        }
        last_entry_block_.clear();
        resolved_expiry_ = chain.expiry; // keep for live leg marks + restart reattach

        // Order-value ceiling. The equity path below checks this per order; the
        // basket has no single (qty × price), so sum the legs' notional and run the
        // same limit. Without this the highest-notional orders the engine places —
        // multi-leg NFO baskets — were the only ones with no ceiling at all. Checked
        // before pinning so a rejected basket leaves no leg subscriptions behind.
        double basket_notional = 0;
        for (const auto& l : legs)
            basket_notional += std::abs(l.price * l.quantity);
        if (!position_mgr_->validate_order_notional(basket_notional)) {
            refuse_entry(tr("basket notional %1 (%2 legs) exceeds the max order value")
                             .arg(basket_notional, 0, 'f', 2)
                             .arg(legs.size()));
            return;
        }

        // Pin the resolved leg symbols into the live WS subscription window so
        // they stay fresh for mark-to-market during the life of the position.
        QStringList syms;
        for (const auto& l : legs)
            syms << l.symbol;
        fno_bridge_->pin_legs(deployment_.broker_id, deployment_.underlying, chain.expiry, syms);

        signal.symbol = deployment_.underlying; // underlying for bookkeeping
        signal.legs = legs;
        emit_order_signal(signal);
        return; // skip the equity single-symbol path below
    }
    // ── Equity single-symbol path ───────────────────────────────────────────

    const double price = candles.last().close;
    signal.symbol = deployment_.symbol;
    signal.side = deployment_.entry_side;
    signal.quantity = entry_units(price);
    if (!(signal.quantity > 0)) {
        refuse_entry(tr("at %1, one unit costs more than this deployment puts into a trade").arg(price, 0, 'f', 2));
        return;
    }
    if (!position_mgr_->validate_order_value(signal.quantity, price)) {
        refuse_entry(tr("%1 × %2 is more than the max order value")
                         .arg(QString::number(signal.quantity, 'g', 12), QString::number(price, 'f', 2)));
        return;
    }
    last_entry_block_.clear();

    emit_order_signal(signal);
}

void DeploymentRunner::refuse_entry(const QString& why) {
    // The figures in it change from tick to tick, the reason does not.
    static const QRegularExpression figures(QStringLiteral("[0-9.,]+"));
    QString reason = why;
    reason.remove(figures);
    if (reason == last_entry_block_)
        return;
    last_entry_block_ = reason;
    const QString msg = tr("Entry NOT placed — %1").arg(why);
    LOG_WARN("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, msg));
    emit_live_snapshot(current_mark(), msg, QStringLiteral("reject"));
    emit error_occurred(deployment_.id, msg);
}

double DeploymentRunner::entry_units(double price) const {
    if (sizing_.is_fixed())
        return deployment_.quantity;
    const FillSide side = deployment_.entry_side == QLatin1String("SELL") ? FillSide::Sell : FillSide::Buy;
    const double stop = strategy_.stop_loss > 0 ? strategy_.stop_loss : strategy_.trailing_stop;
    return sizing_.units(with_tradable_lot(cost_model_, venue_ && venue_->is_24x7()), side, price,
                         position_mgr_->metrics().total_pnl, stop);
}

void DeploymentRunner::evaluate_exit(const QVector<OhlcvCandle>& candles, const QVector<OhlcvCandle>* previous) {
    auto result =
        ConditionEvaluator::evaluate_group(strategy_.exit_conditions, strategy_.exit_logic, candles, false, previous);

    if (!result.triggered)
        return;

    AlgoOrderSignal signal;
    signal.deployment_id = deployment_.id;
    signal.account_id = deployment_.broker_account_id;
    signal.exchange = deployment_.exchange;
    signal.product_type = deployment_.product_type;
    signal.order_type = "MARKET";
    signal.price = candles.last().close;
    signal.reason = "exit_signal";

    // ── F&O multi-leg exit branch ───────────────────────────────────────────
    if (deployment_.instrument_type != QLatin1String("equity") && fno_bridge_ && position_mgr_->has_legs()) {
        signal.symbol = deployment_.underlying;
        signal.legs = fincept::algo::fno::build_exit_legs(position_mgr_->legs());
        emit_order_signal(signal);
        return; // skip the equity single-symbol exit path below
    }
    // ── Equity single-symbol exit path (unchanged) ──────────────────────────

    auto pos = position_mgr_->position();
    signal.symbol = deployment_.symbol;
    signal.side = (pos.side == PositionSide::Long) ? "SELL" : "BUY";
    signal.quantity = pos.quantity;

    emit_order_signal(signal);
}

void DeploymentRunner::emit_order_signal(const AlgoOrderSignal& signal_in) {
    // A stop was requested (possibly from another thread, before the queued stop()
    // ran): never place another order.
    if (stop_requested()) {
        LOG_WARN("AlgoEngine",
                 QString("Deployment %1: %2 suppressed - stop requested").arg(deployment_.id, signal_in.reason));
        return;
    }
    // A live order's fill could not be confirmed: the broker-side position is
    // unknown, so NO further order (entry, exit, stop-loss) may be sent — an
    // "exit" for an entry that never filled would open a fresh opposite position.
    // The same when the broker holds less than this deployment thinks.
    if (fill_unconfirmed_ || !blocked_reason_.isEmpty())
        return;
    // Only one order in flight at a time. Position/risk state updates only when a
    // fill arrives, so without this guard a stop-loss re-fires on every tick (and
    // entry/exit on every candle) until the fill lands — flooding duplicate orders.
    if (!pending_orders_.isEmpty())
        return;
    if (signal_in.legs.isEmpty() && !(signal_in.quantity > 0))
        return; // nothing to trade

    // Back off after a rejection. A rejected exit leaves the position open, so the very next
    // tick re-fires the same stop-loss / take-profit and the broker rejects it again — a
    // sustained rejection (market closed, margin, bad symbol) became one live order attempt
    // per tick for as long as it lasted.
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (last_reject_ms_ > 0 && now - last_reject_ms_ < reject_backoff_ms_)
        return;

    // Stamp the deployment's mode so the engine routes paper→simulated-fill and
    // live→broker. This is the single safety gate that stops a PAPER deployment
    // from ever hitting a real broker, even though it carries a real account id
    // (the account is its data source).
    AlgoOrderSignal signal = signal_in;
    signal.mode = deployment_.mode;
    signal.paper_portfolio_id = deployment_.paper_portfolio_id; // paper basket target
    if (signal.price <= 0)
        signal.price = position_mgr_->metrics().current_price;

    PendingOrder pending;
    pending.signal = signal;
    pending.submitted_ms = now;
    pending.basket = !signal.legs.isEmpty();
    pending_orders_.append(pending);
    paper_wait_told_ = false;
    if (!pending.is_entry())
        open_exit_reason_ = signal.reason; // stands until the position is closed
    // Saved before it is sent: a crash from here on must not lead to a second buy. An exit goes
    // out all the same, what it closes is compared with the broker's book.
    if (!save_state() && pending.is_entry() && pending.is_live()) {
        pending_orders_.removeLast();
        last_reject_ms_ = now;
        reject_backoff_ms_ = kRunnerClosedBackoffMs;
        const QString why = tr("Entry NOT sent: it could not be saved first, so a restart might have repeated it.");
        emit_live_snapshot(signal.price, why, QStringLiteral("reject"));
        emit error_occurred(deployment_.id, why);
        return;
    }

    // Told before it is sent: the engine may refuse it at once, and that has to be the last word.
    emit_live_snapshot(
        signal.price,
        signal.legs.isEmpty()
            ? QStringLiteral("%1: %2 %3 @ MARKET").arg(signal.reason, signal.side).arg(signal.quantity, 0, 'g', 12)
            : QStringLiteral("%1: %2-leg basket @ MARKET").arg(signal.reason).arg(signal.legs.size()));
    // The deployment's decision. The order audit trail is written where the order leaves
    // the terminal (UnifiedTrading for live, AlgoEngine::execute_order for simulated paper).
    LOG_INFO("AlgoEngine", logf("Algo order requested", {{"deployment", deployment_.id},
                                                         {"account", deployment_.broker_account_id},
                                                         {"mode", deployment_.mode},
                                                         {"symbol", signal.symbol},
                                                         {"side", signal.side},
                                                         {"type", "market"},
                                                         {"qty", signal.quantity},
                                                         {"legs", signal.legs.size()},
                                                         {"reason", signal.reason}}));
    emit order_requested(signal);
}

void DeploymentRunner::on_order_filled(const QString& broker_order_id, double fill_price, double fill_qty,
                                       double known_fees) {
    int idx = -1;
    for (int i = 0; i < pending_orders_.size(); ++i) {
        const PendingOrder& p = pending_orders_[i];
        // A LIVE fill is only ever confirmed against the broker order id it was
        // accepted under; the id-less match is for the paper simulator.
        const bool idless_paper = p.broker_order_id.isEmpty() && p.signal.mode != QLatin1String("live");
        if ((!broker_order_id.isEmpty() && p.broker_order_id == broker_order_id) || idless_paper) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        if (!broker_order_id.isEmpty())
            LOG_WARN("AlgoEngine", QString("Deployment %1: fill for order %2 matches no order in flight — ignored; "
                                           "verify the position at the broker")
                                       .arg(deployment_.id, broker_order_id));
        return;
    }

    auto pending = pending_orders_.takeAt(idx);
    int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (pending.unconfirmed) {
        // A later look at the order book found out what had become of it.
        fill_unconfirmed_ = false;
        unconfirmed_text_.clear();
        log_event(QStringLiteral("info"),
                  QStringLiteral("Order %1 is confirmed after all — the deployment goes on").arg(broker_order_id));
    }

    // Broker order books may omit the average price / filled quantity of a
    // completed order; fall back to the signal's reference values.
    if (fill_price <= 0)
        fill_price = pending.signal.price;
    if (fill_qty <= 0)
        fill_qty = pending.signal.quantity;

    bool is_entry = (pending.signal.reason == "entry_signal");
    double pnl = 0;
    double gross = 0;
    if (!is_entry)
        consecutive_exit_rejects_ = 0;

    // Commission + taxes per the deployment's cost model: what the paper simulator
    // charges, and for a live fill an ESTIMATE (the broker's order book reports no
    // fees) — deducting it keeps live P&L and the loss limits conservative.
    const double fees = known_fees >= 0 ? known_fees : estimate_fees(pending.signal.side, fill_qty, fill_price);

    if (is_entry) {
        PositionSide side = (pending.signal.side == "BUY") ? PositionSide::Long : PositionSide::Short;
        position_mgr_->record_entry(side, fill_qty, fill_price, now, fees);
        book_watch_.opened(now);
    } else {
        pnl = position_mgr_->record_exit(fill_qty, fill_price, now, fees);
        gross = position_mgr_->last_exit_gross();
        book_watch_.reduced(now);
    }
    position_mgr_->count_orders(1);
    const double left_open = position_mgr_->position().quantity;
    if (left_open <= 0) {
        open_exit_reason_.clear();
    } else if (!is_entry) {
        // Filled in part, the remainder is dead: it goes out again in a moment.
        last_reject_ms_ = now;
        reject_backoff_ms_ = kRunnerRejectBackoffMs;
    }
    book_next_ms_ = now + book::kBookSettleMs;

    AlgoTradeRecord trade;
    trade.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    trade.deployment_id = deployment_.id;
    trade.symbol = feed_symbol();
    trade.side = pending.signal.side;
    trade.quantity = fill_qty;
    trade.price = fill_price;
    trade.pnl = pnl;
    trade.reason = pending.signal.reason;
    trade.timestamp = now;
    trade.broker_order_id = broker_order_id;
    trade.latency_ms = now - pending.submitted_ms;
    trade.fees = fees;
    trade.gross_pnl = gross;
    trade.ref_price = pending.signal.price;
    trade.mode = pending.signal.mode;

    save_fill({trade});
    emit trade_executed(trade);
    emit metrics_updated(deployment_.id, position_mgr_->metrics());
    persist_equity_snapshot(true);
    QString fill_note = QStringLiteral("%1 FILLED %2 @ %3")
                            .arg(is_entry ? QStringLiteral("ENTRY") : QStringLiteral("EXIT"))
                            .arg(fill_qty, 0, 'g', 12)
                            .arg(fill_price, 0, 'f', 2);
    if (fees > 0)
        fill_note += QStringLiteral(" (fees %1%2)")
                         .arg(fees, 0, 'f', 2)
                         .arg(pending.signal.mode == QLatin1String("live") ? QStringLiteral(" est.") : QString());
    if (is_entry && fill_qty < pending.signal.quantity * (1.0 - 1e-9))
        fill_note +=
            QStringLiteral(" — %1 were ordered, the rest was not filled").arg(pending.signal.quantity, 0, 'g', 12);
    if (!is_entry && left_open > 0)
        fill_note += QStringLiteral(" — %1 still open, closing the rest").arg(left_open, 0, 'g', 12);
    if (!is_entry && position_mgr_->is_paused()) {
        // The realizing exit tripped a loss limit — say so, otherwise the card just
        // stops trading with no explanation.
        const bool dd = position_mgr_->metrics().halt_reason == QLatin1String("max_drawdown_limit");
        LOG_WARN("AlgoEngine", QString("Deployment %1: %2 reached — new entries halted %3")
                                   .arg(deployment_.id,
                                        dd ? QStringLiteral("max drawdown limit") : QStringLiteral("daily loss limit"),
                                        dd ? QStringLiteral("until a manual resume")
                                           : QStringLiteral("until the next trading day")));
        fill_note += dd ? QStringLiteral(" — MAX DRAWDOWN LIMIT HIT, entries halted until resumed")
                        : QStringLiteral(" — DAILY LOSS LIMIT HIT, entries halted");
    }
    emit_live_snapshot(fill_price, fill_note);
    update_hold(now);
    if (flatten_pending_ && !is_entry && !in_position()) {
        flatten_pending_ = false;
        emit flatten_finished(deployment_.id, true, QStringLiteral("position closed"));
    }
    after_order_settled();
}

std::optional<DeploymentRunner::PendingOrder> DeploymentRunner::take_order(const QString& broker_order_id) {
    if (pending_orders_.isEmpty())
        return std::nullopt;
    // One order is in flight at a time. An answer that names another one is about an order
    // that was settled before.
    const PendingOrder& first = pending_orders_.first();
    if (!broker_order_id.isEmpty() && !first.broker_order_id.isEmpty() && first.broker_order_id != broker_order_id) {
        LOG_WARN("AlgoEngine", QString("Deployment %1: answer for order %2 matches no order in flight — ignored")
                                   .arg(deployment_.id, broker_order_id));
        return std::nullopt;
    }
    PendingOrder taken = pending_orders_.takeFirst();
    if (taken.unconfirmed) {
        fill_unconfirmed_ = false;
        unconfirmed_text_.clear();
    }
    return taken;
}

void DeploymentRunner::on_order_rejected(const QString& broker_order_id, const QString& reason) {
    const auto taken = take_order(broker_order_id);
    if (!taken)
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    last_reject_ms_ = now;
    // While the exchange is closed the next try would be refused as well.
    reject_backoff_ms_ = regular_session_open(venue_, now) ? kRunnerRejectBackoffMs : kRunnerClosedBackoffMs;
    save_state();
    report_rejection(!taken->is_entry(), taken->signal.reason, reason);
    update_hold(now);
    after_order_settled();
}

void DeploymentRunner::on_order_not_sent(const QString& reason) {
    const auto taken = take_order(QString());
    if (!taken)
        return;
    LOG_INFO("AlgoEngine",
             QString("Deployment %1: %2 not sent — %3").arg(deployment_.id, taken->signal.reason, reason));
    log_event(QStringLiteral("order"), QStringLiteral("%1 not sent — %2").arg(taken->signal.reason, reason));
    save_state();
    after_order_settled();
}

void DeploymentRunner::on_order_unanswered(const QString& detail) {
    if (pending_orders_.isEmpty())
        return;
    PendingOrder& p = pending_orders_.first();
    p.awaiting_fill = true;
    p.unanswered = true;
    const QString what = p.signal.reason;
    save_state();
    LOG_WARN("AlgoEngine", QString("Deployment %1: no answer to the %2 order (%3) — looking for it in the order book")
                               .arg(deployment_.id, what, detail));
    emit_live_snapshot(
        current_mark(),
        tr("%1: no answer from the broker (%2). Looking for the order in its order book, nothing else is "
           "sent meanwhile.")
            .arg(what, detail),
        QStringLiteral("order"));
}

std::optional<DeploymentRunner::InFlight> DeploymentRunner::in_flight() const {
    if (pending_orders_.isEmpty())
        return std::nullopt;
    return InFlight{pending_orders_.first().signal, pending_orders_.first().submitted_ms};
}

bool DeploymentRunner::can_be_looked_up(const PendingOrder& p) const {
    if (!p.broker_order_id.isEmpty())
        return true;
    // Without an id only its absence says something, and only on the day it was sent: the next
    // morning's order book is empty whatever happened. The legs of a basket cannot be looked for.
    return p.unanswered && !p.basket && trading_day_key(venue_, p.submitted_ms) == today_key();
}

void DeploymentRunner::retry_open_exit() {
    if (flatten_pending_ && open_exit_reason_.isEmpty() && in_position())
        open_exit_reason_ = QStringLiteral("flatten_on_stop"); // an entry filled after the request
    if (open_exit_reason_.isEmpty() || !pending_orders_.isEmpty())
        return;
    if (!in_position()) {
        open_exit_reason_.clear();
        return;
    }
    if (paused_.load() && !flatten_pending_)
        return; // nothing is sent while paused
    AlgoOrderSignal sig;
    if (build_exit_signal(open_exit_reason_, current_mark(), sig))
        emit_order_signal(sig);
}

void DeploymentRunner::report_rejection(bool was_exit, const QString& what, const QString& reason) {
    LOG_ERROR("AlgoEngine", QString("Deployment %1: %2 rejected: %3").arg(deployment_.id, what, reason));
    if (was_exit)
        ++consecutive_exit_rejects_;
    // The card's activity line + the Dashboard error stream: a rejected order used
    // to leave "entry_signal: BUY 10 @ MARKET" as the last word on a RUNNING card.
    QString note = QStringLiteral("ORDER REJECTED (%1): %2").arg(what, reason);
    if (was_exit)
        note += QStringLiteral(" — position still OPEN, retrying");
    emit_live_snapshot(current_mark(), note);
    emit error_occurred(deployment_.id, QStringLiteral("Order rejected (%1): %2").arg(what, reason));
    // A protective exit that keeps failing must not stay a silent retry loop.
    static constexpr int kExitRejectAlertEvery = 3;
    if (was_exit && consecutive_exit_rejects_ > 0 && consecutive_exit_rejects_ % kExitRejectAlertEvery == 0)
        post_alert(QStringLiteral("Algo '%1': %2 exit orders in a row were rejected — the position is NOT closed. "
                                  "Last reason: %3")
                       .arg(strategy_.name)
                       .arg(consecutive_exit_rejects_)
                       .arg(reason));
}

void DeploymentRunner::post_alert(const QString& message) {
    // ToastService is a GUI-thread object; the runners live on the engine thread.
    if (auto* app = QCoreApplication::instance()) {
        QMetaObject::invokeMethod(
            app,
            [message]() {
                fincept::ui::ToastService::instance().post(fincept::ui::ToastService::Severity::Error, message,
                                                           QStringLiteral("algo"));
            },
            Qt::QueuedConnection);
    }
}

void DeploymentRunner::on_order_accepted(const QString& broker_order_id, const QString& note) {
    if (pending_orders_.isEmpty())
        return;
    PendingOrder& p = pending_orders_.first();
    p.broker_order_id = broker_order_id;
    p.awaiting_fill = true;
    save_state(); // with its id a restart can ask the broker what became of it
    const QString ref = broker_order_id.isEmpty() ? QStringLiteral("basket") : QStringLiteral("order ") + broker_order_id;
    const QString remark = note.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(note);
    LOG_INFO("AlgoEngine", QString("Deployment %1: %2 %3 accepted by the broker%4 — confirming the fill")
                               .arg(deployment_.id, p.signal.reason, ref, remark));
    emit_live_snapshot(current_mark(),
                       QStringLiteral("%1: %2 accepted%3 — confirming fill…").arg(p.signal.reason, ref, remark));
}

void DeploymentRunner::on_order_size(double quantity) {
    if (!pending_orders_.isEmpty() && quantity > 0)
        pending_orders_.first().signal.quantity = quantity;
}

void DeploymentRunner::on_order_sent_in_part(const QString& broker_order_id, double quantity, const QString& what) {
    if (pending_orders_.isEmpty())
        return;
    on_order_size(quantity);
    on_order_accepted(broker_order_id, what);
    emit error_occurred(deployment_.id, what);
    post_alert(QStringLiteral("Algo '%1': %2").arg(strategy_.name, what));
}

void DeploymentRunner::on_order_unconfirmed(const QString& broker_order_id, const QString& detail) {
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    fill_recheck_ms_ = now + kRunnerFillRecheckMs;
    const bool known_already = fill_unconfirmed_;
    fill_unconfirmed_ = true; // latch: emit_order_signal sends nothing from now on
    QString what = QStringLiteral("order");
    QString order_id = broker_order_id;
    bool asks_again = !broker_order_id.isEmpty();
    if (!pending_orders_.isEmpty()) {
        PendingOrder& p = pending_orders_.first();
        p.awaiting_fill = false;
        p.unconfirmed = true; // held — never purged by the heartbeat
        if (!broker_order_id.isEmpty())
            p.broker_order_id = broker_order_id;
        what = p.signal.reason;
        order_id = p.broker_order_id;
        asks_again = can_be_looked_up(p);
    }
    // A partially-reported basket is not recorded either.
    basket_fills_.clear();
    basket_trades_.clear();
    basket_rejected_ = 0;
    if (known_already) {
        after_order_settled(); // looked up again without news: the user has been told
        return;
    }
    const QString msg =
        QStringLiteral("FILL UNCONFIRMED (%1, order %2): %3. No position was recorded and this deployment will place "
                       "NO further orders. Check the order and position at the broker, then stop this deployment.")
            .arg(what, order_id.isEmpty() ? QStringLiteral("?") : order_id, detail) +
        (asks_again ? QStringLiteral(" It keeps asking the broker and goes on by itself once the order's outcome is "
                                     "known.")
                    : QString());
    unconfirmed_text_ = msg;
    save_state();
    LOG_ERROR("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, msg));
    emit_live_snapshot(current_mark(), msg);
    emit error_occurred(deployment_.id, msg);
    post_alert(QStringLiteral("Algo '%1': %2").arg(strategy_.name, msg));
    update_hold(now);
    if (flatten_pending_) {
        flatten_pending_ = false;
        emit flatten_finished(deployment_.id, false, msg);
    }
    after_order_settled();
}

void DeploymentRunner::on_order_queued_for_approval(const QString& approval_id) {
    if (pending_orders_.isEmpty() || approval_id.isEmpty())
        return;
    pending_orders_.first().awaiting_approval = true;
    pending_orders_.first().approval_id = approval_id;
    save_state();
    LOG_WARN("AlgoEngine", QString("Deployment %1: account is in Semi-Auto — order queued for approval (%2), NOT sent")
                               .arg(deployment_.id, approval_id));
    emit_live_snapshot(pending_orders_.first().signal.price, QStringLiteral("Awaiting approval in Action Center"));
}

void DeploymentRunner::on_approval_resolved(const QString& approval_id, bool approved, const QString& broker_order_id,
                                            const QString& detail) {
    if (approval_id.isEmpty())
        return; // an empty id would match a normal (non-queued) in-flight order
    int idx = -1;
    for (int i = 0; i < pending_orders_.size(); ++i) {
        if (pending_orders_[i].approval_id == approval_id) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        // Already purged by the heartbeat (ActionCenter has expired it too). Do
        // NOT fall through to on_order_filled/on_order_rejected — they resolve the
        // FIRST pending order, which by now may be an unrelated later signal.
        LOG_WARN("AlgoEngine", QString("Deployment %1: approval %2 resolved but that order is no longer in flight "
                                       "— ignored")
                                   .arg(deployment_.id, approval_id));
        return;
    }

    pending_orders_[idx].awaiting_approval = false;
    pending_orders_[idx].approval_id.clear();

    if (approved) {
        // Approval = the broker ACCEPTED the order, not that it filled. Keep it in
        // flight; AlgoEngine confirms the fill from the order book and then calls
        // on_order_filled / on_order_rejected / on_order_unconfirmed.
        pending_orders_[idx].broker_order_id = broker_order_id;
        pending_orders_[idx].awaiting_fill = true;
        // The fill-confirmation window starts when the order was actually sent, not
        // when the signal first waited for approval.
        pending_orders_[idx].submitted_ms = QDateTime::currentMSecsSinceEpoch();
        save_state();
        if (!broker_order_id.isEmpty()) // else the engine reports what it knows instead
            emit_live_snapshot(current_mark(),
                               QStringLiteral("Approved — order %1 sent, confirming fill…").arg(broker_order_id));
    } else {
        const bool declined =
            !detail.startsWith(QLatin1String("Expired")) && !detail.startsWith(QLatin1String("Execution failed"));
        on_order_rejected(broker_order_id, detail.isEmpty() ? QStringLiteral("rejected in Action Center") : detail);
        if (declined) // a person said no: do not put the same order before them again at once
            reject_backoff_ms_ = std::max(reject_backoff_ms_, kRunnerDeclinedBackoffMs);
    }
}

// ── Multi-leg F&O basket fills (P3.4) ───────────────────────────────────────
// One call per leg from AlgoEngine::execute_basket. Fills accumulate in
// basket_fills_ / basket_rejected_ until the whole in-flight basket is
// accounted for, then finalize_basket_if_complete() records or abandons it.

void DeploymentRunner::on_leg_filled(int leg_index, const AlgoOrderLeg& leg, double fill_price, double fill_qty) {
    if (pending_orders_.isEmpty())
        return;
    const PendingOrder& pending = pending_orders_.first();
    const bool is_entry = (pending.signal.reason == "entry_signal");
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    // As for a single order: what the paper simulator charges, for a live fill an estimate.
    const double fees = estimate_fees(leg.side, fill_qty, fill_price);
    double gross = 0;
    double net = 0;

    if (is_entry) {
        // Record the fill as an open leg position; P&L marks come from leg quotes.
        AlgoLegPosition lp;
        lp.symbol = leg.symbol;
        lp.instrument_token = leg.instrument_token;
        lp.is_call = leg.is_call; // a PUT leg must be marked from the chain's PE side
        lp.strike = leg.strike;
        lp.side_sign = (leg.side == QLatin1String("BUY")) ? 1 : -1;
        lp.quantity = fill_qty;
        lp.entry_price = fill_price;
        lp.current_price = fill_price;
        lp.unrealized_pnl = 0;
        lp.entry_fees = fees;
        basket_fills_.append(lp);
    } else {
        // Exit fill: mark the matching open leg at the exit price so the realized
        // basket P&L (computed in record_exit_legs from the open legs' marks)
        // reflects the exit fills. Count it for completion via basket_fills_.
        position_mgr_->update_leg_price(leg.symbol, fill_price);
        for (const auto& open : position_mgr_->legs()) {
            if (open.symbol == leg.symbol) {
                gross = (fill_price - open.entry_price) * fill_qty * open.side_sign;
                net = gross - open.entry_fees - fees;
                break;
            }
        }
        AlgoLegPosition lp;
        lp.symbol = leg.symbol;
        lp.quantity = fill_qty;
        lp.entry_fees = fees; // of the exit: summed up when the basket is complete
        basket_fills_.append(lp);
    }

    // One trade row per leg (symbol = underlying for grouping; leg_symbol = the concrete
    // contract), saved together with the basket once every leg has reported.
    AlgoTradeRecord trade;
    trade.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    trade.deployment_id = deployment_.id;
    trade.symbol = deployment_.underlying.isEmpty() ? deployment_.symbol : deployment_.underlying;
    trade.side = leg.side;
    trade.quantity = fill_qty;
    trade.price = fill_price;
    trade.pnl = net;
    trade.reason = pending.signal.reason;
    trade.timestamp = now;
    trade.broker_order_id = QString();
    trade.latency_ms = now - pending.submitted_ms;
    trade.leg_symbol = leg.symbol;
    trade.leg_index = leg_index;
    trade.fees = fees;
    trade.gross_pnl = gross;
    trade.ref_price = leg.price;
    trade.mode = pending.signal.mode;
    basket_trades_.append(trade);

    finalize_basket_if_complete();
}

void DeploymentRunner::on_leg_rejected(int leg_index, const QString& reason) {
    basket_rejected_++;
    LOG_ERROR("AlgoEngine",
              QString("Deployment %1: basket leg %2 rejected: %3").arg(deployment_.id).arg(leg_index).arg(reason));
    finalize_basket_if_complete();
}

void DeploymentRunner::finalize_basket_if_complete() {
    if (pending_orders_.isEmpty())
        return;
    const PendingOrder& pending = pending_orders_.first();
    const int expected = pending.signal.legs.size();
    if (expected <= 0)
        return;
    if (basket_fills_.size() + basket_rejected_ < expected)
        return; // still waiting on legs

    const bool is_entry = (pending.signal.reason == "entry_signal");
    const QString pending_reason = pending.signal.reason; // `pending` dangles after removeFirst()
    const bool is_live_order = pending.is_live();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    pending_orders_.removeFirst(); // release the in-flight guard
    double fees = 0;
    for (const auto& f : std::as_const(basket_fills_))
        fees += f.entry_fees;
    const QString fee_text = fees > 0 ? QStringLiteral(" (fees %1%2)")
                                            .arg(fees, 0, 'f', 2)
                                            .arg(is_live_order ? QStringLiteral(" est.") : QString())
                                      : QString();

    double pnl = 0;
    if (is_entry) {
        if (basket_rejected_ == 0 && !basket_fills_.isEmpty()) {
            position_mgr_->record_entry_legs(basket_fills_, now);
            position_mgr_->count_orders(basket_fills_.size());
            book_watch_.opened(now);
            last_leg_marks_ms_ = now;
            persist_resolved_legs();
            save_fill(basket_trades_);
            emit_live_snapshot(current_mark(),
                               QStringLiteral("ENTRY basket filled (%1 legs)").arg(basket_fills_.size()) + fee_text);
        } else {
            basket_trades_.clear(); // reversed: no position came of these fills
            last_reject_ms_ = now;
            reject_backoff_ms_ = regular_session_open(venue_, now) ? kRunnerRejectBackoffMs : kRunnerClosedBackoffMs;
            save_state();
            // Partial entry: the engine has rolled back the filled legs at the
            // broker; record no position so we stay flat.
            LOG_WARN("AlgoEngine",
                     QString("Deployment %1: entry basket aborted (%2 filled, %3 rejected) — no position recorded")
                         .arg(deployment_.id)
                         .arg(basket_fills_.size())
                         .arg(basket_rejected_));
            emit_live_snapshot(current_mark(), QStringLiteral("ENTRY basket aborted — rolled back"));
        }
    } else if (basket_rejected_ > 0) {
        // Exit basket rejected: the legs are still open at the broker (a partial
        // exit never reaches here — the engine latches it as unconfirmed). Keep
        // the basket, back off and let the exit/stop-loss retry.
        last_reject_ms_ = now;
        reject_backoff_ms_ = regular_session_open(venue_, now) ? kRunnerRejectBackoffMs : kRunnerClosedBackoffMs;
        const int rejected = basket_rejected_;
        basket_fills_.clear();
        basket_trades_.clear();
        basket_rejected_ = 0;
        save_state();
        report_rejection(true, pending_reason.isEmpty() ? QStringLiteral("exit") : pending_reason,
                         QStringLiteral("%1 of %2 exit legs rejected").arg(rejected).arg(expected));
        emit metrics_updated(deployment_.id, position_mgr_->metrics());
        after_order_settled();
        return;
    } else {
        // Exit: open legs were marked at their exit fills in on_leg_filled.
        consecutive_exit_rejects_ = 0;
        pnl = position_mgr_->record_exit_legs(now, fees);
        position_mgr_->count_orders(basket_fills_.size());
        clear_resolved_legs(); // basket closed — nothing to reattach on restart
        resolved_expiry_.clear();
        open_exit_reason_.clear();
        save_fill(basket_trades_);
        QString exit_note = QStringLiteral("EXIT basket FILLED, P&L %1").arg(pnl, 0, 'f', 2) + fee_text;
        if (position_mgr_->is_paused()) {
            const bool dd = position_mgr_->metrics().halt_reason == QLatin1String("max_drawdown_limit");
            LOG_WARN(
                "AlgoEngine",
                QString("Deployment %1: %2 reached — new entries halted %3")
                    .arg(deployment_.id, dd ? QStringLiteral("max drawdown limit") : QStringLiteral("daily loss limit"),
                         dd ? QStringLiteral("until a manual resume") : QStringLiteral("until the next trading day")));
            exit_note += dd ? QStringLiteral(" — MAX DRAWDOWN LIMIT HIT, entries halted until resumed")
                            : QStringLiteral(" — DAILY LOSS LIMIT HIT, entries halted");
        }
        emit_live_snapshot(current_mark(), exit_note);
    }

    for (const auto& trade : std::exchange(basket_trades_, {}))
        emit trade_executed(trade);
    basket_fills_.clear();
    basket_rejected_ = 0;
    book_next_ms_ = now + book::kBookSettleMs;
    emit metrics_updated(deployment_.id, position_mgr_->metrics());
    persist_equity_snapshot(true);
    update_hold(now);
    if (flatten_pending_ && !is_entry && !in_position()) {
        flatten_pending_ = false;
        emit flatten_finished(deployment_.id, true, QStringLiteral("basket closed"));
    }
    after_order_settled();
}

void DeploymentRunner::on_heartbeat() {
    if (!running_.load())
        return;
    int64_t now = QDateTime::currentMSecsSinceEpoch();

    // Day rollover: the daily loss limit latches the runner off (is_paused()
    // gates every entry/exit evaluation). Without this check the latch never
    // clears, so a "daily" limit halts the deployment for the lifetime of the
    // process. The heartbeat keeps running while the runner is latched and no
    // quote arrives.
    roll_day_if_needed();
    settle_expired_basket(now);
    follow_paper_account(now);

    // Keep the DB metrics row fresh (~5s) so the summary cards and any structural
    // rebuild show current values instead of stale zeros, and the state a restart
    // goes on from.
    persist_metrics();
    save_state();
    persist_equity_snapshot(false);
    // A sign of life, also while no price arrives: the screen warns when it stays away.
    emit_live_snapshot(current_mark(), QString());

    // Flatten in progress: a refused exit is sent again by retry_open_exit() below, for a
    // bounded time; nothing can be sent once orders are blocked.
    if (flatten_pending_ && !is_live() && now - flatten_started_ms_ > kRunnerPaperFlattenMs && paper_order_waits() &&
        current_mark() > 0)
        fill_paper_order(current_mark()); // no new price comes: simulated money is no reason to stay stuck
    if (flatten_pending_) {
        const bool blocked = fill_unconfirmed_ || !blocked_reason_.isEmpty();
        if (!in_position() && !order_in_flight()) {
            flatten_pending_ = false;
            emit flatten_finished(deployment_.id, true, QStringLiteral("no position"));
        } else if (blocked || now - flatten_started_ms_ > kRunnerFlattenLimitMs) {
            flatten_pending_ = false;
            emit flatten_finished(
                deployment_.id, false,
                blocked ? (fill_unconfirmed_ ? unconfirmed_text_ : blocked_reason_)
                        : QStringLiteral("the exit did not complete within %1 s").arg(kRunnerFlattenLimitMs / 1000));
        }
    }

    // Purge orders that never reported a fill/rejection so a lost ack doesn't
    // permanently block new signals (the in-flight guard in emit_order_signal).
    // An order parked in the Semi-Auto approval queue is NOT a lost ack — it is
    // waiting on a human — so it keeps the guard until ActionCenter's approval
    // window (ActionCenter::pending_ttl_minutes(): 5 min by default, user-
    // configurable) has certainly expired it, plus a minute of slack. Purging it
    // earlier would let the runner re-signal and stack duplicate approval requests.
    // A LIVE order that was (or may have been) sent and never reported back is NOT
    // purged either: it may still be working at the broker, and freeing the guard
    // would let the runner send another order on top of an unknown position. It
    // latches the runner instead (on_order_unconfirmed). Confirmation normally
    // resolves well inside these limits.
    const int64_t approval_limit_ms =
        (static_cast<int64_t>(fincept::trading::ActionCenter::pending_ttl_minutes()) + 1) * 60000;
    static constexpr int64_t kAwaitFillLimitMs = 5LL * 60000;
    for (int i = pending_orders_.size() - 1; i >= 0; --i) {
        if (pending_orders_[i].unconfirmed)
            continue; // held until its outcome is known or the user stops the deployment
        // A paper order waits for its next quote (quiet feed) longer than a lost
        // acknowledgement would, and while the exchange is closed for as long as that takes.
        const int64_t age = pending_orders_[i].paper_working
                                ? paper_fill::waited_ms(session(now), pending_orders_[i].submitted_ms, now)
                                : now - pending_orders_[i].submitted_ms;
        const int64_t limit = pending_orders_[i].awaiting_approval ? approval_limit_ms
                              : pending_orders_[i].awaiting_fill   ? kAwaitFillLimitMs
                              : pending_orders_[i].paper_working   ? paper_wait_limit_ms()
                                                                   : 60000;
        if (age > limit && !pending_orders_[i].awaiting_approval &&
            pending_orders_[i].signal.mode == QLatin1String("live")) {
            if (i == 0)
                on_order_unconfirmed(pending_orders_[i].broker_order_id,
                                     QStringLiteral("no fill or rejection was reported within %1 s").arg(limit / 1000));
            continue;
        }
        if (age > limit) {
            LOG_WARN("AlgoEngine", QString("Deployment %1: pending order timed out (no %2 in %3s), clearing")
                                       .arg(deployment_.id,
                                            pending_orders_[i].awaiting_approval ? QStringLiteral("approval")
                                                                                 : QStringLiteral("fill/reject"))
                                       .arg(limit / 1000));
            const bool simulated = pending_orders_[i].paper_working;
            const QString what = pending_orders_[i].signal.reason;
            pending_orders_.removeAt(i);
            if (simulated)
                emit_live_snapshot(current_mark(),
                                   tr("%1: the paper order expired unfilled, no price came for %2 minutes")
                                       .arg(what)
                                       .arg(limit / 60000),
                                   QStringLiteral("order"));
        }
    }

    if (stop_requested())
        return;
    // The exit that a refusal, a partial fill or a lost quote left undone.
    retry_open_exit();

    if (history_pending_ && now - history_asked_ms_ > kRunnerHistoryWaitMs)
        on_history(false, {}, 0, QStringLiteral("no answer within %1 s").arg(kRunnerHistoryWaitMs / 1000));
    else if (!history_pending_ && history_retry_ms_ > 0 && now >= history_retry_ms_)
        request_history();
    if (refine_pending_ && now - refine_asked_ms_ > kRunnerRefineWaitMs)
        on_bars_refined(false, {}, 0); // the rules go on with the bar as it was built here

    if (paused_.load())
        return;
    // Unconfirmed order: the broker may know by now.
    if (fill_unconfirmed_ && now >= fill_recheck_ms_ && !pending_orders_.isEmpty() &&
        can_be_looked_up(pending_orders_.first())) {
        fill_recheck_ms_ = now + kRunnerFillRecheckMs;
        emit fill_check_requested(deployment_.id, pending_orders_.first().broker_order_id);
    }
    // Is the position still there? (Squared off by the broker, closed by hand, ...)
    if (is_live() && in_position() && pending_orders_.isEmpty() && now >= book_next_ms_ &&
        regular_session_open(venue_, now))
        ask_for_book_check(now);

    update_hold(now);
    // Without prices: open the feed again now and then. The account may have had no session when
    // it was opened, and nothing tells when it gets one.
    if (hold_ == AlgoHold::NoPrice && now - feed_opened_ms_ > kRunnerFeedRetryMs)
        start_market_data();
}

// ── What holds the deployment back ──────────────────────────────────────────

void DeploymentRunner::update_hold(int64_t now) {
    if (paused_.load() || !running_.load()) {
        set_hold(AlgoHold::None, QString());
        return;
    }
    if (fill_unconfirmed_ || !blocked_reason_.isEmpty()) {
        set_hold(AlgoHold::Blocked, fill_unconfirmed_ ? unconfirmed_text_ : blocked_reason_);
        return;
    }
    if (deployment_.broker_id.isEmpty() || deployment_.broker_account_id.isEmpty()) {
        set_hold(AlgoHold::NoPrice, tr("No broker account is attached to this deployment, so it gets no prices. Deploy "
                                       "it again with a connected broker."));
        return;
    }
    if (!regular_session_open(venue_, now)) {
        set_hold(AlgoHold::MarketClosed,
                 tr("%1 is closed. The rules, stop-loss and take-profit go on when it opens.").arg(venue_->id));
        return;
    }
    // Silence counts from the opening of the session: before it no price was due.
    const int64_t open = session(now).open_ms;
    const int64_t since = std::max({last_price_ms_, started_ms_, open});
    const int64_t legs_since = std::max({last_leg_marks_ms_, started_ms_, open});
    const bool no_price = now - since >= (uses_public_prices() ? kRunnerPublicNoPriceMs : kRunnerNoPriceMs);
    const bool no_leg_price = position_mgr_->has_legs() && now - legs_since >= kRunnerChainMaxAgeMs;
    if (no_price || no_leg_price) {
        const QString what = no_price ? feed_symbol() : tr("the option contracts");
        set_hold(AlgoHold::NoPrice,
                 in_position()
                     ? tr("No price of %1 arrives from %2. The stop-loss, take-profit and exit rules of the open "
                          "position cannot be checked until one does.")
                           .arg(what, price_source())
                     : tr("No price of %1 arrives from %2. The rules cannot be checked until one does.")
                           .arg(what, price_source()));
        // Without known trading hours the exchange may simply be closed: no alarm then.
        if (in_position() && venue_ &&
            now - (no_price ? since : legs_since) >=
                (uses_public_prices() ? kRunnerPublicNoPriceAlertMs : kRunnerNoPriceAlertMs) &&
            (no_price_alert_ms_ == 0 || now - no_price_alert_ms_ >= kRunnerNoPriceAlertGapMs)) {
            no_price_alert_ms_ = now;
            post_alert(QStringLiteral("Algo '%1': %2").arg(strategy_.name, hold_reason_));
        }
        return;
    }
    if (history_pending_) {
        set_hold(AlgoHold::History,
                 tr("The price history is loading. The rules wait for it; the stop-loss and take-profit do not."));
        return;
    }
    set_hold(AlgoHold::None, QString());
}

void DeploymentRunner::set_hold(AlgoHold hold, const QString& reason) {
    if (hold == hold_ && reason == hold_reason_)
        return;
    const AlgoHold before = hold_;
    hold_ = hold;
    hold_reason_ = reason;
    // A closed market or a loading history explains itself. Missing prices belong in the log;
    // what blocks orders has been written there by whoever blocked them.
    QString note;
    if (hold == AlgoHold::NoPrice)
        note = reason;
    else if (before == AlgoHold::NoPrice)
        note = tr("Prices arrive again");
    if (hold == AlgoHold::NoPrice)
        LOG_WARN("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, reason));
    last_emit_ms_ = 0; // not lost to the once-a-second limit
    emit_live_snapshot(current_mark(), note, QStringLiteral("info"));
}

// ── The broker's book ───────────────────────────────────────────────────────

QVector<book::Claim> DeploymentRunner::claims() const {
    QVector<book::Claim> out;
    if (!is_live())
        return out;
    const bool moving = order_in_flight();
    const int basket_product = static_cast<int>(algo_basket_product(deployment_.product_type));
    const auto order_product = algo_order_product(deployment_.product_type);
    const int product = order_product ? static_cast<int>(*order_product) : -1;
    if (position_mgr_->has_legs()) {
        for (const auto& leg : position_mgr_->legs())
            out.append({deployment_.id, leg.symbol, algo_basket_exchange(), basket_product,
                        leg.quantity * leg.side_sign, moving});
        return out;
    }
    const auto pos = position_mgr_->position();
    if (pos.side != PositionSide::None) {
        out.append({deployment_.id, deployment_.symbol, deployment_.exchange, product,
                    pos.side == PositionSide::Long ? pos.quantity : -pos.quantity, moving});
    } else if (moving) {
        const AlgoOrderSignal& entry = pending_orders_.first().signal;
        if (entry.legs.isEmpty())
            out.append({deployment_.id, entry.symbol, entry.exchange, product, 0.0, true});
        for (const auto& leg : entry.legs)
            out.append({deployment_.id, leg.symbol, algo_basket_exchange(), basket_product, 0.0, true});
    }
    return out;
}

void DeploymentRunner::ask_for_book_check(int64_t now) {
    book_next_ms_ = now + kRunnerBookEveryMs; // should no answer come back
    emit book_check_requested(deployment_.id);
}

void DeploymentRunner::on_book_checked(const book::Verdict& verdict) {
    if (!running_.load() || stop_requested())
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (!in_position()) {
        adopt_on_next_book_ = false;
        unblock_orders();
        return;
    }
    if (!pending_orders_.isEmpty()) { // the book is about to change
        book_next_ms_ = now + kRunnerBookAgainMs;
        return;
    }
    if (adopt_on_next_book_) {
        adopt_on_next_book_ = false;
        if (verdict.readable) {
            adopt_broker_quantity(verdict);
        } else {
            const QString why = tr("The broker's positions could not be read (%1), so the deployment is still blocked. "
                                   "Press RESUME again later.")
                                    .arg(verdict.error);
            emit_live_snapshot(current_mark(), why, QStringLiteral("risk"));
            emit error_occurred(deployment_.id, why);
        }
        return;
    }
    switch (book::judge(book_watch_, verdict, now)) {
        case book::Finding::Agrees:
            book_next_ms_ = now + kRunnerBookEveryMs;
            unblock_orders();
            break;
        case book::Finding::Unsure:
            book_next_ms_ = now + (verdict.readable ? kRunnerBookAgainMs : kRunnerBookUnreadableMs);
            if (!verdict.readable)
                LOG_WARN_RL("AlgoEngine", QStringLiteral("book_unreadable:") + deployment_.id, 600000,
                            logf("Position could not be compared with the broker",
                                 {{"deployment", deployment_.id}, {"error", verdict.error}}));
            break;
        case book::Finding::Differs:
            book_next_ms_ = now + kRunnerBookEveryMs;
            block_orders(book_difference_text(verdict));
            break;
    }
}

QString DeploymentRunner::book_difference_text(const book::Verdict& v) const {
    const QString side = v.claimed > 0 ? tr("long") : tr("short");
    const QString claimed = QString::number(std::abs(v.claimed), 'g', 12);
    const QString what =
        v.held > 0 ? tr("The broker holds only %1 of the %2 %3 (%4) of this deployment.")
                         .arg(QString::number(v.held, 'g', 12), claimed, v.symbol, side)
                   : tr("The broker no longer holds the %1 %2 (%3) of this deployment.").arg(claimed, v.symbol, side);
    return what + QLatin1Char(' ') +
           tr("It was closed somewhere else. Nothing more is sent, so that an exit cannot open the opposite position. "
              "RESUME goes on with what the broker holds, STOP ends the deployment.");
}

bool DeploymentRunner::on_exit_book(const book::Verdict& verdict) {
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (pending_orders_.isEmpty())
        return false; // settled meanwhile
    if (book::exit_allowed(book_watch_, verdict, now)) {
        if (!verdict.covered)
            LOG_WARN(
                "AlgoEngine",
                QString("Deployment %1: the broker's position list does not show %2 yet; the exit goes out because "
                        "the order book confirmed the entry moments ago")
                    .arg(deployment_.id, verdict.symbol));
        else
            book::judge(book_watch_, verdict, now);
        return true;
    }
    const PendingOrder taken = pending_orders_.takeFirst();
    last_reject_ms_ = now;
    reject_backoff_ms_ = kRunnerRejectBackoffMs;
    if (!verdict.readable) {
        report_rejection(
            true, taken.signal.reason,
            tr("the broker's positions could not be read (%1), so the exit was not sent").arg(verdict.error));
    } else if (book::judge(book_watch_, verdict, now) == book::Finding::Differs) {
        block_orders(book_difference_text(verdict));
    } else {
        // One short reading may be a hiccup of the list: the next one, seconds from now, decides.
        book_next_ms_ = now + kRunnerBookAgainMs;
        emit_live_snapshot(current_mark(),
                           tr("Exit held back: the broker shows less of %1 than this deployment holds. Asking again.")
                               .arg(verdict.symbol),
                           QStringLiteral("risk"));
    }
    save_state();
    after_order_settled();
    return false;
}

void DeploymentRunner::block_orders(const QString& reason) {
    if (blocked_reason_ == reason)
        return;
    blocked_reason_ = reason;
    save_state();
    LOG_ERROR("AlgoEngine", QString("Deployment %1: orders blocked — %2").arg(deployment_.id, reason));
    emit_live_snapshot(current_mark(), reason, QStringLiteral("risk"));
    emit error_occurred(deployment_.id, reason);
    post_alert(QStringLiteral("Algo '%1': %2").arg(strategy_.name, reason));
    update_hold(QDateTime::currentMSecsSinceEpoch());
}

void DeploymentRunner::unblock_orders() {
    if (blocked_reason_.isEmpty())
        return;
    blocked_reason_.clear();
    save_state();
    const QString note = tr("The broker's book and this deployment agree again: orders are sent as before.");
    LOG_INFO("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, note));
    emit_live_snapshot(current_mark(), note, QStringLiteral("info"));
    update_hold(QDateTime::currentMSecsSinceEpoch());
}

void DeploymentRunner::adopt_broker_quantity(const book::Verdict& v) {
    if (v.covered) {
        unblock_orders();
        return;
    }
    QString note;
    if (position_mgr_->has_legs()) {
        position_mgr_->keep_only(0);
        clear_resolved_legs();
        resolved_expiry_.clear();
        note =
            tr("%1 is gone at the broker, so this deployment lets go of the whole basket. Close what is left of it at "
               "the broker yourself. The result is not known here and not in the P&L.")
                .arg(v.symbol);
    } else {
        const double before = position_mgr_->position().quantity;
        position_mgr_->keep_only(v.held);
        note = v.held > 0
                   ? tr("Going on with %1 of %2 %3. The result of the rest is not known here and not in the P&L.")
                         .arg(QString::number(v.held, 'g', 12), QString::number(before, 'g', 12), v.symbol)
                   : tr("Going on without a position in %1. Its result is not known here and not in the P&L.")
                         .arg(v.symbol);
    }
    if (!in_position())
        open_exit_reason_.clear();
    book_watch_.seen = true;
    book_watch_.first_short_ms = 0;
    blocked_reason_.clear();
    persist_metrics();
    save_state();
    LOG_WARN("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, note));
    emit_live_snapshot(current_mark(), note, QStringLiteral("risk"));
    emit metrics_updated(deployment_.id, position_mgr_->metrics());
    update_hold(QDateTime::currentMSecsSinceEpoch());
}

// ── Expired contracts ───────────────────────────────────────────────────────

// Options end with the session of their expiry day: no order can close them any more, the
// exchange settles them at their intrinsic value. Without this the deployment would hold them
// for ever and send exits for contracts that no longer exist.
void DeploymentRunner::settle_expired_basket(int64_t now) {
    if (!position_mgr_->has_legs() || resolved_expiry_.isEmpty() || fill_unconfirmed_)
        return;
    const QDate day = fincept::algo::fno::expiry_date(resolved_expiry_);
    if (!day.isValid())
        return;
    QDateTime close = venue_ ? fincept::core::market::session_close_utc(*venue_, day) : QDateTime();
    if (!close.isValid()) // hours unknown: the end of that day
        close = QDateTime(day.addDays(1), QTime(0, 0)).toUTC();
    const int64_t close_ms = close.toMSecsSinceEpoch();
    if (now < close_ms + kRunnerSettleAfterMs || order_in_flight())
        return;
    // The value of the underlying at the close: its last price of that day, or the same price
    // repeated in the evening - not the next morning's.
    const double spot = last_tick_price_;
    const bool closing_price_known =
        spot > 0 && last_price_stamp_ms_ >= close_ms - 10 * 60000 && last_price_stamp_ms_ <= close_ms + 10 * 3600000LL;
    if (!closing_price_known && now < close_ms + kRunnerSettleGiveUpMs)
        return; // it may still arrive

    pending_orders_.clear();
    QVector<AlgoTradeRecord> trades;
    QString note;
    if (closing_price_known) {
        const auto legs = position_mgr_->legs();
        for (int i = 0; i < legs.size(); ++i) {
            const auto& leg = legs[i];
            const double value = std::max(0.0, leg.is_call ? spot - leg.strike : leg.strike - spot);
            position_mgr_->update_leg_price(leg.symbol, value);
            AlgoTradeRecord trade;
            trade.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            trade.deployment_id = deployment_.id;
            trade.symbol = feed_symbol();
            trade.side = leg.side_sign > 0 ? QStringLiteral("SELL") : QStringLiteral("BUY");
            trade.quantity = leg.quantity;
            trade.price = value;
            trade.reason = QStringLiteral("expired");
            trade.timestamp = now;
            trade.leg_symbol = leg.symbol;
            trade.leg_index = i;
            trade.gross_pnl = (value - leg.entry_price) * leg.quantity * leg.side_sign;
            trade.pnl = trade.gross_pnl - leg.entry_fees;
            trade.ref_price = value;
            trade.mode = deployment_.mode;
            trades.append(trade);
        }
        const double pnl = position_mgr_->record_exit_legs(now);
        note = tr("The contracts expired on %1. Their value was worked out from %2 at %3: P&L %4. The exchange's own "
                  "settlement price may differ a little.")
                   .arg(resolved_expiry_, feed_symbol(), QString::number(spot, 'f', 2), QString::number(pnl, 'f', 2));
    } else {
        position_mgr_->keep_only(0);
        note = tr("The contracts expired on %1, and no closing price of %2 is known here. Their result is not in the "
                  "P&L.")
                   .arg(resolved_expiry_, feed_symbol());
    }
    if (is_live())
        note += QLatin1Char(' ') + tr("Check the settlement in your broker account.");
    clear_resolved_legs();
    resolved_expiry_.clear();
    open_exit_reason_.clear();
    blocked_reason_.clear();
    save_fill(trades);
    for (const auto& trade : std::as_const(trades))
        emit trade_executed(trade);
    LOG_WARN("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, note));
    emit_live_snapshot(current_mark(), note, QStringLiteral("fill"));
    if (is_live() || !closing_price_known)
        post_alert(QStringLiteral("Algo '%1': %2").arg(strategy_.name, note));
    emit metrics_updated(deployment_.id, position_mgr_->metrics());
    persist_equity_snapshot(true);
    update_hold(now);
}

// ── Saved state ─────────────────────────────────────────────────────────────

QJsonObject DeploymentRunner::state_json() const {
    QJsonObject o;
    o["v"] = 1;
    o["position_manager"] = position_mgr_->to_json();
    o["eval_day"] = last_eval_day_;
    o["price"] = last_tick_price_;
    o["price_ms"] = static_cast<double>(last_price_stamp_ms_);
    if (!resolved_expiry_.isEmpty())
        o["expiry"] = resolved_expiry_;
    if (!open_exit_reason_.isEmpty())
        o["open_exit"] = open_exit_reason_;
    if (!blocked_reason_.isEmpty())
        o["blocked"] = blocked_reason_;
    if (fill_unconfirmed_)
        o["unconfirmed"] = unconfirmed_text_;
    o["book"] = QJsonObject{{"fill_ms", static_cast<double>(book_watch_.last_fill_ms)}, {"seen", book_watch_.seen}};
    QJsonArray orders;
    for (const auto& p : pending_orders_) {
        QJsonObject order;
        order["symbol"] = p.signal.symbol;
        order["side"] = p.signal.side;
        order["quantity"] = p.signal.quantity;
        order["price"] = p.signal.price;
        order["reason"] = p.signal.reason;
        order["mode"] = p.signal.mode;
        order["basket"] = p.basket;
        order["submitted_ms"] = static_cast<double>(p.submitted_ms);
        order["broker_order_id"] = p.broker_order_id;
        order["approval_id"] = p.approval_id;
        order["awaiting_approval"] = p.awaiting_approval;
        order["awaiting_fill"] = p.awaiting_fill;
        order["unconfirmed"] = p.unconfirmed;
        order["unanswered"] = p.unanswered;
        order["paper_working"] = p.paper_working;
        orders.append(order);
    }
    if (!orders.isEmpty())
        o["orders"] = orders;
    return o;
}

bool DeploymentRunner::save_state() {
    return deployment_state::save_state(deployment_.id, state_json());
}

void DeploymentRunner::save_fill(const QVector<AlgoTradeRecord>& trades) {
    auto& db = Database::instance();
    const auto write_all = [&]() {
        bool ok = true;
        for (const auto& trade : trades)
            ok = persist_trade(trade) && ok;
        ok = persist_metrics() && ok;
        return save_state() && ok;
    };
    // All of it or nothing: a trade without its position (or the reverse) would be picked up
    // by a restart as a different position than the one that exists.
    if (db.begin_transaction().is_ok()) {
        const bool written = write_all();
        if (db.commit().is_ok()) {
            if (!written)
                LOG_ERROR("AlgoEngine", QString("Deployment %1: a fill was saved incompletely").arg(deployment_.id));
            return;
        }
        db.rollback();
    }
    LOG_WARN("AlgoEngine",
             QString("Deployment %1: fill could not be saved in one step, saving its parts").arg(deployment_.id));
    write_all();
}

bool DeploymentRunner::persist_trade(const AlgoTradeRecord& trade) {
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO algo_trades (id, deployment_id, symbol, side, quantity, price, pnl, "
                             "reason, broker_order_id, latency_ms, leg_symbol, leg_index, fees, gross_pnl, ref_price, "
                             "mode, ts_ms, created_at) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, datetime('now'))"));
    const auto text = deployment_state::not_null; // only an option leg has a leg_symbol
    q.addBindValue(trade.id);
    q.addBindValue(trade.deployment_id);
    q.addBindValue(text(trade.symbol));
    q.addBindValue(text(trade.side));
    q.addBindValue(trade.quantity);
    q.addBindValue(trade.price);
    q.addBindValue(trade.pnl);
    q.addBindValue(text(trade.reason));
    q.addBindValue(text(trade.broker_order_id));
    q.addBindValue(QVariant::fromValue(trade.latency_ms));
    q.addBindValue(text(trade.leg_symbol));
    q.addBindValue(trade.leg_index);
    q.addBindValue(trade.fees);
    q.addBindValue(trade.gross_pnl);
    q.addBindValue(trade.ref_price);
    q.addBindValue(text(trade.mode));
    q.addBindValue(QVariant::fromValue(trade.timestamp));
    if (q.exec())
        return true;
    // A database that has not run v057 has no reason / latency / cost columns (the
    // original v023 table names the reason column signal_reason): still record the
    // fill with what that schema has rather than losing the row.
    const QString first_err = q.lastError().text();
    QSqlQuery legacy(db);
    legacy.prepare(QStringLiteral("INSERT INTO algo_trades (id, deployment_id, symbol, side, quantity, price, pnl, "
                                  "signal_reason, broker_order_id, leg_symbol, leg_index, created_at) "
                                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, datetime('now'))"));
    legacy.addBindValue(trade.id);
    legacy.addBindValue(trade.deployment_id);
    legacy.addBindValue(text(trade.symbol));
    legacy.addBindValue(text(trade.side));
    legacy.addBindValue(trade.quantity);
    legacy.addBindValue(trade.price);
    legacy.addBindValue(trade.pnl);
    legacy.addBindValue(text(trade.reason));
    legacy.addBindValue(text(trade.broker_order_id));
    legacy.addBindValue(text(trade.leg_symbol));
    legacy.addBindValue(trade.leg_index);
    if (legacy.exec())
        return true;
    LOG_ERROR("AlgoEngine", QString("Failed to persist trade: %1 / %2").arg(first_err, legacy.lastError().text()));
    return false;
}

bool DeploymentRunner::persist_metrics() {
    auto m = position_mgr_->metrics();
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO algo_metrics (deployment_id, total_pnl, unrealized_pnl, "
                             "total_trades, win_rate, max_drawdown, current_position_qty, current_position_side, "
                             "current_position_entry, current_price, updated_at) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, datetime('now'))"));
    q.addBindValue(deployment_.id);
    q.addBindValue(m.total_pnl);
    q.addBindValue(m.unrealized_pnl);
    q.addBindValue(m.total_trades);
    q.addBindValue(m.win_rate);
    q.addBindValue(m.max_drawdown);
    q.addBindValue(m.current_position_qty);
    q.addBindValue(m.current_position_side);
    q.addBindValue(m.current_position_entry);
    q.addBindValue(m.current_price);
    if (!q.exec()) {
        LOG_ERROR("AlgoEngine", QString("Failed to persist metrics: %1").arg(q.lastError().text()));
        return false;
    }
    // Risk state (v057 columns) in its own statement so a database without them
    // still persists the core metrics above. It is what lets the daily-loss limit
    // survive a restart within the same exchange trading day.
    const RiskState rs = position_mgr_->risk_state();
    QSqlQuery r(db);
    r.prepare(QStringLiteral("UPDATE algo_metrics SET daily_pnl = ?, daily_date = ?, peak_equity = ?, risk_halted = ?, "
                             "halt_reason = ?, total_fees = ?, trades_today = ? WHERE deployment_id = ?"));
    r.addBindValue(rs.daily_pnl);
    r.addBindValue(rs.day_key);
    r.addBindValue(rs.peak_equity);
    r.addBindValue((rs.paused_by_loss_limit ? 1 : 0) | (rs.halted_by_drawdown ? 2 : 0));
    r.addBindValue(rs.halt_reason);
    r.addBindValue(m.total_fees);
    r.addBindValue(rs.trades_today);
    r.addBindValue(deployment_.id);
    // Best effort (schema v057), but it carries the daily-loss limit across a restart.
    // Fails on every save on an old schema: one line per deployment every 10 minutes.
    if (!r.exec())
        LOG_WARN_RL("AlgoEngine", QStringLiteral("risk_state_save:") + deployment_.id, 600000,
                    logf("Risk state could not be saved",
                         {{"deployment", deployment_.id}, {"error", r.lastError().text()}}));
    return true;
}

// ── Monitoring helpers ───────────────────────────────────────────────────────

int DeploymentRunner::today_key() const {
    return trading_day_key(venue_, QDateTime::currentMSecsSinceEpoch());
}

double DeploymentRunner::estimate_fees(const QString& side, double qty, double price) const {
    return execution::fees(cost_model_, side == QLatin1String("SELL") ? FillSide::Sell : FillSide::Buy, qty, price)
        .total();
}

double DeploymentRunner::recent_atr() const {
    // Wilder's ATR, as in the backtest: the same bar costs the same slippage in both.
    const auto atr = IndicatorEngine::compute(QStringLiteral("ATR"), aggregator_->closed_candles(),
                                              QJsonObject{{"period", 14}}, QStringLiteral("value"));
    return atr.valid ? atr.current.value(QStringLiteral("value"), std::numeric_limits<double>::quiet_NaN())
                     : std::numeric_limits<double>::quiet_NaN();
}

void DeploymentRunner::persist_equity_snapshot(bool force) {
    const auto m = position_mgr_->metrics();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const double equity = m.total_pnl + m.unrealized_pnl;
    if (!force && last_equity_snap_ms_ > 0 &&
        (now - last_equity_snap_ms_ < kRunnerEquitySnapMs ||
         (std::abs(equity - last_equity_snap_value_) < 1e-9 && now - last_equity_snap_ms_ < 10 * kRunnerEquitySnapMs)))
        return;
    last_equity_snap_ms_ = now;
    last_equity_snap_value_ = equity;
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO algo_equity_snapshots (deployment_id, ts_ms, equity, realized, "
                             "unrealized, fees, price, position_qty) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue(deployment_.id);
    q.addBindValue(QVariant::fromValue(static_cast<qint64>(now)));
    q.addBindValue(equity);
    q.addBindValue(m.total_pnl);
    q.addBindValue(m.unrealized_pnl);
    q.addBindValue(m.total_fees);
    q.addBindValue(m.current_price);
    q.addBindValue(m.current_position_qty);
    if (!q.exec()) // best effort (schema v057)
        LOG_DEBUG_RL("AlgoEngine", QStringLiteral("equity_snapshot_save:") + deployment_.id, 60000,
                     logf("Equity snapshot could not be saved",
                          {{"deployment", deployment_.id}, {"error", q.lastError().text()}}));
}

void DeploymentRunner::log_event(const QString& kind, const QString& message) {
    if (message.isEmpty())
        return;
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO algo_events (deployment_id, ts_ms, kind, message) VALUES (?, ?, ?, ?)"));
    q.addBindValue(deployment_.id);
    q.addBindValue(QVariant::fromValue(static_cast<qint64>(QDateTime::currentMSecsSinceEpoch())));
    q.addBindValue(kind);
    q.addBindValue(message.left(500));
    if (!q.exec()) // best effort (schema v057)
        LOG_DEBUG_RL("AlgoEngine", QStringLiteral("event_save:") + deployment_.id, 60000,
                     logf("Deployment event could not be saved",
                          {{"deployment", deployment_.id}, {"kind", kind}, {"error", q.lastError().text()}}));
}

bool DeploymentRunner::entry_gates_allow(QString* why) const {
    if (flatten_pending_) {
        if (why)
            *why = QStringLiteral("closing the position before stopping");
        return false;
    }
    if (limits_.max_trades_per_day > 0 && position_mgr_->metrics().trades_today >= limits_.max_trades_per_day) {
        if (why)
            *why = QStringLiteral("max %1 trade(s) per day reached").arg(limits_.max_trades_per_day);
        return false;
    }
    if (!venue_ && limits_.has_window()) {
        if (why)
            *why =
                QStringLiteral("the trading hours of this exchange are not known, so the entry window %1-%2 cannot be "
                               "checked")
                    .arg(limits_.window_start, limits_.window_end);
        return false;
    }
    if (venue_ && (limits_.regular_session_only || limits_.has_window())) {
        const QDateTime now_utc = QDateTime::currentDateTimeUtc();
        if (limits_.regular_session_only &&
            fincept::core::market::session_status(*venue_, now_utc).state != fincept::core::market::SessionState::Open) {
            if (why)
                *why = QStringLiteral("outside %1's regular session").arg(venue_->id);
            return false;
        }
        if (limits_.has_window()) {
            const QTime local = now_utc.toTimeZone(fincept::core::market::venue_timezone(*venue_)).time();
            if (!limits_.in_window(local)) {
                if (why)
                    *why = QStringLiteral("outside the entry window %1-%2 (%3 time)")
                               .arg(limits_.window_start, limits_.window_end, venue_->id);
                return false;
            }
        }
    }
    return true;
}

// ── Paper fills on the next quote ───────────────────────────────────────────

void DeploymentRunner::on_paper_order_accepted(const QString& sim_order_id) {
    // The only in-flight order (see the guard in emit_order_signal) is this one.
    for (auto& p : pending_orders_) {
        if (p.signal.mode == QLatin1String("live") || !p.broker_order_id.isEmpty())
            continue;
        p.broker_order_id = sim_order_id;
        p.paper_working = true;
        if (session(QDateTime::currentMSecsSinceEpoch()).open)
            return;
        // Closed for the night: what is being closed for a STOP is worth its last price, anything
        // else waits for the opening.
        if (flatten_pending_ && current_mark() > 0)
            fill_paper_order(current_mark());
        else
            emit_live_snapshot(
                current_mark(),
                tr("%1: the exchange is closed, the paper order fills when it opens").arg(p.signal.reason),
                QStringLiteral("order"));
        return;
    }
}

bool DeploymentRunner::paper_order_waits() const {
    if (pending_orders_.isEmpty())
        return false;
    const PendingOrder& p = pending_orders_.first();
    return p.paper_working && !p.is_live() && p.signal.legs.isEmpty();
}

void DeploymentRunner::fill_waiting_paper_order(double price, int64_t quote_ms) {
    if (!paper_order_waits())
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (paper_fill::may_fill(session(now), pending_orders_.first().submitted_ms, quote_ms, now))
        fill_paper_order(price);
}

void DeploymentRunner::fill_paper_order(double price) {
    if (!paper_order_waits() || !(price > 0))
        return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const PendingOrder p = pending_orders_.first(); // a copy: what follows settles it
    const bool entry = p.is_entry();
    const QString id = p.broker_order_id;
    const FillSide side = p.signal.side == QLatin1String("SELL") ? FillSide::Sell : FillSide::Buy;
    const double fill_px = execution::slipped_price(cost_model_, side, price, recent_atr());
    double qty = p.signal.quantity;
    if (entry && !sizing_.is_fixed()) {
        qty = entry_units(fill_px); // of the price it fills at, as in the backtest
        if (!(qty > 0)) {
            on_order_rejected(
                id, tr("at %1, one unit costs more than this deployment puts into a trade").arg(fill_px, 0, 'f', 2));
            return;
        }
    }
    if (!entry) {
        follow_paper_account(now);
        if (!paper_order_waits())
            return; // closed in the account meanwhile
        qty = std::min(qty, position_mgr_->position().quantity);
    }
    // Same provenance as the submit line: algo:<id> entry, algo_exit:<id> exit.
    const QString source = (entry ? QStringLiteral("algo:") : QStringLiteral("algo_exit:")) + deployment_.id;
    const paper_book::Row row = paper_book::row_of(deployment_);
    if (!row.valid() && entry && !deployment_.paper_portfolio_id.isEmpty()) {
        on_order_rejected(id, tr("the paper account this deployment trades in is not available"));
        reject_backoff_ms_ = std::max(reject_backoff_ms_, kRunnerDeclinedBackoffMs);
        return;
    }
    double fees = -1; // by the cost model
    if (row.valid()) {
        const paper_book::Booking booking = paper_book::book(row, p.signal.side, qty, fill_px, !entry, source);
        if (booking.outcome == paper_book::Booking::Outcome::Wait) {
            if (!std::exchange(paper_wait_told_, true))
                emit_live_snapshot(current_mark(),
                                   tr("%1: the paper order waits, %2").arg(p.signal.reason, booking.why),
                                   QStringLiteral("order"));
            return;
        }
        if (booking.outcome == paper_book::Booking::Outcome::Refused) {
            on_order_rejected(id, tr("refused by the paper account: %1").arg(booking.why));
            // Neither cash nor the exchange's rules change within seconds.
            reject_backoff_ms_ = std::max(reject_backoff_ms_, kRunnerDeclinedBackoffMs);
            return;
        }
        qty = booking.quantity;
        fees = booking.fees;
    } else {
        // Simulated without PaperTrading, which writes the order audit trail otherwise
        // (the submit: AlgoEngine::execute_order).
        LOG_AUDIT("Orders", "Order filled",
                  {{"venue", "paper"},
                   {"account", deployment_.broker_account_id},
                   {"mode", "paper"},
                   {"symbol", p.signal.symbol},
                   {"side", p.signal.side},
                   {"qty", qty},
                   {"price", fill_px},
                   {"client_id", id},
                   {"source", source}});
    }
    on_order_filled(id, fill_px, qty, fees);
}

// ── The paper account ───────────────────────────────────────────────────────

std::optional<book::Claim> DeploymentRunner::paper_claim(const QString& portfolio_id) const {
    if (is_live() || is_fno())
        return std::nullopt;
    const auto pos = position_mgr_->position();
    if (pos.side == PositionSide::None)
        return std::nullopt;
    const paper_book::Row row = paper_book::row_of(deployment_);
    if (!row.valid() || row.portfolio_id != portfolio_id)
        return std::nullopt;
    const auto product = algo_order_product(deployment_.product_type);
    return book::Claim{deployment_.id,
                       row.symbol,
                       row.exchange,
                       product ? static_cast<int>(*product) : -1,
                       pos.side == PositionSide::Long ? pos.quantity : -pos.quantity,
                       false};
}

void DeploymentRunner::follow_paper_account(int64_t now) {
    const paper_book::Row row = paper_book::row_of(deployment_);
    if (!row.valid())
        return; // it keeps its own book only
    const auto claim = paper_claim(row.portfolio_id);
    if (!claim)
        return;
    const QVector<book::Line> lines{{row.symbol, row.exchange, claim->product, paper_book::held(row), false}};
    const auto same = [](const book::Line& line, const book::Claim& c) { return line.symbol == c.symbol; };
    const book::Rules rules{.per_product = true, .demat_apart = false, .demat_products = {}};
    const double held =
        book::held_for(*claim, AlgoEngine::instance().paper_claims_beside(*this, row.portfolio_id), lines, rules, same);
    const AlgoPosition pos = position_mgr_->position();
    if (book::enough(held, pos.quantity))
        return;

    const double gone = pos.quantity - held;
    const auto close = paper_book::last_close(row, pos.side, pos.entry_time);
    QVector<AlgoTradeRecord> trades;
    QString note;
    if (close) {
        AlgoTradeRecord trade;
        trade.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        trade.deployment_id = deployment_.id;
        trade.symbol = feed_symbol();
        trade.side = pos.side == PositionSide::Long ? QStringLiteral("SELL") : QStringLiteral("BUY");
        trade.quantity = gone;
        trade.price = close->price;
        trade.fees = close->fees_per_unit * gone;
        trade.pnl = position_mgr_->record_exit(gone, close->price, now, trade.fees);
        trade.gross_pnl = position_mgr_->last_exit_gross();
        trade.reason = QStringLiteral("closed_in_account");
        trade.timestamp = now;
        trade.ref_price = close->price;
        trade.mode = deployment_.mode;
        trades.append(trade);
        note = tr("%1 %2 were closed in the paper account at %3 (by hand, or at the end of the session): P&L %4")
                   .arg(QString::number(gone, 'g', 12), feed_symbol(), QString::number(close->price, 'f', 2),
                        QString::number(trade.pnl, 'f', 2));
    } else {
        position_mgr_->keep_only(held);
        note =
            tr("The paper account no longer holds %1 %2 of this deployment. How they ended is not known here and not "
               "in the P&L.")
                .arg(QString::number(gone, 'g', 12), feed_symbol());
    }
    if (!in_position()) {
        open_exit_reason_.clear();
        pending_orders_.clear(); // an exit that has nothing left to close
    }
    save_fill(trades);
    for (const auto& trade : std::as_const(trades))
        emit trade_executed(trade);
    LOG_INFO("AlgoEngine", QString("Deployment %1: %2").arg(deployment_.id, note));
    emit_live_snapshot(current_mark(), note, QStringLiteral("fill"));
    emit metrics_updated(deployment_.id, position_mgr_->metrics());
    persist_equity_snapshot(true);
    if (flatten_pending_ && !in_position()) {
        flatten_pending_ = false;
        emit flatten_finished(deployment_.id, true, QStringLiteral("position closed"));
    }
}

// ── Flatten (stop with a position open) ─────────────────────────────────────

bool DeploymentRunner::build_exit_signal(const QString& reason, double ref_price, AlgoOrderSignal& signal) {
    if (!in_position())
        return false;
    signal = AlgoOrderSignal{};
    signal.deployment_id = deployment_.id;
    signal.account_id = deployment_.broker_account_id;
    signal.exchange = deployment_.exchange;
    signal.product_type = deployment_.product_type;
    signal.order_type = "MARKET";
    signal.price = ref_price;
    signal.reason = reason;
    // Same construction as evaluate_exit(): F&O closes every open leg, equity
    // closes the position with the opposite side.
    if (deployment_.instrument_type != QLatin1String("equity") && fno_bridge_ && position_mgr_->has_legs()) {
        signal.symbol = deployment_.underlying;
        signal.legs = fincept::algo::fno::build_exit_legs(position_mgr_->legs());
        return !signal.legs.isEmpty();
    }
    const auto pos = position_mgr_->position();
    if (pos.side == PositionSide::None || pos.quantity <= 0)
        return false;
    signal.symbol = deployment_.symbol;
    signal.side = (pos.side == PositionSide::Long) ? "SELL" : "BUY";
    signal.quantity = pos.quantity;
    return true;
}

void DeploymentRunner::request_flatten() {
    if (!running_.load() || stop_requested()) {
        emit flatten_finished(deployment_.id, !in_position(), QStringLiteral("not running"));
        return;
    }
    leaving_ = true;
    if (!in_position() && !order_in_flight()) {
        emit flatten_finished(deployment_.id, true, QStringLiteral("no position"));
        return;
    }
    if (fill_unconfirmed_ || !blocked_reason_.isEmpty()) {
        emit flatten_finished(deployment_.id, false, fill_unconfirmed_ ? unconfirmed_text_ : blocked_reason_);
        return;
    }
    flatten_pending_ = true;
    flatten_started_ms_ = QDateTime::currentMSecsSinceEpoch();
    log_event(QStringLiteral("order"), QStringLiteral("Stop requested — closing the open position first"));
    // Through the normal order path: in-flight guard, reject back-off, paper
    // simulation or the live broker with its approval queue and fill
    // confirmation. If another order is in flight the heartbeat sends it later.
    retry_open_exit();
}

void DeploymentRunner::persist_resolved_legs() {
    const QJsonArray arr = fincept::algo::fno::leg_positions_to_json(position_mgr_->legs());
    const QString json = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE algo_deployments SET resolved_legs_json = ?, resolved_expiry = ?, "
                             "underlying = ?, instrument_type = ?, updated_at = datetime('now') WHERE id = ?"));
    q.addBindValue(json);
    const auto text = deployment_state::not_null;
    q.addBindValue(text(resolved_expiry_));
    q.addBindValue(text(deployment_.underlying));
    q.addBindValue(text(deployment_.instrument_type));
    q.addBindValue(deployment_.id);
    if (!q.exec())
        LOG_ERROR("AlgoEngine", QString("Failed to persist resolved legs: %1").arg(q.lastError().text()));
}

void DeploymentRunner::clear_resolved_legs() {
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE algo_deployments SET resolved_legs_json = '[]', resolved_expiry = '', "
                             "updated_at = datetime('now') WHERE id = ?"));
    q.addBindValue(deployment_.id);
    if (!q.exec())
        LOG_ERROR("AlgoEngine", logf("Resolved legs could not be cleared",
                                     {{"deployment", deployment_.id}, {"error", q.lastError().text()}}));
}

void DeploymentRunner::restore_state_from_db() {
    if (!restore_saved_state())
        restore_legacy_state();
    if (position_mgr_->is_paused())
        LOG_WARN("AlgoEngine", QString("Deployment %1: restored with entries halted (%2)")
                                   .arg(deployment_.id, position_mgr_->metrics().halt_reason));
    const auto pos = position_mgr_->position();
    if (pos.side != PositionSide::None)
        LOG_INFO("AlgoEngine", QString("Deployment %1: restored open %2 %3 @ %4 across restart")
                                   .arg(deployment_.id, position_side_to_string(pos.side))
                                   .arg(pos.quantity, 0, 'g', 12)
                                   .arg(pos.entry_price, 0, 'f', 2));
    else if (position_mgr_->has_legs())
        LOG_INFO("AlgoEngine", QString("Deployment %1: reattached open F&O basket (%2 legs, expiry %3) across restart")
                                   .arg(deployment_.id)
                                   .arg(position_mgr_->legs().size())
                                   .arg(resolved_expiry_));
}

bool DeploymentRunner::restore_saved_state() {
    const DeploymentStateRow row = deployment_state::load(deployment_.id);
    if (row.state.isEmpty())
        return false;
    // algo_metrics is written with every save of the state. Where it is clearly newer, a version
    // of the terminal that does not know the state has run this deployment since: its figures
    // are the current ones.
    {
        QSqlQuery q(Database::instance().connection());
        q.prepare(QStringLiteral("SELECT CAST(strftime('%s', updated_at) AS INTEGER) FROM algo_metrics "
                                 "WHERE deployment_id = ?"));
        q.addBindValue(deployment_.id);
        if (q.exec() && q.next() && q.value(0).toLongLong() * 1000 > row.state_ms + 60000) {
            LOG_WARN("AlgoEngine",
                     QString("Deployment %1: its figures are newer than its saved state; going on with the figures")
                         .arg(deployment_.id));
            return false;
        }
    }
    const QJsonObject& o = row.state;
    if (!position_mgr_->restore(o.value(QStringLiteral("position_manager")).toObject(), today_key()))
        return false;
    last_eval_day_ = o.value(QStringLiteral("eval_day")).toInt();
    last_tick_price_ = o.value(QStringLiteral("price")).toDouble();
    last_price_stamp_ms_ = static_cast<int64_t>(o.value(QStringLiteral("price_ms")).toDouble());
    resolved_expiry_ = o.value(QStringLiteral("expiry")).toString();
    open_exit_reason_ = o.value(QStringLiteral("open_exit")).toString();
    blocked_reason_ = o.value(QStringLiteral("blocked")).toString();
    const QJsonObject watch = o.value(QStringLiteral("book")).toObject();
    book_watch_.last_fill_ms = static_cast<int64_t>(watch.value(QStringLiteral("fill_ms")).toDouble());
    book_watch_.seen = watch.value(QStringLiteral("seen")).toBool();

    for (const auto& v : o.value(QStringLiteral("orders")).toArray()) {
        const QJsonObject saved = v.toObject();
        PendingOrder p;
        p.signal.deployment_id = deployment_.id;
        p.signal.account_id = deployment_.broker_account_id;
        p.signal.exchange = deployment_.exchange;
        p.signal.product_type = deployment_.product_type;
        p.signal.symbol = saved.value(QStringLiteral("symbol")).toString();
        p.signal.side = saved.value(QStringLiteral("side")).toString();
        p.signal.quantity = saved.value(QStringLiteral("quantity")).toDouble();
        p.signal.price = saved.value(QStringLiteral("price")).toDouble();
        p.signal.reason = saved.value(QStringLiteral("reason")).toString();
        p.signal.mode = saved.value(QStringLiteral("mode")).toString();
        p.submitted_ms = static_cast<int64_t>(saved.value(QStringLiteral("submitted_ms")).toDouble());
        p.broker_order_id = saved.value(QStringLiteral("broker_order_id")).toString();
        p.approval_id = saved.value(QStringLiteral("approval_id")).toString();
        p.awaiting_approval = saved.value(QStringLiteral("awaiting_approval")).toBool();
        p.awaiting_fill = saved.value(QStringLiteral("awaiting_fill")).toBool();
        p.unconfirmed = saved.value(QStringLiteral("unconfirmed")).toBool();
        p.unanswered = saved.value(QStringLiteral("unanswered")).toBool();
        p.paper_working = saved.value(QStringLiteral("paper_working")).toBool();
        p.basket = saved.value(QStringLiteral("basket")).toBool();
        // A simulated order that still waits for its next quote goes on waiting, for as long as
        // it would have. Any other simulated one was not booked anywhere: the rules decide anew.
        if (!p.is_live() && (p.basket || !p.paper_working || !paper_order_still_due(p.submitted_ms)))
            continue;
        if (p.basket)
            p.broker_order_id.clear(); // its legs cannot be asked for one by one
        pending_orders_.append(p);
    }
    if (o.contains(QStringLiteral("unconfirmed")) && !pending_orders_.isEmpty()) {
        fill_unconfirmed_ = true;
        unconfirmed_text_ = o.value(QStringLiteral("unconfirmed")).toString();
        pending_orders_.first().unconfirmed = true;
    }
    return true;
}

bool DeploymentRunner::paper_order_still_due(int64_t placed_ms) const {
    const int64_t limit = paper_wait_limit_ms();
    if (paper_fill::waited_ms(session(started_ms_), placed_ms, started_ms_) > limit)
        return false;
    if (started_ms_ - placed_ms <= limit)
        return true;
    // Placed at the end of a session, or after it: due at the next opening, not at a later one.
    if (!venue_ || venue_->is_24x7() || regular_session_open(venue_, placed_ms + limit))
        return false;
    using fincept::trading::PaperMarkService;
    const QDateTime placed = QDateTime::fromMSecsSinceEpoch(placed_ms, QTimeZone::UTC);
    QDateTime until = PaperMarkService::session_close_after(venue_, placed);
    if (regular_session_open(venue_, placed_ms))
        until = PaperMarkService::session_close_after(venue_, until);
    return until.isValid() && started_ms_ < until.toMSecsSinceEpoch();
}

int64_t DeploymentRunner::paper_wait_limit_ms() const {
    return uses_public_prices() ? kRunnerPublicPaperWaitMs : kRunnerPaperWaitMs;
}

// Orders that were on their way when the terminal closed: find out what became of them before
// anything else is sent.
void DeploymentRunner::check_orders_after_restart() {
    if (pending_orders_.isEmpty() || !pending_orders_.first().is_live())
        return;
    const PendingOrder p = pending_orders_.first();
    if (p.awaiting_approval && !p.approval_id.isEmpty()) {
        emit approval_check_requested(deployment_.id, p.approval_id);
    } else if (!p.broker_order_id.isEmpty()) {
        pending_orders_.first().submitted_ms = started_ms_; // the confirmation gets its full time again
        emit fill_check_requested(deployment_.id, p.broker_order_id);
    } else if (!p.unconfirmed) {
        const QString why = tr("the terminal closed while the order was being sent");
        pending_orders_.first().unanswered = true;
        if (!can_be_looked_up(pending_orders_.first())) {
            on_order_unconfirmed(QString(), why);
            return;
        }
        on_order_unanswered(why);
        emit fill_check_requested(deployment_.id, QString());
    }
}

// A deployment saved by a version that did not write algo_deployment_state.
void DeploymentRunner::restore_legacy_state() {
    auto db = Database::instance().connection();

    // ── F&O: reattach an open multi-leg basket persisted before the restart ──────
    // Done first (and independently of algo_metrics) so a basket-open deployment
    // resumes its legs even if the metrics row is missing. Marks refresh on the
    // next tick; metrics (total_pnl etc.) are restored from algo_metrics below.
    if (deployment_.instrument_type != QLatin1String("equity")) {
        QSqlQuery lq(db);
        lq.prepare(QStringLiteral("SELECT resolved_legs_json, resolved_expiry FROM algo_deployments WHERE id = ?"));
        lq.addBindValue(deployment_.id);
        const bool legs_read = lq.exec();
        if (!legs_read)
            LOG_ERROR("AlgoEngine", logf("Open F&O basket could not be read on restore",
                                         {{"deployment", deployment_.id}, {"error", lq.lastError().text()}}));
        if (legs_read && lq.next()) {
            const QString legs_json = lq.value("resolved_legs_json").toString();
            QJsonParseError legs_err{};
            const auto doc = QJsonDocument::fromJson(legs_json.toUtf8(), &legs_err);
            if (!doc.isArray() && !legs_json.trimmed().isEmpty())
                LOG_ERROR("AlgoEngine", logf("Stored F&O legs are not valid JSON, open basket not re-attached",
                                             {{"deployment", deployment_.id},
                                              {"bytes", legs_json.size()},
                                              {"error", legs_err.error != QJsonParseError::NoError
                                                            ? legs_err.errorString()
                                                            : QStringLiteral("not an array")}}));
            if (doc.isArray()) {
                const auto restored = fincept::algo::fno::leg_positions_from_json(doc.array());
                if (!restored.isEmpty()) {
                    resolved_expiry_ = lq.value("resolved_expiry").toString();
                    position_mgr_->restore_legs(restored);
                }
            }
        }
    }

    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT total_pnl, total_trades, win_rate, max_drawdown, current_position_qty, "
                             "current_position_side, current_position_entry, unrealized_pnl FROM algo_metrics "
                             "WHERE deployment_id = ?"));
    q.addBindValue(deployment_.id);
    if (!q.exec()) {
        LOG_ERROR("AlgoEngine", logf("Deployment state could not be read on restore",
                                     {{"deployment", deployment_.id}, {"error", q.lastError().text()}}));
        return;
    }
    if (!q.next())
        return; // fresh deploy — no prior state

    const QString side_s = q.value("current_position_side").toString();
    const PositionSide side = (side_s == "LONG")    ? PositionSide::Long
                              : (side_s == "SHORT") ? PositionSide::Short
                                                    : PositionSide::None;
    const double qty = q.value("current_position_qty").toDouble();
    const double entry = q.value("current_position_entry").toDouble();

    position_mgr_->restore_state(side, qty, entry, q.value("total_pnl").toDouble(), q.value("total_trades").toInt(),
                                 q.value("win_rate").toDouble(), q.value("max_drawdown").toDouble());

    // Daily-loss / drawdown state (v057): it used to reset on every restart, so a
    // restart granted a fresh daily loss budget mid-day. Taken only within the
    // same exchange trading day (the drawdown halt regardless of the day).
    {
        QSqlQuery rq(db);
        rq.prepare(QStringLiteral("SELECT daily_pnl, daily_date, peak_equity, risk_halted, halt_reason, total_fees, "
                                  "trades_today FROM algo_metrics WHERE deployment_id = ?"));
        rq.addBindValue(deployment_.id);
        const bool risk_read = rq.exec();
        if (!risk_read)
            LOG_WARN("AlgoEngine", logf("Risk state could not be read on restore",
                                        {{"deployment", deployment_.id}, {"error", rq.lastError().text()}}));
        if (risk_read && rq.next()) {
            RiskState rs;
            rs.daily_pnl = rq.value(0).toDouble();
            rs.day_key = rq.value(1).toInt();
            rs.peak_equity = rq.value(2).toDouble();
            const int halted = rq.value(3).toInt();
            rs.paused_by_loss_limit = (halted & 1) != 0;
            rs.halted_by_drawdown = (halted & 2) != 0;
            rs.halt_reason = rq.value(4).toString();
            rs.trades_today = rq.value(6).toInt();
            // A basket's marks were not saved: it starts at its entry prices, so without a value
            // of yesterday to count from.
            const double last_unrealized = side == PositionSide::None ? 0.0 : q.value("unrealized_pnl").toDouble();
            position_mgr_->restore_risk_state(rs, today_key(), rq.value(5).toDouble(), last_unrealized);
        }
    }
}

void DeploymentRunner::update_deployment_status(const QString& status, const QString& message) {
    auto db = Database::instance().connection();
    QSqlQuery q(db);
    // Once it runs, what an earlier run had to report is over. A stop leaves it standing.
    const bool write_message = !message.isEmpty() || status == QLatin1String("running");
    q.prepare(write_message ? QStringLiteral("UPDATE algo_deployments SET status = ?, error_message = ?, "
                                             "updated_at = datetime('now') WHERE id = ?")
                            : QStringLiteral(
                                  "UPDATE algo_deployments SET status = ?, updated_at = datetime('now') WHERE id = ?"));
    q.addBindValue(status);
    if (write_message)
        q.addBindValue(message.isEmpty() ? QStringLiteral("") : message);
    q.addBindValue(deployment_.id);
    if (!q.exec())
        LOG_ERROR("AlgoEngine", logf("Deployment status could not be saved", {{"deployment", deployment_.id},
                                                                             {"status", status},
                                                                             {"error", q.lastError().text()}}));
}

AlgoMetrics DeploymentRunner::metrics() const {
    return position_mgr_->metrics();
}

AlgoPosition DeploymentRunner::position() const {
    return position_mgr_->position();
}

} // namespace fincept::algo

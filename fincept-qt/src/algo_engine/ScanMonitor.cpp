// src/algo_engine/ScanMonitor.cpp
#include "algo_engine/ScanMonitor.h"

#include "algo_engine/CandleDataFetcher.h"
#include "algo_engine/ConditionEvaluator.h"
#include "algo_engine/RealtimeScanRunner.h"
#include "core/logging/Logger.h"
#include "services/algo_trading/AlgoTradingService.h"
#include "services/algo_trading/AlgoTradingTypes.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/ScanEventRepository.h"
#include "trading/AccountManager.h"
#include "trading/instruments/InstrumentRepository.h"
#include "ui/notifications/NotificationService.h"

#include <QDateTime>
#include <QJsonObject>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace fincept::algo {

namespace {

/// Symbols of a realtime scan whose history is asked for at once; the next ones follow the answer.
constexpr int kScanHistoryBatch = 50;

/// Calendar days of bars the watch's rules are evaluated on.
int scan_monitor_days(const ScanWatch& w) {
    return std::max(w.lookback_days, scan::history_days(scan::history_bars(w.conditions), w.timeframe));
}

} // namespace

using fincept::notifications::NotificationRequest;
using fincept::notifications::NotificationService;
using fincept::notifications::NotifLevel;
using fincept::notifications::NotifTrigger;
using fincept::ui::ToastService;

ScanMonitor& ScanMonitor::instance() {
    static ScanMonitor s;
    return s;
}

ScanMonitor::~ScanMonitor() {
    // stop_watch() stops the poll timer and posts stop()+deleteLater() to each
    // realtime runner on scan_thread_; the thread drains those before finishing.
    // keys() is a copy, so taking entries out of runners_ while iterating is safe.
    const auto ids = runners_.keys();
    for (const QString& id : ids)
        stop_watch(id);
    if (scan_thread_) {
        scan_thread_->quit();
        scan_thread_->wait(3000);
    }
}

void ScanMonitor::start() {
    auto r = ScanWatchRepository::instance().list_active();
    if (r.is_err()) {
        LOG_ERROR("ScanMonitor", QString("load active watches: %1").arg(QString::fromStdString(r.error())));
        return;
    }
    for (const auto& w : r.value()) {
        if (w.mode == QStringLiteral("realtime"))
            continue; // realtime universe scans are started on demand from the Universe tab
        start_watch(w);
    }
    LOG_DEBUG("ScanMonitor", QString("started %1 active watch(es)").arg(r.value().size()));
}

void ScanMonitor::start_watch(const ScanWatch& w) {
    stop_watch(w.id); // idempotent
    if (w.mode == QStringLiteral("realtime")) {
        start_realtime(w);
        return;
    }
    Runner* run = add_runner(w);
    run->timer = new QTimer(this);
    const int interval_ms = qMax(30, w.interval_sec) * 1000; // floor 30s (rate limits)
    run->timer->setInterval(interval_ms);
    const QString id = w.id;
    connect(run->timer, &QTimer::timeout, this, [this, id]() { poll(id); });
    run->timer->start();
    // Evaluate on (re)start, but on the next event-loop turn rather than inline:
    // poll() goes straight to CandleDataFetcher (broker REST / Yahoo) for up to 50
    // symbols, and start() runs on the pre-window boot path in main.cpp — doing
    // that work inline delays the first paint. `this` as the context object means
    // the callback is dropped if the monitor goes away, and poll() re-checks that
    // the watch still exists.
    QTimer::singleShot(0, this, [this, id]() { poll(id); });
}

ScanMonitor::Runner* ScanMonitor::add_runner(const ScanWatch& w) {
    auto* run = new Runner();
    run->watch = w;
    run->run = ++last_run_;
    runners_.insert(w.id, run);
    return run;
}

ScanMonitor::Runner* ScanMonitor::runner_of(const QString& id, quint64 run) const {
    Runner* runner = runners_.value(id);
    return runner && runner->run == run ? runner : nullptr;
}

scan::Coverage ScanMonitor::coverage(const QString& id) const {
    const Runner* runner = runners_.value(id);
    return runner ? runner->coverage : scan::Coverage();
}

QString ScanMonitor::exchange_of(const ScanWatch& w) {
    const QString named = scan::named_exchange(w.universe, w.actions);
    return named.isEmpty() ? services::algo::AlgoTradingService::default_exchange_hint({}, w.account_id) : named;
}

void ScanMonitor::set_status(const QString& id, const QString& status) {
    ScanWatchRepository::instance().touch_status(id, status, QDateTime::currentMSecsSinceEpoch());
    emit watch_status_changed(id, status);
}

void ScanMonitor::set_coverage(const QString& id, const scan::Coverage& coverage) {
    Runner* runner = runners_.value(id);
    if (!runner || runner->coverage == coverage)
        return;
    if (!coverage.why.isEmpty() && coverage.why != runner->coverage.why)
        LOG_WARN("ScanMonitor", QString("watch %1: %2").arg(id, scan::coverage_text(coverage)));
    runner->coverage = coverage;
    emit coverage_changed(id);
}

void ScanMonitor::stop_watch(const QString& id) {
    if (auto* run = runners_.take(id)) {
        if (run->timer) {
            run->timer->stop();
            run->timer->deleteLater();
        }
        if (run->rt) {
            QMetaObject::invokeMethod(run->rt, "stop", Qt::QueuedConnection);
            run->rt->deleteLater(); // deleted on the scan thread after stop() runs
        }
        delete run;
    }
}

void ScanMonitor::reload(const QString& id) {
    auto r = ScanWatchRepository::instance().get(id);
    if (r.is_err()) {
        stop_watch(id);
        return;
    }
    const ScanWatch w = r.value();
    if (!w.active) {
        stop_watch(id);
        return;
    }
    start_watch(w);
}

void ScanMonitor::poll(const QString& id) {
    const Runner* runner = runners_.value(id);
    if (!runner)
        return;
    const ScanWatch w = runner->watch; // a copy: cached bars answer before fetch_multi() returns
    if (w.symbols.isEmpty() || w.conditions.isEmpty())
        return;

    CandleDataFetcher::instance().fetch_multi(
        w.symbols, w.timeframe, scan_monitor_days(w), data_source_from_string(w.data_source), w.broker_id, w.account_id,
        [this, id, run = runner->run](const QHash<QString, FetchedBars>& data, const QMap<QString, QString>& errors) {
            on_candles(id, run, data, errors);
        },
        exchange_of(w), /*this_listing_only=*/!scan::named_exchange(w.universe, w.actions).isEmpty());
}

void ScanMonitor::on_candles(const QString& id, quint64 run, const QHash<QString, FetchedBars>& data,
                             const QMap<QString, QString>& errors) {
    Runner* runner = runner_of(id, run);
    if (!runner)
        return; // removed or edited mid-fetch
    const ScanWatch w = runner->watch;
    const QVector<QJsonObject> leaves = report::rule_leaves(w.conditions);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 cooldown_ms = static_cast<qint64>(qMax(0, w.cooldown_min)) * 60000;
    bool any_fired = false;
    scan::Coverage coverage;
    coverage.undecided = static_cast<int>(errors.size());
    if (!errors.isEmpty())
        coverage.why = QStringLiteral("%1: %2").arg(errors.firstKey(), errors.first());

    for (auto it = data.begin(); it != data.end(); ++it) {
        const QString& symbol = it.key();
        const auto eval = ConditionEvaluator::evaluate_group(w.conditions, w.logic, it.value().candles,
                                                             /*full_details*/ true);
        if (!eval.unknown)
            ++coverage.decided;
        else if (++coverage.undecided == 1)
            coverage.why = QStringLiteral("%1: %2").arg(symbol, report::undecided_reason(eval));
        if (runner->gates[symbol].fires(eval, now, cooldown_ms)) {
            dispatch(w, symbol, report::holding_texts(leaves, eval).join(QStringLiteral(" & ")));
            any_fired = true;
        }
    }
    set_coverage(id, coverage);

    if (any_fired) {
        // One-shot: once a watch triggers it leaves LIVE WATCHES. The fired event
        // is already persisted in scan_watch_events (kept for ALERT HISTORY), so
        // removing the watch row does not erase the history.
        ScanWatchRepository::instance().remove(id);
        emit watch_status_changed(id, QStringLiteral("triggered"));
        QTimer::singleShot(0, this, [this, id]() { stop_watch(id); }); // stop runner after we return
        return;
    }
    // "watching" only when something is watched: a list without bars, or without enough of them
    // for its rules, never fires.
    set_status(id, data.isEmpty()          ? QStringLiteral("error")
                   : coverage.decided == 0 ? QStringLiteral("warming")
                                           : QStringLiteral("watching"));
}

QStringList ScanMonitor::resolve_universe(const ScanWatch& w) {
    const QString u = w.universe;
    // "<EXCHANGE>_EQ": every equity of that exchange in the broker's instrument
    // master — any exchange the broker trades (it used to be NSE / BSE only).
    if (u.endsWith(QStringLiteral("_EQ")) && u.size() > 3) {
        const QString exch = u.chopped(3);
        const auto rows = fincept::trading::InstrumentRepository::instance().list(exch, w.broker_id,
                                                                                  fincept::trading::InstrumentType::EQ);
        QStringList out;
        out.reserve(rows.size());
        for (const auto& inst : rows)
            out.append(inst.symbol);
        return out;
    }
    if (u == QStringLiteral("NIFTY50"))
        return fincept::services::algo::nifty50_symbols();
    return w.symbols; // '' / CUSTOM
}

void ScanMonitor::start_realtime(const ScanWatch& w) {
    if (w.conditions.isEmpty())
        return;

    // Live prices come from this account's broker only, so a symbol it does not trade is left out:
    // its name there would be another company's.
    const QString exchange = exchange_of(w);
    const QStringList traded = trading::AccountManager::instance().account_exchanges(w.account_id);
    QStringList symbols = resolve_universe(w);
    symbols.removeDuplicates();
    QVector<ScanListing> listings;
    QStringList listed;
    for (const QString& symbol : symbols) {
        if (const auto at_broker = broker_symbol_for(symbol, exchange, traded)) {
            listings.append({symbol, *at_broker, algo_venue(symbol, exchange)});
            listed.append(symbol);
        }
    }
    const int elsewhere = static_cast<int>(symbols.size() - listed.size());

    Runner* run = add_runner(w);
    run->coverage.elsewhere = elsewhere;
    run->coverage.loading = static_cast<int>(listed.size());
    if (listings.isEmpty()) {
        LOG_WARN("ScanMonitor", QString("realtime watch %1: %2 symbols, none traded at %3 (instrument master loaded?)")
                                    .arg(w.id)
                                    .arg(symbols.size())
                                    .arg(w.broker_id));
        set_status(w.id, QStringLiteral("error"));
        return;
    }

    if (!scan_thread_) {
        scan_thread_ = new QThread(this);
        scan_thread_->setObjectName(QStringLiteral("scan-rt"));
        scan_thread_->start();
    }

    auto* rt = new RealtimeScanRunner(w, listings, elsewhere);
    rt->moveToThread(scan_thread_);
    connect(rt, &RealtimeScanRunner::match_found, this, &ScanMonitor::on_realtime_match);
    connect(rt, &RealtimeScanRunner::status_changed, this, &ScanMonitor::set_status);
    connect(rt, &RealtimeScanRunner::coverage_changed, this, &ScanMonitor::set_coverage);
    run->rt = rt;

    QMetaObject::invokeMethod(rt, "start", Qt::QueuedConnection);
    set_status(w.id, QStringLiteral("warming"));
    emit coverage_changed(w.id);
    LOG_INFO("ScanMonitor", QString("realtime watch %1 started: %2 symbols").arg(w.id).arg(listed.size()));
    load_history(w.id, run->run, listed);
}

// Warm-up: fetch history on the MAIN thread (CandleDataFetcher owns a QNAM with
// main-thread affinity), then forward each symbol's candles to the runner. The
// forward is guarded by a runners_ lookup (main-thread-only map) so a stop()
// mid-fetch is a no-op, and uses the receiver-context invoke so it is cancelled
// if the runner is deleted before delivery. A broker limits how many requests it
// takes per second: one batch at a time.
void ScanMonitor::load_history(const QString& id, quint64 run, const QStringList& symbols) {
    const Runner* runner = runner_of(id, run);
    if (!runner || symbols.isEmpty())
        return;
    const ScanWatch w = runner->watch;
    const QStringList batch = symbols.first(std::min<qsizetype>(kScanHistoryBatch, symbols.size()));
    CandleDataFetcher::instance().fetch_multi(
        batch, w.timeframe, scan_monitor_days(w), data_source_from_string(w.data_source), w.broker_id, w.account_id,
        [this, id, run, batch, rest = symbols.sliced(batch.size())](const QHash<QString, FetchedBars>& data,
                                                                    const QMap<QString, QString>& errors) {
            const Runner* asking = runner_of(id, run);
            if (!asking)
                return; // stopped while fetching
            RealtimeScanRunner* rt = asking->rt;
            for (const QString& symbol : batch)
                QMetaObject::invokeMethod(
                    rt,
                    [rt, symbol, candles = data.value(symbol).candles, error = errors.value(symbol)]() {
                        rt->warm(symbol, candles, error);
                    },
                    Qt::QueuedConnection);
            QMetaObject::invokeMethod(
                this, [this, id, run, rest]() { load_history(id, run, rest); }, Qt::QueuedConnection);
        },
        exchange_of(w), /*this_listing_only=*/true);
}

void ScanMonitor::on_realtime_match(const QString& watch_id, const QString& symbol, double price,
                                    const QString& detail) {
    auto it = runners_.find(watch_id);
    if (it == runners_.end())
        return;
    // Continuous: the runner already applied edge + cooldown gating, so just
    // dispatch (toast / providers / scan_watch_events / watch_fired). Unlike the
    // poll path, do NOT remove the watch — it keeps scanning.
    dispatch(it.value()->watch, symbol, detail);
    // Rich signal for the Universe matches table (carries the live price).
    emit realtime_match(watch_id, symbol, price, detail);
}

void ScanMonitor::dispatch(const ScanWatch& w, const QString& symbol, const QString& detail) {
    const QString msg = QString("%1 — %2").arg(symbol, detail);
    const QJsonObject actions = w.actions;

    if (actions.value("toast").toBool(true))
        ToastService::instance().post(ToastService::Severity::Warning, msg, "scan:" + w.id);

    if (actions.value("providers").toBool(false)) {
        NotificationRequest req;
        req.title = QString("Alert: %1").arg(w.name);
        req.message = msg;
        req.level = NotifLevel::Warning;
        req.trigger = NotifTrigger::PriceAlert;
        NotificationService::instance().send(req);
    }

    ScanWatchRepository::instance().touch_fired(w.id, QDateTime::currentMSecsSinceEpoch());
    fincept::ScanEventRepository::instance().record(w.id, symbol, detail, QDateTime::currentMSecsSinceEpoch());
    LOG_INFO("ScanMonitor", QString("FIRE %1 / %2: %3").arg(w.name, symbol, detail));
    emit watch_fired(w.id, symbol, detail);
}

void ScanMonitor::test_fire(const QString& id, const QString& symbol) {
    auto r = ScanWatchRepository::instance().get(id);
    if (r.is_err())
        return;
    dispatch(r.value(), symbol.isEmpty() ? QStringLiteral("TEST") : symbol, QStringLiteral("test fire"));
}

} // namespace fincept::algo

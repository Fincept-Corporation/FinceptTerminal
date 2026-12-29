// src/algo_engine/ScanMonitor.h
#pragma once
#include "algo_engine/ScanRules.h"
#include "storage/repositories/ScanWatchRepository.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

class QTimer;
class QThread;

namespace fincept::algo {

class RealtimeScanRunner;
struct FetchedBars;

/// Background service that runs persisted ScanWatches: polls candles on a timer,
/// evaluates each watch's conditions per symbol, edge+cooldown gates, and fires
/// toast/provider alerts. Singleton; lives on the main thread.
class ScanMonitor : public QObject {
    Q_OBJECT
  public:
    static ScanMonitor& instance();

    void start();                   // load active watches, begin polling
    void reload(const QString& id); // re-read one watch and (re)start/stop its runner
    void stop_watch(const QString& id);
    void test_fire(const QString& id, const QString& symbol);

    /// How many of the watch's symbols its rules could be decided on at the last look; all zero
    /// before the first one.
    scan::Coverage coverage(const QString& id) const;

    /// The exchange a watch reads its bare symbols on: the one it names, else where its account
    /// usually trades.
    static QString exchange_of(const ScanWatch& w);

  signals:
    void watch_fired(const QString& watch_id, const QString& symbol, const QString& detail);
    void watch_status_changed(const QString& watch_id, const QString& status);
    void coverage_changed(const QString& watch_id);
    // Realtime-only: carries the live price for the Universe matches table. The
    // generic watch_fired (above) still drives toasts + alert history for both modes.
    void realtime_match(const QString& watch_id, const QString& symbol, double price, const QString& detail);

  private:
    ScanMonitor() = default;
    // Required: scan_thread_ is a running QThread owned by this object. Deleting a
    // running QThread is qFatal in Qt 6, and this singleton is destroyed after
    // QApplication unwinds — so without an explicit quit()+wait() every exit that
    // had a realtime watch running aborted with a crash dialog.
    ~ScanMonitor() override;
    Q_DISABLE_COPY(ScanMonitor)

    struct Runner {
        ScanWatch watch;
        quint64 run = 0; // an answer asked for before an edit or a restart is not this run's
        QTimer* timer = nullptr;
        QHash<QString, scan::MatchGate> gates;
        scan::Coverage coverage;
        RealtimeScanRunner* rt = nullptr; // non-null for mode=='realtime'
    };

    void start_watch(const ScanWatch& w);
    Runner* add_runner(const ScanWatch& w);
    /// The watch's runner, if it is still the one of that run.
    Runner* runner_of(const QString& id, quint64 run) const;
    void poll(const QString& id);
    void on_candles(const QString& id, quint64 run, const QHash<QString, FetchedBars>& data,
                    const QMap<QString, QString>& errors);
    void dispatch(const ScanWatch& w, const QString& symbol, const QString& detail);
    void set_status(const QString& id, const QString& status);
    void set_coverage(const QString& id, const scan::Coverage& coverage);

    void start_realtime(const ScanWatch& w);
    void load_history(const QString& id, quint64 run, const QStringList& symbols);
    void on_realtime_match(const QString& watch_id, const QString& symbol, double price, const QString& detail);
    QStringList resolve_universe(const ScanWatch& w);

    QThread* scan_thread_ = nullptr; // lazily created; hosts all RealtimeScanRunners

    QHash<QString, Runner*> runners_;
    quint64 last_run_ = 0;
};

} // namespace fincept::algo

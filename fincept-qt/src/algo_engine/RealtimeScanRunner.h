// src/algo_engine/RealtimeScanRunner.h
#pragma once
#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/AlgoMarket.h"
#include "algo_engine/SymbolScan.h"
#include "storage/repositories/ScanWatchRepository.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <map>
#include <memory>

class QTimer;

namespace fincept::trading {
struct BrokerQuote;
}

namespace fincept::algo {

/// A symbol of a realtime scan, and how its broker is asked for it.
struct ScanListing {
    QString symbol;
    BrokerSymbol at_broker;
    const fincept::core::market::Venue* venue = nullptr;
};

/// Runs ONE realtime universe scan on ScanMonitor's dedicated scan thread.
/// Subscribes the whole universe to the live quote feed, keeps a per-symbol candle
/// window (SymbolScan), and on a coalesced sweep (default 500 ms) evaluates the strategy
/// conditions on every symbol that priced since the last sweep. Emits match_found
/// on a fresh false→true edge, gated by a per-symbol cooldown. Alert-only — there is
/// NO position/order machinery here.
class RealtimeScanRunner : public QObject {
    Q_OBJECT
  public:
    /// `elsewhere`: symbols of the scan that its broker does not trade, for the coverage.
    RealtimeScanRunner(const ScanWatch& watch, const QVector<ScanListing>& listings, int elsewhere,
                       QObject* parent = nullptr);
    ~RealtimeScanRunner() override;

  public slots:
    void start(); // scan thread
    void stop();  // scan thread
    /// The symbol's history, or why there is none. Scan thread.
    void warm(const QString& symbol, const QVector<OhlcvCandle>& candles, const QString& error);

  signals:
    void match_found(const QString& watch_id, const QString& symbol, double price, const QString& detail);
    void status_changed(const QString& watch_id, const QString& status);
    void coverage_changed(const QString& watch_id, const fincept::algo::scan::Coverage& coverage);

  private:
    void on_sweep();
    QString consumer_id(const QString& symbol) const;

    const QString watch_id_;
    const QVector<ScanListing> listings_;
    const int elsewhere_;
    const SymbolScan::Rules rules_;
    const QString timeframe_;
    const QString account_id_;
    const int sweep_ms_;

    std::map<QString, std::unique_ptr<SymbolScan>> scans_; // built in start() (scan thread)
    QTimer* sweep_timer_ = nullptr;
    scan::Coverage coverage_; // as last reported
    qint64 coverage_ms_ = 0;
};

} // namespace fincept::algo

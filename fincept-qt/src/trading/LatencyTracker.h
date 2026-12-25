#pragma once
// LatencyTracker — per-order and data-path latency monitoring with optional
// SQLite batch persistence (migration v067: `order_latency`).
//
// Tracks the timing of an operation through its execution stages (validation ->
// broker round-trip -> response processing), keeps an in-memory ring of recent
// entries for fast stats/reporting, and — when persistence is started — writes
// completed entries in batches on a dedicated background worker thread (WAL +
// busy_timeout via SqliteSupport).
//
// Retention policy:
//   - RecordType::Order ("ORDER") logs are kept forever.
//   - RecordType::Data  ("DATA")  logs are auto-purged after `data_retention_days`.
//
// Usage (caller picks a unique tracking_id, e.g. a UUID or temp order ref):
//   auto& lt = LatencyTracker::instance();
//   lt.begin(tid);
//   ... run validation ...
//   lt.mark_validation_done(tid);
//   lt.mark_broker_request_sent(tid);
//   ... fire broker HTTP call ...
//   lt.mark_broker_response_received(tid);
//   ... process response ...
//   lt.mark_complete(tid, order_id, account_id, broker, symbol, "PLACE",
//                    success ? "SUCCESS" : "FAILED", error);
//
// All methods are thread-safe.

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QVector>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

namespace fincept::trading {

class LatencyTracker {
  public:
    enum class RecordType {
        Order, ///< Kept permanently.
        Data,  ///< Auto-purged after `data_retention_days`.
    };

    struct OrderLatency {
        QString order_id;
        QString account_id;
        QString broker;
        QString symbol;
        QString order_type; // "PLACE","SMART","CANCEL","CLOSE_ALL","BASKET","SPLIT"
        RecordType record_type = RecordType::Order;
        double validation_ms = 0;
        double broker_rtt_ms = 0;
        double response_ms = 0;
        double total_ms = 0;
        QString status; // "SUCCESS","FAILED"
        QString error;
        QDateTime timestamp;
    };

    struct LatencyStats {
        double avg_rtt_ms = 0, p50_rtt_ms = 0, p95_rtt_ms = 0, p99_rtt_ms = 0, avg_total_ms = 0;
        int total_orders = 0, failed_orders = 0;
    };

    static constexpr int kDefaultDataRetentionDays = 30;
    static constexpr int kMaxHistory = 5000;

    LatencyTracker() = default;
    ~LatencyTracker();
    LatencyTracker(const LatencyTracker&) = delete;
    LatencyTracker& operator=(const LatencyTracker&) = delete;

    static LatencyTracker& instance();

    // Start background SQLite batch persistence against `db_path`.
    // Pass `set_journal_mode = false` when sharing the app's already-opened
    // database (inherits its negotiated WAL/TRUNCATE mode), or `true` for a
    // standalone file / test DB (requests WAL and reads back the active mode).
    // Stops any existing worker before restarting. Returns true once the worker
    // connection is open, schema is ready, initial purge ran, and history loaded.
    bool start_persistence(const QString& db_path, int data_retention_days = kDefaultDataRetentionDays,
                           bool set_journal_mode = false);

    // Block until all entries enqueued prior to this call are committed to SQLite.
    void flush();

    // Drain queued entries, close the worker connection, and join the worker thread.
    // Safe to call multiple times or when persistence was never started.
    void shutdown();

    bool is_persistence_active() const { return running_.load(std::memory_order_acquire); }

    void set_data_retention_days(int days);
    int data_retention_days() const { return data_retention_days_.load(std::memory_order_acquire); }

    // Flush queued entries, delete DATA logs older than `retention_days` (or the
    // configured retention window when `< 0`), and prune matching entries from the
    // in-memory ring. ORDER logs are never deleted. Returns rows removed.
    int purge_expired_data(int retention_days = -1);

    // Lightweight in-flight tracking keyed by a caller-chosen tracking_id.
    void begin(const QString& tracking_id);
    void mark_validation_done(const QString& tracking_id);
    void mark_broker_request_sent(const QString& tracking_id);
    void mark_broker_response_received(const QString& tracking_id);
    void mark_complete(const QString& tracking_id, const QString& order_id, const QString& account_id,
                       const QString& broker, const QString& symbol, const QString& order_type, const QString& status,
                       const QString& error = {}, RecordType record_type = RecordType::Order);

    // Append a pre-built latency record directly (useful for DATA-path logging and tests).
    void record_entry(const OrderLatency& entry);

    QVector<OrderLatency> get_history(const QString& account_id = {}, int limit = 100) const;

    // Order latency statistics over the in-memory ring (excludes RecordType::Data rows).
    LatencyStats get_stats(const QString& broker = {}, int last_n_hours = 24) const;

  private:
    struct InFlight {
        QElapsedTimer total;
        QElapsedTimer stage;
        double validation_ms = 0;
        double broker_rtt_ms = 0;
    };

    struct QueuedWrite {
        OrderLatency entry;
        uint64_t seq = 0;
    };

    struct PurgeRequest {
        int retention_days = 0;
        bool done = false;
        int deleted_rows = 0;
    };

    void append_and_enqueue(OrderLatency entry);
    void worker_loop(QString db_path, bool set_journal_mode, QString conn_name);

    static constexpr size_t kBatchSize = 64;
    static constexpr size_t kMaxQueueSize = 10000;
    static constexpr int kFlushIntervalMs = 500;
    static constexpr qint64 kPurgeIntervalMs = 24LL * 60 * 60 * 1000;

    // In-memory state (never acquire worker_mutex_ while holding mutex_).
    QHash<QString, InFlight> in_flight_;
    QVector<OrderLatency> history_;
    mutable QMutex mutex_;

    // Background persistence worker state.
    std::atomic<bool> running_{false};
    std::atomic<int> data_retention_days_{kDefaultDataRetentionDays};
    std::atomic<uint64_t> dropped_writes_{0};

    std::mutex worker_mutex_;
    std::condition_variable worker_cv_;
    std::condition_variable done_cv_;
    std::deque<QueuedWrite> pending_;
    uint64_t next_seq_ = 0;
    uint64_t committed_seq_ = 0;
    uint64_t flush_target_seq_ = 0;
    bool init_done_ = false;
    bool init_ok_ = false;
    bool stop_requested_ = false;
    PurgeRequest* purge_req_ = nullptr;
    std::thread worker_;
};

} // namespace fincept::trading

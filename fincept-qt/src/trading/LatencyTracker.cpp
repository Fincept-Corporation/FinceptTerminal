// LatencyTracker — per-order and data-path latency monitoring with SQLite
// batch persistence (migration v067: `order_latency`).

#include "trading/LatencyTracker.h"

#include "core/logging/Logger.h"
#include "storage/sqlite/SqliteSupport.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace fincept::trading {

namespace {

constexpr const char* kLtLogTag = "LatencyTracker";
const db::PragmaProfile kLtDbPragmas{8000, 5000, true, 64LL * 1024 * 1024};

std::atomic<uint64_t> s_lt_conn_counter{0};

QString lt_record_type_str(LatencyTracker::RecordType type) {
    return type == LatencyTracker::RecordType::Data ? QStringLiteral("DATA") : QStringLiteral("ORDER");
}

LatencyTracker::RecordType lt_record_type_from_str(const QString& s) {
    return s.compare(QLatin1String("DATA"), Qt::CaseInsensitive) == 0 ? LatencyTracker::RecordType::Data
                                                                      : LatencyTracker::RecordType::Order;
}

qint64 lt_cutoff_ms(int retention_days) {
    const int clamped = std::min(retention_days, 36500);
    return QDateTime::currentMSecsSinceEpoch() - static_cast<qint64>(clamped) * 86400LL * 1000LL;
}

bool lt_ensure_schema(QSqlDatabase& db) {
    static const char* kStatements[] = {
        "CREATE TABLE IF NOT EXISTS order_latency ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  order_id TEXT NOT NULL DEFAULT '',"
        "  account_id TEXT NOT NULL DEFAULT '',"
        "  broker TEXT NOT NULL DEFAULT '',"
        "  symbol TEXT NOT NULL DEFAULT '',"
        "  order_type TEXT NOT NULL DEFAULT '',"
        "  record_type TEXT NOT NULL DEFAULT 'ORDER',"
        "  validation_ms REAL NOT NULL DEFAULT 0,"
        "  broker_rtt_ms REAL NOT NULL DEFAULT 0,"
        "  response_ms REAL NOT NULL DEFAULT 0,"
        "  total_ms REAL NOT NULL DEFAULT 0,"
        "  status TEXT NOT NULL DEFAULT '',"
        "  error TEXT NOT NULL DEFAULT '',"
        "  timestamp_ms INTEGER NOT NULL DEFAULT 0,"
        "  created_at TEXT NOT NULL DEFAULT (datetime('now'))"
        ")",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_ts ON order_latency (timestamp_ms DESC)",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_account_ts ON order_latency (account_id, timestamp_ms DESC)",
        "CREATE INDEX IF NOT EXISTS idx_order_latency_broker_ts ON order_latency (broker, timestamp_ms DESC)",
        ("CREATE INDEX IF NOT EXISTS idx_order_latency_data_ts ON order_latency (timestamp_ms) "
         "WHERE record_type = 'DATA'"),
    };

    for (const char* stmt : kStatements) {
        QSqlQuery q(db);
        if (!q.exec(QString::fromLatin1(stmt))) {
            LOG_WARN(kLtLogTag, QStringLiteral("Failed to ensure order_latency schema: %1").arg(q.lastError().text()));
            return false;
        }
    }
    return true;
}

int lt_delete_expired_data(QSqlDatabase& db, int retention_days) {
    if (retention_days <= 0)
        return 0;

    const qint64 cutoff = lt_cutoff_ms(retention_days);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM order_latency WHERE record_type = 'DATA' AND timestamp_ms < ?"));
    q.addBindValue(cutoff);
    if (!q.exec()) {
        LOG_WARN(kLtLogTag, QStringLiteral("Failed to purge expired DATA latency rows: %1").arg(q.lastError().text()));
        return 0;
    }
    const int affected = q.numRowsAffected();
    if (affected > 0) {
        LOG_INFO(
            kLtLogTag,
            QStringLiteral("Purged %1 DATA latency log(s) older than %2 day(s)").arg(affected).arg(retention_days));
    }
    return affected > 0 ? affected : 0;
}

QVector<LatencyTracker::OrderLatency> lt_load_recent(QSqlDatabase& db, int limit) {
    QVector<LatencyTracker::OrderLatency> out;
    if (limit <= 0)
        return out;

    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT order_id, account_id, broker, symbol, order_type, record_type, "
                             "validation_ms, broker_rtt_ms, response_ms, total_ms, status, error, timestamp_ms "
                             "FROM order_latency ORDER BY timestamp_ms DESC, id DESC LIMIT ?"));
    q.addBindValue(limit);
    if (!q.exec()) {
        LOG_WARN(kLtLogTag, QStringLiteral("Failed to load recent latency history: %1").arg(q.lastError().text()));
        return out;
    }
    while (q.next()) {
        LatencyTracker::OrderLatency e;
        e.order_id = q.value(0).toString();
        e.account_id = q.value(1).toString();
        e.broker = q.value(2).toString();
        e.symbol = q.value(3).toString();
        e.order_type = q.value(4).toString();
        e.record_type = lt_record_type_from_str(q.value(5).toString());
        e.validation_ms = q.value(6).toDouble();
        e.broker_rtt_ms = q.value(7).toDouble();
        e.response_ms = q.value(8).toDouble();
        e.total_ms = q.value(9).toDouble();
        e.status = q.value(10).toString();
        e.error = q.value(11).toString();
        e.timestamp = QDateTime::fromMSecsSinceEpoch(q.value(12).toLongLong());
        out.append(e);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

bool lt_write_batch(QSqlDatabase& db, const std::vector<LatencyTracker::OrderLatency>& batch) {
    if (batch.empty())
        return true;

    QSqlQuery tx(db);
    if (!tx.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        LOG_WARN(kLtLogTag, QStringLiteral("BEGIN IMMEDIATE failed for latency batch: %1").arg(tx.lastError().text()));
        return false;
    }

    QSqlQuery ins(db);
    if (!ins.prepare(QStringLiteral("INSERT INTO order_latency ("
                                    "  order_id, account_id, broker, symbol, order_type, record_type, "
                                    "  validation_ms, broker_rtt_ms, response_ms, total_ms, status, error, timestamp_ms"
                                    ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
        LOG_WARN(kLtLogTag, QStringLiteral("Prepare insert failed for latency batch: %1").arg(ins.lastError().text()));
        tx.exec(QStringLiteral("ROLLBACK"));
        return false;
    }

    // Qt's SQLite driver binds a null QString as SQL NULL, which violates NOT NULL columns.
    const auto non_null = [](const QString& s) -> QString { return s.isNull() ? QStringLiteral("") : s; };

    for (const auto& e : batch) {
        ins.bindValue(0, non_null(e.order_id));
        ins.bindValue(1, non_null(e.account_id));
        ins.bindValue(2, non_null(e.broker));
        ins.bindValue(3, non_null(e.symbol));
        ins.bindValue(4, non_null(e.order_type));
        ins.bindValue(5, lt_record_type_str(e.record_type));
        ins.bindValue(6, e.validation_ms);
        ins.bindValue(7, e.broker_rtt_ms);
        ins.bindValue(8, e.response_ms);
        ins.bindValue(9, e.total_ms);
        ins.bindValue(10, non_null(e.status));
        ins.bindValue(11, non_null(e.error));
        ins.bindValue(12,
                      e.timestamp.isValid() ? e.timestamp.toMSecsSinceEpoch() : QDateTime::currentMSecsSinceEpoch());
        if (!ins.exec()) {
            LOG_WARN(kLtLogTag, QStringLiteral("Insert failed for latency row: %1").arg(ins.lastError().text()));
            tx.exec(QStringLiteral("ROLLBACK"));
            return false;
        }
        ins.finish();
    }

    if (!tx.exec(QStringLiteral("COMMIT"))) {
        LOG_WARN(kLtLogTag, QStringLiteral("COMMIT failed for latency batch: %1").arg(tx.lastError().text()));
        tx.exec(QStringLiteral("ROLLBACK"));
        return false;
    }
    return true;
}

} // namespace

LatencyTracker& LatencyTracker::instance() {
    static LatencyTracker s;
    return s;
}

LatencyTracker::~LatencyTracker() {
    shutdown();
}

bool LatencyTracker::start_persistence(const QString& db_path, int data_retention_days, bool set_journal_mode) {
    shutdown();
    if (db_path.trimmed().isEmpty())
        return false;

    data_retention_days_.store(data_retention_days, std::memory_order_release);
    dropped_writes_.store(0, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(worker_mutex_);
        pending_.clear();
        next_seq_ = 0;
        committed_seq_ = 0;
        flush_target_seq_ = 0;
        init_done_ = false;
        init_ok_ = false;
        stop_requested_ = false;
        purge_req_ = nullptr;
    }

    const QString conn_name = QStringLiteral("fincept_latency_writer_%1").arg(++s_lt_conn_counter);
    worker_ = std::thread(&LatencyTracker::worker_loop, this, db_path, set_journal_mode, conn_name);

    bool ok = false;
    {
        std::unique_lock<std::mutex> lock(worker_mutex_);
        done_cv_.wait(lock, [this] { return init_done_; });
        ok = init_ok_;
    }

    if (!ok) {
        if (worker_.joinable())
            worker_.join();
        running_.store(false, std::memory_order_release);
    }
    return ok;
}

void LatencyTracker::flush() {
    std::unique_lock<std::mutex> lock(worker_mutex_);
    if (!running_.load(std::memory_order_acquire) && pending_.empty())
        return;
    const uint64_t target = next_seq_;
    if (committed_seq_ >= target)
        return;
    if (target > flush_target_seq_)
        flush_target_seq_ = target;
    worker_cv_.notify_one();
    done_cv_.wait(lock,
                  [this, target] { return committed_seq_ >= target || !running_.load(std::memory_order_acquire); });
}

void LatencyTracker::shutdown() {
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(worker_mutex_);
        if (!worker_.joinable())
            return;
        stop_requested_ = true;
        worker_cv_.notify_all();
        to_join = std::move(worker_);
    }
    if (to_join.joinable())
        to_join.join();
    running_.store(false, std::memory_order_release);
}

void LatencyTracker::set_data_retention_days(int days) {
    data_retention_days_.store(days, std::memory_order_release);
}

int LatencyTracker::purge_expired_data(int retention_days) {
    const int days = retention_days >= 0 ? retention_days : data_retention_days_.load(std::memory_order_acquire);
    if (days <= 0)
        return 0;

    int deleted = 0;
    {
        std::unique_lock<std::mutex> lock(worker_mutex_);
        if (!running_.load(std::memory_order_acquire))
            return 0;
        // Wait if another purge is already in flight.
        done_cv_.wait(lock, [this] { return purge_req_ == nullptr || !running_.load(std::memory_order_acquire); });
        if (!running_.load(std::memory_order_acquire))
            return 0;

        PurgeRequest req;
        req.retention_days = days;
        purge_req_ = &req;
        worker_cv_.notify_one();
        done_cv_.wait(lock, [this, &req] { return req.done || !running_.load(std::memory_order_acquire); });
        if (purge_req_ == &req)
            purge_req_ = nullptr;
        deleted = req.deleted_rows;
        done_cv_.notify_all();
    }

    // Mirror the purge in the in-memory ring so get_history() stays consistent.
    const QDateTime cutoff = QDateTime::fromMSecsSinceEpoch(lt_cutoff_ms(days));
    {
        QMutexLocker lock(&mutex_);
        history_.erase(std::remove_if(history_.begin(), history_.end(),
                                      [&cutoff](const OrderLatency& e) {
                                          return e.record_type == RecordType::Data && e.timestamp < cutoff;
                                      }),
                       history_.end());
    }
    return deleted;
}

void LatencyTracker::worker_loop(QString db_path, bool set_journal_mode, QString conn_name) {
    {
        QSqlDatabase conn = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn_name);
        conn.setDatabaseName(db_path);
        const bool opened = conn.open();
        bool ready = false;
        if (opened) {
            db::apply_pragmas(conn, kLtDbPragmas, set_journal_mode);
            ready = lt_ensure_schema(conn);
        } else {
            LOG_WARN(kLtLogTag,
                     QStringLiteral("Failed to open latency DB %1: %2").arg(db_path, conn.lastError().text()));
        }

        if (ready) {
            const int retention = data_retention_days_.load(std::memory_order_acquire);
            if (retention > 0)
                lt_delete_expired_data(conn, retention);

            QVector<OrderLatency> loaded = lt_load_recent(conn, kMaxHistory);
            if (!loaded.isEmpty()) {
                QMutexLocker lock(&mutex_);
                loaded.append(history_);
                while (loaded.size() > kMaxHistory)
                    loaded.removeFirst();
                history_ = std::move(loaded);
            }
        }

        {
            std::lock_guard<std::mutex> lock(worker_mutex_);
            init_ok_ = ready;
            init_done_ = true;
            if (ready)
                running_.store(true, std::memory_order_release);
        }
        done_cv_.notify_all();

        if (!ready) {
            if (conn.isOpen())
                conn.close();
            // Scope exits and destroys `conn` before removeDatabase().
        } else {
            qint64 last_purge_ms = QDateTime::currentMSecsSinceEpoch();
            std::vector<OrderLatency> batch;
            batch.reserve(kBatchSize);

            for (;;) {
                uint64_t batch_max_seq = 0;
                PurgeRequest* req_to_run = nullptr;
                bool should_stop = false;

                {
                    std::unique_lock<std::mutex> lock(worker_mutex_);
                    const auto should_wake = [this] {
                        return stop_requested_ || purge_req_ != nullptr || pending_.size() >= kBatchSize ||
                               flush_target_seq_ > committed_seq_;
                    };
                    if (!should_wake()) {
                        if (pending_.empty()) {
                            worker_cv_.wait(lock, [this] {
                                return stop_requested_ || purge_req_ != nullptr || !pending_.empty() ||
                                       flush_target_seq_ > committed_seq_;
                            });
                        } else {
                            worker_cv_.wait_for(lock, std::chrono::milliseconds(kFlushIntervalMs), should_wake);
                        }
                    }

                    const size_t take = std::min(pending_.size(), kBatchSize);
                    batch.clear();
                    for (size_t i = 0; i < take; ++i) {
                        batch_max_seq = std::max(batch_max_seq, pending_.front().seq);
                        batch.push_back(std::move(pending_.front().entry));
                        pending_.pop_front();
                    }

                    // Drain everything if flushing, purging, or stopping.
                    const bool drain_all =
                        stop_requested_ || purge_req_ != nullptr || flush_target_seq_ > committed_seq_;
                    if (drain_all) {
                        while (!pending_.empty()) {
                            batch_max_seq = std::max(batch_max_seq, pending_.front().seq);
                            batch.push_back(std::move(pending_.front().entry));
                            pending_.pop_front();
                        }
                    }

                    if (purge_req_ != nullptr && !purge_req_->done && pending_.empty())
                        req_to_run = purge_req_;

                    should_stop = stop_requested_ && pending_.empty();
                }

                if (!batch.empty()) {
                    lt_write_batch(conn, batch);
                    {
                        std::lock_guard<std::mutex> lock(worker_mutex_);
                        if (batch_max_seq > committed_seq_)
                            committed_seq_ = batch_max_seq;
                    }
                    done_cv_.notify_all();
                }

                if (req_to_run) {
                    const int deleted = lt_delete_expired_data(conn, req_to_run->retention_days);
                    {
                        std::lock_guard<std::mutex> lock(worker_mutex_);
                        req_to_run->deleted_rows = deleted;
                        req_to_run->done = true;
                        last_purge_ms = QDateTime::currentMSecsSinceEpoch();
                    }
                    done_cv_.notify_all();
                }

                const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
                const int retention = data_retention_days_.load(std::memory_order_acquire);
                if (retention > 0 && (now_ms - last_purge_ms) >= kPurgeIntervalMs) {
                    lt_delete_expired_data(conn, retention);
                    last_purge_ms = now_ms;
                }

                if (should_stop)
                    break;
            }

            // Fail-safe: wake any waiter still blocked on flush/purge.
            {
                std::lock_guard<std::mutex> lock(worker_mutex_);
                running_.store(false, std::memory_order_release);
                if (purge_req_ && !purge_req_->done)
                    purge_req_->done = true;
            }
            done_cv_.notify_all();
            conn.close();
        }
    }
    QSqlDatabase::removeDatabase(conn_name);
}

void LatencyTracker::append_and_enqueue(OrderLatency entry) {
    if (!entry.timestamp.isValid())
        entry.timestamp = QDateTime::currentDateTime();

    {
        QMutexLocker lock(&mutex_);
        history_.append(entry);
        while (history_.size() > kMaxHistory)
            history_.removeFirst();
    }

    if (!running_.load(std::memory_order_acquire))
        return;

    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(worker_mutex_);
        if (!running_.load(std::memory_order_acquire))
            return;
        if (pending_.size() >= kMaxQueueSize) {
            pending_.pop_front();
            const uint64_t dropped = dropped_writes_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (dropped == 1 || (dropped % 1000) == 0) {
                LOG_WARN(kLtLogTag,
                         QStringLiteral("Latency persistence queue full; dropped %1 oldest record(s)").arg(dropped));
            }
        }
        const bool was_empty = pending_.empty();
        pending_.push_back(QueuedWrite{std::move(entry), ++next_seq_});
        notify = was_empty || pending_.size() >= kBatchSize;
    }
    if (notify)
        worker_cv_.notify_one();
}

void LatencyTracker::begin(const QString& tracking_id) {
    QMutexLocker lock(&mutex_);
    InFlight f;
    f.total.start();
    f.stage.start();
    in_flight_.insert(tracking_id, f);
}

void LatencyTracker::mark_validation_done(const QString& tracking_id) {
    QMutexLocker lock(&mutex_);
    auto it = in_flight_.find(tracking_id);
    if (it == in_flight_.end())
        return;
    it->validation_ms = static_cast<double>(it->stage.restart());
}

void LatencyTracker::mark_broker_request_sent(const QString& tracking_id) {
    QMutexLocker lock(&mutex_);
    auto it = in_flight_.find(tracking_id);
    if (it == in_flight_.end())
        return;
    it->stage.restart();
}

void LatencyTracker::mark_broker_response_received(const QString& tracking_id) {
    QMutexLocker lock(&mutex_);
    auto it = in_flight_.find(tracking_id);
    if (it == in_flight_.end())
        return;
    it->broker_rtt_ms = static_cast<double>(it->stage.restart());
}

void LatencyTracker::mark_complete(const QString& tracking_id, const QString& order_id, const QString& account_id,
                                   const QString& broker, const QString& symbol, const QString& order_type,
                                   const QString& status, const QString& error, RecordType record_type) {
    OrderLatency entry;
    {
        QMutexLocker lock(&mutex_);
        auto it = in_flight_.find(tracking_id);
        if (it == in_flight_.end()) {
            LOG_WARN(kLtLogTag, QStringLiteral("mark_complete for unknown tracking_id: %1").arg(tracking_id));
            return;
        }

        entry.order_id = order_id;
        entry.account_id = account_id;
        entry.broker = broker;
        entry.symbol = symbol;
        entry.order_type = order_type;
        entry.record_type = record_type;
        entry.validation_ms = it->validation_ms;
        entry.broker_rtt_ms = it->broker_rtt_ms;
        entry.response_ms = static_cast<double>(it->stage.elapsed());
        entry.total_ms = static_cast<double>(it->total.elapsed());
        entry.status = status;
        entry.error = error;
        entry.timestamp = QDateTime::currentDateTime();

        in_flight_.erase(it);
    }
    append_and_enqueue(std::move(entry));
}

void LatencyTracker::record_entry(const OrderLatency& entry) {
    append_and_enqueue(entry);
}

QVector<LatencyTracker::OrderLatency> LatencyTracker::get_history(const QString& account_id, int limit) const {
    QMutexLocker lock(&mutex_);
    QVector<OrderLatency> out;
    if (limit <= 0)
        return out;

    for (int i = history_.size() - 1; i >= 0 && out.size() < limit; --i) {
        const OrderLatency& e = history_.at(i);
        if (!account_id.isEmpty() && e.account_id != account_id)
            continue;
        out.append(e);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

LatencyTracker::LatencyStats LatencyTracker::get_stats(const QString& broker, int last_n_hours) const {
    QMutexLocker lock(&mutex_);
    LatencyStats stats;

    const QDateTime cutoff =
        (last_n_hours > 0) ? QDateTime::currentDateTime().addSecs(-qint64(last_n_hours) * 3600) : QDateTime();

    QVector<double> rtts;
    double sum_rtt = 0;
    double sum_total = 0;

    for (const OrderLatency& e : history_) {
        if (e.record_type == RecordType::Data)
            continue;
        if (!broker.isEmpty() && e.broker != broker)
            continue;
        if (cutoff.isValid() && e.timestamp < cutoff)
            continue;

        ++stats.total_orders;
        if (e.status == QStringLiteral("FAILED"))
            ++stats.failed_orders;

        rtts.append(e.broker_rtt_ms);
        sum_rtt += e.broker_rtt_ms;
        sum_total += e.total_ms;
    }

    if (stats.total_orders == 0)
        return stats;

    stats.avg_rtt_ms = sum_rtt / stats.total_orders;
    stats.avg_total_ms = sum_total / stats.total_orders;

    std::sort(rtts.begin(), rtts.end());
    auto percentile = [&rtts](double p) -> double {
        if (rtts.isEmpty())
            return 0;
        int idx = static_cast<int>(std::ceil(p / 100.0 * rtts.size())) - 1;
        if (idx < 0)
            idx = 0;
        if (idx >= rtts.size())
            idx = rtts.size() - 1;
        return rtts.at(idx);
    };
    stats.p50_rtt_ms = percentile(50);
    stats.p95_rtt_ms = percentile(95);
    stats.p99_rtt_ms = percentile(99);

    return stats;
}

} // namespace fincept::trading

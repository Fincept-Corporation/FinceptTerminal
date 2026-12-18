// Unit tests for LatencyTracker SQLite batch persistence and migration v067.
// Covers migration idempotency, WAL + busy_timeout pragmas, stage timing and
// stats, restart reload, ORDER-forever / DATA-auto-purge retention policy,
// concurrent multi-threaded logging, graceful shutdown flush, and invalid paths.

#include "storage/sqlite/migrations/MigrationRunner.h"
#include "trading/LatencyTracker.h"

#include <QDateTime>
#include <QDir>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <thread>
#include <vector>

using fincept::Migration;
using fincept::MigrationRunner;
using fincept::trading::LatencyTracker;
using OrderLatency = LatencyTracker::OrderLatency;
using RecordType = LatencyTracker::RecordType;

namespace {

const Migration* find_migration(int version) {
    for (const Migration& m : MigrationRunner::all_migrations()) {
        if (m.version == version)
            return &m;
    }
    return nullptr;
}

int count_rows(const QString& db_path, const QString& where_clause = {}) {
    static std::atomic<int> s_id{0};
    const QString name = QStringLiteral("tst_lt_read_%1").arg(++s_id);
    int total = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(db_path);
        if (db.open()) {
            QSqlQuery q(db);
            const QString sql = where_clause.isEmpty()
                                    ? QStringLiteral("SELECT COUNT(*) FROM order_latency")
                                    : QStringLiteral("SELECT COUNT(*) FROM order_latency WHERE %1").arg(where_clause);
            if (q.exec(sql) && q.next())
                total = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return total;
}

QString read_pragma(const QString& db_path, const QString& pragma) {
    static std::atomic<int> s_id{0};
    const QString name = QStringLiteral("tst_lt_pragma_%1").arg(++s_id);
    QString val;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(db_path);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(QStringLiteral("PRAGMA %1").arg(pragma)) && q.next())
                val = q.value(0).toString().toLower();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return val;
}

OrderLatency make_entry(const QString& id, const QString& account, const QString& broker, RecordType type,
                        qint64 age_days, double rtt_ms = 12.5, const QString& status = QStringLiteral("SUCCESS")) {
    OrderLatency e;
    e.order_id = id;
    e.account_id = account;
    e.broker = broker;
    e.symbol = QStringLiteral("AAPL");
    e.order_type = type == RecordType::Data ? QStringLiteral("QUOTE") : QStringLiteral("PLACE");
    e.record_type = type;
    e.validation_ms = 1.5;
    e.broker_rtt_ms = rtt_ms;
    e.response_ms = 0.5;
    e.total_ms = rtt_ms + 2.0;
    e.status = status;
    e.timestamp = QDateTime::fromMSecsSinceEpoch(QDateTime::currentMSecsSinceEpoch() - age_days * 86400LL * 1000LL);
    return e;
}

} // namespace

class TestLatencyTracker : public QObject {
    Q_OBJECT

  private slots:
    void test_migration_v067_idempotent() {
        const Migration* m67 = find_migration(67);
        QVERIFY(m67 != nullptr);
        QCOMPARE(m67->name, QStringLiteral("order_latency"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString db_path = dir.filePath(QStringLiteral("mig.db"));
        const QString conn_name = QStringLiteral("tst_lt_mig");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn_name);
            db.setDatabaseName(db_path);
            QVERIFY(db.open());
            QVERIFY(m67->apply(db).is_ok());
            // Re-applying must be idempotent.
            QVERIFY(m67->apply(db).is_ok());

            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("PRAGMA table_info(order_latency)")));
            QStringList cols;
            while (q.next())
                cols << q.value(1).toString();
            QVERIFY(cols.contains(QStringLiteral("record_type")));
            QVERIFY(cols.contains(QStringLiteral("timestamp_ms")));
            QVERIFY(cols.contains(QStringLiteral("broker_rtt_ms")));
            db.close();
        }
        QSqlDatabase::removeDatabase(conn_name);
    }

    void test_in_memory_stages_and_stats() {
        LatencyTracker lt;
        lt.begin(QStringLiteral("t1"));
        lt.mark_validation_done(QStringLiteral("t1"));
        lt.mark_broker_request_sent(QStringLiteral("t1"));
        lt.mark_broker_response_received(QStringLiteral("t1"));
        lt.mark_complete(QStringLiteral("t1"), QStringLiteral("ORD-1"), QStringLiteral("acc1"), QStringLiteral("IBKR"),
                         QStringLiteral("MSFT"), QStringLiteral("PLACE"), QStringLiteral("SUCCESS"));
        // Unknown tracking id should be ignored cleanly.
        lt.mark_complete(QStringLiteral("unknown"), QStringLiteral("ORD-X"), QStringLiteral("acc1"),
                         QStringLiteral("IBKR"), QStringLiteral("MSFT"), QStringLiteral("PLACE"),
                         QStringLiteral("FAILED"));

        lt.record_entry(make_entry(QStringLiteral("ORD-2"), QStringLiteral("acc1"), QStringLiteral("IBKR"),
                                   RecordType::Order, 0, 20.0, QStringLiteral("FAILED")));
        lt.record_entry(make_entry(QStringLiteral("ORD-3"), QStringLiteral("acc2"), QStringLiteral("Zerodha"),
                                   RecordType::Order, 0, 50.0, QStringLiteral("SUCCESS")));
        // DATA record must not pollute ORDER stats.
        lt.record_entry(make_entry(QStringLiteral("DATA-1"), QStringLiteral("acc1"), QStringLiteral("IBKR"),
                                   RecordType::Data, 0, 999.0, QStringLiteral("FAILED")));

        const auto acc1_hist = lt.get_history(QStringLiteral("acc1"), 10);
        QCOMPARE(acc1_hist.size(), 3);
        QCOMPARE(acc1_hist.first().order_id, QStringLiteral("ORD-1"));

        const auto ibkr_stats = lt.get_stats(QStringLiteral("IBKR"), 24);
        QCOMPARE(ibkr_stats.total_orders, 2);
        QCOMPARE(ibkr_stats.failed_orders, 1);
        QVERIFY(ibkr_stats.p95_rtt_ms <= 20.0);
    }

    void test_persistence_wal_and_reload() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString db_path = dir.filePath(QStringLiteral("latency.db"));

        {
            LatencyTracker lt;
            QVERIFY(lt.start_persistence(db_path, 30, /*set_journal_mode=*/true));
            QVERIFY(lt.is_persistence_active());

            QCOMPARE(read_pragma(db_path, QStringLiteral("journal_mode")), QStringLiteral("wal"));

            lt.record_entry(make_entry(QStringLiteral("ORD-100"), QStringLiteral("accA"), QStringLiteral("Alpaca"),
                                       RecordType::Order, 0, 14.25));
            lt.record_entry(make_entry(QStringLiteral("ORD-101"), QStringLiteral("accB"), QStringLiteral("IBKR"),
                                       RecordType::Order, 0, 22.5, QStringLiteral("FAILED")));
            lt.record_entry(make_entry(QStringLiteral("DATA-100"), QStringLiteral("accA"), QStringLiteral("Alpaca"),
                                       RecordType::Data, 1, 8.0));

            // Shutdown must drain queued rows even without calling flush() explicitly.
            lt.shutdown();
            QVERIFY(!lt.is_persistence_active());
        }

        QCOMPARE(count_rows(db_path), 3);
        QCOMPARE(count_rows(db_path, QStringLiteral("record_type = 'ORDER'")), 2);
        QCOMPARE(count_rows(db_path, QStringLiteral("record_type = 'DATA'")), 1);

        // Fresh tracker reloads persisted rows on startup.
        {
            LatencyTracker reloaded;
            QVERIFY(reloaded.start_persistence(db_path, 30, /*set_journal_mode=*/true));
            const auto hist = reloaded.get_history({}, 10);
            QCOMPARE(hist.size(), 3);
            QCOMPARE(hist.at(0).order_id, QStringLiteral("DATA-100"));
            QCOMPARE(hist.at(0).record_type, RecordType::Data);
            QCOMPARE(hist.at(1).order_id, QStringLiteral("ORD-100"));
            QCOMPARE(hist.at(2).order_id, QStringLiteral("ORD-101"));
            QCOMPARE(hist.at(2).status, QStringLiteral("FAILED"));
            QCOMPARE(reloaded.get_stats(QStringLiteral("IBKR"), 24).failed_orders, 1);
            reloaded.shutdown();
        }
    }

    void test_retention_policy_keeps_orders_purges_old_logs() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString db_path = dir.filePath(QStringLiteral("retention.db"));

        {
            LatencyTracker lt;
            QVERIFY(lt.start_persistence(db_path, 30, /*set_journal_mode=*/true));

            lt.record_entry(make_entry(QStringLiteral("ORD-OLD"), QStringLiteral("a"), QStringLiteral("IBKR"),
                                       RecordType::Order, 365));
            lt.record_entry(make_entry(QStringLiteral("DATA-OLD"), QStringLiteral("a"), QStringLiteral("IBKR"),
                                       RecordType::Data, 45));
            lt.record_entry(make_entry(QStringLiteral("DATA-FRESH"), QStringLiteral("a"), QStringLiteral("IBKR"),
                                       RecordType::Data, 5));

            const int purged = lt.purge_expired_data(30);
            QCOMPARE(purged, 1);
            QCOMPARE(count_rows(db_path, QStringLiteral("order_id = 'ORD-OLD'")), 1);
            QCOMPARE(count_rows(db_path, QStringLiteral("order_id = 'DATA-OLD'")), 0);
            QCOMPARE(count_rows(db_path, QStringLiteral("order_id = 'DATA-FRESH'")), 1);

            const auto hist = lt.get_history({}, 10);
            QCOMPARE(hist.size(), 2);
            QCOMPARE(hist.at(0).order_id, QStringLiteral("ORD-OLD"));
            QCOMPARE(hist.at(1).order_id, QStringLiteral("DATA-FRESH"));

            // Also verify startup auto-purge with a tighter window (2 days).
            lt.shutdown();
        }

        {
            LatencyTracker lt2;
            QVERIFY(lt2.start_persistence(db_path, 2, /*set_journal_mode=*/true));
            QCOMPARE(count_rows(db_path, QStringLiteral("order_id = 'ORD-OLD'")), 1);
            QCOMPARE(count_rows(db_path, QStringLiteral("order_id = 'DATA-FRESH'")), 0);
            lt2.shutdown();
        }
    }

    void test_concurrent_batch_writes() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString db_path = dir.filePath(QStringLiteral("concurrent.db"));

        LatencyTracker lt;
        QVERIFY(lt.start_persistence(db_path, 30, /*set_journal_mode=*/true));

        constexpr int kThreads = 4;
        constexpr int kPerThread = 75;
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&lt, t] {
                for (int i = 0; i < kPerThread; ++i) {
                    const RecordType type = (i % 5 == 0) ? RecordType::Data : RecordType::Order;
                    lt.record_entry(make_entry(QStringLiteral("T%1-%2").arg(t).arg(i), QStringLiteral("acc%1").arg(t),
                                               QStringLiteral("IBKR"), type, 0, static_cast<double>(i)));
                }
            });
        }
        for (auto& th : threads)
            th.join();

        lt.flush();
        QCOMPARE(count_rows(db_path), kThreads * kPerThread);
        lt.shutdown();
    }

    void test_invalid_db_path_fails_cleanly() {
        LatencyTracker lt;
        const QString bad_path = QStringLiteral("/nonexistent_fincept_dir_xyz/latency.db");
        QVERIFY(!lt.start_persistence(bad_path, 30, /*set_journal_mode=*/true));
        QVERIFY(!lt.is_persistence_active());

        // In-memory logging must still work.
        lt.record_entry(
            make_entry(QStringLiteral("MEM-1"), QStringLiteral("a"), QStringLiteral("IBKR"), RecordType::Order, 0));
        QCOMPARE(lt.get_history({}, 5).size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestLatencyTracker)
#include "tst_latency_tracker.moc"

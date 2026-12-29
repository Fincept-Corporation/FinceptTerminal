// PythonRunLanes: long Python runs leave one slot to the short ones, the limit of the pool is
// never passed, and each lane is first come, first served.

#include "python/PythonRunLanes.h"

#include <QRandomGenerator>
#include <QTest>

using fincept::python::known_long_run;
using fincept::python::RunLanes;

namespace {

using Lanes = RunLanes<QString>;

/// Starts everything that may start on a pool with `running` / `running_long` busy slots.
QStringList start_all(Lanes& lanes, const QStringList& long_ones, int running, int running_long, int max_running) {
    QStringList started;
    while (const auto next = lanes.take(running, running_long, max_running)) {
        started << *next;
        ++running;
        if (long_ones.contains(*next))
            ++running_long;
    }
    return started;
}

} // namespace

class TstPythonRunLanes : public QObject {
    Q_OBJECT

  private slots:
    void long_runs_leave_one_slot();
    void a_short_run_passes_long_ones_that_must_wait();
    void the_older_request_goes_first_when_both_may_start();
    void long_runs_are_not_starved_by_short_ones();
    void a_full_pool_starts_nothing();
    void one_slot_is_shared_by_both_lanes();
    void cancelled_requests_are_taken_out_in_order();
    void clear_empties_both_lanes();
    void random_traffic_keeps_every_promise();
    void which_commands_are_long_data();
    void which_commands_are_long();
};

void TstPythonRunLanes::long_runs_leave_one_slot() {
    Lanes lanes;
    for (const char* name : {"train", "backtest", "optimise"})
        lanes.add(QString::fromLatin1(name), true);
    QCOMPARE(start_all(lanes, {"train", "backtest", "optimise"}, 0, 0, 3), QStringList({"train", "backtest"}));
    QCOMPARE(lanes.waiting(), 1);
    QCOMPARE(lanes.waiting_long(), 1);
    // One of the two ends: the third may go.
    QCOMPARE(start_all(lanes, {"optimise"}, 1, 1, 3), QStringList({"optimise"}));
    QVERIFY(lanes.is_empty());
}

void TstPythonRunLanes::a_short_run_passes_long_ones_that_must_wait() {
    Lanes lanes;
    lanes.add(QStringLiteral("long 3"), true);
    lanes.add(QStringLiteral("long 4"), true);
    lanes.add(QStringLiteral("e-mail"), false);
    QCOMPARE(start_all(lanes, {}, 2, 2, 3), QStringList({"e-mail"}));
    QCOMPARE(lanes.waiting_long(), 2);
}

void TstPythonRunLanes::the_older_request_goes_first_when_both_may_start() {
    Lanes lanes;
    lanes.add(QStringLiteral("long"), true);
    lanes.add(QStringLiteral("short 1"), false);
    lanes.add(QStringLiteral("short 2"), false);
    QCOMPARE(start_all(lanes, {"long"}, 0, 0, 3), QStringList({"long", "short 1", "short 2"}));

    lanes.add(QStringLiteral("short 3"), false);
    lanes.add(QStringLiteral("long 2"), true);
    QCOMPARE(start_all(lanes, {"long 2"}, 1, 0, 3), QStringList({"short 3", "long 2"}));
}

void TstPythonRunLanes::long_runs_are_not_starved_by_short_ones() {
    Lanes lanes;
    lanes.add(QStringLiteral("long"), true);
    for (int i = 0; i < 20; ++i)
        lanes.add(QStringLiteral("short %1").arg(i), false);
    QCOMPARE(lanes.take(2, 0, 3).value_or(QString()), QStringLiteral("long"));
}

void TstPythonRunLanes::a_full_pool_starts_nothing() {
    Lanes lanes;
    lanes.add(QStringLiteral("short"), false);
    lanes.add(QStringLiteral("long"), true);
    QVERIFY(!lanes.take(3, 0, 3));
    QVERIFY(!lanes.take(4, 3, 3)); // the limit was lowered meanwhile
    QCOMPARE(lanes.waiting(), 2);
}

void TstPythonRunLanes::one_slot_is_shared_by_both_lanes() {
    Lanes lanes;
    lanes.add(QStringLiteral("long"), true);
    lanes.add(QStringLiteral("short"), false);
    QCOMPARE(lanes.take(0, 0, 1).value_or(QString()), QStringLiteral("long"));
    QVERIFY(!lanes.take(1, 1, 1));
    QCOMPARE(lanes.take(0, 0, 1).value_or(QString()), QStringLiteral("short"));
}

void TstPythonRunLanes::cancelled_requests_are_taken_out_in_order() {
    Lanes lanes;
    lanes.add(QStringLiteral("a"), true);
    lanes.add(QStringLiteral("b x"), false);
    lanes.add(QStringLiteral("c x"), true);
    lanes.add(QStringLiteral("d"), false);
    lanes.add(QStringLiteral("e x"), false);
    const auto gone = lanes.take_if([](const QString& r) { return r.endsWith(QLatin1Char('x')); });
    QCOMPARE(gone, QList<QString>({"b x", "c x", "e x"}));
    QCOMPARE(start_all(lanes, {"a"}, 0, 0, 3), QStringList({"a", "d"}));
    QVERIFY(lanes.take_if([](const QString&) { return true; }).isEmpty());
}

void TstPythonRunLanes::clear_empties_both_lanes() {
    Lanes lanes;
    lanes.add(QStringLiteral("a"), true);
    lanes.add(QStringLiteral("b"), false);
    lanes.clear();
    QVERIFY(lanes.is_empty());
    QCOMPARE(lanes.waiting(), 0);
    QVERIFY(!lanes.take(0, 0, 3));
}

void TstPythonRunLanes::random_traffic_keeps_every_promise() {
    struct Job {
        int id = 0;
        bool is_long = false;
    };
    for (quint32 seed = 1; seed <= 200; ++seed) {
        QRandomGenerator rng(seed);
        const int max_running = 1 + static_cast<int>(rng.bounded(4));
        RunLanes<Job> lanes;
        QList<Job> running;
        int next_id = 0;
        int last_started[2] = {-1, -1};
        const auto running_long = [&running]() {
            return static_cast<int>(
                std::count_if(running.cbegin(), running.cend(), [](const Job& j) { return j.is_long; }));
        };
        for (int step = 0; step < 300; ++step) {
            const quint32 what = rng.bounded(3);
            if (what < 2) {
                const bool is_long = rng.bounded(2) == 0;
                lanes.add(Job{next_id++, is_long}, is_long);
            } else if (!running.isEmpty()) {
                running.removeAt(rng.bounded(static_cast<int>(running.size())));
            }
            while (const auto job = lanes.take(static_cast<int>(running.size()), running_long(), max_running)) {
                QVERIFY(job->id > last_started[job->is_long ? 1 : 0]); // first come, first served in its lane
                last_started[job->is_long ? 1 : 0] = job->id;
                running.append(*job);
            }
            QVERIFY(running.size() <= max_running);
            if (max_running > 1)
                QVERIFY(running_long() <= max_running - 1);
            // A free slot next to a waiting short run does not exist.
            QVERIFY(running.size() == max_running || lanes.waiting() == lanes.waiting_long());
        }
    }
}

void TstPythonRunLanes::which_commands_are_long_data() {
    QTest::addColumn<QString>("script");
    QTest::addColumn<QStringList>("args");
    QTest::addColumn<bool>("is_long");

    const QString vbt = QStringLiteral("Analytics/backtesting/vectorbt/vectorbt_provider.py");
    QTest::newRow("backtest") << vbt << QStringList{"run_backtest", "--stdin"} << true;
    QTest::newRow("optimise") << vbt << QStringList{"optimize", "--stdin"} << true;
    QTest::newRow("walk forward") << vbt << QStringList{"walk_forward", "--stdin"} << true;
    QTest::newRow("sweep") << vbt << QStringList{"indicator_param_sweep", "--stdin"} << true;
    QTest::newRow("one indicator") << vbt << QStringList{"calculate_indicator", "--stdin"} << false;
    QTest::newRow("strategy list") << vbt << QStringList{"get_strategies", "{}"} << false;
    QTest::newRow("capabilities") << vbt << QStringList{"get_capabilities", "{}"} << false;

    QTest::newRow("RL training") << "ai_quant_lab/qlib_rl.py" << QStringList{"train", "{}"} << true;
    QTest::newRow("model training") << "ai_quant_lab/qlib_service.py" << QStringList{"train_model", "{}"} << true;
    QTest::newRow("retrain") << "ai_quant_lab/qlib_rolling_retraining.py" << QStringList{"retrain", "{}"} << true;
    QTest::newRow("data set") << "ai_quant_lab/qlib_rolling_retraining.py" << QStringList{"build_dataset", "{}"}
                              << true;
    QTest::newRow("one observation") << "ai_quant_lab/qlib_online_learning.py" << QStringList{"train", "{}"} << false;
    QTest::newRow("model list") << "ai_quant_lab/qlib_service.py" << QStringList{"list_models"} << false;
    QTest::newRow("live order book") << "ai_quant_lab/qlib_high_frequency.py" << QStringList{"analyze", "{}"} << false;

    QTest::newRow("agent task") << "agents/deepagents/cli.py" << QStringList{"execute_task", "--stdin"} << true;
    QTest::newRow("agent without command") << "agents/finagent_core/main.py" << QStringList{} << true;
    QTest::newRow("agent status") << "agents/deepagents/cli.py" << QStringList{"check_status"} << false;
    QTest::newRow("agent list") << "agents/deepagents/cli.py" << QStringList{"list_capabilities"} << false;
    QTest::newRow("agent server status") << "agents/rdagents/cli.py" << QStringList{"mcp_status"} << false;

    QTest::newRow("image index") << "vision_quant/setup_index.py" << QStringList{"build", "{}"} << true;
    QTest::newRow("image index status") << "vision_quant/setup_index.py" << QStringList{"status", "{}"} << false;

    // The names mean nothing elsewhere.
    QTest::newRow("screener") << "screener_data.py" << QStringList{"custom", "-"} << false;
    QTest::newRow("a data script") << "fred_data.py" << QStringList{"train"} << false;
    QTest::newRow("e-mail") << "notify_smtp.py" << QStringList{} << false;
}

void TstPythonRunLanes::which_commands_are_long() {
    QFETCH(QString, script);
    QFETCH(QStringList, args);
    QFETCH(bool, is_long);
    QCOMPARE(known_long_run(script, args), is_long);
}

QTEST_APPLESS_MAIN(TstPythonRunLanes)
#include "tst_python_run_lanes.moc"

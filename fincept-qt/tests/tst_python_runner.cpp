// PythonRunner with real processes. The test's own executable plays the interpreter (it re-runs
// itself with FINCEPT_FAKE_PYTHON set), so no Python is needed: a "script" waits for the gate
// file it is given and prints when it ran. tests/runner_stubs replaces the Python setup, the
// credential store, the yfinance daemon and the usage reporter.
//
// What must hold: three processes at most, long runs at most two of them, first come, first
// served in each lane, a waiting request can be cancelled, and every end frees its slot.

#include "core/process/ProcessTree.h"
#include "python/PythonRunner.h"
#include "python/PythonSetupManager.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>

using fincept::python::PythonResult;
using fincept::python::PythonRunner;
using fincept::python::PythonSetupManager;

namespace {

const QString kLongScript = QStringLiteral("ai_quant_lab/qlib_rl.py"); // "train" is a known long command
const QString kShortScript = QStringLiteral("notify_smtp.py");
const QString kNumpy1Script = QStringLiteral("Analytics/backtesting/vectorbt/vectorbt_provider.py");

int fake_python(int argc, char** argv) {
    const QCoreApplication app(argc, argv);
    const qint64 from = QDateTime::currentMSecsSinceEpoch();
    for (const QString& arg : QCoreApplication::arguments()) {
        if (!arg.startsWith(QLatin1String("gate=")))
            continue;
        for (int i = 0; i < 6000 && !QFile::exists(arg.mid(5)); ++i)
            QThread::msleep(10);
    }
    const QJsonObject out{{"from", from}, {"to", QDateTime::currentMSecsSinceEpoch()}};
    std::printf("%s\n", QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
    return 0;
}

struct Finished {
    QString name;
    bool ok = false;
    QString error;
    qint64 from = 0;
    qint64 to = 0;
    bool is_long = false;
};

/// The most of `runs` that were at work at the same moment.
int most_at_once(const QList<Finished>& runs) {
    int most = 0;
    for (const Finished& at : runs)
        most = std::max(most, static_cast<int>(std::count_if(runs.cbegin(), runs.cend(), [&at](const Finished& r) {
                            return r.from <= at.from && at.from < r.to;
                        })));
    return most;
}

} // namespace

class TstPythonRunner : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();

    void long_runs_leave_a_slot_to_short_ones();
    void short_runs_go_first_come_first_served();
    void a_burst_never_passes_the_limits();
    void a_waiting_request_is_cancelled_without_being_started();
    void the_budget_or_the_caller_can_say_a_run_is_long();
    void code_waits_as_a_short_run();
    void an_interpreter_that_does_not_start_frees_the_slot();
    void runs_wait_while_a_repair_has_the_environments();
    void without_an_interpreter_requests_are_answered_at_once();
    void a_run_stopped_by_a_repair_says_so();
    void shutdown_drops_what_waits(); // last: nothing runs after it

  private:
    PythonRunner& runner() { return PythonRunner::instance(); }
    QString gate(const QString& name) const { return gates_.filePath(name); }
    void open(const QString& name) const {
        QFile f(gate(name));
        QVERIFY(f.open(QIODevice::WriteOnly));
    }
    /// Starts a run that ends once `gate_name` is open (empty = at once).
    void start(const QString& name, bool is_long, const QString& gate_name = {},
               const PythonRunner::RunOptions& opts = {}) {
        QStringList args{is_long ? QStringLiteral("train") : QStringLiteral("send")};
        if (!gate_name.isEmpty())
            args << QStringLiteral("gate=") + gate(gate_name);
        runner().run_with_options(is_long ? kLongScript : kShortScript, args, opts,
                                  [this, name, is_long](const PythonResult& r) { note(name, is_long, r); });
    }
    void note(const QString& name, bool is_long, const PythonResult& r) {
        const QJsonObject o = QJsonDocument::fromJson(r.output.toUtf8()).object();
        finished_.append({name, r.success, r.error, o.value("from").toInteger(), o.value("to").toInteger(), is_long});
    }
    QStringList names() const {
        QStringList out;
        for (const Finished& f : finished_)
            out << f.name;
        return out;
    }

    QTemporaryDir gates_;
    QList<Finished> finished_;
};

void TstPythonRunner::initTestCase() {
    QVERIFY(gates_.isValid());
    QDir::setCurrent(QStringLiteral(FINCEPT_SOURCE_DIR)); // scripts/, should the build folder be elsewhere
    const QString broken = gates_.filePath(QStringLiteral("broken_python"));
    QFile f(broken);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("this is not a program");
    f.close();
    PythonSetupManager::instance().broken_interpreter = broken;
    QVERIFY(runner().is_available());
    QVERIFY2(QFile::exists(runner().scripts_dir() + QLatin1Char('/') + kLongScript),
             qPrintable(runner().scripts_dir()));
}

void TstPythonRunner::init() {
    QTRY_COMPARE_WITH_TIMEOUT(runner().pending_count(), 0, 60000);
    finished_.clear();
    for (const QString& g : QDir(gates_.path()).entryList({QStringLiteral("g_*")}))
        QFile::remove(gates_.filePath(g));
}

void TstPythonRunner::long_runs_leave_a_slot_to_short_ones() {
    QSignalSpy changed(&runner(), &PythonRunner::queue_changed);
    start("A", true, "g_a");
    start("B", true, "g_b");
    start("C", true, "g_c");
    PythonRunner::QueueState s = runner().queue_state();
    QCOMPARE(s.running, 2);
    QCOMPARE(s.running_long, 2);
    QCOMPARE(s.waiting, 1);
    QCOMPARE(s.waiting_long, 1);
    QCOMPARE(s.max_running, 3);
    QCOMPARE(runner().pending_count(), 3);
    QCOMPARE(changed.count(), 3);

    start("mail", false);
    QCOMPARE(runner().queue_state().running, 3);
    QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"mail"}), 60000); // while A and B are still at work
    start("order", false);
    QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"mail", "order"}), 60000);
    s = runner().queue_state();
    QCOMPARE(s.running, 2);
    QCOMPARE(s.waiting_long, 1);

    open("g_a");
    QTRY_COMPARE_WITH_TIMEOUT(runner().queue_state().waiting, 0, 60000); // C has A's slot
    open("g_b");
    open("g_c");
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 5, 60000);
    for (const Finished& f : std::as_const(finished_))
        QVERIFY2(f.ok, qPrintable(f.name + ": " + f.error));
    s = runner().queue_state();
    QCOMPARE(s.running + s.running_long + s.waiting + s.waiting_long, 0);
    QCOMPARE(runner().pending_count(), 0);
}

void TstPythonRunner::short_runs_go_first_come_first_served() {
    start("A", true, "g_a");
    start("B", true, "g_b");
    start("first", false, "g_first");
    for (int i = 1; i <= 4; ++i) {
        start(QStringLiteral("long %1").arg(i), true);
        start(QStringLiteral("short %1").arg(i), false);
    }
    QCOMPARE(runner().queue_state().waiting, 8);
    open("g_first");
    QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"first", "short 1", "short 2", "short 3", "short 4"}), 60000);
    QCOMPARE(runner().queue_state().waiting_long, 4);
    open("g_a");
    open("g_b");
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 11, 60000);
}

void TstPythonRunner::a_burst_never_passes_the_limits() {
    for (int i = 0; i < 8; ++i) {
        start(QStringLiteral("long %1").arg(i), true);
        start(QStringLiteral("short %1").arg(i), false);
        QVERIFY(runner().queue_state().running <= 3);
        QVERIFY(runner().queue_state().running_long <= 2);
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 16, 120000);
    QVERIFY(most_at_once(finished_) <= 3);
    QList<Finished> long_ones = finished_;
    long_ones.removeIf([](const Finished& f) { return !f.is_long; });
    QCOMPARE(long_ones.size(), 8);
    QVERIFY(most_at_once(long_ones) <= 2);
}

void TstPythonRunner::a_waiting_request_is_cancelled_without_being_started() {
    start("A", true, "g_a");
    start("B", true, "g_b");
    PythonRunner::RunOptions opts;
    opts.cancel_token = std::make_shared<std::atomic<bool>>(false);
    start("C", true, {}, opts);
    QCOMPARE(runner().queue_state().waiting, 1);
    opts.cancel_token->store(true);
    // Nothing else happens in the runner: A and B go on for as long as they like.
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 1, 10000);
    QCOMPARE(finished_.first().name, QStringLiteral("C"));
    QVERIFY(!finished_.first().ok);
    QCOMPARE(finished_.first().error, QStringLiteral("Cancelled"));
    QCOMPARE(finished_.first().from, qint64(0));
    QCOMPARE(runner().queue_state().waiting, 0);
    QCOMPARE(runner().queue_state().running_long, 2);
    open("g_a");
    open("g_b");
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 3, 60000);
}

void TstPythonRunner::the_budget_or_the_caller_can_say_a_run_is_long() {
    using Length = PythonRunner::RunLength;
    const auto counts_as_long = [this](bool long_command, int timeout_ms, Length length) {
        PythonRunner::RunOptions opts;
        opts.timeout_ms = timeout_ms;
        opts.length = length;
        const QString g = QStringLiteral("g_%1").arg(finished_.size());
        const qsizetype before = finished_.size();
        start("x", long_command, g, opts);
        const bool is_long = runner().queue_state().running_long == 1;
        open(g);
        const bool ended = QTest::qWaitFor([this, before]() { return finished_.size() > before; }, 60000) &&
                           QTest::qWaitFor([this]() { return runner().pending_count() == 0; }, 60000);
        return ended ? static_cast<int>(is_long) : -1;
    };
    constexpr int kScript = PythonRunner::kTimeoutFromScript;
    QCOMPARE(counts_as_long(false, kScript, Length::Auto), 0);
    QCOMPARE(counts_as_long(true, kScript, Length::Auto), 1);
    QCOMPARE(counts_as_long(false, 5 * 60'000, Length::Auto), 0);
    QCOMPARE(counts_as_long(false, 15 * 60'000, Length::Auto), 1);
    QCOMPARE(counts_as_long(false, 0, Length::Auto), 1);     // no limit at all
    QCOMPARE(counts_as_long(true, 60'000, Length::Auto), 0); // the caller stops it after a minute
    QCOMPARE(counts_as_long(false, kScript, Length::Long), 1);
    QCOMPARE(counts_as_long(true, kScript, Length::Short), 0);
}

void TstPythonRunner::code_waits_as_a_short_run() {
    start("A", true, "g_a");
    start("B", true, "g_b");
    runner().run_code(QStringLiteral("print(1)"), [this](const PythonResult& r) { note("code", false, r); });
    QCOMPARE(runner().queue_state().running, 3);
    QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList({"code"}), 60000);
    QVERIFY(finished_.first().ok);
    open("g_a");
    open("g_b");
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 3, 60000);
}

void TstPythonRunner::an_interpreter_that_does_not_start_frees_the_slot() {
    for (int i = 0; i < 5; ++i) {
        runner().run(kNumpy1Script, {QStringLiteral("get_strategies")},
                     [this](const PythonResult& r) { note("broken", false, r); });
    }
    start("works", false);
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 6, 60000);
    QCOMPARE(finished_.last().name, QStringLiteral("works"));
    QVERIFY(finished_.last().ok);
    QVERIFY(!finished_.first().ok);
    QVERIFY(!finished_.first().error.isEmpty());
    QCOMPARE(runner().pending_count(), 0);
}

void TstPythonRunner::runs_wait_while_a_repair_has_the_environments() {
    auto& setup = PythonSetupManager::instance();
    start("before", false, "g_before");
    setup.repairing = true;
    start("held", false);
    QTest::qWait(1500);
    QVERIFY(finished_.isEmpty());
    QCOMPARE(runner().queue_state().waiting, 1);
    open("g_before"); // what runs already goes on to its end, and its slot stays empty
    QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList{"before"}, 60000);
    QCOMPARE(runner().queue_state().waiting, 1);
    setup.repairing = false;
    QTRY_COMPARE_WITH_TIMEOUT(names(), (QStringList{"before", "held"}), 60000);
    QVERIFY(finished_.last().ok);
}

void TstPythonRunner::without_an_interpreter_requests_are_answered_at_once() {
    auto& setup = PythonSetupManager::instance();
    const QString own = setup.analytics_interpreter;
    const QString moved = gates_.filePath(QStringLiteral("moved_python"));
    QVERIFY(QFile::copy(own, moved));
    setup.analytics_interpreter = moved;
    emit setup.core_ready();
    QCOMPARE(runner().python_path(), moved);

    setup.repairing = true;
    start("held", false);
    QVERIFY(QFile::remove(moved)); // set aside, and the install begins
    setup.installing = true;
    emit setup.running_changed(true);
    QCOMPARE(names(), QStringList{"held"}); // not left waiting for minutes
    QVERIFY(!finished_[0].ok);
    QVERIFY2(finished_[0].error.contains(QLatin1String("installing")), qPrintable(finished_[0].error));
    QVERIFY(!runner().is_available());

    setup.repairing = setup.installing = false;
    setup.analytics_interpreter = own;
    emit setup.core_ready();
    start("again", false);
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 2, 60000);
    QVERIFY(finished_.last().ok);
}

void TstPythonRunner::a_run_stopped_by_a_repair_says_so() {
    start("stopped", false, "g_never");
    QTRY_COMPARE_WITH_TIMEOUT(runner().queue_state().running, 1, 60000);
    const auto of_ours = []() { return fincept::process::running_from(QCoreApplication::applicationDirPath()); };
    QTRY_COMPARE_WITH_TIMEOUT(of_ours().size(), 1, 60000); // Linux confirms a start a moment later
    const auto programs = of_ours();
    fincept::process::stop_tree(programs.first(), QStringLiteral("for a repair"));
    QTRY_COMPARE_WITH_TIMEOUT(finished_.size(), 1, 60000);
    QVERIFY(!finished_[0].ok);
    QCOMPARE(finished_[0].error, QStringLiteral("for a repair"));
    QTRY_COMPARE_WITH_TIMEOUT(runner().pending_count(), 0, 60000);
}

void TstPythonRunner::shutdown_drops_what_waits() {
    start("A", true, "g_never");
    start("B", true, "g_never");
    start("C", true, "g_never");
    start("D", false, "g_never");
    PythonRunner::shutdown();
    QCOMPARE(runner().pending_count(), 0);
    start("E", false);
    QTest::qWait(300);
    QVERIFY(finished_.isEmpty()); // no callback any more
    QCOMPARE(runner().pending_count(), 0);
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsSet("FINCEPT_FAKE_PYTHON"))
        return fake_python(argc, argv);
    QCoreApplication app(argc, argv);
    qputenv("FINCEPT_FAKE_PYTHON", "1"); // inherited by every process the runner starts
    TstPythonRunner test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_python_runner.moc"

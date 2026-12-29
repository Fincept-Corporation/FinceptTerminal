// src/core/crash/CrashHandler.{h,cpp} against real crashes: the test runs its own executable again, which
// dies on purpose. What it leaves behind has to say what happened, where, and what was logged last.

#include "core/crash/CrashHandler.h"
#include "core/logging/Logger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdlib>
#include <stdexcept>
#include <thread>

#ifdef Q_OS_WIN
#    include <windows.h>
#endif

namespace crash = fincept::crash;

namespace {

constexpr const char kHow[] = "FINCEPT_CRASH_HOW";
constexpr const char kFolder[] = "FINCEPT_CRASH_FOLDER";

int (*volatile g_deeper)(int) = nullptr;
int dig(int depth) {
    volatile char room[4096];
    room[depth % 4096] = static_cast<char>(depth);
    return g_deeper(depth + 1) + room[depth % 4096];
}

/// Addresses nothing is at, read at run time: a compiler that sees such a crash coming refuses it.
volatile quintptr g_nowhere = 0;
volatile int* bad_address(quintptr where) {
    const volatile quintptr address = where;
    return reinterpret_cast<volatile int*>(quintptr(address));
}

#ifdef Q_OS_WIN
/// An exception somebody handles.
void trip() {
    __try {
        *reinterpret_cast<volatile int*>(0x20) = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
#endif

int die(const QByteArray& how, const QString& folder) {
#ifdef Q_OS_WIN
    // No dialog and no report to the system for a crash that is meant.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    crash::install(folder);
    auto& log = fincept::Logger::instance();
    log.set_file(folder + QStringLiteral("/fincept.log"));
    crash::set_log_file(folder + QStringLiteral("/fincept.log"));
    log.set_writer_paused_for_testing(true); // what follows waits in memory
    LOG_INFO("Test", "the last line before the end");
    g_deeper = dig;
    if (how == "read")
        return *bad_address(0x10);
    if (how == "nowhere")
        return reinterpret_cast<int (*)(int)>(quintptr(g_nowhere))(1);
    if (how == "stack")
        return dig(0);
    if (how == "stack of a thread")
        std::thread([]() { dig(0); }).join();
    if (how == "throw")
        throw std::runtime_error("nobody catches this");
    if (how == "throw in a thread")
        std::thread([]() { throw std::runtime_error("nobody catches this"); }).join();
    if (how == "two at once") {
        std::thread other([]() { *bad_address(0x30) = 1; });
        *bad_address(0x30) = 1;
        other.join();
    }
    if (how == "abort")
        std::abort();
    if (how == "fatal") {
        crash::set_reason(QStringLiteral("Qt gave up:\nno platform plugin"));
        std::abort();
    }
#ifdef Q_OS_WIN
    if (how == "heap") {
        void* p = HeapAlloc(GetProcessHeap(), 0, 64);
        HeapFree(GetProcessHeap(), 0, p);
        HeapFree(GetProcessHeap(), 0, p);
        HeapFree(GetProcessHeap(), 0, p);
    }
    if (how == "handled") {
        for (int i = 0; i < 6; ++i)
            trip();
        LOG_INFO("Test", "the session goes on");
        log.set_writer_paused_for_testing(false);
        log.flush();
    }
    if (how == "handled, then a crash") {
        for (int i = 0; i < 6; ++i)
            trip();
        throw std::runtime_error("nobody catches this");
    }
#endif
    return 0;
}

} // namespace

class TestCrashHandler : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    QString log() const {
        QFile f(dir_.filePath(QStringLiteral("fincept.log")));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }
    /// The exit code, or -1 after a crash.
    int run(const char* how) {
        QFile::remove(dir_.filePath(QStringLiteral("fincept.log")));
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QString::fromLatin1(kHow), QString::fromLatin1(how));
        env.insert(QString::fromLatin1(kFolder), dir_.path());
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {});
        if (!child.waitForFinished(60'000)) {
            child.kill();
            child.waitForFinished();
            return -2;
        }
        return child.exitStatus() == QProcess::NormalExit && child.exitCode() < 200 && child.exitCode() >= 0
                   ? child.exitCode()
                   : -1;
    }

  private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        for (int i = 0; i < 9; ++i) { // of earlier times
            QFile f(dir_.filePath(QStringLiteral("crash_2026010%1_000000_1.dmp").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        crash::install(dir_.path());
        QCOMPARE(QDir(dir_.path()).entryList({QStringLiteral("crash_*.dmp")}).size(), 5); // the newest few stay
        QVERIFY(!crash::take_last());
    }

    void a_crash_says_what_and_where() {
        QVERIFY(run("read") < 0);
        const QString text = log();
        QVERIFY2(text.contains(QStringLiteral("the last line before the end")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("[FATAL] [Crash] ")), qPrintable(text));
#ifdef Q_OS_WIN
        QVERIFY2(text.contains(QStringLiteral("Access violation reading 0x10 (0xC0000005) where=tst_crash_handler")),
                 qPrintable(text));
#else
        QVERIFY2(text.contains(QStringLiteral("Segmentation fault at 0x10 (signal ")), qPrintable(text));
#endif
        QVERIFY(text.indexOf(QStringLiteral("the last line")) < text.indexOf(QStringLiteral("[Crash]")));
        static const QRegularExpression calls(
            QStringLiteral("\\] \\[FATAL\\] \\[Crash\\] Calls, innermost first: tst_crash_handler\\S*\\+0x[0-9A-F]+ "
                           "\\S+\\+0x[0-9A-F]+"));
        QVERIFY2(text.contains(calls), qPrintable(text));

        // The next start is told once.
        const auto last = crash::take_last();
        QVERIFY(last);
        QVERIFY(std::abs(last->at.secsTo(QDateTime::currentDateTime())) < 60);
        QVERIFY(!last->what.isEmpty());
        QVERIFY2(last->where.startsWith(QStringLiteral("tst_crash_handler")), qPrintable(last->where));
        QVERIFY(last->where.contains(QStringLiteral("+0x")));
        QVERIFY(QFile::exists(last->note));
#ifdef Q_OS_WIN
        QVERIFY(QFileInfo(last->dump).size() > 10'000);
#endif
        QVERIFY(!crash::take_last());
    }

    void every_way_to_die_leaves_a_note_data() {
        QTest::addColumn<QString>("what");
        QTest::newRow("abort") << "The program called abort()";
        QTest::newRow("fatal") << "Qt gave up: no platform plugin";
        QTest::newRow("throw in a thread") << "Uncaught C++ exception: nobody catches this";
#ifdef Q_OS_WIN
        QTest::newRow("throw") << "Uncaught C++ exception: nobody catches this (0xE06D7363)";
        QTest::newRow("stack") << "Stack overflow (0xC00000FD)";
        QTest::newRow("stack of a thread") << "Stack overflow (0xC00000FD)";
        QTest::newRow("nowhere") << "Access violation executing 0x0 (0xC0000005)";
        QTest::newRow("two at once") << "Access violation writing 0x30 (0xC0000005)";
        QTest::newRow("heap") << "Heap corruption (0xC0000374)";
        QTest::newRow("handled, then a crash") << "Uncaught C++ exception: nobody catches this (0xE06D7363)";
#else
        QTest::newRow("throw") << "Uncaught C++ exception: nobody catches this";
        QTest::newRow("stack") << "";
        QTest::newRow("nowhere") << "Segmentation fault at 0x0 (signal 11)";
#endif
    }
    void every_way_to_die_leaves_a_note() {
        QFETCH(QString, what);
        QVERIFY(run(QTest::currentDataTag()) != 0);
        const auto last = crash::take_last();
        QVERIFY2(last, qPrintable(log()));
        if (!what.isEmpty())
            QCOMPARE(last->what, what);
        const QString text = log();
        QCOMPARE(text.count(QStringLiteral("the last line before the end")), 1);
        QVERIFY2(text.contains(QStringLiteral("[FATAL] [Crash] ") + last->what), qPrintable(text));
#if defined(Q_OS_WIN)
        // The way there leads through the test, whatever was broken.
        QVERIFY2(text.section(QStringLiteral("innermost first: "), -1).contains(QStringLiteral("tst_crash_handler")),
                 qPrintable(text));
        QVERIFY(QFileInfo(last->dump).size() > 10'000);
#endif
    }

    void a_good_end_leaves_no_note() {
        QCOMPARE(run("well"), 0);
        QVERIFY(!crash::take_last());
        QVERIFY(!log().contains(QStringLiteral("[Crash]")));
        QVERIFY(log().contains(QStringLiteral("the last line before the end")));
#ifdef Q_OS_WIN
        // Handled by its own code: in the log, a few times at most, but no crash.
        QCOMPARE(run("handled"), 0);
        QVERIFY(!crash::take_last());
        const QString text = log();
        QCOMPARE(text.count(QStringLiteral("Access violation writing 0x20")), 3);
        QCOMPARE(text.count(QStringLiteral("the last line before the end")), 1);
        QVERIFY(text.trimmed().endsWith(QStringLiteral("the session goes on"))); // behind the reports, not over them
#endif
    }
};

int main(int argc, char** argv) {
    const QByteArray how = qgetenv(kHow);
    if (!how.isEmpty())
        return die(how, qEnvironmentVariable(kFolder));
    QCoreApplication app(argc, argv);
    TestCrashHandler test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_crash_handler.moc"

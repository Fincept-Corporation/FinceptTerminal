// PythonSetupManager's health check and repair, with the real installer pipeline and real processes.
//
// Copies of this executable play the tools, by the name they are given: `uv` (makes interpreters,
// environments and packages out of small files, and writes down how it was called) and `python`
// (answers the check by looking whether the packages are there). Every test has a data folder of
// its own, installed by run_setup() like a user's. Nothing is downloaded.
//
// What must hold: only what is damaged is replaced, nothing that works is lost when that fails,
// no program is stopped without having been asked about, and the outcome is told as it is.

#include "core/config/AppPaths.h"
#include "core/process/ProcessTree.h"
#include "python/PythonEnvRelocation.h"
#include "python/PythonEnvRepair.h"
#include "python/PythonSetupManager.h"
#include "ui/notifications/NotificationService.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <cstdio>
#include <memory>

using namespace fincept::python;
using fincept::AppPaths;
using Health = EnvironmentHealth::State;

namespace {

const QString kTrading = QStringLiteral("venv-numpy1");
const QString kAnalytics = QStringLiteral("venv-numpy2");
const QString kBaseName = QStringLiteral("cpython-3.11.9-test");

QString exe(const QString& dir, const char* name) {
#ifdef Q_OS_WIN
    return dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".exe");
#else
    return dir + QLatin1Char('/') + QLatin1String(name);
#endif
}

QString base_bin(const QString& root) {
    const QString dir = root + QStringLiteral("/python/") + kBaseName;
#ifdef Q_OS_WIN
    return dir;
#else
    return dir + QStringLiteral("/bin");
#endif
}

QString venv_bin(const QString& venv) {
#ifdef Q_OS_WIN
    return venv + QStringLiteral("/Scripts");
#else
    return venv + QStringLiteral("/bin");
#endif
}

QString interpreter(const QString& bin) {
#ifdef Q_OS_WIN
    return exe(bin, "python");
#else
    return exe(bin, "python3");
#endif
}

QString site_packages(const QString& venv) {
#ifdef Q_OS_WIN
    return venv + QStringLiteral("/Lib/site-packages");
#else
    return venv + QStringLiteral("/lib/python3.11/site-packages");
#endif
}

QByteArray read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

bool write(const QString& path, const QByteArray& content, QIODevice::OpenMode how = QIODevice::WriteOnly) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(how) && f.write(content) == content.size();
}

bool copy_self(const QString& to) {
    QDir().mkpath(QFileInfo(to).absolutePath());
    QFile::remove(to);
    return QFile::copy(QCoreApplication::applicationFilePath(), to);
}

// ── The tools ────────────────────────────────────────────────────────────────

/// Import name of a package.
QString module_of(const QString& package) {
    return package == QLatin1String("beautifulsoup4") ? QStringLiteral("bs4") : package;
}

QStringList packages_for(const QString& requirements, const QString& python) {
    if (python.contains(kTrading))
        return {QStringLiteral("numpy"), QStringLiteral("vectorbt")};
    QStringList out{QStringLiteral("numpy"),    QStringLiteral("pandas"),     QStringLiteral("yfinance"),
                    QStringLiteral("requests"), QStringLiteral("websockets"), QStringLiteral("beautifulsoup4"),
                    QStringLiteral("certifi"),  QStringLiteral("curl_cffi")};
    if (!requirements.contains(QLatin1String("core")))
        out << QStringLiteral("scipy");
    return out;
}

/// `name==version` lines of a lock file.
QHash<QString, QString> pins(const QString& lock) {
    QHash<QString, QString> out;
    for (const QString& line : QString::fromUtf8(read(lock)).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        out.insert(line.section(QLatin1String("=="), 0, 0), line.section(QLatin1String("=="), 1).trimmed());
    return out;
}

void install_package(const QString& root, const QString& site, const QString& name, const QString& version) {
    const QString module = module_of(name);
    const QString dist = name + QLatin1Char('-') + version + QStringLiteral(".dist-info");
    for (const QString& old : QDir(site).entryList({name + QStringLiteral("-*.dist-info")}, QDir::Dirs))
        QDir(site + QLatin1Char('/') + old).removeRecursively();
    const QHash<QString, QByteArray> files{{module + QStringLiteral("/__init__.py"), "ok\n"},
                                           {module + QStringLiteral("/data.bin"), "content of " + name.toUtf8()},
                                           {dist + QStringLiteral("/METADATA"), "Name: " + name.toUtf8()}};
    QByteArray record;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const QByteArray hash = QCryptographicHash::hash(it.value(), QCryptographicHash::Sha256)
                                    .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        record += it.key().toUtf8() + ",sha256=" + hash + ',' + QByteArray::number(it.value().size()) + '\n';
        write(site + QLatin1Char('/') + it.key(), it.value());
    }
    record += "../../Scripts/" + name.toUtf8() + ".exe,sha256=x,1\n"; // launchers do not count
    write(site + QLatin1Char('/') + dist + QStringLiteral("/RECORD"), record + dist.toUtf8() + "/RECORD,,\n");
    // A copy in the download cache that lost a file, or an antivirus that takes it away each time.
    if (QFile::exists(root + QStringLiteral("/test/bad_cache_") + name) ||
        QFile::exists(root + QStringLiteral("/test/taken_away_") + name))
        QFile::remove(site + QLatin1Char('/') + module + QStringLiteral("/data.bin"));
}

int fail(const char* why) {
    std::fprintf(stderr, "error: %s\n", why);
    return 2;
}

int run_uv(const QStringList& args) {
    const QString root = QFileInfo(QFileInfo(QCoreApplication::applicationFilePath()).absolutePath()).absolutePath();
    const bool offline = qEnvironmentVariableIsSet("UV_OFFLINE");
    if (args.value(0) == QLatin1String("--version")) {
        std::printf("uv 0.7.12 (test)\n");
        return 0;
    }
    const auto after = [&args](const char* option) {
        const qsizetype at = args.indexOf(QLatin1String(option));
        return at < 0 ? QString() : args.value(at + 1);
    };
    const bool makes_venv = args.value(0) == QLatin1String("venv");
    const QString what = makes_venv ? args.value(0) : args.mid(0, 2).join(QLatin1Char(' '));
    const QString python = after("--python");
    const QString venv = makes_venv ? args.value(1) : QFileInfo(QFileInfo(python).absolutePath()).absolutePath();
    const QString on = makes_venv || what.startsWith(QLatin1String("pip ")) ? QFileInfo(venv).fileName()
                                                                            : args.mid(2).join(QLatin1Char(' '));
    const QStringList line{what, on, offline ? QStringLiteral("offline") : QStringLiteral("online")};
    write(root + QStringLiteral("/test/calls"), line.join(QLatin1Char('|')).toUtf8() + '\n',
          QIODevice::WriteOnly | QIODevice::Append);

    if (what == QLatin1String("python install")) {
        if (offline)
            return fail("network is disabled");
        return copy_self(interpreter(base_bin(root))) ? 0 : fail("no interpreter");
    }
    if (makes_venv) {
        if (QFile::exists(venv + QStringLiteral("/pyvenv.cfg")))
            QDir(venv).removeRecursively();
        QDir().mkpath(site_packages(venv));
        write(venv + QStringLiteral("/pyvenv.cfg"), "home = " + base_bin(root).toUtf8() + "\nversion_info = 3.11.9\n");
        return copy_self(interpreter(venv_bin(venv))) ? 0 : fail("no environment");
    }
    if (what == QLatin1String("cache clean")) {
        for (const QString& name : args.mid(2))
            QFile::remove(root + QStringLiteral("/test/bad_cache_") + name);
        return 0;
    }
    if (what == QLatin1String("pip freeze")) {
        for (const QString& dist : QDir(site_packages(venv)).entryList({QStringLiteral("*.dist-info")}, QDir::Dirs))
            std::printf("%s==%s\n", qPrintable(dist.section(QLatin1Char('-'), 0, 0)),
                        qPrintable(dist.section(QLatin1Char('-'), 1).chopped(10)));
        return 0;
    }
    if (what == QLatin1String("pip compile")) {
        const QString lock = after("-o");
        const QHash<QString, QString> before = pins(lock);
        QByteArray out;
        for (const QString& name : packages_for(args.value(2), python))
            out += name.toUtf8() + "==" + before.value(name, QStringLiteral("2.0")).toUtf8() + '\n';
        std::fprintf(stderr, "Resolved 9 packages in 1ms\n");
        return write(lock, out) ? 0 : fail("no lock");
    }
    if (what == QLatin1String("pip install")) {
        const bool up_to_date = !QDir(site_packages(venv)).entryList({QStringLiteral("*.dist-info")}).isEmpty();
        if (QFile::exists(root + QStringLiteral("/test/no_package")) && up_to_date)
            return 0;
        if (QFile::exists(root + QStringLiteral("/test/no_package")) ||
            QFile::exists(root + QStringLiteral("/test/no_install")) ||
            (offline && QFile::exists(root + QStringLiteral("/test/not_in_cache"))))
            return fail("failed to download: network is unreachable");
        const QHash<QString, QString> versions = pins(venv + QStringLiteral("/requirements.lock"));
        for (const QString& name : packages_for(after("-r"), python))
            install_package(root, site_packages(venv), name, versions.value(name, QStringLiteral("2.0")));
        std::fprintf(stderr, "Resolved 9 packages in 1ms\nInstalled 9 packages in 1ms\n");
        return 0;
    }
    return fail("unknown command");
}

int run_python(const QStringList& args) {
    const QString bin = QFileInfo(QCoreApplication::applicationFilePath()).absolutePath();
#ifdef Q_OS_WIN
    const QString above = QFileInfo(bin).absolutePath();
    const bool is_base = !QFile::exists(above + QStringLiteral("/pyvenv.cfg"));
    const QString prefix = is_base ? bin : above;
#else
    const QString prefix = QFileInfo(bin).absolutePath();
    const bool is_base = !QFile::exists(prefix + QStringLiteral("/pyvenv.cfg"));
#endif
    QString home = bin;
    if (!is_base)
        home = QString::fromUtf8(read(prefix + QStringLiteral("/pyvenv.cfg"))).section(QLatin1Char('\n'), 0, 0).mid(7);
    if (!QFile::exists(interpreter(home)) || QFile::exists(home + QStringLiteral("/broken")))
        return fail("No Python at the place the environment names");
    if (args.contains(QLatin1String("compileall")))
        return 0;
    const qsizetype code = args.indexOf(QLatin1String("-c"));
    if (code < 0) { // a program of the terminal: ends when the test opens the gate
        const QString root = QFileInfo(prefix).absolutePath();
        std::printf("up\n");
        std::fflush(stdout);
        for (int i = 0; i < 6000 && !QFile::exists(root + QStringLiteral("/test/gate")); ++i)
            QThread::msleep(10);
        return 0;
    }
    if (const QByteArray ms = qgetenv("FINCEPT_TEST_CHECK_MS"); !ms.isEmpty())
        QThread::msleep(ms.toULong());
    QStringList bad;
    for (const QString& module : args.mid(code + 2)) {
        if (!is_base &&
            read(site_packages(prefix) + QLatin1Char('/') + module + QStringLiteral("/__init__.py")) != "ok\n")
            bad << module + QStringLiteral(" (ModuleNotFoundError: No module named '%1')").arg(module);
    }
    std::printf("FINCEPT-VERIFY-BASE %s\nFINCEPT-VERIFY %s\n", qPrintable(home),
                bad.isEmpty() ? "OK" : qPrintable(QStringLiteral("MISSING ") + bad.join(QStringLiteral("; "))));
    return 0;
}

} // namespace

class TstPythonEnvRepair : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    // Essentials only: no trading environment
    void nothing_installed_is_not_a_repair();
    void what_works_is_left_alone();
    void a_missing_file_is_found_by_its_package();
    void an_altered_file_is_found_by_its_package();
    void damage_is_told_once();
    void a_damaged_environment_is_renewed();
    void the_network_is_used_when_the_cache_does_not_do();
    void damaged_copies_in_the_cache_are_fetched_anew();
    void what_is_damaged_again_and_again_is_not_called_repaired();
    void a_failed_install_brings_the_old_environment_back();
    void the_interpreter_is_replaced_without_the_environments();
    void a_renewed_interpreter_stays_when_the_next_install_fails();
    void programs_are_only_stopped_after_asking();
    void a_program_that_starts_meanwhile_is_waited_for();
    void a_cancelled_check_changes_nothing();
    void an_install_ends_a_check_and_has_it_done_again();
    void a_setup_request_follows_the_repair();

    // From here on with both environments (the choice for the full set lasts as long as the process)
    void only_the_damaged_environment_is_renewed_at_its_versions();
    void rebuild_all_takes_back_an_upgrade();
    void rebuild_all_goes_on_after_a_new_interpreter();
    void what_is_in_use_is_named_and_not_called_renewed();
    void what_the_terminal_does_not_use_is_named();

  private:
    PythonSetupManager& setup() { return PythonSetupManager::instance(); }
    QString root() const { return AppPaths::root(); }
    QString env(const QString& venv) const { return root() + QLatin1Char('/') + venv; }
    QString site(const QString& venv, const QString& file) const {
        return site_packages(env(venv)) + QLatin1Char('/') + file;
    }
    void flag(const QString& name) { QVERIFY(write(root() + QStringLiteral("/test/") + name, "1")); }
    /// Installs like the terminal does, and leaves a mark in every environment's folder.
    void install(SetupScope scope);
    bool same_folder(const QString& venv) const { return QFile::exists(env(venv) + QStringLiteral("/mark")); }
    /// Runs a repair to its end and returns what the user is told.
    QString repaired(bool expect_success, const RepairOptions& how = {});
    /// How uv was called since the installation: "<command>|<environment or packages>|<offline/online>".
    QStringList calls() const {
        return QString::fromUtf8(read(root() + QStringLiteral("/test/calls")))
            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    }
    QStringList left_over() const {
        return QDir(root()).entryList({QStringLiteral("*.unusable-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    }
    std::unique_ptr<QProcess> start_program(const QString& venv, const QString& script) {
        auto p = std::make_unique<QProcess>();
        fincept::process::own_tree(p.get());
        p->start(interpreter(venv_bin(env(venv))), {QStringLiteral("-u"), QStringLiteral("-B"), script});
        if (!p->waitForReadyRead(20000))
            p.reset();
        return p;
    }
    QStringList& toasts() { return fincept::ui::ToastService::instance().posted; }

    std::unique_ptr<QTemporaryDir> folder_;
};

void TstPythonEnvRepair::initTestCase() {
    // The manager reads uv's proxy from here instead of asking the system for one.
    qputenv("HTTPS_PROXY", "http://127.0.0.1:9");
    QVERIFY2(!setup().find_requirements_file(QStringLiteral("requirements-numpy2-core.txt")).isEmpty(),
             "resources/ not found above the test");
}

void TstPythonEnvRepair::init() {
    folder_ = std::make_unique<QTemporaryDir>();
    QVERIFY(folder_->isValid());
    AppPaths::test_root() = QFileInfo(folder_->path()).canonicalFilePath();
    QVERIFY(copy_self(exe(root() + QStringLiteral("/uv"), "uv")));
    qunsetenv("FINCEPT_TEST_CHECK_MS");
    // The manager outlives the tests: let it see that nothing is installed here.
    QSignalSpy changed(&setup(), &PythonSetupManager::health_changed);
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 2, 20000);
    QCOMPARE(setup().health().state, Health::NotChecked);
    toasts().clear();
}

void TstPythonEnvRepair::cleanup() {
    QTRY_VERIFY_WITH_TIMEOUT(!setup().is_running() && !setup().is_repairing(), 60000);
    // Windows holds the file of a program that has just ended a moment longer.
    QDir folder(folder_->path());
    (void)QTest::qWaitFor([&folder]() { return !folder.exists() || folder.removeRecursively(); }, 5000);
}

void TstPythonEnvRepair::install(SetupScope scope) {
    QSignalSpy done(&setup(), &PythonSetupManager::setup_complete);
    setup().run_setup(scope);
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 60000);
    QVERIFY2(done[0][0].toBool(), qPrintable(done[0][1].toString()));
    for (const QString& venv : {kTrading, kAnalytics}) {
        if (QFile::exists(env(venv)))
            QVERIFY(write(env(venv) + QStringLiteral("/mark"), "1"));
    }
    QFile::remove(root() + QStringLiteral("/test/calls"));
    toasts().clear();
}

QString TstPythonEnvRepair::repaired(bool expect_success, const RepairOptions& how) {
    QSignalSpy done(&setup(), &PythonSetupManager::repair_finished);
    if (const RepairStart answer = setup().repair(how); answer != RepairStart::Started) {
        QTest::qFail(qPrintable(QStringLiteral("not started: %1").arg(static_cast<int>(answer))), __FILE__, __LINE__);
        return {};
    }
    if (!QTest::qWaitFor([&done]() { return !done.isEmpty(); }, 120000)) {
        QTest::qFail("the repair did not end", __FILE__, __LINE__);
        return {};
    }
    const QString message = done[0][1].toString();
    if (done[0][0].toBool() != expect_success)
        QTest::qFail(qPrintable(QStringLiteral("ended otherwise: ") + message), __FILE__, __LINE__);
    if (done.size() != 1)
        QTest::qFail("ended more than once", __FILE__, __LINE__);
    if (setup().is_repairing() || setup().holds_programs() || setup().is_running())
        QTest::qFail("still at work after the end", __FILE__, __LINE__);
    return message;
}

void TstPythonEnvRepair::nothing_installed_is_not_a_repair() {
    QCOMPARE(setup().repair(), RepairStart::NothingInstalled);
    QVERIFY(!setup().is_repairing());
}

void TstPythonEnvRepair::what_works_is_left_alone() {
    install(SetupScope::Essentials);
    QVERIFY(setup().is_core_ready());
    QVERIFY(repaired(true).contains(QLatin1String("Nothing had to be repaired")));
    QVERIFY(same_folder(kAnalytics));
    QCOMPARE(calls(), QStringList());
    QCOMPARE(setup().health().state, Health::Works);
    QVERIFY(setup().health().checked_at.isValid());
    QVERIFY(setup().is_core_ready());
}

void TstPythonEnvRepair::a_missing_file_is_found_by_its_package() {
    install(SetupScope::Essentials);
    // Every import still works: only the package's own file list shows it.
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("bs4/data.bin"))));
    QVERIFY(write(site(kAnalytics, QStringLiteral("requests/data.bin")), "")); // as a power cut leaves it
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    const QString problem = setup().health().problem;
    QVERIFY2(problem.contains(QLatin1String("beautifulsoup4")) && problem.contains(QLatin1String("requests")) &&
                 !problem.contains(QLatin1String("pandas")),
             qPrintable(problem));
    QVERIFY(same_folder(kAnalytics)); // a check changes nothing
}

void TstPythonEnvRepair::an_altered_file_is_found_by_its_package() {
    install(SetupScope::Essentials);
    // Right size, wrong content: the import fails and no file is missing.
    QVERIFY(write(site(kAnalytics, QStringLiteral("curl_cffi/__init__.py")), QByteArray(3, '\0')));
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    QVERIFY2(setup().health().problem.contains(QLatin1String("curl-cffi")), qPrintable(setup().health().problem));
}

void TstPythonEnvRepair::damage_is_told_once() {
    install(SetupScope::Essentials);
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    for (int i = 0; i < 2; ++i) {
        QSignalSpy changed(&setup(), &PythonSetupManager::health_changed);
        setup().check_health();
        QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 2, 60000); // checking, damaged
    }
    QCOMPARE(toasts().size(), 1);
    QVERIFY(toasts()[0].contains(QLatin1String("numpy")) && toasts()[0].contains(QLatin1String("Settings")));
    QVERIFY(setup().is_core_ready()); // what still works goes on
}

void TstPythonEnvRepair::a_damaged_environment_is_renewed() {
    install(SetupScope::Essentials);
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/__init__.py"))));
    QSignalSpy running(&setup(), &PythonSetupManager::running_changed);
    QSignalSpy core(&setup(), &PythonSetupManager::core_ready);
    const QString said = repaired(true);
    QCOMPARE(said, QStringLiteral("The Python environment was repaired and works."));
    QCOMPARE(toasts(), QStringList{said});
    QVERIFY(!same_folder(kAnalytics));
    QCOMPARE(read(site(kAnalytics, QStringLiteral("numpy/__init__.py"))), QByteArray("ok\n"));
    // What is in the download cache needs no network.
    QCOMPARE(calls(), (QStringList{"venv|venv-numpy2|offline", "pip install|venv-numpy2|offline"}));
    QCOMPARE(running.size(), 2); // reported like every install
    QCOMPARE(core.size(), 1);
    QCOMPARE(setup().health().state, Health::Works);
    QVERIFY(!QFile::exists(relocation::repair_flag_path(root())));
    QVERIFY(!QFile::exists(env(kTrading))); // not asked for, not installed
    QTRY_COMPARE_WITH_TIMEOUT(left_over(), QStringList(), 20000);
}

void TstPythonEnvRepair::the_network_is_used_when_the_cache_does_not_do() {
    install(SetupScope::Essentials);
    flag(QStringLiteral("not_in_cache"));
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    repaired(true);
    QVERIFY(calls().contains(QLatin1String("pip install|venv-numpy2|offline")));
    QCOMPARE(calls().last(), QStringLiteral("pip install|venv-numpy2|online"));
    QCOMPARE(setup().health().state, Health::Works);
}

void TstPythonEnvRepair::damaged_copies_in_the_cache_are_fetched_anew() {
    install(SetupScope::Essentials);
    flag(QStringLiteral("bad_cache_pandas"));
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("pandas/data.bin"))));
    repaired(true);
    QCOMPARE(calls().filter(QStringLiteral("cache clean")), QStringList{"cache clean|pandas|online"});
    QCOMPARE(setup().health().state, Health::Works);
    QTRY_COMPARE_WITH_TIMEOUT(left_over(), QStringList(), 20000);
}

void TstPythonEnvRepair::what_is_damaged_again_and_again_is_not_called_repaired() {
    install(SetupScope::Essentials);
    flag(QStringLiteral("taken_away_yfinance"));
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("yfinance/data.bin"))));
    const QString said = repaired(false);
    QVERIFY2(said.contains(QLatin1String("yfinance")) && said.contains(QLatin1String("antivirus")), qPrintable(said));
    QCOMPARE(calls().filter(QStringLiteral("pip install")).size(), 3);
    QCOMPARE(setup().health().state, Health::Damaged);
    QVERIFY(setup().is_core_ready()); // the rest of it works
}

void TstPythonEnvRepair::a_failed_install_brings_the_old_environment_back() {
    install(SetupScope::Essentials);
    flag(QStringLiteral("no_install"));
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("certifi/data.bin"))));
    QSignalSpy core(&setup(), &PythonSetupManager::core_ready);
    const QString said = repaired(false);
    QVERIFY2(said.contains(QLatin1String("put back")) && said.contains(QLatin1String("network is unreachable")),
             qPrintable(said));
    QVERIFY(same_folder(kAnalytics));
    QVERIFY(setup().is_core_ready());
    QCOMPARE(core.size(), 1); // who waited for an interpreter goes on
    QCOMPARE(setup().health().state, Health::Damaged);
    QVERIFY(
        !QFile::exists(relocation::repair_flag_path(root()))); // as before: the next start repairs nothing by itself
    QTRY_COMPARE_WITH_TIMEOUT(left_over(), QStringList(), 20000);

    // Asked again with the network back, it goes through.
    QVERIFY(QFile::remove(root() + QStringLiteral("/test/no_install")));
    repaired(true);
    QCOMPARE(setup().health().state, Health::Works);
}

void TstPythonEnvRepair::the_interpreter_is_replaced_without_the_environments() {
    install(SetupScope::Essentials);
    QVERIFY(write(base_bin(root()) + QStringLiteral("/broken"), "1"));
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    QVERIFY2(setup().health().problem.startsWith(QLatin1String("The Python interpreter")),
             qPrintable(setup().health().problem));
    repaired(true);
    QVERIFY(same_folder(kAnalytics));
    QVERIFY(calls().contains(QLatin1String("python install|3.11.9|online"))); // the cache does not have it
    QVERIFY(!QFile::exists(base_bin(root()) + QStringLiteral("/broken")));
    QCOMPARE(setup().health().state, Health::Works);
}

void TstPythonEnvRepair::a_renewed_interpreter_stays_when_the_next_install_fails() {
    install(SetupScope::Essentials);
    QVERIFY(write(base_bin(root()) + QStringLiteral("/broken"), "1"));
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin")))); // shows once the interpreter runs
    flag(QStringLiteral("no_package")); // the environment itself is brought up to date by "installing" nothing
    const QString said = repaired(false);
    QVERIFY2(said.contains(QLatin1String("put back")), qPrintable(said));
    QVERIFY(!QFile::exists(base_bin(root()) + QStringLiteral("/broken")));
    QVERIFY(same_folder(kAnalytics)); // the old environment, on the new interpreter
    QVERIFY(setup().is_core_ready());
    QCOMPARE(setup().health().state, Health::Damaged);
    QTRY_COMPARE_WITH_TIMEOUT(left_over(), QStringList(), 20000);
}

void TstPythonEnvRepair::programs_are_only_stopped_after_asking() {
    install(SetupScope::Essentials);
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    const auto notebook = start_program(kAnalytics, QStringLiteral("scripts/notebook_cell_runner.py"));
    QVERIFY(notebook);
    QCOMPARE(setup().running_programs(), QStringList{"notebook_cell_runner.py"});
    QCOMPARE(setup().repair(), RepairStart::ProgramsRunning);
    QVERIFY(!setup().is_repairing());
    QCOMPARE(setup().health().state, Health::NotChecked);
    QCOMPARE(notebook->state(), QProcess::Running);

    RepairOptions agreed;
    agreed.stop_programs = true;
    repaired(true, agreed);
    QTRY_COMPARE_WITH_TIMEOUT(notebook->state(), QProcess::NotRunning, 20000);
    QVERIFY(fincept::process::stop_reason(notebook.get()).contains(QLatin1String("repaired")));

    // Agreed to, and nothing damaged any more: then nothing has to stop.
    const auto second = start_program(kAnalytics, QStringLiteral("scripts/notebook_cell_runner.py"));
    QVERIFY(second);
    repaired(true, agreed);
    QCOMPARE(second->state(), QProcess::Running);
    flag(QStringLiteral("gate"));
    QVERIFY(second->waitForFinished(20000));
}

void TstPythonEnvRepair::a_program_that_starts_meanwhile_is_waited_for() {
    install(SetupScope::Essentials);
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    qputenv("FINCEPT_TEST_CHECK_MS", "1500");
    QSignalSpy done(&setup(), &PythonSetupManager::repair_finished);
    QCOMPARE(setup().repair(), RepairStart::Started);
    QVERIFY(setup().holds_programs());
    const auto late = start_program(kAnalytics, QStringLiteral("scripts/agent.py"));
    QVERIFY(late);
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    QTest::qWait(1200);
    QCOMPARE(late->state(), QProcess::Running); // nobody was asked about it
    QVERIFY(same_folder(kAnalytics));
    flag(QStringLiteral("gate"));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 60000);
    QVERIFY(done[0][0].toBool());
    QCOMPARE(late->exitStatus(), QProcess::NormalExit);
    QVERIFY(fincept::process::stop_reason(late.get()).isEmpty());
    QVERIFY(!same_folder(kAnalytics));
}

void TstPythonEnvRepair::a_cancelled_check_changes_nothing() {
    install(SetupScope::Essentials);
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    toasts().clear();
    qputenv("FINCEPT_TEST_CHECK_MS", "30000");
    QSignalSpy done(&setup(), &PythonSetupManager::repair_finished);
    QCOMPARE(setup().repair(), RepairStart::Started);
    QCOMPARE(setup().repair(), RepairStart::Busy);
    QTest::qWait(300);
    setup().cancel();
    QCOMPARE(done.size(), 1);
    QVERIFY(!done[0][0].toBool());
    QVERIFY(toasts().isEmpty()); // the user did that
    QVERIFY(!setup().is_repairing());
    QCOMPARE(setup().health().state, Health::Damaged); // as it was known before
    QVERIFY(same_folder(kAnalytics));
    QVERIFY(setup().is_core_ready());
    // The interpreter it had started does not go on for its 30 s.
    bool gone = false; // (on Windows a running program cannot be deleted)
    QTRY_VERIFY_WITH_TIMEOUT((gone = gone || QFile::remove(interpreter(venv_bin(env(kAnalytics))))), 5000);
}

void TstPythonEnvRepair::an_install_ends_a_check_and_has_it_done_again() {
    install(SetupScope::Essentials);
    // A file that the install puts there anew: a check in the middle of it would call that damage.
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    QVERIFY(write(relocation::repair_flag_path(root()), "1")); // or it would find nothing to do
    QList<Health> seen;
    QObject here;
    connect(&setup(), &PythonSetupManager::health_changed, &here, [&]() { seen << setup().health().state; });
    qputenv("FINCEPT_TEST_CHECK_MS", "500");
    setup().check_health();
    QCOMPARE(setup().health().state, Health::Checking);
    setup().run_setup(SetupScope::Essentials);
    QVERIFY(setup().is_running());
    QCOMPARE(setup().health().state, Health::NotChecked);
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Works, 60000);
    QCOMPARE(seen, (QList<Health>{Health::Checking, Health::NotChecked, Health::Checking, Health::Works}));
    QVERIFY(QFile::exists(site(kAnalytics, QStringLiteral("numpy/data.bin"))));
    QCOMPARE(toasts().filter(QStringLiteral("damaged")), QStringList());
}

void TstPythonEnvRepair::a_setup_request_follows_the_repair() {
    install(SetupScope::Essentials);
    qputenv("FINCEPT_TEST_CHECK_MS", "500");
    QStringList order;
    QObject here;
    connect(&setup(), &PythonSetupManager::running_changed, &here,
            [&order](bool on) { order << (on ? QStringLiteral("install") : QStringLiteral("installed")); });
    connect(&setup(), &PythonSetupManager::repair_finished, &here, [&order]() { order << QStringLiteral("repaired"); });
    QCOMPARE(setup().repair(), RepairStart::Started);
    setup().run_setup();
    QVERIFY(!setup().is_running());
    QTRY_COMPARE_WITH_TIMEOUT(order, (QStringList{"repaired", "install", "installed"}), 60000);
}

void TstPythonEnvRepair::only_the_damaged_environment_is_renewed_at_its_versions() {
    install(SetupScope::Full);
    QVERIFY(setup().is_full_installed());
    // The versions of an earlier install, older than what a fresh one would choose.
    QVERIFY(write(env(kAnalytics) + QStringLiteral("/requirements.lock"),
                  "numpy==1.0\npandas==1.0\nyfinance==1.0\nrequests==1.0\nwebsockets==1.0\nbeautifulsoup4==1.0\n"
                  "certifi==1.0\ncurl_cffi==1.0\nscipy==1.0\n"));
    QVERIFY(QDir(site(kAnalytics, QStringLiteral("scipy-2.0.dist-info"))).removeRecursively()); // gone altogether
    setup().check_health();
    QTRY_COMPARE_WITH_TIMEOUT(setup().health().state, Health::Damaged, 60000);
    QVERIFY2(setup().health().problem.contains(QLatin1String("scipy")), qPrintable(setup().health().problem));

    const auto backtest = start_program(kTrading, QStringLiteral("scripts/vectorbt_provider.py"));
    QVERIFY(backtest);
    RepairOptions agreed;
    agreed.stop_programs = true;
    repaired(true, agreed);
    QCOMPARE(backtest->state(), QProcess::Running); // its environment works
    QVERIFY(same_folder(kTrading));
    QVERIFY(!same_folder(kAnalytics));
    QVERIFY(QFile::exists(site(kAnalytics, QStringLiteral("scipy-1.0.dist-info"))));
    QVERIFY(QFile::exists(site(kAnalytics, QStringLiteral("numpy-1.0.dist-info"))));
    QCOMPARE(calls().filter(kTrading), QStringList());
    QCOMPARE(calls().filter(QStringLiteral("online")), QStringList());
    QVERIFY(setup().is_full_installed());
    flag(QStringLiteral("gate"));
    QVERIFY(backtest->waitForFinished(20000));
}

void TstPythonEnvRepair::rebuild_all_takes_back_an_upgrade() {
    install(SetupScope::Full);
    // An upgrade that works by itself and does not fit the rest: no check can tell.
    install_package(root(), site_packages(env(kTrading)), QStringLiteral("numpy"), QStringLiteral("9.9"));
    QVERIFY(repaired(true).contains(QLatin1String("Nothing had to be repaired")));
    QVERIFY(QFile::exists(site(kTrading, QStringLiteral("numpy-9.9.dist-info"))));
    RepairOptions all;
    all.rebuild_all = true;
    QCOMPARE(repaired(true, all), QStringLiteral("The Python environment was repaired and works."));
    QVERIFY(QFile::exists(site(kTrading, QStringLiteral("numpy-2.0.dist-info"))));
    QVERIFY(!same_folder(kTrading));
    QVERIFY(!same_folder(kAnalytics));
}

void TstPythonEnvRepair::rebuild_all_goes_on_after_a_new_interpreter() {
    install(SetupScope::Full);
    install_package(root(), site_packages(env(kTrading)), QStringLiteral("numpy"), QStringLiteral("9.9"));
    QVERIFY(write(base_bin(root()) + QStringLiteral("/broken"), "1"));
    RepairOptions all;
    all.rebuild_all = true;
    QCOMPARE(repaired(true, all), QStringLiteral("The Python environment was repaired and works."));
    QVERIFY(!QFile::exists(base_bin(root()) + QStringLiteral("/broken")));
    QVERIFY(QFile::exists(site(kTrading, QStringLiteral("numpy-2.0.dist-info"))));
    QVERIFY(!same_folder(kTrading));
    QVERIFY(!same_folder(kAnalytics));
}

void TstPythonEnvRepair::what_is_in_use_is_named_and_not_called_renewed() {
#ifndef Q_OS_WIN
    QSKIP("Elsewhere a folder can be moved whatever is open in it");
#else
    install(SetupScope::Full);
    QFile in_use(env(kTrading) + QStringLiteral("/pyvenv.cfg"));
    QVERIFY(in_use.open(QIODevice::ReadOnly));
    RepairOptions all;
    all.rebuild_all = true;
    QString said = repaired(false, all);
    QVERIFY2(said.startsWith(QLatin1String("The trading environment (venv-numpy1) could not be replaced")),
             qPrintable(said));
    QVERIFY2(!said.contains(QLatin1String("Nothing was changed")), qPrintable(said));
    QVERIFY(same_folder(kTrading));
    QVERIFY(!same_folder(kAnalytics)); // this one was renewed
    QCOMPARE(setup().health().state, Health::Works);

    QVERIFY(QFile::remove(site(kTrading, QStringLiteral("numpy/data.bin"))));
    said = repaired(false);
    QVERIFY2(said.endsWith(QLatin1String("Nothing was changed.")), qPrintable(said));
    QVERIFY(same_folder(kTrading));
    QCOMPARE(setup().health().state, Health::Damaged);
    QVERIFY(setup().is_core_ready());

    in_use.close();
    QCOMPARE(repaired(true), QStringLiteral("The Python environment was repaired and works."));
    QVERIFY(!same_folder(kTrading));
    QCOMPARE(setup().health().state, Health::Works);
#endif
}

void TstPythonEnvRepair::what_the_terminal_does_not_use_is_named() {
    install(SetupScope::Full);
    install_package(root(), site_packages(env(kAnalytics)), QStringLiteral("my_tools"), QStringLiteral("3.0"));
    QVERIFY(repaired(true).contains(QLatin1String("Nothing"))); // no damage by itself
    QVERIFY(QFile::remove(site(kAnalytics, QStringLiteral("scipy/data.bin"))));
    const QString said = repaired(true);
    QVERIFY2(said.endsWith(QLatin1String("does not use them: my-tools.")), qPrintable(said));
}

int main(int argc, char** argv) {
    const QCoreApplication app(argc, argv);
    const QString name = QFileInfo(QCoreApplication::applicationFilePath()).completeBaseName();
    if (name == QLatin1String("uv"))
        return run_uv(QCoreApplication::arguments().mid(1));
    if (name.startsWith(QLatin1String("python")) && !name.startsWith(QLatin1String("python_")))
        return run_python(QCoreApplication::arguments().mid(1));
    TstPythonEnvRepair test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_python_env_repair.moc"

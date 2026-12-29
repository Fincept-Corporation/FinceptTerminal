// screens/settings/PythonEnvSection: what the page says about the installed Python environments, and
// when its buttons may be used. tests/stubs/python_env stands in for the setup manager; uv is this
// program itself, started with "pip" (see main()). Offscreen.
#include "python/PythonSetupManager.h"
#include "screens/settings/PythonEnvSection.h"
#include "ui/widgets/HealthFix.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <cstdio>
#include <memory>

using fincept::python::EnvironmentHealth;
using fincept::python::PythonSetupManager;
using fincept::screens::PythonEnvSection;
using State = EnvironmentHealth::State;

class TstPythonEnvSection : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    std::unique_ptr<PythonEnvSection> page_;
    QObject answers_; // parent of the timers of answer()

    static PythonSetupManager& setup() { return PythonSetupManager::instance(); }

    void open() {
        page_ = std::make_unique<PythonEnvSection>();
        page_->resize(1000, 900);
        page_->show();
        QCoreApplication::processEvents();
    }
    QPushButton* button(const QString& text) const {
        for (auto* b : page_->findChildren<QPushButton*>())
            if (b->text() == text)
                return b;
        return nullptr;
    }
    /// Everything the labels of the page show now.
    QString shown() const {
        QStringList out;
        for (const auto* l : page_->findChildren<QLabel*>())
            if (l->isVisible())
                out << l->text();
        return out.join(QLatin1Char('\n'));
    }
    QTableWidget* table() const { return page_->findChild<QTableWidget*>(); }
    bool listed() const { return table()->isVisible() && table()->rowCount() == 3; }

    /// Answers the message boxes to come by the text of a button each, and tells what they said.
    void answer(const QStringList& buttons, QStringList* said = nullptr) {
        auto* t = new QTimer(&answers_);
        connect(t, &QTimer::timeout, this, [t, left = buttons, said]() mutable {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box || box->property("answered").toBool())
                return;
            box->setProperty("answered", true);
            if (said)
                *said << box->text() + QLatin1Char('\n') + box->informativeText();
            const QString wanted = left.takeFirst();
            if (left.isEmpty())
                t->stop();
            for (auto* b : box->buttons()) {
                if (b->text().remove(QLatin1Char('&')) == wanted) {
                    b->click();
                    return;
                }
            }
            const QString asked = box->text();
            box->reject();
            QFAIL(qPrintable(QStringLiteral("no answer %1 to: %2").arg(wanted, asked)));
        });
        t->start(5);
    }

  private slots:
    void initTestCase() {
        for (const char* venv : {"venv-numpy1", "venv-numpy2"}) {
            QVERIFY(QDir(dir_.path()).mkpath(QLatin1String(venv)));
            QFile f(dir_.filePath(QLatin1String(venv) + QStringLiteral("/python")));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
    }
    void init() {
        setup().reset();
        setup().folder = dir_.path();
        setup().uv = QCoreApplication::applicationFilePath();
        fincept::ui::repairs_asked = 0;
    }
    void cleanup() {
        qDeleteAll(answers_.children());
        page_.reset();
    }

    void nothing_is_installed() {
        setup().uv = dir_.filePath(QStringLiteral("no-uv"));
        open();
        QVERIFY2(shown().contains(QStringLiteral("Not installed — market data needs it")), qPrintable(shown()));
        QVERIFY(!shown().contains(QStringLiteral("CONDITION")));
        QVERIFY(!button(QStringLiteral("REPAIR"))->isVisible());
        QVERIFY(!button(QStringLiteral("REINSTALL ALL"))->isVisible());
        QVERIFY(button(QStringLiteral("SET UP PYTHON"))->isVisible());
        QCOMPARE(setup().checks, 0);
    }

    void it_is_checked_once_when_the_page_opens() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        open();
        QCOMPARE(setup().checks, 1);
        QVERIFY2(shown().contains(QStringLiteral("Checking the installed libraries")), qPrintable(shown()));
        setup().end_check();
        QVERIFY2(shown().contains(QStringLiteral("Works — last checked: ")), qPrintable(shown()));
        QVERIFY(shown().contains(QStringLiteral("Ready — market data")));

        page_->hide();
        page_->show();
        QCOMPARE(setup().checks, 1);
    }

    void damage_is_never_called_ready() {
        setup().status = {.venv_numpy1_created = true,
                          .venv_numpy2_created = true,
                          .core_ready = true,
                          .full_requested = true,
                          .full_ready = true};
        open();
        setup().end_check(QStringLiteral("The trading environment has damaged packages: <b>numpy</b>."));
        QVERIFY2(
            shown().contains(QStringLiteral("Damaged: The trading environment has damaged packages: <b>numpy</b>.")),
            qPrintable(shown()));
        QVERIFY2(!shown().contains(QStringLiteral("Ready —")), qPrintable(shown()));
        QVERIFY2(!shown().contains(QStringLiteral("Every Python feature is available")), qPrintable(shown()));
        QCOMPARE(button(QStringLiteral("REPAIR"))->objectName(), QStringLiteral("pyLibPrimary"));
        QVERIFY(button(QStringLiteral("REPAIR"))->isEnabled());

        // Looked at again: it is not well before that is known.
        setup().check_health();
        QVERIFY2(!shown().contains(QStringLiteral("Ready —")), qPrintable(shown()));
        setup().end_check();
        QVERIFY(shown().contains(QStringLiteral("Ready —")));
        QCOMPARE(button(QStringLiteral("REPAIR"))->objectName(), QStringLiteral("pyLibSecondary"));
    }

    void damage_without_the_essentials() {
        setup().status = {.venv_numpy2_created = true};
        setup().now = {State::Damaged, QStringLiteral("The analytics environment does not start (gone)."), {}};
        open();
        QVERIFY2(shown().contains(QStringLiteral("Not usable now")), qPrintable(shown()));
        QVERIFY(!shown().contains(QStringLiteral("Not installed — market data")));
        QVERIFY(button(QStringLiteral("REPAIR"))->isEnabled());
    }

    void a_running_installation_is_checked_when_it_is_done() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        setup().snap = {.running = true, .overall_percent = 40};
        open();
        QCOMPARE(setup().checks, 0);
        QVERIFY(!button(QStringLiteral("REPAIR"))->isEnabled());
        QVERIFY(!button(QStringLiteral("REINSTALL ALL"))->isEnabled());
        setup().snap = {.finished = true, .succeeded = true};
        emit setup().setup_complete(true, {});
        QCOMPARE(setup().checks, 1);
        QVERIFY(button(QStringLiteral("REPAIR"))->isEnabled()); // a check that is going on serves the repair
    }

    void installing_waits_for_the_list_and_the_check() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        open();
        setup().end_check();
        QVERIFY(!button(QStringLiteral("Install Missing"))->isEnabled()); // still listing: all would count as missing
        QTRY_VERIFY(listed());
        QVERIFY(button(QStringLiteral("Install Missing"))->isEnabled());

        setup().check_health();
        for (const char* text : {"Install Missing", "Upgrade All", "Install / Upgrade Selected"})
            QVERIFY2(!button(QLatin1String(text))->isEnabled(), text);
        QVERIFY(!table()->cellWidget(0, 6)->isEnabled());
        QVERIFY(button(QStringLiteral("Refresh"))->isEnabled());
        setup().end_check();
        QVERIFY(button(QStringLiteral("Install Missing"))->isEnabled());
        QVERIFY(table()->cellWidget(0, 6)->isEnabled());
    }

    void nothing_can_be_pressed_during_a_repair() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true, .full_requested = true};
        open();
        setup().end_check();
        QTRY_VERIFY(listed());
        button(QStringLiteral("REPAIR"))->click();
        QCOMPARE(fincept::ui::repairs_asked, 1);

        QCOMPARE(setup().repair(), fincept::python::RepairStart::Started);
        for (const char* text : {"REPAIR", "REINSTALL ALL", "INSTALL ALL LIBRARIES", "Refresh", "Install Missing",
                                 "Upgrade All", "Install / Upgrade Selected"})
            QVERIFY2(!button(QLatin1String(text))->isEnabled(), text);
        QVERIFY2(shown().contains(QStringLiteral("Being repaired")), qPrintable(shown()));
        QVERIFY(!shown().contains(QStringLiteral("Ready —")));

        // Its install ends before the repair does: no listing yet, which would hold the folder.
        emit setup().setup_complete(true, {});
        QVERIFY(!table()->isVisible());
        QVERIFY2(shown().contains(QStringLiteral("The Python environment is being repaired")), qPrintable(shown()));
        setup().end_repair(true);
        QTRY_VERIFY(listed());
        QVERIFY(button(QStringLiteral("Install Missing"))->isEnabled());
        QVERIFY(shown().contains(QStringLiteral("Ready —")));
    }

    void a_repair_elsewhere_is_listed_when_the_page_opens_again() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        open();
        setup().end_check();
        QTRY_VERIFY(listed());
        page_->hide();
        table()->setRowCount(0); // to see that it is filled again
        QCOMPARE(setup().repair(), fincept::python::RepairStart::Started);
        setup().end_repair(true);
        QCOMPARE(table()->rowCount(), 0);
        page_->show();
        QTRY_VERIFY(listed());
    }

    void reinstalling_asks_first() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true, .full_requested = true};
        open();
        setup().end_check();
        QStringList said;
        answer({QStringLiteral("Cancel")}, &said);
        button(QStringLiteral("REINSTALL ALL"))->click();
        QVERIFY(setup().repairs.isEmpty());
        QVERIFY2(said.value(0).contains(QStringLiteral("upgrades made here since then are taken back")),
                 qPrintable(said.join(QLatin1Char('\n'))));

        answer({QStringLiteral("Reinstall All")});
        button(QStringLiteral("REINSTALL ALL"))->click();
        QCOMPARE(setup().repairs.size(), 1);
        QVERIFY(setup().repairs.first().rebuild_all);
        QVERIFY(!setup().repairs.first().stop_programs);
    }

    void the_essentials_alone_have_no_way_back() { // no versions are recorded with them
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        open();
        setup().end_check();
        QTRY_VERIFY(listed());
        QStringList said;
        answer({QStringLiteral("Cancel")}, &said);
        button(QStringLiteral("REINSTALL ALL"))->click();
        answer({QStringLiteral("Cancel")}, &said);
        button(QStringLiteral("Upgrade All"))->click();
        setup().status.full_requested = true;
        answer({QStringLiteral("Cancel")}, &said);
        button(QStringLiteral("Upgrade All"))->click();
        QCOMPARE(said.size(), 3);
        QVERIFY2(!said[0].contains(QStringLiteral("taken back")), qPrintable(said[0]));
        QVERIFY2(said[1].contains(QStringLiteral("cannot take an upgrade back")), qPrintable(said[1]));
        QVERIFY2(said[2].contains(QStringLiteral("REINSTALL ALL")), qPrintable(said[2]));
    }

    void running_programs_are_not_stopped_without_a_question() {
        setup().status = {.venv_numpy2_created = true, .core_ready = true};
        setup().programs = QStringList{QStringLiteral("notebook_cell_runner.py")};
        open();
        setup().end_check();
        QStringList said;
        answer({QStringLiteral("Reinstall All"), QStringLiteral("Cancel")}, &said);
        button(QStringLiteral("REINSTALL ALL"))->click();
        QCOMPARE(said.size(), 2);
        QVERIFY2(said[1].contains(QStringLiteral("notebook_cell_runner.py")), qPrintable(said[1]));
        QVERIFY(setup().repairs.isEmpty());

        answer({QStringLiteral("Reinstall All"), QStringLiteral("Stop Them and Reinstall")});
        button(QStringLiteral("REINSTALL ALL"))->click();
        QCOMPARE(setup().repairs.size(), 1);
        QVERIFY(setup().repairs.first().rebuild_all && setup().repairs.first().stop_programs);
    }

    void a_failed_install_says_why_and_is_checked() {
        setup().status = {.venv_numpy1_created = true, .venv_numpy2_created = true, .core_ready = true};
        setup().env.insert(QStringLiteral("FAKE_UV_FAILS_IN"), QStringLiteral("venv-numpy1"));
        open();
        setup().end_check();
        QTRY_VERIFY(listed());
        QCOMPARE(setup().checks, 1);
        button(QStringLiteral("Install Missing"))->click(); // one package each: the first fails, the second does not
        QVERIFY(!button(QStringLiteral("REPAIR"))->isEnabled());
        QVERIFY(!button(QStringLiteral("REINSTALL ALL"))->isEnabled());
        QTRY_VERIFY2(shown().contains(QStringLiteral("Not everything was installed: error: Failed to fetch")),
                     qPrintable(shown()));
        QVERIFY2(shown().contains(QStringLiteral("3 packages — 2 missing")), qPrintable(shown()));
        QCOMPARE(setup().checks, 2); // what it changed is looked at
        QVERIFY(button(QStringLiteral("REPAIR"))->isEnabled());
        setup().end_check();

        setup().env.remove(QStringLiteral("FAKE_UV_FAILS_IN"));
        QTRY_VERIFY(button(QStringLiteral("Install Missing"))->isEnabled());
        button(QStringLiteral("Install Missing"))->click();
        QTRY_VERIFY2(shown().contains(QStringLiteral("Installation finished")), qPrintable(shown()));
        QVERIFY(!shown().contains(QStringLiteral("Not everything was installed")));
    }

    void a_repair_that_begins_meanwhile_ends_the_install() {
        setup().status = {.venv_numpy1_created = true, .venv_numpy2_created = true, .core_ready = true};
        open();
        setup().end_check();
        QTRY_VERIFY(listed());
        button(QStringLiteral("Install Missing"))->click();
        setup().repairing = true; // from the status bar, while the first of two batches installs
        QTRY_VERIFY2(shown().contains(QStringLiteral("A repair of the Python environment has begun")),
                     qPrintable(shown()));
        QVERIFY(!table()->isVisible());
        QCOMPARE(setup().checks, 1);
    }
};

/// uv as the page uses it: `pip list` and `pip install`.
static int fake_uv(const QStringList& args) {
    const QString python = args.value(args.indexOf(QStringLiteral("--python")) + 1);
    if (args.value(1) == QLatin1String("list")) {
        std::fputs("Package  Version\n-------- -------\npip      24.0\n", stdout);
        if (python.contains(QLatin1String("venv-numpy2")))
            std::fputs("yfinance 0.2.66\n", stdout);
        return 0;
    }
    std::fputs("Using Python 3.11.9 environment at: here\n", stderr);
    const QString failing = qEnvironmentVariable("FAKE_UV_FAILS_IN");
    if (!failing.isEmpty() && python.contains(failing)) {
        std::fputs("error: Failed to fetch: `https://pypi.org/simple/vectorbt/`\n  Caused by: no route\n", stderr);
        return 2;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && qstrcmp(argv[1], "pip") == 0) {
        QStringList args;
        for (int i = 1; i < argc; ++i)
            args << QString::fromLocal8Bit(argv[i]);
        return fake_uv(args);
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstPythonEnvSection t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_python_env_section.moc"

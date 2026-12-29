#include "ui/widgets/HealthFix.h"

#include "python/PythonSetupManager.h"
#include "ui/notifications/NotificationService.h"
#include "ui/widgets/Requirements.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>

namespace fincept::ui {

namespace {

struct HealthFixText {
    Q_DECLARE_TR_FUNCTIONS(fincept::ui::HealthFix)
};

/// True when the user agrees. Cancel is the default: a repair cannot be stopped half-way.
bool hfix_ask(QWidget* context, const QString& text, const QString& info, const QString& yes) {
    QMessageBox box(QMessageBox::Question, HealthFixText::tr("Repair the Python environment"), text,
                    QMessageBox::NoButton, context);
    box.setInformativeText(info);
    auto* go = box.addButton(yes, QMessageBox::AcceptRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(box.addButton(QMessageBox::Cancel)));
    box.exec();
    return box.clickedButton() == go;
}

} // namespace

void repair_python_environment(QWidget* context) {
    using python::PythonSetupManager;
    using python::RepairStart;
    using Severity = ToastService::Severity;
    auto& setup = PythonSetupManager::instance();
    const QPointer<QWidget> window = context ? context->window() : nullptr;
    if (!hfix_ask(window, HealthFixText::tr("Repair the Python environment now?"),
                  HealthFixText::tr("It checks the installed libraries and renews the damaged ones, at the versions "
                                    "they had. This can take a few minutes. Prices, charts and analytics pause "
                                    "meanwhile; the bottom bar shows the progress."),
                  HealthFixText::tr("Repair")))
        return;
    RepairStart start = setup.repair();
    if (start == RepairStart::ProgramsRunning) {
        if (!hfix_ask(window, HealthFixText::tr("Stop these programs first?"),
                      HealthFixText::tr("They run from the environment that is to be repaired:\n%1\nWhat they have not "
                                        "finished is lost.")
                          .arg(setup.running_programs().join(QLatin1Char('\n'))),
                      HealthFixText::tr("Stop them and repair")))
            return;
        start = setup.repair({.stop_programs = true});
    }
    switch (start) {
        case RepairStart::Started:
            return; // its result is announced by PythonSetupManager
        case RepairStart::ProgramsRunning:
            ToastService::instance().post(
                Severity::Warning, HealthFixText::tr("A Python program is still running. Try again in a moment."),
                QStringLiteral("python:repair"));
            return;
        case RepairStart::Busy:
            ToastService::instance().post(Severity::Info,
                                          HealthFixText::tr("The Python environment is being installed or repaired "
                                                            "already."),
                                          QStringLiteral("python:repair"));
            return;
        case RepairStart::NothingInstalled:
            break;
    }
    SetupLink link; // nothing to repair: it has to be installed
    link.screen_id = QStringLiteral("settings");
    link.section = QStringLiteral("python_env");
    open_setup_link(link, window);
}

void fix_health_issue(const HealthIssue& issue, QWidget* context) {
    SetupLink link;
    switch (issue.fix) {
        case HealthIssue::Fix::None:
            return;
        case HealthIssue::Fix::RepairPython:
            repair_python_environment(context);
            return;
        case HealthIssue::Fix::OpenSettings:
            link.screen_id = QStringLiteral("settings");
            link.section = issue.target;
            link.focus = issue.focus;
            break;
        case HealthIssue::Fix::OpenScreen:
            link.screen_id = issue.target;
            break;
    }
    open_setup_link(link, context);
}

} // namespace fincept::ui

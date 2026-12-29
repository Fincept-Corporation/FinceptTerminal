#pragma once
// TEST STUB for tst_python_runner: a finished setup whose numpy-2 interpreter is the test's own
// executable, and whose numpy-1 interpreter is a file that cannot be started. The test plays a
// repair with `repairing`, `analytics_interpreter` and the signals.

#include <QCoreApplication>
#include <QObject>
#include <QString>

namespace fincept::python {

enum class SetupScope : int { Essentials = 0, Full = 1 };

class PythonSetupManager : public QObject {
    Q_OBJECT
  public:
    static PythonSetupManager& instance() {
        static PythonSetupManager m;
        return m;
    }
    QString broken_interpreter;
    QString analytics_interpreter = QCoreApplication::applicationFilePath();
    bool repairing = false;
    bool installing = false;

    bool is_running() const { return installing; }
    bool is_repairing() const { return repairing; }
    bool holds_programs() const { return repairing && !installing; }
    bool is_core_ready() const { return true; }
    SetupScope running_scope() const { return SetupScope::Full; }
    int overall_percent() const { return 100; }
    QString install_dir() const { return QCoreApplication::applicationDirPath(); }
    QString explain_missing_module(const QString& text, const QString&) const { return text; }
    QString python_path(const QString& venv = QStringLiteral("venv-numpy2")) const {
        return venv == QLatin1String("venv-numpy1") ? broken_interpreter : analytics_interpreter;
    }

  signals:
    void setup_complete(bool success, const QString& error);
    void core_ready();
    void running_changed(bool running);
};

} // namespace fincept::python

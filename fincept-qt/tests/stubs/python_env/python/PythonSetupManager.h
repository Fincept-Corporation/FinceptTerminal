#pragma once
// TEST STUB — shadows src/python/PythonSetupManager.h for tst_python_env_section: what
// screens/settings/PythonEnvSection uses of it, with a state the test sets and counts of what
// the page asked for. uv is the test program itself (see its main()).

#include <QDateTime>
#include <QFileInfo>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace fincept::python {

struct SetupStatus {
    bool venv_numpy1_created = false;
    bool venv_numpy2_created = false;
    bool core_ready = false;
    bool full_requested = false;
    bool full_ready = false;
};

enum class SetupScope : int { Essentials = 0, Full = 1 };

struct SetupSnapshot {
    bool running = false;
    bool finished = false;
    bool succeeded = false;
    bool cancelled = false;
    SetupScope scope = SetupScope::Essentials;
    int overall_percent = 0;
};

struct SetupProgress {
    int overall = 0;
};

struct EnvironmentHealth {
    enum class State { NotChecked, Checking, Works, Damaged };
    State state = State::NotChecked;
    QString problem;
    QDateTime checked_at;
};

struct RepairOptions {
    bool stop_programs = false;
    bool rebuild_all = false;
};

enum class RepairStart { Started, ProgramsRunning, Busy, NothingInstalled };

class PythonSetupManager : public QObject {
    Q_OBJECT
  public:
    static PythonSetupManager& instance() {
        static PythonSetupManager m;
        return m;
    }

    // ── what the test sets ──
    SetupStatus status;
    SetupSnapshot snap;
    EnvironmentHealth now;
    bool repairing = false;
    QStringList programs;
    QString folder; ///< holds venv-numpy1/python and venv-numpy2/python
    QString uv;
    QProcessEnvironment env;

    // ── what the page asked for ──
    int checks = 0;
    int setups = 0;
    QList<RepairOptions> repairs;

    void reset() {
        status = {};
        snap = {};
        now = {};
        repairing = false;
        programs.clear();
        env = QProcessEnvironment::systemEnvironment();
        checks = setups = 0;
        repairs.clear();
    }

    SetupStatus check_status() const { return status; }
    SetupSnapshot snapshot() const { return snap; }
    bool is_core_ready() const { return status.core_ready; }
    bool is_full_installed() const { return status.full_ready; }
    bool is_full_requested() const { return status.full_requested; }
    void set_background_mode() {}
    void run_setup() { ++setups; }
    void request_full_install() {}

    EnvironmentHealth health() const { return now; }
    void check_health() {
        if (snap.running || repairing || now.state == EnvironmentHealth::State::Checking)
            return;
        ++checks;
        now.state = EnvironmentHealth::State::Checking;
        emit health_changed();
    }
    void end_check(const QString& problem = {}) {
        now.state = problem.isEmpty() ? EnvironmentHealth::State::Works : EnvironmentHealth::State::Damaged;
        now.problem = problem;
        now.checked_at = QDateTime::currentDateTime();
        emit health_changed();
    }
    RepairStart repair(const RepairOptions& options = {}) {
        if (snap.running || repairing)
            return RepairStart::Busy;
        if (!options.stop_programs && !programs.isEmpty())
            return RepairStart::ProgramsRunning;
        repairs << options;
        repairing = true;
        emit health_changed();
        return RepairStart::Started;
    }
    void end_repair(bool success) {
        repairing = false;
        now.state = success ? EnvironmentHealth::State::Works : EnvironmentHealth::State::Damaged;
        if (success)
            now.problem.clear();
        now.checked_at = QDateTime::currentDateTime();
        emit repair_finished(success, QStringLiteral("done"));
        emit health_changed();
    }
    bool is_repairing() const { return repairing; }
    QStringList running_programs() const { return programs; }

    QString uv_path() const { return uv; }
    QString python_path(const QString& venv) const { return folder + QLatin1Char('/') + venv + QStringLiteral("/python"); }
    QProcessEnvironment uv_environment() const { return env; }
    QString find_requirements_file(const QString& name) const { return name; }
    static QStringList read_requirement_lines(const QString& path) {
        return path.contains(QLatin1String("numpy1"))
                   ? QStringList{QStringLiteral("vectorbt==0.28.1")}
                   : QStringList{QStringLiteral("yfinance==0.2.66"), QStringLiteral("numpy>=2.2.3,<3.0")};
    }
    static QString requirement_name(const QString& spec) {
        return spec.section(QLatin1Char('='), 0, 0).section(QLatin1Char('>'), 0, 0);
    }
    static QString canonical_package_name(const QString& name) { return name.toLower(); }

  signals:
    void progress_changed(const fincept::python::SetupProgress& progress);
    void setup_complete(bool success, const QString& error);
    void running_changed(bool running);
    void health_changed();
    void repair_finished(bool success, const QString& message);
};

} // namespace fincept::python

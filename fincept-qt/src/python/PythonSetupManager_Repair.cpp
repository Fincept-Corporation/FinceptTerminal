// src/python/PythonSetupManager_Repair.cpp
//
// Health and repair of the installed Python environments.
//
//   repair() ─▶ check ─▶ nothing damaged ─────────────────────────────▶ repair_finished(true)
//                 ▲  └─▶ stop what runs from it ─▶ set it aside ─▶ install run
//                 └──────────────────────────────────── worked ──────────┤
//                                    put the old one back ◀── failed ────┘
//
// All state lives on the GUI thread. What blocks (running interpreters, reading file lists,
// moving and deleting folders) runs on the global thread pool, which QCoreApplication drains
// before this singleton goes; its results come back as queued calls.
#include "core/logging/Logger.h"
#include "core/privacy/LogRedact.h"
#include "core/process/ProcessTree.h"
#include "python/PythonEnvRelocation.h"
#include "python/PythonEnvRepair.h"
#include "python/PythonSetupManager.h"
#include "ui/notifications/NotificationService.h" // ToastService

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::python {

namespace {

constexpr const char* kPsrTag = "PythonRepair";
constexpr const char* kPsrAnalytics = "venv-numpy2";

/// While something is damaged: the interpreter, then an environment, then once more without the download cache.
constexpr int kPsrMaxInstalls = 3;
/// How long to wait for programs that started after the user agreed to a repair.
constexpr int kPsrWaitStepMs = 500;
constexpr int kPsrWaitMs = 60 * 1000;

QString psr_env_name(const QString& venv) {
    return venv == QLatin1String(kPsrAnalytics) ? PythonSetupManager::tr("The analytics environment (%1)").arg(venv)
                                                : PythonSetupManager::tr("The trading environment (%1)").arg(venv);
}

QString psr_first_names(const QStringList& names) {
    constexpr qsizetype kShown = 3;
    const QString shown = names.mid(0, kShown).join(QStringLiteral(", "));
    return names.size() <= kShown ? shown
                                  : PythonSetupManager::tr("%1 and %2 more").arg(shown).arg(names.size() - kShown);
}

/// What is wrong, for the user; empty when everything installed works.
QString psr_describe(const envrepair::Inspection& found) {
    using relocation::VenvVerdict;
    if (!found.base_problem.isEmpty())
        return PythonSetupManager::tr("The Python interpreter does not work (%1).").arg(found.base_problem);
    QStringList lines;
    for (const envrepair::EnvReport& env : found.envs) {
        const QString name = psr_env_name(env.verdict.venv);
        if (env.absent() || env.works())
            continue;
        if (env.verdict.state == VenvVerdict::Broken)
            lines << PythonSetupManager::tr("%1 does not start (%2).").arg(name, env.verdict.detail);
        else if (!env.damaged.isEmpty())
            lines << PythonSetupManager::tr("%1 has damaged packages: %2.").arg(name, psr_first_names(env.damaged));
        else
            lines
                << PythonSetupManager::tr("%1 cannot load its essential libraries (%2).").arg(name, env.verdict.detail);
    }
    return lines.join(QLatin1Char(' '));
}

/// The terminal's programs that run from one of `dirs`.
QList<QProcess*> psr_programs(const QStringList& dirs) {
    QList<QProcess*> out;
    for (const QString& dir : dirs)
        out << process::running_from(dir);
    return out;
}

/// Script (or module) name of a Python process; never its other arguments.
QString psr_program_name(const QProcess* p) {
    const QStringList args = p->arguments();
    for (qsizetype i = 0; i < args.size(); ++i) {
        if (args[i] == QLatin1String("-m"))
            return args.value(i + 1);
        if (!args[i].startsWith(QLatin1Char('-')))
            return QFileInfo(args[i]).fileName();
    }
    return QFileInfo(p->program()).fileName();
}

/// Names of the programs whose end the user would notice, each once.
QStringList psr_names(const QList<QProcess*>& programs) {
    QStringList out;
    for (const QProcess* p : programs) {
        const QString name = psr_program_name(p);
        // PythonWorker's market data service starts again by itself.
        const bool market_data =
            name == QLatin1String("yfinance_data.py") && p->arguments().contains(QLatin1String("--daemon"));
        if (!market_data && !out.contains(name))
            out << name;
    }
    return out;
}

QStringList psr_env_dirs(const QString& root) {
    QStringList out;
    for (const char* venv : relocation::kVenvNames)
        out << root + QLatin1Char('/') + QLatin1String(venv);
    return out;
}

void psr_toast(bool good, const QString& message) {
    using Toast = fincept::ui::ToastService;
    Toast::instance().post(good ? Toast::Severity::Success : Toast::Severity::Warning, message,
                           QStringLiteral("python-setup"));
}

} // namespace

struct PythonSetupManager::Repair {
    RepairOptions options;
    SetupScope scope = SetupScope::Essentials;
    int installs = 0;              // runs started so far
    int waited_ms = 0;             // for programs to end by themselves
    QHash<QString, QString> moved; // folder → where it went for the last install, which it outlives if that fails
    QSet<QString> renewed;         // every folder replaced so far
    QStringList packages_before;   // what the environments held at the beginning
    std::atomic<bool> stop{false};
};

EnvironmentHealth PythonSetupManager::health() const {
    QMutexLocker lock(&mutex_);
    return health_;
}

// ─────────────────────────────────────────────────────────────────────────────
// Check
// ─────────────────────────────────────────────────────────────────────────────

void PythonSetupManager::check_health() {
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this]() { check_health(); }, Qt::QueuedConnection);
        return;
    }
    if (!running_.load() && !repairing_.load() && !check_stop_)
        start_check();
}

void PythonSetupManager::start_check() {
    const auto stop = std::make_shared<std::atomic<bool>>(false);
    check_stop_ = stop;
    check_asked_ = false;
    {
        QMutexLocker lock(&mutex_);
        known_health_ = health_.state;
        health_.state = EnvironmentHealth::State::Checking;
    }
    emit health_changed();

    const QString root = install_dir();
    const QString base = base_python_path();
    // Only an install that went through promises that everything in its lock file is there.
    const SetupStatus st = check_status();
    QSet<QString> complete;
    if (st.venv_numpy1_ready)
        complete << QLatin1String(relocation::kVenvNames[0]);
    if (st.venv_numpy2_ready)
        complete << QLatin1String(relocation::kVenvNames[1]);
    PythonSetupManager* const self = this; // outlives the global pool (see the file header)
    (void)QtConcurrent::run([self, stop, root, base, complete]() {
        envrepair::Inspection found = envrepair::inspect(root, base, complete, *stop);
        QMetaObject::invokeMethod(
            self,
            [self, stop, found = std::move(found)]() {
                if (self->check_stop_ != stop)
                    return; // ended early
                self->check_stop_.reset();
                self->on_checked(found);
            },
            Qt::QueuedConnection);
    });
}

void PythonSetupManager::stop_check() {
    if (!check_stop_)
        return;
    check_stop_->store(true);
    check_stop_.reset();
    {
        QMutexLocker lock(&mutex_);
        health_.state = known_health_; // nothing new was learnt
    }
    emit health_changed();
}

void PythonSetupManager::on_checked(const envrepair::Inspection& found) {
    using State = EnvironmentHealth::State;
    const QString problem = psr_describe(found);
    const bool anything = std::any_of(found.envs.cbegin(), found.envs.cend(),
                                      [](const envrepair::EnvReport& env) { return !env.absent(); });
    {
        QMutexLocker lock(&mutex_);
        health_.state = !problem.isEmpty() ? State::Damaged : anything ? State::Works : State::NotChecked;
        health_.problem = problem;
        health_.checked_at = QDateTime::currentDateTime();
    }
    if (problem.isEmpty())
        LOG_INFO(kPsrTag, "Python environments checked, no damage found");
    else
        LOG_WARN(kPsrTag, "Python environment damaged: " + privacy::redact_text(problem));
    emit health_changed();

    if (repair_) {
        continue_repair(found);
    } else if (problem.isEmpty()) {
        damage_told_.clear();
    } else if (problem != damage_told_) {
        damage_told_ = problem;
        psr_toast(false, tr("The Python environment is damaged. %1 Repair it in Settings → Python Env.").arg(problem));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Repair
// ─────────────────────────────────────────────────────────────────────────────

QStringList PythonSetupManager::running_programs() const {
    return psr_names(psr_programs(psr_env_dirs(install_dir())));
}

RepairStart PythonSetupManager::repair(const RepairOptions& options) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (running_.load() || repairing_.load())
        return RepairStart::Busy;
    const QString root = install_dir();
    const QStringList envs = psr_env_dirs(root);
    if (base_python_path().isEmpty() && !QFileInfo::exists(relocation::repair_flag_path(root)) &&
        std::none_of(envs.cbegin(), envs.cend(), [](const QString& dir) { return QFileInfo::exists(dir); }))
        return RepairStart::NothingInstalled;
    if (!options.stop_programs && !running_programs().isEmpty())
        return RepairStart::ProgramsRunning;

    repair_ = std::make_shared<Repair>();
    repair_->options = options;
    // Asked before anything is moved: which environments exist is part of the answer.
    repair_->scope = is_full_requested() ? SetupScope::Full : SetupScope::Essentials;
    repairing_.store(true);
    holds_programs_.store(true);
    repair_offline_done_.store(false); // the download cache first, then the network
    if (tidy_stop_)
        tidy_stop_->store(true); // it must not take what is set aside from now on for an old leftover
    set_background_mode();
    LOG_INFO(kPsrTag,
             QString("Python repair started scope=%1 stop_programs=%2 rebuild_all=%3")
                 .arg(repair_->scope == SetupScope::Full ? QStringLiteral("full") : QStringLiteral("essentials"))
                 .arg(options.stop_programs)
                 .arg(options.rebuild_all));
    if (!check_stop_) // a check that is already going on serves as well
        start_check();
    return RepairStart::Started;
}

void PythonSetupManager::continue_repair(const envrepair::Inspection& found) {
    const QString root = install_dir();
    Repair& r = *repair_;

    QStringList dirs;
    QStringList damaged;
    QStringList installed;
    for (const envrepair::EnvReport& env : found.envs) {
        installed << env.installed;
        const QString dir = root + QLatin1Char('/') + env.verdict.venv;
        // Asked in every round: the files of one that works may not have been let go in the one before.
        const bool to_renew = r.options.rebuild_all && !r.renewed.contains(dir);
        if (env.absent() || (env.works() && !to_renew))
            continue;
        dirs << dir;
        damaged << env.damaged;
    }
    if (r.installs == 0)
        r.packages_before = installed;
    if (!found.base_problem.isEmpty()) {
        // Nothing runs without the interpreter. It is replaced alone: the environments are
        // built on this very path and may be fine once it is back. Not when all are to be
        // renewed: the install would first note the versions they have now as those to keep.
        if (!r.options.rebuild_all)
            dirs.clear();
        const QDir python(root + QStringLiteral("/python"));
        for (const QString& name : python.entryList({QStringLiteral("cpython-%1-*").arg(QLatin1String(kPythonVersion))},
                                                    QDir::Dirs | QDir::NoDotAndDotDot))
            dirs << python.filePath(name);
    }

    const SetupStatus st = check_status();
    const bool incomplete = st.needs_setup || st.needs_package_sync;
    if (found.works() && dirs.isEmpty() && (r.installs > 0 || !incomplete)) {
        QString message = tr("The Python environment works. Nothing had to be repaired.");
        if (r.installs > 0) {
            message = tr("The Python environment was repaired and works.");
            QStringList gone;
            for (const QString& name : std::as_const(r.packages_before)) {
                if (!installed.contains(name) && !gone.contains(name))
                    gone << name;
            }
            if (!gone.isEmpty())
                message += QLatin1Char(' ') +
                           tr("Not installed again, because the terminal does not use them: %1.").arg(gone.join(", "));
        }
        end_repair(true, message);
        return;
    }
    if (!found.works() && r.installs >= kPsrMaxInstalls) {
        end_repair(false, tr("The Python environment was installed anew and is still damaged. %1 An antivirus program "
                             "may be removing its files: allow the folder %2 there, then repair again.")
                              .arg(psr_describe(found), QDir::toNativeSeparators(root)));
        return;
    }
    // Without its requirements an environment cannot be installed: then a damaged one is better than none.
    for (const char* file : {"requirements-numpy1.txt", "requirements-numpy2.txt", "requirements-numpy2-core.txt"}) {
        if (find_requirements_file(QLatin1String(file)).isEmpty()) {
            end_repair(false, tr("Setup file missing: %1 — reinstall Fincept Terminal.").arg(QLatin1String(file)));
            return;
        }
    }
    free_and_replace(dirs, damaged);
}

void PythonSetupManager::free_and_replace(const QStringList& dirs, const QStringList& damaged_packages) {
    Repair& r = *repair_;
    const QString root = install_dir();
    // The interpreter lies under python/: without it nothing of the environments goes on.
    const bool base = std::any_of(dirs.cbegin(), dirs.cend(), [&root](const QString& d) {
        return d.startsWith(root + QStringLiteral("/python/"));
    });
    const QList<QProcess*> programs = psr_programs(base ? psr_env_dirs(root) : dirs);
    if (const QStringList names = psr_names(programs); !names.isEmpty() && !r.options.stop_programs) {
        // None ran when the repair was asked for. Most of what starts meanwhile is over in seconds.
        if (r.waited_ms >= kPsrWaitMs) {
            end_repair(false, tr("Not repaired, because these Python programs run from the environment that has to be "
                                 "replaced: %1. Repair again to have them stopped.")
                                  .arg(names.join(", ")));
            return;
        }
        r.waited_ms += kPsrWaitStepMs;
        QTimer::singleShot(kPsrWaitStepMs, this, [this, going = repair_, dirs, damaged_packages]() {
            if (repair_ == going)
                free_and_replace(dirs, damaged_packages);
        });
        return;
    }
    for (QProcess* p : programs) {
        LOG_INFO(kPsrTag, "Stopping a Python program for the repair script=" + psr_program_name(p));
        process::stop_tree(p, tr("Stopped, because the Python environment is being repaired."));
    }
    replace(dirs, damaged_packages);
}

void PythonSetupManager::replace(const QStringList& dirs, const QStringList& damaged_packages) {
    const QString root = install_dir();
    const QString analytics = root + QLatin1Char('/') + QLatin1String(kPsrAnalytics);
    if (dirs.contains(analytics) || std::any_of(dirs.cbegin(), dirs.cend(), [&root](const QString& d) {
            return d.startsWith(root + QStringLiteral("/python/"));
        }))
        core_ready_.store(false); // nothing starts from it until it is back
    if (repair_->scope == SetupScope::Full)
        remember_full_request(); // what else says so is about to be moved away

    PythonSetupManager* const self = this;
    (void)QtConcurrent::run([self, going = repair_, root, dirs, damaged_packages]() {
        // First of all: should the terminal end in the middle, its next start goes on with the install.
        const QString flag = relocation::repair_flag_path(root);
        const bool had_flag = QFileInfo::exists(flag);
        QSaveFile f(flag);
        if (!f.open(QIODevice::WriteOnly) || f.write("repair\n") < 0 || !f.commit())
            LOG_WARN(kPsrTag, "Could not write the repair flag path=" + privacy::redact_home(flag));
        QHash<QString, QString> moved;
        for (const QString& dir : dirs) {
            const QString aside = envrepair::set_aside(root, dir, going->stop);
            if (!aside.isEmpty())
                moved.insert(dir, aside);
        }
        if (moved.isEmpty() && !dirs.isEmpty() && !had_flag)
            QFile::remove(flag);
        if (going->stop.load()) { // cancelled: as if nothing had been
            const std::atomic<bool> never{false};
            bool all_back = true;
            for (auto it = moved.cbegin(); it != moved.cend(); ++it)
                all_back = envrepair::put_back(root, it.value(), it.key(), never) && all_back;
            if (all_back && !had_flag)
                QFile::remove(flag);
        }
        QMetaObject::invokeMethod(
            self,
            [self, going, dirs, moved, damaged_packages]() {
                if (self->repair_ == going)
                    self->on_set_aside(dirs, moved, damaged_packages);
                else
                    (void)self->check_status(); // cancelled meanwhile: core_ready_ as the disk says
            },
            Qt::QueuedConnection);
    });
}

void PythonSetupManager::on_set_aside(const QStringList& dirs, const QHash<QString, QString>& moved,
                                      const QStringList& damaged_packages) {
    if (moved.isEmpty() && !dirs.isEmpty()) {
        (void)check_status(); // core_ready_ as before
        const bool one_env = dirs.size() == 1 && psr_env_dirs(install_dir()).contains(dirs.first());
        QString message =
            tr("%1 could not be replaced: a program has one of its files open. Close other programs that "
               "may use it, then repair again.")
                .arg(one_env ? psr_env_name(QFileInfo(dirs.first()).fileName()) : tr("The Python environment"));
        if (repair_->installs == 0)
            message += QLatin1Char(' ') + tr("Nothing was changed.");
        end_repair(false, message);
        return;
    }
    Repair& r = *repair_;
    // Damaged again right after it was installed: then its packages came damaged from the download cache.
    const bool again =
        std::any_of(moved.keyBegin(), moved.keyEnd(), [&r](const QString& dir) { return r.renewed.contains(dir); });
    uncached_packages_ = again ? damaged_packages : QStringList();
    r.moved = moved;
    r.renewed.unite(QSet<QString>(moved.keyBegin(), moved.keyEnd()));
    ++r.installs;
    holds_programs_.store(false); // what needs a missing environment is told that it is being installed
    run_setup(r.scope);
}

void PythonSetupManager::repair_run_ended(bool success, const QString& error) {
    if (success) {
        start_check(); // on_checked() → continue_repair()
        return;
    }
    if (repair_->moved.isEmpty()) {
        end_repair(false, tr("The Python environment could not be installed. %1").arg(error));
        return;
    }
    // A damaged environment is better than none.
    PythonSetupManager* const self = this;
    (void)QtConcurrent::run([self, going = repair_, old = repair_->moved, root = install_dir(), error]() {
        const std::atomic<bool> never{false}; // also when the terminal is closing
        bool all_back = true;
        for (auto it = old.cbegin(); it != old.cend(); ++it)
            all_back = envrepair::put_back(root, it.value(), it.key(), never) && all_back;
        if (all_back)
            QFile::remove(relocation::repair_flag_path(root));
        QMetaObject::invokeMethod(
            self,
            [self, going, all_back, error]() {
                if (self->repair_ != going)
                    return;
                if (self->check_status().core_ready)
                    emit self->core_ready(); // who waits for an interpreter has the old one again
                self->end_repair(false, all_back
                                            ? tr("The Python environment could not be installed anew, so the old "
                                                 "one was put back. %1")
                                                  .arg(error)
                                            : tr("The Python environment could not be installed anew. The terminal "
                                                 "tries again at its next start. %1")
                                                  .arg(error));
            },
            Qt::QueuedConnection);
    });
}

void PythonSetupManager::end_repair(bool success, const QString& message, bool tell) {
    if (!repair_)
        return;
    repair_->stop.store(true);
    repair_.reset();
    uncached_packages_.clear();
    repairing_.store(false);
    holds_programs_.store(false);
    LOG_INFO(kPsrTag, QString("Python repair ended success=%1 message=\"%2\"")
                          .arg(success)
                          .arg(privacy::redact_text(message.section(QLatin1Char('\n'), 0, 0)).left(300)));
    damage_told_ = health().problem; // told with the message
    if (tell)
        psr_toast(success, message.section(QLatin1Char('\n'), 0, 0));
    tidy_up();
    emit repair_finished(success, message);
    emit health_changed();
    if (std::exchange(setup_asked_, false))
        QTimer::singleShot(0, this, [this]() { run_setup(); });
}

void PythonSetupManager::tidy_up() {
    const QString root = install_dir();
    // With an install outstanding a set-aside folder is all there is of that environment.
    if (tidy_stop_ || repairing_.load() || running_.load() || QFileInfo::exists(relocation::repair_flag_path(root)))
        return;
    const auto stop = std::make_shared<std::atomic<bool>>(false);
    tidy_stop_ = stop;
    PythonSetupManager* const self = this;
    (void)QtConcurrent::run([self, stop, root]() {
        envrepair::remove_set_aside(root, *stop);
        QMetaObject::invokeMethod(self, [self]() { self->tidy_stop_.reset(); }, Qt::QueuedConnection);
    });
}

} // namespace fincept::python

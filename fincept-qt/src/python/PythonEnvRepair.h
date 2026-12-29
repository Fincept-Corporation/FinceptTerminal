#pragma once
// PythonEnvRepair.h — the file side of PythonSetupManager::repair(): which of the installed
// Python environments are damaged, and moving a damaged one out of the way and back.
//
// Damaged means that the interpreter does not start, that an essential library cannot be
// imported, or that files are gone. Every installed package carries the list of its files
// (RECORD), so what an antivirus took away or a crash left empty is found by name, in all
// packages, without importing them.
//
// Every function here blocks: worker threads only. Raising `stop` ends it early; its result
// then means nothing.

#include "python/PythonEnvRelocation.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <atomic>

namespace fincept::python::envrepair {

/// One environment, packages included.
struct EnvReport {
    relocation::VenvVerdict verdict;
    QStringList damaged;   ///< packages with missing, empty or altered files, or missing altogether
    QStringList installed; ///< every package, by name

    bool absent() const { return verdict.state == relocation::VenvVerdict::Absent; }
    bool works() const { return verdict.state == relocation::VenvVerdict::Ok && damaged.isEmpty(); }
};

struct Inspection {
    QString base_problem;  ///< why the interpreter under the environments does not run; empty when it does
    QList<EnvReport> envs; ///< one per relocation::kVenvNames, in that order

    bool works() const;
};

/// Looks at every environment under `root`. `base_python` is the managed CPython they are
/// built on. In the environments named in `complete` everything their lock file lists must be
/// there: their last install went through. Changes nothing.
Inspection inspect(const QString& root, const QString& base_python, const QSet<QString>& complete,
                   const std::atomic<bool>& stop);

/// The packages of a site-packages folder. `altered`: also compare the content of every file
/// with its checksum, which reads them all.
struct PackageScan {
    QStringList installed;
    QStringList damaged;
};
PackageScan scan_packages(const QString& site_packages, bool altered, const std::atomic<bool>& stop);

/// Renames `dir` to `<root>/<name>.unusable-<time>`, trying again for a few seconds: an
/// antivirus or an indexer holds files open for moments. Empty when it stays in use.
QString set_aside(const QString& root, const QString& dir, const std::atomic<bool>& stop);
/// Undoes set_aside(); whatever is at `dir` now is set aside in its place.
bool put_back(const QString& root, const QString& aside, const QString& dir, const std::atomic<bool>& stop);
/// Deletes what set_aside() left under `root`. Files of a program that still runs stay for the next time.
void remove_set_aside(const QString& root, const std::atomic<bool>& stop);

/// The versions an environment held outlive it: they are known to work together and are in the
/// download cache. Kept beside it by set_aside(); the next install of that environment takes
/// them as its preference. Empty path when there is nothing.
QString kept_lock_path(const QString& root, const QString& venv);

} // namespace fincept::python::envrepair

#include "python/PythonEnvRepair.h"

#include "core/logging/Logger.h"
#include "core/privacy/LogRedact.h"
#include "python/PythonSetupManager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QThread>

#include <algorithm>
#include <utility>

namespace fincept::python::envrepair {
namespace {

constexpr const char* kEnvRepairTag = "PythonRepair";
constexpr const char* kEnvRepairLock = "requirements.lock"; // PythonSetupManager::lock_path()
constexpr int kEnvRepairRenameMs = 5000;

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kEnvRepairPathCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kEnvRepairPathCase = Qt::CaseSensitive;
#endif

/// A path relative to site-packages as a key: RECORD and the disk may differ in case on Windows.
QString envrepair_key(const QString& relative) {
    return kEnvRepairPathCase == Qt::CaseInsensitive ? relative.toLower() : relative;
}

QString envrepair_site_packages(const QString& venv_dir) {
#ifdef Q_OS_WIN
    return venv_dir + QStringLiteral("/Lib/site-packages");
#else
    const QStringList python =
        QDir(venv_dir + QStringLiteral("/lib")).entryList({QStringLiteral("python*")}, QDir::Dirs);
    return venv_dir + QStringLiteral("/lib/") + python.value(0) + QStringLiteral("/site-packages");
#endif
}

struct RecordLine {
    QString path;
    QString hash; ///< "sha256=…", or empty
    qint64 size = -1;
};

/// `path,hash,size`; only the path can hold a comma, and is quoted then.
RecordLine envrepair_parse_record(const QString& line) {
    const qsizetype last = line.lastIndexOf(QLatin1Char(','));
    const qsizetype before = last > 0 ? line.lastIndexOf(QLatin1Char(','), last - 1) : -1;
    if (before <= 0)
        return {};
    RecordLine r;
    r.path = line.left(before);
    if (r.path.size() > 1 && r.path.startsWith(QLatin1Char('"')) && r.path.endsWith(QLatin1Char('"')))
        r.path = r.path.mid(1, r.path.size() - 2).replace(QLatin1String("\"\""), QLatin1String("\""));
    r.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    r.hash = line.mid(before + 1, last - before - 1);
    bool ok = false;
    const qint64 size = line.mid(last + 1).toLongLong(&ok);
    r.size = ok ? size : -1;
    return r;
}

/// False when the file does not have the checksum its package recorded.
bool envrepair_content_matches(const QString& path, const QString& recorded) {
    const QString prefix = QStringLiteral("sha256=");
    if (!recorded.startsWith(prefix))
        return true;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return true; // not readable now is not altered
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f))
        return true;
    const QByteArray actual = hash.result().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return recorded.mid(prefix.size()) == QLatin1String(actual);
}

/// Names a lock file lists that `installed` does not have.
QStringList envrepair_not_installed(const QString& lock_file, const QStringList& installed) {
    QStringList out;
    for (const QString& spec : PythonSetupManager::read_requirement_lines(lock_file)) {
        const QString name = PythonSetupManager::canonical_package_name(PythonSetupManager::requirement_name(spec));
        if (!name.isEmpty() && !installed.contains(name) && !out.contains(name))
            out << name;
    }
    return out;
}

/// Read-only files need their permission changed first on Windows.
void envrepair_remove_tree(const QString& dir, const std::atomic<bool>& stop) {
    const QFileInfoList entries =
        QDir(dir).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo& e : entries) {
        if (stop.load())
            return;
        const QString path = e.filePath();
        if (e.isDir() && !e.isSymLink() && !e.isJunction()) {
            envrepair_remove_tree(path, stop);
        } else if (!QFile::remove(path) && !e.isSymLink()) {
            QFile::setPermissions(path, e.permissions() | QFileDevice::WriteUser);
            QFile::remove(path);
        }
    }
    QDir().rmdir(dir);
}

} // namespace

bool Inspection::works() const {
    return base_problem.isEmpty() &&
           std::all_of(envs.cbegin(), envs.cend(), [](const EnvReport& e) { return e.absent() || e.works(); });
}

PackageScan scan_packages(const QString& site_packages, bool altered, const std::atomic<bool>& stop) {
    PackageScan out;
    // One walk over the folder is far cheaper than asking for every listed file.
    QHash<QString, qint64> sizes;
    QDirIterator it(site_packages, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    const qsizetype prefix = site_packages.size() + 1;
    while (it.hasNext() && !stop.load()) {
        const QFileInfo fi = it.nextFileInfo();
        sizes.insert(envrepair_key(fi.filePath().mid(prefix)), fi.size());
    }

    const QString suffix = QStringLiteral(".dist-info");
    const QStringList dists = QDir(site_packages).entryList({QLatin1Char('*') + suffix}, QDir::Dirs, QDir::Name);
    for (const QString& dist : dists) {
        if (stop.load())
            break;
        const QString name =
            PythonSetupManager::canonical_package_name(dist.chopped(suffix.size()).section(QLatin1Char('-'), 0, -2));
        if (name.isEmpty())
            continue;
        out.installed << name;
        QFile record(site_packages + QLatin1Char('/') + dist + QStringLiteral("/RECORD"));
        if (!record.open(QIODevice::ReadOnly))
            continue; // installed in a way that keeps no list
        const QStringList lines = QString::fromUtf8(record.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString& raw : lines) {
            const RecordLine r = envrepair_parse_record(raw.trimmed());
            // Launchers outside site-packages are not needed to import a package, and bytecode is made anew.
            if (r.path.isEmpty() || r.path.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(r.path) ||
                r.path.endsWith(QLatin1String(".pyc")))
                continue;
            const auto on_disk = sizes.constFind(envrepair_key(r.path));
            const bool gone = on_disk == sizes.cend() || (*on_disk == 0 && r.size > 0);
            if (gone || (altered && !stop.load() &&
                         !envrepair_content_matches(site_packages + QLatin1Char('/') + r.path, r.hash))) {
                out.damaged << name;
                break;
            }
        }
    }
    return out;
}

Inspection inspect(const QString& root, const QString& base_python, const QSet<QString>& complete,
                   const std::atomic<bool>& stop) {
    Inspection out;
    bool any_broken = false;
    for (const char* venv : relocation::kVenvNames) {
        const QString name = QLatin1String(venv);
        const QString dir = root + QLatin1Char('/') + name;
        EnvReport report;
        report.verdict = stop.load() ? relocation::VenvVerdict{} : relocation::verify(root, name, &stop);
        if (!report.absent() && !stop.load()) {
            const QString site = envrepair_site_packages(dir);
            PackageScan scan = scan_packages(site, false, stop);
            if (complete.contains(name))
                scan.damaged << envrepair_not_installed(dir + QLatin1Char('/') + QLatin1String(kEnvRepairLock),
                                                        scan.installed);
            // Every file is there and an import fails all the same: look at what is in the files.
            if (scan.damaged.isEmpty() && report.verdict.state == relocation::VenvVerdict::PackagesMissing)
                scan.damaged = scan_packages(site, true, stop).damaged;
            report.installed = std::move(scan.installed);
            report.damaged = std::move(scan.damaged);
            any_broken = any_broken || report.verdict.state != relocation::VenvVerdict::Ok;
        }
        out.envs << report;
    }
    if (any_broken && !stop.load())
        out.base_problem = relocation::interpreter_problem(base_python, &stop);
    return out;
}

QString kept_lock_path(const QString& root, const QString& venv) {
    return root + QStringLiteral("/.") + venv + QStringLiteral(".versions");
}

QString set_aside(const QString& root, const QString& dir, const std::atomic<bool>& stop) {
    const QString name = QFileInfo(dir).fileName();
    const QString lock = dir + QLatin1Char('/') + QLatin1String(kEnvRepairLock);
    if (QFileInfo::exists(lock)) {
        QFile::remove(kept_lock_path(root, name));
        QFile::copy(lock, kept_lock_path(root, name));
    }
    const QString stem = root + QLatin1Char('/') + name + QStringLiteral(".unusable-") +
                         QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddhhmmss"));
    QString aside = stem;
    for (int n = 2; QFileInfo::exists(aside); ++n)
        aside = stem + QLatin1Char('-') + QString::number(n);
    const QDeadlineTimer deadline(kEnvRepairRenameMs);
    while (!QDir().rename(dir, aside)) {
        if (deadline.hasExpired() || stop.load()) {
            LOG_WARN(kEnvRepairTag,
                     "A Python environment is in use and stays where it is path=" + privacy::redact_home(dir));
            return {};
        }
        QThread::msleep(250);
    }
    return aside;
}

bool put_back(const QString& root, const QString& aside, const QString& dir, const std::atomic<bool>& stop) {
    if (QFileInfo::exists(dir) && set_aside(root, dir, stop).isEmpty())
        return false;
    QFile::remove(kept_lock_path(root, QFileInfo(dir).fileName())); // it has its own again
    return QDir().rename(aside, dir);
}

void remove_set_aside(const QString& root, const std::atomic<bool>& stop) {
    const QStringList left = QDir(root).entryList({QStringLiteral("*.unusable-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& name : left) {
        const QString dir = root + QLatin1Char('/') + name;
        envrepair_remove_tree(dir, stop);
        if (stop.load())
            return;
        LOG_INFO(kEnvRepairTag, QString("Set-aside Python folder %1 name=%2")
                                    .arg(QFileInfo::exists(dir) ? QStringLiteral("still in use, kept for now")
                                                                : QStringLiteral("removed"),
                                         name));
    }
}

} // namespace fincept::python::envrepair

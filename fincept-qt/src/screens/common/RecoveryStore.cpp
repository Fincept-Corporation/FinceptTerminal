// src/screens/common/RecoveryStore.cpp
#include "screens/common/RecoveryStore.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace fincept::screens {

namespace {

const QString kRecoveryInfo = QStringLiteral("info.json");

QSet<QString>& held_recovery_copies() { // folders
    static QSet<QString> held;
    return held;
}

bool replace_file(const QString& path, const QByteArray& bytes) {
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}

} // namespace

RecoveryStore::RecoveryStore(const QString& folder) : folder_(QDir::cleanPath(folder)) {}

QString RecoveryStore::new_id() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString RecoveryStore::path_of(const QString& id, const QString& name) const {
    // Ids come back from saved panel states: nothing in one may lead out of the folder.
    static const QRegularExpression kId(QStringLiteral("^[A-Za-z0-9-]{1,64}$"));
    if (!kId.match(id).hasMatch())
        return {};
    return name.isEmpty() ? folder_ + QLatin1Char('/') + id : folder_ + QLatin1Char('/') + id + QLatin1Char('/') + name;
}

bool RecoveryStore::find(const QString& id, Copy* copy) const {
    const QString path = path_of(id, kRecoveryInfo);
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject info = QJsonDocument::fromJson(f.readAll()).object();
    const QDateTime saved_at =
        QDateTime::fromString(info.value(QLatin1String("saved_at")).toString(), Qt::ISODateWithMs);
    if (!saved_at.isValid())
        return false;
    *copy = {id, info.value(QLatin1String("title")).toString(), info.value(QLatin1String("path")).toString(), saved_at};
    return true;
}

QVector<RecoveryStore::Copy> RecoveryStore::copies() const {
    QVector<Copy> out;
    const QStringList ids = QDir(folder_).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& id : ids)
        if (Copy copy; find(id, &copy))
            out.append(copy);
    std::sort(out.begin(), out.end(), [](const Copy& a, const Copy& b) { return a.saved_at > b.saved_at; });
    return out;
}

QByteArray RecoveryStore::read(const QString& id, const QString& name) const {
    QFile f(path_of(id, name));
    return !f.fileName().isEmpty() && f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

bool RecoveryStore::write(const Copy& copy, const Files& files) const {
    const QString folder = path_of(copy.id);
    if (folder.isEmpty() || !QDir().mkpath(folder))
        return false;
    for (const auto& [name, bytes] : files)
        if (!replace_file(path_of(copy.id, name), bytes))
            return false;
    const QJsonObject info{{QStringLiteral("title"), copy.title},
                           {QStringLiteral("path"), copy.path},
                           {QStringLiteral("saved_at"), copy.saved_at.toUTC().toString(Qt::ISODateWithMs)}};
    return replace_file(path_of(copy.id, kRecoveryInfo), QJsonDocument(info).toJson(QJsonDocument::Compact));
}

bool RecoveryStore::remove(const QString& id) const {
    const QString folder = path_of(id);
    if (folder.isEmpty())
        return false;
    QFile::remove(path_of(id, kRecoveryInfo)); // first, so that half a copy is never offered
    return QDir(folder).removeRecursively();
}

bool RecoveryStore::hold(const QString& id) const {
    const QString folder = path_of(id);
    if (folder.isEmpty() || held_recovery_copies().contains(folder))
        return false;
    held_recovery_copies().insert(folder);
    return true;
}

void RecoveryStore::let_go(const QString& id) const {
    held_recovery_copies().remove(path_of(id));
}

bool RecoveryStore::is_held(const QString& id) const {
    return held_recovery_copies().contains(path_of(id));
}

bool RecoveryWriter::write(quint64 revision, const QString& title, const QString& path,
                           const RecoveryStore::Files& files) {
    QMutexLocker lock(&mutex_);
    if (removed_ || revision < newest_)
        return !removed_; // what is there already is newer
    if (!store_.write({id_, title, path, QDateTime::currentDateTimeUtc()}, files))
        return false;
    newest_ = revision;
    return true;
}

void RecoveryWriter::remove() {
    QMutexLocker lock(&mutex_);
    removed_ = true;
    store_.remove(id_);
}

} // namespace fincept::screens

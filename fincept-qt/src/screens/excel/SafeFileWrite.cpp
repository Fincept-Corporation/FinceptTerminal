// src/screens/excel/SafeFileWrite.cpp
#include "screens/excel/SafeFileWrite.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QStorageInfo>

#ifdef Q_OS_WIN
#    include <qt_windows.h>

#    include <io.h>
#else
#    include <cerrno>
#    include <cstdio>
#    include <cstring>
#    include <unistd.h>
#    ifdef Q_OS_MACOS
#        include <copyfile.h>
#    endif
#endif

namespace fincept::screens {

namespace {

#ifdef Q_OS_WIN

const wchar_t* wide(const QString& native) {
    return reinterpret_cast<const wchar_t*>(native.utf16());
}

void sync_to_disk(QFile& file) {
    _commit(file.handle());
}

/// The new file takes the document's place. A replaced document keeps its permissions, creation
/// date and extra streams (one of them says that it was downloaded).
bool move_into_place(const QString& from, const QString& to, SafeWriteResult* why, QString* detail) {
    const QString source = QDir::toNativeSeparators(from);
    const QString target = QDir::toNativeSeparators(to);
    for (int attempt = 0;; ++attempt) {
        if (QFileInfo::exists(to) &&
            ReplaceFileW(wide(target), wide(source), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))
            return true;
        // A new document, or a disk that cannot replace one that way (some network and USB drives).
        if (MoveFileExW(wide(source), wide(target), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        const DWORD error = GetLastError();
        const bool held =
            error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_LOCK_VIOLATION;
        if (held && attempt < 5) { // virus scanners and sync programs let go after a moment
            Sleep(100);
            continue;
        }
        *why = held ? SafeWriteResult::InUse : SafeWriteResult::Failed;
        *detail = QStringLiteral("system error %1").arg(error);
        return false;
    }
}

void copy_origin_mark(const QString& from, const QString& to) {
    const QString stream = QStringLiteral(":Zone.Identifier");
    QFile mark(from + stream);
    if (!mark.open(QIODevice::ReadOnly))
        return; // not downloaded
    QFile copy(to + stream);
    if (copy.open(QIODevice::WriteOnly))
        copy.write(mark.readAll());
}

#else

void sync_to_disk(QFile& file) {
    ::fsync(file.handle());
}

bool move_into_place(const QString& from, const QString& to, SafeWriteResult* why, QString* detail) {
    const QByteArray source = QFile::encodeName(from);
    const QByteArray target = QFile::encodeName(to);
    if (QFileInfo::exists(to))
        QFile::setPermissions(from, QFile::permissions(to));
#    ifdef Q_OS_MACOS
    if (QFileInfo::exists(to))
        ::copyfile(target.constData(), source.constData(), nullptr, COPYFILE_XATTR | COPYFILE_ACL);
#    endif
    if (std::rename(source.constData(), target.constData()) == 0)
        return true;
    *why =
        errno == EACCES || errno == EPERM || errno == EROFS ? SafeWriteResult::NoPermission : SafeWriteResult::Failed;
    *detail = QString::fromLocal8Bit(std::strerror(errno));
    return false;
}

void copy_origin_mark(const QString& from, const QString& to) {
#    ifdef Q_OS_MACOS
    ::copyfile(QFile::encodeName(from).constData(), QFile::encodeName(to).constData(), nullptr, COPYFILE_XATTR);
#    else
    Q_UNUSED(from);
    Q_UNUSED(to);
#    endif
}

#endif

} // namespace

SafeWriteResult write_file_safely(const QString& path, const QByteArray& bytes, const QString& same_origin_as,
                                  QString* detail) {
    QString ignored;
    QString& reason = detail ? *detail : ignored;

    // Through a link, the file it leads to is the document.
    const QFileInfo named(path);
    const QFileInfo target(named.isSymLink() && !named.canonicalFilePath().isEmpty() ? named.canonicalFilePath()
                                                                                     : named.absoluteFilePath());
    const QDir folder = target.absoluteDir();
    if (!folder.exists())
        return SafeWriteResult::NoFolder;
    if (target.isDir()) {
        reason = QStringLiteral("the name belongs to a folder");
        return SafeWriteResult::Failed;
    }
    if (target.exists() && !target.isWritable())
        return SafeWriteResult::ReadOnly;

    QFile file;
    bool open = false;
    for (int attempt = 0; attempt < 5 && !open; ++attempt) {
        file.setFileName(folder.filePath(
            QStringLiteral("~fincept-%1.tmp").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))));
        open = file.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    }
    if (!open) {
        reason = file.errorString();
        return SafeWriteResult::NoPermission;
    }
    const QString temporary = file.fileName();
    auto give_up = [&](SafeWriteResult result) {
        file.close();
        QFile::remove(temporary);
        return result;
    };
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        reason = file.errorString();
        return give_up(QStorageInfo(folder).bytesAvailable() < bytes.size() ? SafeWriteResult::NoSpace
                                                                            : SafeWriteResult::Failed);
    }
    sync_to_disk(file);
    file.close();
    if (file.error() != QFileDevice::NoError) {
        reason = file.errorString();
        return give_up(SafeWriteResult::Failed);
    }

    if (!file.open(QIODevice::ReadOnly) || file.readAll() != bytes) {
        reason = file.errorString();
        return give_up(SafeWriteResult::NotVerified);
    }
    file.close();

    if (!same_origin_as.isEmpty() && !target.exists())
        copy_origin_mark(same_origin_as, temporary);
    SafeWriteResult why = SafeWriteResult::Failed;
    if (!move_into_place(temporary, target.absoluteFilePath(), &why, &reason))
        return give_up(why);
    return SafeWriteResult::Ok;
}

} // namespace fincept::screens

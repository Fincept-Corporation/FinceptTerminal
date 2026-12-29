// src/screens/excel/SafeFileWrite.h
// Replaces a document on disk without ever leaving it half written: the new
// contents go into a temporary file beside it, are read back and compared, and only
// then take its place. On any error the document stays exactly as it was. QtCore only.
#pragma once

#include <QByteArray>
#include <QString>

namespace fincept::screens {

enum class SafeWriteResult {
    Ok,
    NoFolder,
    ReadOnly,     ///< the document is marked read-only
    NoPermission, ///< no new file may be created in its folder
    InUse,        ///< another program holds the document open
    NoSpace,
    NotVerified, ///< the disk did not give back what was written
    Failed,
};

/// Can run on a worker thread. `same_origin_as` names the file a copy was made from: when Windows
/// has marked that one as downloaded, the copy keeps the mark, and with it Excel's protection
/// against macros from the internet. A document that is replaced keeps its own mark.
/// `detail` receives the system's reason, for the log.
SafeWriteResult write_file_safely(const QString& path, const QByteArray& bytes, const QString& same_origin_as = {},
                                  QString* detail = nullptr);

} // namespace fincept::screens

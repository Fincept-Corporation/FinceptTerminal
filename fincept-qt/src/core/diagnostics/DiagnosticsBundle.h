#pragma once
// DiagnosticsBundle — what a support request needs, as files the user can read before saving them:
// versions, the state of the data, settings, the last logs, notes about crashes. Nothing is sent
// anywhere; the user gets one ZIP file and decides.
//
// Every text goes through log_scrub(). Of a setting only a plain value is shown (a switch, a small
// number, a short word); anything that could be a name, an address or a key is counted, not shown. Left
// out altogether: audit.log (orders and payments), memory dumps and the databases.
//
// Reading and scrubbing takes seconds for large logs: read_files() belongs on a worker thread.

#include "core/result/Result.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>

namespace fincept::diagnostics {

struct File {
    QString name;  ///< in the archive: "logs/fincept.log"
    QString about; ///< for the user
    QByteArray content;
};

/// How a setting is written: its value when that is harmless, else what kind of thing it is.
QString setting_text(const QString& key, const QString& value);

/// Text for the bundle: line by line through log_scrub(), only the last `max_bytes` of it, `known` names
/// (accounts, computer, user) replaced by the value given.
QByteArray scrubbed(const QByteArray& text, qsizetype max_bytes, const QHash<QString, QString>& known = {});

/// What `log_folder` and `crash_folder` hold that helps: the newest logs and the notes about crashes.
QVector<File> read_files(const QString& log_folder, const QString& crash_folder,
                         const QHash<QString, QString>& known = {});

/// One ZIP archive with `files`, written completely or not at all.
Result<void> save(const QString& path, const QVector<File>& files);

} // namespace fincept::diagnostics

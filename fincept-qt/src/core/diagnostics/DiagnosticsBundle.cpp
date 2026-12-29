#include "core/diagnostics/DiagnosticsBundle.h"

#include "core/logging/LogRedact.h"
#include "core/report/ReportZipWriter.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

namespace fincept::diagnostics {

namespace {

struct DiagText {
    Q_DECLARE_TR_FUNCTIONS(fincept::diagnostics::Bundle)
};

constexpr qsizetype diag_kLogBytes = 3LL * 1024 * 1024;
constexpr int diag_kLogs = 4;
constexpr int diag_kNotes = 5;

QByteArray diag_read_end(const QString& path, qsizetype max_bytes) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    if (f.size() > max_bytes)
        f.seek(f.size() - max_bytes);
    return f.readAll();
}

} // namespace

QString setting_text(const QString& key, const QString& value) {
    // A key that names somebody or something secret, whatever the value looks like.
    static const QRegularExpression personal(
        QStringLiteral("key|token|secret|passw|otp|auth|cookie|user|name|nick|mail|phone|address|account|client|"
                       "chat_?id|webhook|url|host|proxy|path|folder|location|wallet|symbol|watch|"
                       "(?<![a-z])(?:pin|city)(?![a-z])"),
        QRegularExpression::CaseInsensitiveOption);
    // Also a version; an address on the network has one part more.
    static const QRegularExpression number(QStringLiteral("^-?\\d{1,6}(\\.\\d{1,6})?$|^\\d{1,3}(\\.\\d{1,3}){1,2}$"));
    // Words, no digits: a key or a code has some.
    static const QRegularExpression words(QStringLiteral("^[A-Za-z_\\-., ]{1,48}$"));
    if (value.isEmpty())
        return QStringLiteral("(empty)");
    if (value == QLatin1String("true") || value == QLatin1String("false") || value == QLatin1String("0") ||
        value == QLatin1String("1"))
        return value;
    if (!personal.match(key).hasMatch() && (number.match(value).hasMatch() || words.match(value).hasMatch()))
        return value;
    return QStringLiteral("(set, %1 characters)").arg(value.size());
}

QByteArray scrubbed(const QByteArray& text, qsizetype max_bytes, const QHash<QString, QString>& known) {
    QByteArray in = text;
    if (in.size() > max_bytes) {
        in = in.right(max_bytes);
        in.remove(0, in.indexOf('\n') + 1); // the first line is cut
        in.prepend("(the beginning is left out)\n");
    }
    QByteArray out;
    out.reserve(in.size());
    const QList<QByteArray> lines = in.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        QString line = QString::fromUtf8(lines.at(i));
        for (auto it = known.cbegin(); it != known.cend(); ++it) {
            if (it.key().size() >= 3) // shorter ones are parts of ordinary words
                line.replace(it.key(), it.value(), Qt::CaseInsensitive);
        }
        out += log_scrub(line).toUtf8();
        if (i + 1 < lines.size())
            out += '\n';
    }
    return out;
}

QVector<File> read_files(const QString& log_folder, const QString& crash_folder, const QHash<QString, QString>& known) {
    QVector<File> out;
    // This session's log, its earlier part, and the sessions before. Not audit.log.
    const auto logs = QDir(log_folder).entryInfoList({QStringLiteral("fincept.log*")}, QDir::Files, QDir::Time);
    for (const QFileInfo& f : logs.mid(0, diag_kLogs)) {
        const QByteArray text = scrubbed(diag_read_end(f.absoluteFilePath(), diag_kLogBytes), diag_kLogBytes, known);
        if (!text.isEmpty())
            out.append({QStringLiteral("logs/") + f.fileName(),
                        f.fileName() == QLatin1String("fincept.log")
                            ? DiagText::tr("What the terminal did in this session")
                            : DiagText::tr("The same up to %1").arg(f.lastModified().toString(Qt::ISODate)),
                        text});
    }
    const auto notes = QDir(crash_folder).entryInfoList({QStringLiteral("crash_*.txt")}, QDir::Files, QDir::Time);
    for (const QFileInfo& f : notes.mid(0, diag_kNotes))
        out.append({QStringLiteral("crashes/") + f.fileName(),
                    DiagText::tr("Where the terminal crashed on %1").arg(f.lastModified().toString(Qt::ISODate)),
                    scrubbed(diag_read_end(f.absoluteFilePath(), 64LL * 1024), 64LL * 1024, known)});
    return out;
}

Result<void> save(const QString& path, const QVector<File>& files) {
    report::zip::ZipWriter zip(QDateTime::currentDateTime());
    for (const File& f : files)
        zip.add_deflated(f.name, f.content);
    const QByteArray bytes = zip.finish();
    QSaveFile out(path);
    if (bytes.isEmpty() || !out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
        return Result<void>::err(DiagText::tr("The file could not be written: %1")
                                     .arg(bytes.isEmpty() ? DiagText::tr("it would be too large") : out.errorString())
                                     .toStdString());
    return Result<void>::ok();
}

} // namespace fincept::diagnostics

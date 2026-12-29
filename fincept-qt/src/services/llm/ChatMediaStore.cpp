// ChatMediaStore.cpp — see ChatMediaStore.h.

#include "services/llm/ChatMediaStore.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "python/PythonRunner.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QLocale>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QThreadPool>

#include <algorithm>
#include <utility>

namespace fincept::ai_chat {

namespace chat_media_store_detail {

constexpr const char* kCmsTag = "ChatMedia";
/// Models scale larger pictures down themselves; nothing is lost and less is sent.
constexpr int kCmsLongestSide = 2000;
constexpr int kCmsMaxPngBytes = 3 * 1024 * 1024;
constexpr int kCmsPdfTimeoutMs = 180000;

QString cms_tr(const char* text) {
    return QCoreApplication::translate("ChatMediaStore", text);
}

QString cms_folder() {
    return QDir(AppPaths::files()).filePath(QStringLiteral("chat_media"));
}

/// The text of `file`, a PDF, is kept beside it.
QString cms_text_path(const QString& file) {
    return QDir(cms_folder()).filePath(file.left(64) + QStringLiteral(".json"));
}

QMutex g_cms_mutex;
QHash<QString, MediaFacts>& cms_known() { // guarded by g_cms_mutex
    static QHash<QString, MediaFacts> facts;
    return facts;
}

void cms_forget(const QString& file) {
    QMutexLocker lock(&g_cms_mutex);
    cms_known().remove(file);
}

bool cms_write(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(cms_folder());
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
}

struct CmsStored {
    QString file;
    QByteArray pdf; ///< a new PDF, whose text is still to be read
    QString error;
};

/// Keep `bytes` under their hash.
CmsStored cms_store(const QByteArray& bytes, const QString& suffix) {
    CmsStored out;
    out.file = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) + suffix;
    const QString path = QDir(cms_folder()).filePath(out.file);
    if (QFileInfo(path).size() != bytes.size() && !cms_write(path, bytes)) {
        out.error = cms_tr("There is not enough room on the disk, or the terminal's data folder cannot be written.");
        LOG_ERROR(kCmsTag, "A file of a chat could not be stored");
        return out;
    }
    cms_forget(out.file);
    if (suffix == QLatin1String(".pdf") && !QFile::exists(cms_text_path(out.file)))
        out.pdf = bytes;
    return out;
}

CmsStored cms_store_picture(QImage picture) {
    if (picture.isNull())
        return {{}, {}, cms_tr("The picture could not be read.")};
    if (std::max(picture.width(), picture.height()) > kCmsLongestSide)
        picture = picture.scaled(kCmsLongestSide, kCmsLongestSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (picture.save(&buffer, "PNG") && bytes.size() <= kCmsMaxPngBytes)
        return cms_store(bytes, QStringLiteral(".png"));
    QImage opaque(picture.size(), QImage::Format_RGB32); // JPEG has no transparency: white, not black
    opaque.fill(Qt::white);
    QPainter(&opaque).drawImage(0, 0, picture);
    bytes.clear();
    buffer.seek(0);
    if (!opaque.save(&buffer, "JPEG", 88))
        return {{}, {}, cms_tr("The picture could not be read.")};
    return cms_store(bytes, QStringLiteral(".jpg"));
}

/// The whole of a file, or why not. Worker thread.
QByteArray cms_read_file(const QString& path, QString& error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = cms_tr("The file could not be opened: %1").arg(f.errorString());
        return {};
    }
    if (f.size() > ChatMediaStore::kMaxFileBytes) {
        const QLocale locale;
        error =
            cms_tr("It is %1. At most %2 can be attached.")
                .arg(locale.formattedDataSize(f.size(), 1), locale.formattedDataSize(ChatMediaStore::kMaxFileBytes, 0));
        return {};
    }
    const QByteArray bytes = f.readAll();
    if (bytes.isEmpty())
        error = cms_tr("The file is empty.");
    return bytes;
}

bool cms_is_pdf(const QByteArray& bytes) {
    return bytes.left(1024).contains("%PDF-"); // some tools write a few bytes before it
}

CmsStored cms_store_file(const QString& path) {
    CmsStored out;
    const QByteArray bytes = cms_read_file(path, out.error);
    if (!out.error.isEmpty())
        return out;
    if (cms_is_pdf(bytes))
        return cms_store(bytes, QStringLiteral(".pdf"));
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true); // a photo lies on its side otherwise
    if (const QSize size = reader.size(); std::max(size.width(), size.height()) > 2 * kCmsLongestSide)
        reader.setScaledSize(size.scaled(2 * kCmsLongestSide, 2 * kCmsLongestSide, Qt::KeepAspectRatio));
    const QImage picture = reader.read();
    if (picture.isNull())
        return {{}, {}, cms_tr("It is neither a PDF nor a picture that can be read.")};
    return cms_store_picture(picture);
}

/// `work` on a worker thread, then `then` on the GUI thread, unless `ctx` is gone.
template <typename Work, typename Then>
void cms_run(QObject* ctx, Work work, Then then) {
    QPointer<QObject> life(ctx);
    QThreadPool::globalInstance()->start([life, work = std::move(work), then = std::move(then)]() {
        auto result = work();
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [life, result = std::move(result), then]() {
                if (life)
                    then(result);
            },
            Qt::QueuedConnection);
    });
}

void cms_finish(const CmsStored& stored, const QString& name, QObject* ctx, const ChatMediaStore::Done& done) {
    if (!stored.error.isEmpty()) {
        done({}, stored.error);
        return;
    }
    const auto answer = [file = stored.file, name, done](const QString& no_text) {
        AttachedMedia a;
        a.media.kind = file.endsWith(QLatin1String(".pdf")) ? ChatMedia::Kind::Pdf : ChatMedia::Kind::Picture;
        a.media.file = file;
        a.media.name = name;
        a.facts = ChatMediaStore::facts(file);
        a.media.pages = a.facts.pages;
        a.no_text = no_text;
        done(a, {});
    };
    if (stored.pdf.isEmpty()) {
        answer({});
        return;
    }
    read_pdf_text(stored.pdf, ctx, [file = stored.file, answer, done](const PdfText& read) {
        if (read.needs_password) {
            ChatMediaStore::remove({file});
            done({}, read.error);
            return;
        }
        if (read.error.isEmpty()) {
            const QJsonObject kept{{"pages", read.pages}, {"locked", read.locked}, {"text", read.text}};
            cms_write(cms_text_path(file), QJsonDocument(kept).toJson(QJsonDocument::Compact));
            cms_forget(file);
        }
        answer(read.error);
    });
}

QJsonObject cms_kept_text(const QString& file) {
    QFile f(cms_text_path(file));
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
}

} // namespace chat_media_store_detail

using namespace chat_media_store_detail;

void read_pdf_text(const QByteArray& pdf, QObject* ctx, std::function<void(const PdfText& result)> done) {
    python::PythonRunner::RunOptions options;
    options.timeout_ms = kCmsPdfTimeoutMs;
    options.stdin_data = pdf;
    options.credential_allowlist = QStringList{}; // it reads a file from outside: no keys for it
    options.max_output_bytes = 32LL * 1024 * 1024;
    options.length = python::PythonRunner::RunLength::Short;
    QPointer<QObject> life(ctx);
    python::PythonRunner::instance().run_with_options(
        QStringLiteral("agents/pdf_text.py"), {}, options,
        [life, done = std::move(done)](const python::PythonResult& result) {
            if (!life)
                return;
            PdfText read = parse_pdf_text(result.output.toUtf8());
            if (read.pages == 0 && read.error.isEmpty())
                read.error = result.error.isEmpty() ? cms_tr("Its text could not be read.")
                                                    : result.error.section(QLatin1Char('\n'), 0, 0).left(300);
            if (!read.error.isEmpty())
                LOG_WARN(kCmsTag, "The text of a PDF could not be read: " + read.error);
            done(read);
        });
}

QStringList ChatMediaStore::name_filters() {
    static const QStringList kFilters = [] {
        QStringList out{QStringLiteral("*.pdf")};
        for (const QByteArray& format : QImageReader::supportedImageFormats())
            if (!format.startsWith("svg") && format != "pdf") // a drawing written as text goes as text
                out << QStringLiteral("*.") + QString::fromLatin1(format).toLower();
        out.removeDuplicates();
        return out;
    }();
    return kFilters;
}

bool ChatMediaStore::takes(const QString& path) {
    return name_filters().contains(QStringLiteral("*.") + QFileInfo(path).suffix().toLower());
}

void ChatMediaStore::attach_file(const QString& path, QObject* ctx, Done done) {
    const QString name = QFileInfo(path).fileName();
    QPointer<QObject> life(ctx);
    cms_run(
        ctx, [path]() { return cms_store_file(path); },
        [life, name, done = std::move(done)](const CmsStored& stored) { cms_finish(stored, name, life, done); });
}

void ChatMediaStore::attach_picture(const QImage& picture, const QString& name, QObject* ctx, Done done) {
    QPointer<QObject> life(ctx);
    cms_run(
        ctx, [picture]() { return cms_store_picture(picture); },
        [life, name, done = std::move(done)](const CmsStored& stored) { cms_finish(stored, name, life, done); });
}

void ChatMediaStore::read_pdf_file(const QString& path, QObject* ctx, std::function<void(const PdfText& result)> done) {
    struct Read {
        QByteArray bytes;
        QString error;
    };
    QPointer<QObject> life(ctx);
    cms_run(
        ctx,
        [path]() {
            Read r;
            r.bytes = cms_read_file(path, r.error);
            if (r.error.isEmpty() && !cms_is_pdf(r.bytes))
                r.error = cms_tr("It is not a PDF.");
            return r;
        },
        [life, done = std::move(done)](const Read& r) {
            if (!r.error.isEmpty()) {
                PdfText failed;
                failed.error = r.error;
                done(failed);
                return;
            }
            read_pdf_text(r.bytes, life, done);
        });
}

QString ChatMediaStore::path_of(const QString& file) {
    return is_media_file_name(file) ? QDir(cms_folder()).filePath(file) : QString();
}

MediaFacts ChatMediaStore::facts(const QString& file) {
    const QString path = path_of(file);
    if (path.isEmpty())
        return {};
    {
        QMutexLocker lock(&g_cms_mutex);
        if (const auto it = cms_known().constFind(file); it != cms_known().constEnd())
            return it.value();
    }
    MediaFacts f;
    f.bytes = QFileInfo(path).size(); // 0 when it is not there
    if (file.endsWith(QLatin1String(".pdf"))) {
        const QJsonObject kept = cms_kept_text(file);
        f.pages = kept.value(QLatin1String("pages")).toInt();
        f.locked = kept.value(QLatin1String("locked")).toBool();
        f.text = kept.value(QLatin1String("text")).toString().size();
    } else {
        const QSize size = QImageReader(path).size();
        f.pixels = size.isValid() ? qint64(size.width()) * size.height() : 0;
    }
    QMutexLocker lock(&g_cms_mutex);
    cms_known().insert(file, f);
    return f;
}

QByteArray ChatMediaStore::read(const QString& file) {
    QFile f(path_of(file));
    return !f.fileName().isEmpty() && f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString ChatMediaStore::text(const QString& file) {
    return is_media_file_name(file) ? cms_kept_text(file).value(QLatin1String("text")).toString() : QString();
}

void ChatMediaStore::remove(const QSet<QString>& files) {
    for (const QString& file : files) {
        const QString path = path_of(file);
        if (path.isEmpty())
            continue;
        QFile::remove(cms_text_path(file));
        if (QFile::exists(path) && !QFile::remove(path)) // open in another program: next time
            LOG_WARN(kCmsTag, "A file of a deleted chat could not be removed yet");
        cms_forget(file);
    }
}

void ChatMediaStore::remove_all_but(const QSet<QString>& used) {
    QSet<QString> unused;
    for (const QString& file : QDir(cms_folder()).entryList(QDir::Files))
        if (is_media_file_name(file) && !used.contains(file))
            unused.insert(file);
    if (unused.isEmpty())
        return;
    LOG_INFO(kCmsTag, logf("Files that no chat mentions any more removed", {{"files", unused.size()}}));
    remove(unused);
}

} // namespace fincept::ai_chat

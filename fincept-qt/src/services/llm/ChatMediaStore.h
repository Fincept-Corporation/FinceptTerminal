#pragma once
// ChatMediaStore.h — the PDFs and pictures of the user's chats.
//
// A file is copied into the profile's folder when it is attached: a later question in the same
// chat still has it when the original was moved or changed. The copy is named by its content, and
// goes when no chat mentions it any more. The text of a PDF is read and kept with it.
//
// Attaching and removing: GUI thread. Reading: any thread.

#include "services/llm/ChatMedia.h"
#include "services/llm/PdfText.h"

#include <QImage>
#include <QSet>
#include <QString>

#include <functional>

class QObject;

namespace fincept::ai_chat {

struct AttachedMedia {
    ChatMedia media;
    MediaFacts facts;
    QString no_text; ///< why the text of a PDF could not be read, for the user
};

class ChatMediaStore {
  public:
    static constexpr qint64 kMaxFileBytes = 50 * 1024 * 1024; ///< of a file that can be attached

    /// PDF and the pictures Qt reads, by the end of the name.
    static bool takes(const QString& path);
    /// The same for a file dialog: "*.pdf", "*.png" …
    static QStringList name_filters();

    /// `error` (for the user) when it could not be attached. Called once, later on the GUI
    /// thread, and never after `ctx` is gone.
    using Done = std::function<void(const AttachedMedia& attached, const QString& error)>;
    static void attach_file(const QString& path, QObject* ctx, Done done);
    static void attach_picture(const QImage& picture, const QString& name, QObject* ctx, Done done);

    /// The text of a PDF that is not kept, for an agent that only reads text.
    static void read_pdf_file(const QString& path, QObject* ctx, std::function<void(const PdfText& result)> done);

    static MediaFacts facts(const QString& file);
    static QByteArray read(const QString& file);
    static QString text(const QString& file);
    static MediaSource source() { return {&ChatMediaStore::facts, &ChatMediaStore::text}; }
    /// Where the copy is; empty for anything that is not a name of this store.
    static QString path_of(const QString& file);

    static void remove(const QSet<QString>& files);
    /// Remove every file but `used`: what a chat deleted elsewhere, or a draft never sent, left.
    static void remove_all_but(const QSet<QString>& used);
};

} // namespace fincept::ai_chat

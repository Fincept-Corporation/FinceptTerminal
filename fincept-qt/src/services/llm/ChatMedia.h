#pragma once
// ChatMedia.h — PDFs and pictures that go with a chat message.
//
// A message holds one line for each of them, at its very front; ChatMediaStore keeps the file
// and the text of a PDF. What a line becomes is decided each time a request is written, because
// a chat can go on with another model: the file itself where the model reads it, its text where
// not. So a follow-up question still has the file, whatever model answers it.
//
// The text lines and headers here are for the model, so they are English and not translated.
//
// Pure (Qt Core); covered by tests/tst_chat_media.cpp.

#include "services/llm/LlmCost.h"
#include "services/llm/ModelCatalog.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <functional>
#include <vector>

namespace fincept::ai_chat {

// ── Attached text inside a message ───────────────────────────────────────────
// "[Attached file: notes.md, 812 characters]", an empty line, the text, a separator. The length
// says where the text ends, whatever it contains.

inline QString attached_end() {
    return QStringLiteral("\n\n---\n\n");
}

inline QString attached_head(const QString& what, qsizetype length) {
    return QStringLiteral("[Attached ") + what + QStringLiteral(", ") + QString::number(length) +
           QStringLiteral(" characters]");
}

/// "file: notes.md": the name on one line, so that it cannot end the line it stands in.
inline QString attached_file_label(const QString& name, bool only_beginning) {
    return QStringLiteral("file: ") + name.simplified() +
           (only_beginning ? QStringLiteral(" (only its beginning)") : QString());
}

inline QString attached_file_block(const QString& name, const QString& text, bool only_beginning) {
    return attached_head(attached_file_label(name, only_beginning), text.size()) + QStringLiteral("\n\n") + text +
           attached_end();
}

// ── The line of a PDF or picture ─────────────────────────────────────────────

struct ChatMedia {
    enum class Kind { Pdf, Picture };
    Kind kind = Kind::Pdf;
    QString file;         ///< in ChatMediaStore: its SHA-256 and ".pdf", ".png" or ".jpg"
    QString name;         ///< as the user knows it
    int pages = 0;        ///< of a PDF; 0 = not known
    bool as_text = false; ///< the user wants the text of a PDF sent, not its pages

    bool operator==(const ChatMedia& o) const {
        return kind == o.kind && file == o.file && name == o.name && pages == o.pages && as_text == o.as_text;
    }
};

/// "[Attached pdf: 10-K.pdf | 84 pages | <sha256>.pdf]\n"
inline QString media_line(const ChatMedia& m) {
    QString line = m.name.simplified();
    line.replace(QLatin1Char('|'), QLatin1Char('/'));
    line.prepend(m.kind == ChatMedia::Kind::Pdf ? QStringLiteral("[Attached pdf: ")
                                                : QStringLiteral("[Attached picture: "));
    if (m.pages > 0)
        line += QStringLiteral(" | ") + QString::number(m.pages) + QStringLiteral(" pages");
    if (m.as_text)
        line += QStringLiteral(" | text only");
    return line + QStringLiteral(" | ") + m.file + QStringLiteral("]\n");
}

/// A name ChatMediaStore gives a file. Anything else is not looked for on the disk.
inline bool is_media_file_name(const QString& file) {
    static const QRegularExpression rx(QStringLiteral("\\A[0-9a-f]{64}\\.(pdf|png|jpg)\\z"));
    return rx.match(file).hasMatch();
}

struct SplitMessage {
    QVector<ChatMedia> media;
    QString text; ///< the message without their lines
};

/// Take the media lines off the front of a message. Nowhere else: text that only looks like one
/// (pasted, or written by a model) stays text.
inline SplitMessage split_media(const QString& message) {
    SplitMessage out;
    static const QRegularExpression rx(
        QStringLiteral("\\[Attached (pdf|picture): ([^\\n|]*?)(?: \\| (\\d{1,6}) pages)?( \\| text only)? \\| "
                       "([0-9a-f]{64}\\.(?:pdf|png|jpg))\\]\\n"));
    qsizetype at = 0;
    while (message.size() > at && message.at(at) == QLatin1Char('[')) {
        const QRegularExpressionMatch m =
            rx.match(message, at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
        if (!m.hasMatch())
            break;
        ChatMedia one;
        one.kind = m.captured(1) == QLatin1String("pdf") ? ChatMedia::Kind::Pdf : ChatMedia::Kind::Picture;
        one.name = m.captured(2);
        one.pages = m.captured(3).toInt();
        one.as_text = !m.captured(4).isEmpty();
        one.file = m.captured(5);
        out.media.append(one);
        at = m.capturedEnd();
    }
    out.text = message.mid(at);
    return out;
}

/// Two messages of the user as one: the files of both stay at the front.
inline QString join_messages(const QString& first, const QString& second) {
    const SplitMessage a = split_media(first);
    const SplitMessage b = split_media(second);
    QString lines;
    for (const ChatMedia& m : a.media)
        lines += media_line(m);
    for (const ChatMedia& m : b.media)
        if (!a.media.contains(m))
            lines += media_line(m);
    return lines + a.text + QStringLiteral("\n\n") + b.text;
}

/// "[Attached pdf: 10-K.pdf, 84 pages]", as a person or a model reads it.
inline QString media_label(const ChatMedia& m) {
    return (m.kind == ChatMedia::Kind::Pdf ? QStringLiteral("[Attached pdf: ")
                                           : QStringLiteral("[Attached picture: ")) +
           m.name + (m.pages > 0 ? QStringLiteral(", %1 pages]").arg(m.pages) : QStringLiteral("]"));
}

/// A stored message for reading: without the names the files have in the store.
inline QString readable_message(const QString& message) {
    const SplitMessage m = split_media(message);
    QString out;
    for (const ChatMedia& one : m.media)
        out += media_label(one) + QLatin1Char('\n');
    return out.isEmpty() ? message : out + QLatin1Char('\n') + m.text;
}

// ── What one model takes ─────────────────────────────────────────────────────

/// What ChatMediaStore knows about a file.
struct MediaFacts {
    qint64 bytes = 0;    ///< 0: the file is not there (any more)
    int pages = 0;       ///< of a PDF; 0 = not known
    qsizetype text = 0;  ///< characters of a PDF's text; 0: none could be read
    bool locked = false; ///< an encrypted PDF: no provider takes it, only its text can be sent
    qint64 pixels = 0;   ///< of a picture
};

struct MediaRules {
    bool pictures = false; ///< it looks at pictures, or may: that is not known of every model
    bool pdfs = false;     ///< it reads PDF files itself, the pages as pictures included
    int pdf_pages = 0;     ///< of all PDFs in a request
    qint64 bytes = 0;      ///< of all files in a request
    qsizetype tokens = 0;  ///< that files and their text may take of a request
    qsizetype text = 0;    ///< characters of PDF text in a request
};

/// The largest file that is sent as it is. Encoded for the request it grows by a third, and has
/// to stay under what the smallest of the providers takes (Gemini and Groq: 20 to 27 MB).
constexpr qint64 kMediaRequestBytes = 20 * 1024 * 1024;

inline MediaRules media_rules(const QString& provider, const QString& model) {
    MediaRules r;
    r.pictures = ModelCatalog::reads_images(provider, model) != ModelFacts::Reads::No;
    r.pdfs = ModelCatalog::reads_pdfs(provider, model) == ModelFacts::Reads::Yes;
    int context = ModelCatalog::context_window(provider, model);
    if (context <= 0) // as ModelCatalog::attached_text_limit()
        context = provider.compare(QLatin1String("ollama"), Qt::CaseInsensitive) == 0 ? 4096
                  : ModelPrices::is_local(provider)                                   ? 16384
                                                                                      : 128000;
    // Half of what the model takes in: the instructions, the chat and the answer need room too.
    r.tokens = context / 2;
    // Anthropic: 600 pages, 100 with less than a million tokens. Gemini: 1,000. OpenAI states none.
    const bool anthropic = provider.compare(QLatin1String("anthropic"), Qt::CaseInsensitive) == 0;
    r.pdf_pages = !anthropic ? 1000 : context >= 1000000 ? 600 : 100;
    r.bytes = kMediaRequestBytes;
    r.text = ModelCatalog::attached_text_limit(provider, model);
    return r;
}

/// How one file goes out.
struct MediaPlan {
    enum class As { File, Text, Nothing };
    enum class Why { None, CannotLook, NoText, NoRoom, Gone };
    As as = As::Nothing;
    Why why = Why::None;  ///< it does not go out at all
    qsizetype text = 0;   ///< As::Text: characters of its text, from the beginning
    qsizetype tokens = 0; ///< about how much of the model's context it takes
};

/// Decides for all files of a request, `files` with the newest message's first: those get the
/// room, files of earlier messages what is left.
inline QVector<MediaPlan> plan_media(const QVector<QPair<ChatMedia, MediaFacts>>& files, const MediaRules& rules) {
    QVector<MediaPlan> out;
    MediaRules left = rules;
    for (const auto& [media, facts] : files) {
        MediaPlan p;
        const bool there = facts.bytes > 0;
        if (media.kind == ChatMedia::Kind::Picture) {
            // About 750 pixels a token; the models scale larger pictures down to about 4,800.
            p.tokens = std::clamp<qsizetype>(facts.pixels / 750, 300, 4800);
            if (!there)
                p.why = MediaPlan::Why::Gone;
            else if (!rules.pictures)
                p.why = MediaPlan::Why::CannotLook;
            else if (facts.bytes > left.bytes || p.tokens > left.tokens)
                p.why = MediaPlan::Why::NoRoom;
            else
                p.as = MediaPlan::As::File;
        } else {
            // A page is read as text and as a picture of up to 1,568 tokens. Pages that could not
            // be counted: taken for ten, the provider says when that was wrong.
            const int pages = facts.pages > 0 ? facts.pages : 10;
            const qsizetype text_tokens = facts.text > 0 ? facts.text * 2 / 7 : pages * 1500;
            const qsizetype file_tokens = pages * 1568 + text_tokens;
            const qsizetype room = std::min(left.text, left.tokens * 7 / 2);
            if (there && rules.pdfs && !media.as_text && !facts.locked && facts.bytes <= left.bytes &&
                pages <= left.pdf_pages && file_tokens <= left.tokens) {
                p.as = MediaPlan::As::File;
                p.tokens = file_tokens;
                left.pdf_pages -= pages;
            } else if (facts.text > 0 && room >= std::min<qsizetype>(facts.text, 1000)) {
                p.as = MediaPlan::As::Text;
                p.text = std::min(facts.text, room);
                p.tokens = p.text * 2 / 7;
                left.text -= p.text;
            } else {
                p.why = !there && facts.text <= 0                         ? MediaPlan::Why::Gone
                        : facts.text > 0 || (rules.pdfs && !facts.locked) ? MediaPlan::Why::NoRoom
                                                                          : MediaPlan::Why::NoText;
            }
        }
        if (p.as == MediaPlan::As::File)
            left.bytes -= facts.bytes;
        if (p.as == MediaPlan::As::Nothing)
            p.tokens = 0;
        left.tokens -= p.tokens;
        out.append(p);
    }
    return out;
}

/// Why a file does not go out, for the user. `model`: its display name.
inline QString media_why_text(MediaPlan::Why why, const QString& model) {
    switch (why) {
        case MediaPlan::Why::CannotLook:
            return QCoreApplication::translate("ChatMedia", "%1 cannot look at pictures.").arg(model);
        case MediaPlan::Why::NoText:
            return QCoreApplication::translate("ChatMedia",
                                               "It has no text that could be read, and %1 does not take PDF files.")
                .arg(model);
        case MediaPlan::Why::NoRoom:
            return QCoreApplication::translate("ChatMedia", "There is no room for it beside the other files.");
        case MediaPlan::Why::Gone:
            return QCoreApplication::translate("ChatMedia", "The file is no longer there.");
        case MediaPlan::Why::None:
            break;
    }
    return {};
}

// ── On the way to a model ────────────────────────────────────────────────────

/// One message of a request.
struct OutgoingText {
    QString text;
    qsizetype attached = 0; ///< characters of `text` that are the text of its PDFs
};

/// Where the files are: ChatMediaStore, or a test.
struct MediaSource {
    std::function<MediaFacts(const QString& file)> facts;
    std::function<QString(const QString& file)> text;
};

/// Turn the media lines of a conversation (oldest message first) into what a model gets by
/// `rules`: a line that stays is a file to send (media_parts), the others become its text or a
/// word that it is missing. Returns what the user has to be told: files that did not go out.
inline QString resolve_media(std::vector<OutgoingText>& messages, const MediaRules& rules, const MediaSource& source,
                             const QString& model) {
    struct Place {
        std::size_t message;
        QVector<ChatMedia> media;
        QString text;
    };
    std::vector<Place> places;
    QVector<QPair<ChatMedia, MediaFacts>> files;
    for (std::size_t i = messages.size(); i-- > 0;) {
        const SplitMessage m = split_media(messages[i].text);
        if (m.media.isEmpty())
            continue;
        for (const ChatMedia& one : m.media)
            files.append({one, source.facts(one.file)});
        places.push_back({i, m.media, m.text});
    }
    if (files.isEmpty())
        return {};

    const QVector<MediaPlan> plans = plan_media(files, rules);
    QStringList told;
    qsizetype at = 0;
    for (const Place& place : places) {
        QString lines;
        QString blocks;
        for (const ChatMedia& one : place.media) {
            const MediaPlan& plan = plans.at(at);
            const MediaFacts& facts = files.at(at).second;
            ++at;
            if (plan.as == MediaPlan::As::File) {
                ChatMedia known = one;
                known.pages = facts.pages > 0 ? facts.pages : one.pages;
                lines += media_line(known);
            } else if (plan.as == MediaPlan::As::Text) {
                const QString text = source.text(one.file).left(plan.text);
                blocks += attached_file_block(one.name, text, plan.text < facts.text);
            } else {
                blocks += QStringLiteral("[Attached ") +
                          (one.kind == ChatMedia::Kind::Pdf ? QStringLiteral("pdf: ") : QStringLiteral("picture: ")) +
                          one.name + QStringLiteral(". You do not have it: it could not be sent to you.]\n\n");
                told << QCoreApplication::translate("ChatMedia", "“%1” was not sent. %2")
                            .arg(one.name, media_why_text(plan.why, model));
            }
        }
        messages[place.message] = {lines + blocks + place.text, blocks.size()};
    }
    told.removeDuplicates();
    return told.join(QLatin1Char(' '));
}

// ── In a provider's own form ─────────────────────────────────────────────────

enum class MediaDialect { OpenAi, Anthropic, Gemini };

inline QString media_mime(const QString& file) {
    return file.endsWith(QLatin1String(".pdf"))   ? QStringLiteral("application/pdf")
           : file.endsWith(QLatin1String(".png")) ? QStringLiteral("image/png")
                                                  : QStringLiteral("image/jpeg");
}

/// The parts of a message whose files are sent: the files first, then the text, which names
/// them in the same order. `read` gives a file's bytes. `keep_cached` (Anthropic): everything up
/// to the last file is worth keeping, because the next question sends it all again.
inline QJsonArray media_parts(MediaDialect dialect, const SplitMessage& message,
                              const std::function<QByteArray(const QString& file)>& read, bool keep_cached = false) {
    QJsonArray parts;
    QString names;
    for (const ChatMedia& m : message.media) {
        const QByteArray bytes = read(m.file);
        const bool pdf = m.kind == ChatMedia::Kind::Pdf;
        if (bytes.isEmpty()) { // gone since it was looked at
            names += QStringLiteral("[Attached ") + m.name + QStringLiteral(". You do not have it.]\n");
            continue;
        }
        const QString data = QString::fromLatin1(bytes.toBase64());
        const QString mime = media_mime(m.file);
        switch (dialect) {
            case MediaDialect::OpenAi: {
                const QString url = QStringLiteral("data:") + mime + QStringLiteral(";base64,") + data;
                if (pdf)
                    parts.append(
                        QJsonObject{{"type", "file"}, {"file", QJsonObject{{"filename", m.name}, {"file_data", url}}}});
                else
                    parts.append(QJsonObject{{"type", "image_url"}, {"image_url", QJsonObject{{"url", url}}}});
                break;
            }
            case MediaDialect::Anthropic:
                parts.append(
                    QJsonObject{{"type", pdf ? "document" : "image"},
                                {"source", QJsonObject{{"type", "base64"}, {"media_type", mime}, {"data", data}}}});
                break;
            case MediaDialect::Gemini:
                parts.append(QJsonObject{{"inlineData", QJsonObject{{"mimeType", mime}, {"data", data}}}});
                break;
        }
        names += media_label(m) + QLatin1Char('\n');
    }
    if (keep_cached && dialect == MediaDialect::Anthropic && !parts.isEmpty()) {
        QJsonObject last = parts.last().toObject();
        last["cache_control"] = QJsonObject{{"type", "ephemeral"}};
        parts[parts.size() - 1] = last;
    }
    const QString text = names.isEmpty() ? message.text : names + QLatin1Char('\n') + message.text;
    if (dialect == MediaDialect::Gemini)
        parts.append(QJsonObject{{"text", text}});
    else
        parts.append(QJsonObject{{"type", "text"}, {"text", text}});
    return parts;
}

} // namespace fincept::ai_chat

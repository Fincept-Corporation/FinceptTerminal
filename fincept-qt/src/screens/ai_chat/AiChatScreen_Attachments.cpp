// AiChatScreen_Attachments.cpp — the files, PDFs and pictures that go with the next message.
//
// Text files are read when the message is sent. A PDF or picture is copied into ChatMediaStore
// at once, so that the rail can say how the chosen model gets it, and later questions still have
// it. What a model takes is decided in services/llm/ChatMedia.h, for the rail as for the request.

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/ai_chat/AiChatComposer.h"
#include "screens/ai_chat/AiChatContextRail.h"
#include "screens/ai_chat/AiChatScreen.h"
#include "screens/ai_chat/AttachmentPreview.h"
#include "services/llm/ChatMediaStore.h"
#include "services/llm/ModelCatalog.h"
#include "services/llm/ModelRouter.h"
#include "storage/repositories/ChatRepository.h"
#include "ui/widgets/ScreenStatusBar.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLocale>
#include <QUuid>

#include <algorithm>
#include <optional>

namespace fincept::screens {

namespace {

using ai_chat::ChatMedia;
using ai_chat::ChatMediaStore;
using ai_chat::MediaPlan;
using aichat::Attachment;
using Tone = ui::ScreenStatusBar::Tone;

constexpr const char* kAtcTag = "AiChatScreen";

ai_chat::ModelChoice atc_route() {
    return ai_chat::ModelRouter::instance().resolve(QString::fromLatin1(ai_chat::kFeatureAiChat));
}

/// How a PDF or picture goes out, in one line for the rail.
QString atc_describe(const ChatMedia& media, const ai_chat::AttachedMedia& known, const MediaPlan& plan,
                     const ai_chat::ModelChoice& route) {
    QStringList parts;
    if (media.kind == ChatMedia::Kind::Pdf) {
        if (known.facts.pages > 0)
            parts << AiChatScreen::tr("%n page(s)", nullptr, known.facts.pages);
        if (plan.as == MediaPlan::As::File)
            parts << AiChatScreen::tr("sent as the PDF itself");
        else if (plan.text < known.facts.text)
            parts << AiChatScreen::tr("only the first %1 of %2 characters of its text fit")
                         .arg(QLocale().toString(plan.text), QLocale().toString(known.facts.text));
        else
            parts << AiChatScreen::tr("sent as text");
        if (!known.no_text.isEmpty())
            parts << AiChatScreen::tr("its text could not be read: %1").arg(known.no_text);
    } else if (ai_chat::ModelCatalog::reads_images(route.provider_id(), route.model) ==
               ai_chat::ModelFacts::Reads::Unknown) {
        parts << AiChatScreen::tr("it is not known whether %1 looks at pictures").arg(route.label);
    }
    parts << AiChatScreen::tr("≈ %1 tok").arg(aichat::format_count(plan.tokens));
    return parts.join(QStringLiteral(" · "));
}

/// Every stored file that a message of any chat mentions; nothing when they cannot be read.
std::optional<QSet<QString>> atc_files_in_chats() {
    // The lines of its files are the first of a message, 100 to 300 characters each.
    const auto messages =
        ChatRepository::instance().user_messages_beginning_with(QStringLiteral("[Attached p"), 200000);
    if (messages.is_err())
        return std::nullopt;
    QSet<QString> files;
    for (const QString& text : messages.value())
        for (const ChatMedia& m : ai_chat::split_media(text).media)
            files.insert(m.file);
    return files;
}

} // namespace

// ── Attaching ────────────────────────────────────────────────────────────────

void AiChatScreen::add_files(const QStringList& paths) {
    for (const QString& path : paths) {
        const QFileInfo fi(path);
        if (!fi.exists() || !fi.isFile())
            continue;
        Attachment a;
        a.name = fi.fileName();
        a.ref = fi.absoluteFilePath();
        a.bytes = fi.size(); // metadata only — the contents of a text file are read on Send
        if (std::any_of(files_.begin(), files_.end(), [&a](const Attachment& f) { return f.ref == a.ref; }))
            continue;
        const bool media = ChatMediaStore::takes(a.ref);
        if (media)
            a.kind = a.ref.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive) ? Attachment::Kind::Pdf
                                                                                : Attachment::Kind::Image;
        files_.append(a);
        if (media)
            ChatMediaStore::attach_file(
                a.ref, this, [this, ref = a.ref](const ai_chat::AttachedMedia& attached, const QString& error) {
                    media_attached(ref, attached, error);
                });
    }
    send_when_read_ = false; // what is sent has changed: SEND has to be pressed again
    refresh_context_ui();
    ScreenStateManager::instance().notify_changed(this);
}

void AiChatScreen::attach_picture(const QImage& picture) {
    if (picture.isNull())
        return;
    Attachment a;
    a.kind = Attachment::Kind::Image;
    a.name = tr("Pasted picture");
    a.ref = QStringLiteral("pasted:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    files_.append(a);
    ChatMediaStore::attach_picture(picture, a.name, this,
                                   [this, ref = a.ref](const ai_chat::AttachedMedia& attached, const QString& error) {
                                       media_attached(ref, attached, error);
                                   });
    send_when_read_ = false;
    refresh_context_ui();
}

void AiChatScreen::attach_again(const Attachment& sent) {
    const ai_chat::MediaFacts facts = ChatMediaStore::facts(sent.stored);
    if ((facts.bytes <= 0 && facts.text <= 0) ||
        std::any_of(files_.begin(), files_.end(), [&sent](const Attachment& f) { return f.stored == sent.stored; }))
        return;
    const ChatMedia media = aichat::media_of(sent);
    files_.append(aichat::attachment_of(media));
    media_.insert(files_.last().ref, {media, facts, {}});
    refresh_context_ui();
}

void AiChatScreen::media_attached(const QString& ref, const ai_chat::AttachedMedia& attached, const QString& error) {
    const auto it = std::find_if(files_.begin(), files_.end(), [&ref](const Attachment& f) { return f.ref == ref; });
    if (it == files_.end())
        return; // removed in the meantime
    if (!error.isEmpty()) {
        const QString name = it->name;
        files_.erase(it);
        send_when_read_ = false; // the user pressed SEND for a message with it
        status_->show_notice(tr("“%1” was not attached. %2").arg(name, error), QString(), {}, 12000, Tone::Warn);
        refresh_context_ui();
        return;
    }
    if (std::any_of(files_.begin(), files_.end(),
                    [&attached](const Attachment& f) { return f.stored == attached.media.file; })) {
        files_.erase(it); // the same file from another folder: once is enough
        refresh_context_ui();
        send_if_read();
        return;
    }
    // By its content: a picture can be called .pdf.
    it->kind = attached.media.kind == ChatMedia::Kind::Pdf ? Attachment::Kind::Pdf : Attachment::Kind::Image;
    it->stored = attached.media.file;
    it->pages = attached.media.pages;
    media_.insert(ref, attached);
    refresh_context_ui();
    send_if_read();
}

void AiChatScreen::toggle_as_text(const Attachment& item) {
    for (Attachment& f : files_)
        if (f.ref == item.ref)
            f.as_text = !f.as_text;
    refresh_context_ui();
}

void AiChatScreen::pick_files() {
    const QStringList text = {QStringLiteral("*.txt"),  QStringLiteral("*.md"),    QStringLiteral("*.csv"),
                              QStringLiteral("*.json"), QStringLiteral("*.ipynb"), QStringLiteral("*.py"),
                              QStringLiteral("*.sql"),  QStringLiteral("*.log"),   QStringLiteral("*.xml"),
                              QStringLiteral("*.yaml"), QStringLiteral("*.yml")};
    const QStringList media = ChatMediaStore::name_filters();
    const auto filter = [](const QString& what, const QStringList& patterns) {
        return what + QStringLiteral(" (") + patterns.join(QLatin1Char(' ')) + QLatin1Char(')');
    };
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Attach Files to Message"), QString(),
        QStringList{filter(tr("Text files, PDFs and pictures"), text + media), filter(tr("PDFs and pictures"), media),
                    filter(tr("Text files"), text), filter(tr("All files"), {QStringLiteral("*")})}
            .join(QStringLiteral(";;")));
    if (!paths.isEmpty())
        add_files(paths);
}

// ── What goes out ────────────────────────────────────────────────────────────

QVector<Attachment> AiChatScreen::files_as_sent() const {
    QVector<Attachment> out = files_;
    QVector<QPair<ChatMedia, ai_chat::MediaFacts>> media;
    QVector<qsizetype> at;
    for (qsizetype i = 0; i < out.size(); ++i) {
        Attachment& a = out[i];
        if (!a.is_media()) {
            a.tokens = std::min<qsizetype>(std::max<qint64>(0, a.bytes), aichat::kAttachMaxChars) / 4;
        } else if (const auto it = media_.constFind(a.ref); it == media_.constEnd()) {
            a.detail = tr("reading it…");
        } else {
            media.append({aichat::media_of(a), it->facts});
            at.append(i);
        }
    }
    if (media.isEmpty())
        return out;

    const ai_chat::ModelChoice route = atc_route();
    const ai_chat::MediaRules rules = ai_chat::media_rules(route.provider_id(), route.model);
    const QVector<MediaPlan> plans = ai_chat::plan_media(media, rules);
    for (qsizetype k = 0; k < media.size(); ++k) {
        Attachment& a = out[at.at(k)];
        const MediaPlan& plan = plans.at(k);
        a.tokens = plan.tokens;
        if (plan.as == MediaPlan::As::Nothing) {
            a.problem = ai_chat::media_why_text(plan.why, route.label);
            continue;
        }
        a.detail = atc_describe(media.at(k).first, media_.value(a.ref), plan, route);
        if (plan.as == MediaPlan::As::Text) {
            a.text_chars = plan.text;
            a.truncated = plan.text < media.at(k).second.text;
        }
        // Either way is possible when the file itself would go out if the user had not said "text".
        auto whole = media;
        whole[k].first.as_text = false;
        a.can_choose = a.kind == Attachment::Kind::Pdf && media.at(k).second.text > 0 &&
                       ai_chat::plan_media(whole, rules).at(k).as == MediaPlan::As::File;
    }
    return out;
}

bool AiChatScreen::attachments_pending() const {
    return own_data_pending() || std::any_of(files_.begin(), files_.end(),
                                             [](const Attachment& f) { return f.is_media() && f.stored.isEmpty(); });
}

void AiChatScreen::send_if_read() {
    if (!send_when_read_ || attachments_pending())
        return;
    if (streaming_)
        send_when_read_ = false; // another answer started meanwhile: the message waits in the composer
    else
        on_send();
}

// ── The files of deleted chats ───────────────────────────────────────────────

void AiChatScreen::remove_unused_media() {
    if (const auto used = atc_files_in_chats())
        ChatMediaStore::remove_all_but(*used);
    else
        LOG_WARN(kAtcTag, "The chats could not be read, so their files are left as they are");
}

QSet<QString> AiChatScreen::media_of_session(const QString& session_id) {
    QSet<QString> files;
    const auto messages = ChatRepository::instance().get_messages(session_id);
    if (messages.is_ok())
        for (const ChatMessage& m : messages.value())
            if (m.role == QLatin1String("user"))
                for (const ChatMedia& one : ai_chat::split_media(m.content).media)
                    files.insert(one.file);
    return files;
}

void AiChatScreen::remove_media(QSet<QString> files) const {
    if (files.isEmpty())
        return;
    const auto used = atc_files_in_chats(); // another chat may have the same file
    if (!used)
        return;
    files.subtract(*used);
    for (const Attachment& f : files_)
        files.remove(f.stored);
    ChatMediaStore::remove(files);
}

} // namespace fincept::screens

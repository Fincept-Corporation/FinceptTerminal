#pragma once
// AttachmentPreview.h — the text of an attachment in a window of its own: what will be sent
// with a message, or what was. Used by AI Chat and Chat Mode.

class QString;
class QWidget;

namespace fincept::ai_chat {
struct ChatMedia;
struct OwnData;
struct OwnDataTable;
} // namespace fincept::ai_chat

namespace fincept::screens::aichat {

/// One line about an attached portfolio or watchlist: "12 positions · $8.1K · as of 15:42 ·
/// ≈ 900 tok", or why only its name is sent. `table`: what `data` was laid out to.
QString own_data_line(const ai_chat::OwnData& data, const ai_chat::OwnDataTable& table);

/// Opens the window (it does not block). `note`: a line about the text, shown above it.
/// `tables`: lay Markdown tables out; without it the text is shown character by character.
void show_attachment_text(QWidget* parent, const QString& title, const QString& note, const QString& text, bool tables);

/// The same for a PDF or picture of a chat: the picture as it is sent; the text of the PDF, with
/// a button that opens the file itself.
void show_attached_media(QWidget* parent, const ai_chat::ChatMedia& media, const QString& note);

} // namespace fincept::screens::aichat

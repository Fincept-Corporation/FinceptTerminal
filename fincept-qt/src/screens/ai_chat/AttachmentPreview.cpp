// AttachmentPreview.cpp — see AttachmentPreview.h.

#include "screens/ai_chat/AttachmentPreview.h"

#include "screens/ai_chat/AiChatStyle.h"
#include "screens/ai_chat/AiChatTypes.h"
#include "services/llm/ChatMediaStore.h"
#include "services/llm/OwnDataLoader.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/ThemeManager.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens::aichat {

namespace {

class AttachmentWindow : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(AttachmentPreview)
  public:
    AttachmentWindow(QWidget* parent, const QString& title, const QString& note) : QDialog(parent) {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(style::kRoot);
        setWindowTitle(title);
        style::apply_sheet(this);

        auto* vl = new QVBoxLayout(this);
        vl->setContentsMargins(style::u(3), style::u(3), style::u(3), style::u(3));
        vl->setSpacing(style::u(2));
        auto* head = new QLabel(title, this);
        head->setObjectName(style::kSectionTitle);
        head->setTextFormat(Qt::PlainText);
        head->setWordWrap(true);
        vl->addWidget(head);
        auto* say = new QLabel(note, this);
        say->setObjectName(style::kDim);
        say->setTextFormat(Qt::PlainText);
        say->setWordWrap(true);
        say->setVisible(!note.isEmpty());
        vl->addWidget(say);

        body_ = new QVBoxLayout;
        vl->addLayout(body_, 1);
        buttons_ = new QHBoxLayout;
        buttons_->setSpacing(style::u(2));
        buttons_->addStretch(1);
        auto* close = button(tr("CLOSE"), tr("Close (Esc)"));
        close->setDefault(true);
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        vl->addLayout(buttons_);

        connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this,
                [this]() { style::apply_sheet(this); });
        resize(100 * style::avg_char(0), 34 * style::text_h(0));
    }

    void show_text(const QString& text, bool tables) {
        auto* view = new QTextBrowser(this);
        view->setObjectName(style::kPreview);
        view->setAccessibleName(tr("The text that is sent"));
        view->setOpenLinks(false);
        view->setLineWrapMode(tables ? QTextEdit::NoWrap : QTextEdit::WidgetWidth); // a wide table scrolls
        view->setFont(tables ? style::ui_font(-1) : style::mono_font(-1));
        if (tables)
            view->document()->setMarkdown(text, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
                                                                                QTextDocument::MarkdownNoHTML));
        else
            view->setPlainText(text);
        body_->addWidget(view, 1);

        auto* copy = button(tr("COPY"), tr("Copy the whole text"));
        connect(copy, &QPushButton::clicked, copy, [copy, text]() {
            QGuiApplication::clipboard()->setText(text);
            copy->setText(tr("COPIED"));
            QTimer::singleShot(1500, copy, [copy]() { copy->setText(tr("COPY")); });
        });
    }

    void show_picture(const QString& path) {
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(style::kPreview);
        scroll->setAlignment(Qt::AlignCenter);
        auto* label = new QLabel(scroll);
        label->setAccessibleName(tr("The picture that is sent"));
        label->setPixmap(QPixmap(path));
        scroll->setWidget(label);
        body_->addWidget(scroll, 1);
    }

    void say(const QString& text) {
        auto* l = new QLabel(text, this);
        l->setObjectName(style::kBody);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setAlignment(Qt::AlignTop);
        body_->addWidget(l, 1);
    }

    void offer_to_open(const QString& path) {
        auto* open = button(tr("OPEN PDF"), tr("Open the file in your PDF program"));
        connect(open, &QPushButton::clicked, open, [path]() { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
    }

  private:
    /// A button before the ones there are.
    QPushButton* button(const QString& text, const QString& tip) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(style::kBtn);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedHeight(style::button_h());
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        buttons_->insertWidget(1, b); // after the stretch
        return b;
    }

    QVBoxLayout* body_ = nullptr;
    QHBoxLayout* buttons_ = nullptr;
};

void bring_up(AttachmentWindow* w) {
    w->show();
    w->raise();
    w->activateWindow();
}

} // namespace

QString own_data_line(const ai_chat::OwnData& data, const ai_chat::OwnDataTable& table) {
    namespace fmt = ui::formatting;
    if (!data.ok())
        return AttachmentWindow::tr("%1 Only its name is sent.").arg(data.error);
    QStringList parts;
    qsizetype without_price = 0;
    if (data.kind == ai_chat::OwnData::Kind::Portfolio) {
        parts << AttachmentWindow::tr("%n position(s)", nullptr, table.total);
        if (data.book.valued_positions > 0)
            parts << fmt::money(data.book.total_market_value, data.book.base_currency, fmt::Compact::FromSettings);
        without_price = data.book.unpriced.size();
    } else {
        parts << AttachmentWindow::tr("%n symbol(s)", nullptr, table.total);
        without_price = std::count_if(data.watchlist.begin(), data.watchlist.end(),
                                      [](const ai_chat::WatchedSymbol& w) { return !std::isfinite(w.price); });
    }
    if (without_price > 0)
        parts << AttachmentWindow::tr("%1 without a price").arg(without_price);
    if (table.listed < table.total)
        parts << AttachmentWindow::tr("%1 listed, there is no room for more").arg(table.listed);
    parts << AttachmentWindow::tr("as of %1").arg(fmt::time(data.read_at));
    parts << AttachmentWindow::tr("≈ %1 tok").arg(format_count(table.text.size() / 3));
    return parts.join(QStringLiteral(" · "));
}

void show_attachment_text(QWidget* parent, const QString& title, const QString& note, const QString& text,
                          bool tables) {
    auto* w = new AttachmentWindow(parent, title, note);
    w->show_text(text, tables);
    bring_up(w);
}

void show_attached_media(QWidget* parent, const ai_chat::ChatMedia& media, const QString& note) {
    using Store = ai_chat::ChatMediaStore;
    auto* w = new AttachmentWindow(parent, media.name, note);
    const bool there = Store::facts(media.file).bytes > 0;
    if (media.kind == ai_chat::ChatMedia::Kind::Picture) {
        if (there)
            w->show_picture(Store::path_of(media.file));
        else
            w->say(AttachmentWindow::tr("The picture is no longer there."));
    } else {
        const QString text = Store::text(media.file);
        if (!text.isEmpty())
            w->show_text(text, /*tables=*/false);
        else
            w->say(there ? AttachmentWindow::tr("Its text could not be read, or it only holds pictures of its pages.")
                         : AttachmentWindow::tr("The file is no longer there."));
        if (there)
            w->offer_to_open(Store::path_of(media.file));
    }
    bring_up(w);
}

} // namespace fincept::screens::aichat

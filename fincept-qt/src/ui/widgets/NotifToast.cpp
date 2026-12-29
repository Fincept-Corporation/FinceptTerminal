#include "ui/widgets/NotifToast.h"

#include "core/i18n/MessageTexts.h"
#include "ui/notifications/NotificationService.h" // ToastService::Severity
#include "ui/theme/Theme.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEnterEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QVBoxLayout>

namespace fincept::ui {

namespace {

constexpr int kNotifToastWidth = 360; ///< at the default font size
constexpr int kNotifToastTitleLines = 2;
constexpr int kNotifToastTitleChars = 120;
constexpr int kNotifToastTextLines = 6;
constexpr int kNotifToastTextChars = 420;

/// Status colours, never the price-direction ones.
QString notif_toast_accent(int severity) {
    switch (static_cast<ToastService::Severity>(severity)) {
        case ToastService::Severity::Success:
            return colors::SUCCESS();
        case ToastService::Severity::Warning:
            return colors::WARNING();
        case ToastService::Severity::Error:
            return colors::DANGER();
        case ToastService::Severity::Info:
            break;
    }
    return colors::CYAN();
}

} // namespace

int NotifToast::card_width() {
    return metrics::width(kNotifToastWidth);
}

NotifToast::NotifToast(const PopupMessage& message, const QString& time_text)
    : QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    setObjectName(QStringLiteral("notifToast"));
    setCursor(Qt::PointingHandCursor);
    setAccessibleName(message.title);
    setAccessibleDescription(message.text);

    const QString title = popup_excerpt(message.title, kNotifToastTitleLines, kNotifToastTitleChars);
    const QString text = popup_excerpt(message.text, kNotifToastTextLines, kNotifToastTextChars);
    if (title != message.title.trimmed() || text != message.text.trimmed())
        setToolTip(message.title + QLatin1Char('\n') + message.text);

    // Plain text throughout: titles and texts can come from the web or from a workflow.
    const auto label = [this](const QString& content, const char* name) {
        auto* l = new QLabel(this);
        l->setObjectName(QLatin1String(name));
        l->setTextFormat(Qt::PlainText);
        l->setText(i18n::message_text(content));
        return l;
    };
    auto* title_label = label(title, "notifToastTitle");
    title_label->setWordWrap(true);
    auto* time_label = label(time_text, "notifToastTime");

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(14, 10, 12, 12);
    lay->setSpacing(4);
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    head->addWidget(title_label, 1);
    head->addWidget(time_label, 0, Qt::AlignTop);
    lay->addLayout(head);
    if (!text.isEmpty()) {
        auto* text_label = label(text, "notifToastText");
        text_label->setWordWrap(true);
        lay->addWidget(text_label);
    }

    const QString accent = notif_toast_accent(message.severity);
    setStyleSheet(
        QStringLiteral("#notifToast { background:%1; border:1px solid %2; border-left:3px solid %3; }"
                       "#notifToastTitle { color:%3; font-size:%4px; font-weight:700; background:transparent; }"
                       "#notifToastText { color:%5; font-size:%6px; background:transparent; }"
                       "#notifToastTime { color:%7; font-size:%8px; background:transparent; }")
            .arg(colors::BG_SURFACE(), colors::BORDER_MED(), accent, fonts::px(-1), colors::TEXT_PRIMARY(),
                 fonts::px(-2), colors::TEXT_SECONDARY(), fonts::px(-3)));

    // As tall as its text at this width, before anybody asks where it fits.
    ensurePolished();
    for (QLabel* l : findChildren<QLabel*>())
        l->ensurePolished();
    const int width = card_width();
    setFixedSize(width, lay->totalHeightForWidth(width));
}

void NotifToast::enterEvent(QEnterEvent* e) {
    QFrame::enterEvent(e);
    emit hovered(true);
}

void NotifToast::leaveEvent(QEvent* e) {
    QFrame::leaveEvent(e);
    emit hovered(false);
}

void NotifToast::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) {
        e->accept();
        emit clicked();
        return;
    }
    QFrame::mouseReleaseEvent(e);
}

} // namespace fincept::ui

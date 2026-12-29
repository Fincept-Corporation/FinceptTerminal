#include "ui/widgets/NotifBell.h"

#include "services/notifications/NotificationService.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/NotifPanel.h"

#include <QEvent>
#include <QStyle>

namespace fincept::ui {

NotifBell::NotifBell(QWidget* parent) : QPushButton(parent) {
    setObjectName(QStringLiteral("notifBell"));
    setFlat(true);
    setCursor(Qt::PointingHandCursor);
    // Not by click: the panel the user works in keeps the keyboard.
    setFocusPolicy(Qt::TabFocus);

    connect(&fincept::notifications::NotificationService::instance(),
            &fincept::notifications::NotificationService::unread_count_changed, this, &NotifBell::update_label);
    connect(this, &QPushButton::clicked, this, &NotifBell::toggle_panel);
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });

    refresh_theme();
    update_label(); // unread ones of an earlier run count too
}

void NotifBell::toggle_panel() {
    if (panel_ && panel_->isVisible()) {
        panel_->hide();
        return;
    }
    if (!panel_)
        panel_ = new NotifPanel(window());
    panel_->open_at(this);
}

void NotifBell::update_label() {
    const int unread = fincept::notifications::NotificationService::instance().unread_count();
    setText(unread > 0 ? tr("ALERTS [%1]").arg(unread) : tr("ALERTS"));
    setAccessibleName(unread > 0 ? tr("Notifications, %n unread", nullptr, unread) : tr("Notifications, none unread"));
    setToolTip(tr("Your notifications, and whether they were delivered"));
    if (property("unread").toBool() != (unread > 0)) {
        setProperty("unread", unread > 0);
        style()->unpolish(this);
        style()->polish(this);
    }
}

void NotifBell::refresh_theme() {
    setStyleSheet(QStringLiteral("#notifBell { background:transparent; color:%1; border:none; padding:0 4px; }"
                                 "#notifBell[unread=\"true\"] { color:%2; font-weight:700; }"
                                 "#notifBell:hover, #notifBell:focus { color:%3; }")
                      .arg(colors::TEXT_SECONDARY(), colors::WARNING(), colors::AMBER()));
}

void NotifBell::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        update_label();
    QPushButton::changeEvent(event);
}

} // namespace fincept::ui

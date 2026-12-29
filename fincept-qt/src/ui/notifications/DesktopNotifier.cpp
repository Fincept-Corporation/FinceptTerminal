// src/ui/notifications/DesktopNotifier.cpp
#include "ui/notifications/DesktopNotifier.h"

#include "app/WindowFrame.h"
#include "auth/InactivityGuard.h"
#include "core/i18n/LanguageManager.h"
#include "core/logging/Logger.h"
#include "core/window/WindowRegistry.h"
#include "services/notifications/NotificationService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/DateFormat.h"
#include "ui/notifications/NotificationService.h" // ToastService
#include "ui/widgets/NotifToast.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QScreen>
#include <QStyle>
#include <QSystemTrayIcon>

#include <algorithm>
#include <memory>

namespace fincept::ui {

namespace {

constexpr int kPopupMargin = 12;
/// More would cover the screens the messages are about.
constexpr int kMaxPopups = 5;

/// A switch of Settings › Notifications; one that was never touched is on.
bool notifier_switch_on(const char* key) {
    const auto r = SettingsRepository::instance().get(QLatin1String(key));
    return r.is_err() || r.value().isEmpty() || r.value() == QLatin1String("1");
}

int notifier_severity(notifications::NotifLevel level) {
    switch (level) {
        case notifications::NotifLevel::Critical:
            return static_cast<int>(ToastService::Severity::Error);
        case notifications::NotifLevel::Warning:
        case notifications::NotifLevel::Alert:
            return static_cast<int>(ToastService::Severity::Warning);
        case notifications::NotifLevel::Info:
            break;
    }
    return static_cast<int>(ToastService::Severity::Info);
}

struct PopupTarget {
    QScreen* screen = nullptr;
    QRect area;
};

/// The top right corner pop-ups go to: of the window in use while the terminal is in front
/// (below its toolbar), else of the monitor that window is on.
PopupTarget popup_target(const QSize& smallest) {
    const WindowFrame* frame = WindowRegistry::instance().frame_in_use();
    PopupTarget target;
    target.screen = frame ? frame->screen() : nullptr;
    if (!target.screen)
        target.screen = QGuiApplication::primaryScreen();
    if (!target.screen)
        return target;
    QRect window;
    if (frame && frame->isVisible() && !frame->isMinimized() && QApplication::activeWindow()) {
        if (const QWidget* inside = frame->centralWidget())
            window = QRect(inside->mapToGlobal(QPoint(0, 0)), inside->size());
    }
    target.area = popup_area(window, target.screen->availableGeometry(), smallest);
    return target;
}

} // namespace

DesktopNotifier& DesktopNotifier::instance() {
    static DesktopNotifier s;
    return s;
}

void DesktopNotifier::init() {
    if (listening_)
        return;
    listening_ = true;
    clock_.start();
    popup_timer_.setSingleShot(true);
    connect(&popup_timer_, &QTimer::timeout, this, &DesktopNotifier::update_popups);
    // Widgets have to go before the application object does.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        listening_ = false;
        popup_timer_.stop();
        for (const QPointer<NotifToast>& popup : std::as_const(popups_))
            delete popup.data();
        popups_.clear();
    });

    if (QSystemTrayIcon::isSystemTrayAvailable())
        create_tray();
    else
        LOG_INFO("DesktopNotifier", "No system tray available — pop-ups only, no messages of the operating system");

    connect(&ToastService::instance(), &ToastService::posted, this, [this](const ToastService::Notification& n) {
        // Alerts of the watchlist and of the news arrive as notifications too, which follow
        // the user's switches.
        if (n.source.startsWith(QLatin1String("scan:watchlist-alert:")) ||
            n.source.startsWith(QLatin1String("scan:news-rule:")))
            return;
        const bool is_scan = n.source.startsWith(QLatin1String("scan:"));
        if (is_scan &&
            (!notifier_switch_on("notifications.inapp") || !notifier_switch_on("notifications.price_alerts")))
            return;
        tell({static_cast<int>(n.severity), is_scan ? tr("Fincept Alert") : QStringLiteral("Fincept Terminal"),
              n.message, 0, 0});
    });
    connect(&notifications::NotificationService::instance(), &notifications::NotificationService::notification_received,
            this, &DesktopNotifier::on_notification);
}

void DesktopNotifier::create_tray() {
    tray_ = new QSystemTrayIcon(this);
    QIcon ico = QApplication::windowIcon();
    if (ico.isNull())
        ico = qApp->style()->standardIcon(QStyle::SP_MessageBoxInformation);
    tray_->setIcon(ico);
    tray_->setToolTip(QStringLiteral("Fincept Terminal"));

    auto* menu = new QMenu();
    tray_show_ = menu->addAction(QString(), qApp, []() {
        // Bring up a real terminal window. The old "first top-level widget that
        // isn't a QMenu" walk could land on a toast / tooltip / hidden dialog
        // instead of a WindowFrame.
        if (WindowFrame* frame = WindowRegistry::instance().frame_in_use()) {
            frame->bring_to_front();
            return;
        }
        for (auto* tw : qApp->topLevelWidgets()) {
            if (tw->windowType() == Qt::Window || tw->windowType() == Qt::Dialog) {
                tw->showNormal();
                tw->raise();
                tw->activateWindow();
                break;
            }
        }
    });
    menu->addSeparator();
    tray_quit_ = menu->addAction(QString(), qApp, &QApplication::quit);
    retranslate_tray();
    connect(&i18n::LanguageManager::instance(), &i18n::LanguageManager::language_changed, this,
            &DesktopNotifier::retranslate_tray);
    tray_->setContextMenu(menu);
    tray_->show();
    LOG_DEBUG("DesktopNotifier", "Native desktop notifications enabled");
}

void DesktopNotifier::retranslate_tray() {
    tray_show_->setText(tr("Show Fincept"));
    tray_quit_->setText(tr("Quit"));
}

void DesktopNotifier::on_notification(const notifications::NotificationRecord& record) {
    PopupMessage message{notifier_severity(record.request.level), record.request.title, record.request.message,
                         record.id, 0};
    // A locked terminal hides the account; a price or a headline is not part of it.
    const auto trigger = record.request.trigger;
    if ((trigger == notifications::NotifTrigger::OrderFill || trigger == notifications::NotifTrigger::WorkflowNode) &&
        auth::InactivityGuard::instance().is_terminal_locked()) {
        message.title = QStringLiteral("Fincept Terminal");
        message.text = tr("There is a new message about an order or a workflow. Unlock the terminal to read it.");
    }
    tell(message);
}

void DesktopNotifier::notify(const QString& title, const QString& body, int severity) {
    if (!show_os_message(title, body, severity))
        tell({severity, title, body, 0, 0});
}

bool DesktopNotifier::show_os_message(const QString& title, const QString& body, int severity) {
    if (!tray_ || !QSystemTrayIcon::supportsMessages())
        return false;
    QSystemTrayIcon::MessageIcon icon = QSystemTrayIcon::Information;
    switch (static_cast<ToastService::Severity>(severity)) {
        case ToastService::Severity::Warning:
            icon = QSystemTrayIcon::Warning;
            break;
        case ToastService::Severity::Error:
            icon = QSystemTrayIcon::Critical;
            break;
        case ToastService::Severity::Info:
        case ToastService::Severity::Success:
        default:
            icon = QSystemTrayIcon::Information;
            break;
    }
    tray_->showMessage(title, body, icon, 30000);
    return true;
}

// ── Pop-ups ───────────────────────────────────────────────────────────────────

void DesktopNotifier::tell(const PopupMessage& message) {
    if (listening_ && queue_.add(message, clock_.elapsed()))
        update_popups();
}

void DesktopNotifier::update_popups() {
    const qint64 now = clock_.elapsed();
    for (const int id : queue_.expired(now))
        close_popup(id);
    while (queue_.has_waiting() && !show_next_popup(now)) {
        const QList<int> oldest = queue_.giving_way(now);
        if (oldest.isEmpty())
            break;
        close_popup(oldest.constFirst());
    }
    const qint64 wait = queue_.next_change(now);
    if (wait < 0)
        popup_timer_.stop();
    else
        popup_timer_.start(static_cast<int>(wait) + 1);
}

bool DesktopNotifier::show_next_popup(qint64 now) {
    if (popups_.size() >= kMaxPopups)
        return false;
    PopupMessage message = queue_.next();
    if (message.left_out > 0) {
        message.title = QStringLiteral("Fincept Terminal");
        message.text =
            tr("%n more message(s) came at the same time and are not shown one by one.", nullptr, message.left_out);
    }
    auto popup = std::make_unique<NotifToast>(message, formatting::time(QDateTime::currentDateTime()));
    const PopupTarget target =
        popup_target(QSize(NotifToast::card_width() + 2 * kPopupMargin, popup->height() + 2 * kPopupMargin));
    if (!target.screen)
        return false;
    QList<QRect> taken;
    for (const QPointer<NotifToast>& other : std::as_const(popups_)) {
        if (other)
            taken.append(other->geometry());
    }
    const auto place = popup_place(target.area, popup->size(), taken, kPopupMargin);
    if (!place)
        return false;

    const int id = queue_.show_next(now);
    connect(popup.get(), &NotifToast::hovered, this, [this, id](bool over) {
        queue_.hold(id, over, clock_.elapsed());
        update_popups();
    });
    const int record_id = message.record_id;
    connect(popup.get(), &NotifToast::clicked, this, [this, id, record_id]() {
        close_popup(id);
        if (record_id != 0)
            notifications::NotificationService::instance().mark_read(record_id);
        update_popups();
    });
    // The screen first: a position means pixels of that screen, whose scale can differ.
    popup->setScreen(target.screen);
    popup->move(*place);
    popup->show();
    popup->raise();
    popups_.insert(id, popup.release());
    show_os_message(message.title, message.text, message.severity);
    return true;
}

void DesktopNotifier::close_popup(int id) {
    queue_.remove(id);
    if (const QPointer<NotifToast> popup = popups_.take(id)) {
        popup->disconnect(this);
        popup->hide();
        popup->deleteLater(); // it may be the one whose click is being handled
    }
}

} // namespace fincept::ui

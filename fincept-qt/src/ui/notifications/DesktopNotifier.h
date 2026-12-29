// src/ui/notifications/DesktopNotifier.h
#pragma once
#include "ui/notifications/PopupQueue.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

class QAction;
class QSystemTrayIcon;

namespace fincept::notifications {
struct NotificationRecord;
}

namespace fincept::ui {

class NotifToast;

/// Tells the user what just happened, whichever screen they are on: with a pop-up over the
/// terminal window in use (NotifToast) and, where there is a system tray, with a message of
/// the operating system. Qt maps the latter to the platform's own channel:
///   Windows → toast / balloon, macOS → Notification Center, Linux → libnotify.
///
/// It listens to ToastService::posted (short messages of the terminal) and to
/// NotificationService::notification_received (the bell: alerts, orders, workflows; it follows
/// the switches in Settings › Notifications). PopupQueue has the rules: nothing on screen is
/// replaced, and an event that comes through both is told once.
/// Singleton; GUI thread only.
class DesktopNotifier : public QObject {
    Q_OBJECT
  public:
    static DesktopNotifier& instance();

    /// Start listening and create the tray icon. Call once at startup on the GUI thread,
    /// after the app/window icon is set.
    void init();

    /// Tell something that is in neither service: a message of the operating system or,
    /// where there is none, a pop-up. `severity` is a ToastService::Severity cast to int.
    void notify(const QString& title, const QString& body, int severity = 0);

  private:
    DesktopNotifier() = default;
    Q_DISABLE_COPY(DesktopNotifier)

    void create_tray();
    void retranslate_tray();
    void on_notification(const notifications::NotificationRecord& record);

    void tell(const PopupMessage& message);
    /// False when the operating system shows no messages of ours.
    bool show_os_message(const QString& title, const QString& body, int severity);

    /// Take down what has been up long enough and show what waits for a place.
    void update_popups();
    /// False when the next message has no room yet.
    bool show_next_popup(qint64 now);
    void close_popup(int id);

    QSystemTrayIcon* tray_ = nullptr;
    QAction* tray_show_ = nullptr;
    QAction* tray_quit_ = nullptr;

    PopupQueue queue_;
    QHash<int, QPointer<NotifToast>> popups_; ///< on screen, by their id in queue_
    QElapsedTimer clock_;
    QTimer popup_timer_;
    bool listening_ = false;
};

} // namespace fincept::ui

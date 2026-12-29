#pragma once
// Stand-in: remembers what the user would have been told.
#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QThread>

namespace fincept::notifications {

enum class NotifLevel { Info, Warning, Alert, Critical };
enum class NotifTrigger { OrderFill };

struct NotificationRequest {
    QString title, message;
    NotifLevel level = NotifLevel::Info;
    NotifTrigger trigger = NotifTrigger::OrderFill;
};

class NotificationService {
  public:
    static NotificationService& instance() {
        static NotificationService service;
        return service;
    }
    void send(const NotificationRequest& request) {
        auto* app = QCoreApplication::instance();
        if (QThread::currentThread() != app->thread()) { // as the service does
            QMetaObject::invokeMethod(app, [this, request]() { send(request); }, Qt::QueuedConnection);
            return;
        }
        titles << request.title;
        last = request;
    }
    QStringList titles;
    NotificationRequest last;
};

} // namespace fincept::notifications

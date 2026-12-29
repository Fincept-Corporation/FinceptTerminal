#pragma once
// TEST STUB for tst_news_rule_service: records what is handed to the notification service.

#include <QString>
#include <QVector>

namespace fincept::notifications {

enum class NotifLevel { Info, Warning, Alert, Critical };
enum class NotifTrigger { Manual, PriceAlert, OrderFill, NewsAlert, WorkflowNode, NewsRule };

struct NotificationRequest {
    QString title;
    QString message;
    NotifLevel level = NotifLevel::Info;
    NotifTrigger trigger = NotifTrigger::Manual;
};

class NotificationService {
  public:
    static NotificationService& instance() {
        static NotificationService s;
        return s;
    }
    void send(const NotificationRequest& req) { sent.append(req); }

    QVector<NotificationRequest> sent;
};

} // namespace fincept::notifications

#pragma once
// TEST STUB for tst_watchlist_alert_service: records what is handed to the notification service.

#include "storage/repositories/WatchlistRepository.h" // test_log()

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
    QVector<NotificationRequest> sent;
    void send(const NotificationRequest& req) {
        sent.append(req);
        test_log() << QStringLiteral("notify");
    }
};

} // namespace fincept::notifications

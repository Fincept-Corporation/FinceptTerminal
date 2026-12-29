#pragma once
// TEST STUB — shadows src/core/events/EventBus.h for tst_dashboard_screen: nobody listens.

#include <QString>
#include <QVariantMap>

namespace fincept {

class EventBus {
  public:
    static EventBus& instance() {
        static EventBus b;
        return b;
    }
    void publish(const QString&, const QVariantMap&) {}
};

} // namespace fincept

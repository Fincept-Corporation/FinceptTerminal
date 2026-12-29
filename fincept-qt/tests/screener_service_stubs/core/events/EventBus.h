#pragma once
// TEST STUB for tst_screener_service: nobody listens.

#include <QString>
#include <QVariantMap>

namespace fincept {

class EventBus {
  public:
    static EventBus& instance() {
        static EventBus b;
        return b;
    }
    void publish(const QString&, const QVariantMap& = {}) {}
};

} // namespace fincept

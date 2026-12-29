#pragma once
// TEST STUB for tst_names_calendar_panel: remembers what is published.

#include <QPair>
#include <QString>
#include <QVariantMap>
#include <QVector>

namespace fincept {

class EventBus {
  public:
    static EventBus& instance() {
        static EventBus b;
        return b;
    }
    void publish(const QString& event, const QVariantMap& data) { published.append({event, data}); }

    QVector<QPair<QString, QVariantMap>> published;
};

} // namespace fincept

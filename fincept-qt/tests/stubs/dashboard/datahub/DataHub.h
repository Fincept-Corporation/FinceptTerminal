#pragma once
// TEST STUB — shadows src/datahub/DataHub.h for tst_dashboard_screen: delivers nothing.

#include <QStringList>
#include <QVariant>

#include <functional>

class QObject;

namespace fincept::datahub {

class DataHub {
  public:
    static DataHub& instance() {
        static DataHub h;
        return h;
    }
    void subscribe(QObject*, const QString&, std::function<void(const QVariant&)>) {}
    void subscribe_errors(QObject*, const QString&, std::function<void(const QString&)>) {}
    void unsubscribe(QObject*) {}
    void request(const QStringList&, bool = false) {}
};

} // namespace fincept::datahub

#pragma once
// TEST STUB for tst_python_runner: the yfinance daemon is not part of the test.

#include <QJsonObject>
#include <QString>

#include <functional>

namespace fincept::python {

class PythonWorker {
  public:
    using Prepare = std::function<std::function<void()>(bool ok, const QJsonObject& result, const QString& error)>;
    static PythonWorker& instance() {
        static PythonWorker w;
        return w;
    }
    void submit_prepared(const QString&, const QJsonObject&, Prepare) {}
};

} // namespace fincept::python

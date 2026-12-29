#pragma once
// TEST STUB for tst_calendar_services: remembers what is asked for; the test answers.

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace fincept::python {

struct PythonResult {
    bool success = false;
    QString output;
    QString error;
};

class PythonRunner {
  public:
    using Callback = std::function<void(PythonResult)>;
    struct Call {
        QStringList args;
        Callback done;
    };

    static PythonRunner& instance() {
        static PythonRunner r;
        return r;
    }
    void run(const QString& script, const QStringList& args, Callback cb) {
        calls.append({QStringList{script} + args, std::move(cb)});
    }

    QVector<Call> calls;
};

inline QString extract_json(const QString& output) {
    return output;
}

} // namespace fincept::python

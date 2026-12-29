#pragma once
// TEST STUB for tst_screener_service: remembers what the script is asked; the test answers.

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace fincept::python {

struct PythonResult {
    bool success = false;
    QString output;
    QString error;
    int exit_code = -1;
};

class PythonRunner {
  public:
    using Callback = std::function<void(PythonResult)>;
    struct RunOptions {
        int timeout_ms = 0;
        QByteArray stdin_data;
    };
    struct Call {
        QStringList args;
        QByteArray input;
        Callback done;
    };

    static PythonRunner& instance() {
        static PythonRunner r;
        return r;
    }
    void run_with_options(const QString&, const QStringList& args, const RunOptions& opts, Callback cb) {
        calls.append({args, opts.stdin_data, std::move(cb)});
    }

    QVector<Call> calls;
};

} // namespace fincept::python

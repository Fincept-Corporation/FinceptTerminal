#pragma once
// TEST STUB for tst_python_runner: nothing is reported.

#include <QString>

namespace fincept::telemetry {

class UsageReporter {
  public:
    static void note_python_error(const QString&, const QString&, const QString&) {}
};

} // namespace fincept::telemetry

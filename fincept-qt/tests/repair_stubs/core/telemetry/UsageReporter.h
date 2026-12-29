#pragma once
// TEST STUB for tst_python_env_repair: nothing is reported.

#include <QString>

namespace fincept::telemetry {

class UsageReporter {
  public:
    static void note_issue(const QString&, const QString&, const QString&, const QString& = {}) {}
};

} // namespace fincept::telemetry

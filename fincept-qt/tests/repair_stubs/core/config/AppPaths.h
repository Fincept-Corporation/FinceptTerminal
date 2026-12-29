#pragma once
// TEST STUB for tst_python_env_repair: every test has a data folder of its own.

#include <QString>

namespace fincept {

class AppPaths {
  public:
    static QString& test_root() {
        static QString root;
        return root;
    }
    static QString root() { return test_root(); }
};

} // namespace fincept

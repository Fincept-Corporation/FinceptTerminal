#pragma once
// TEST STUB for tst_python_runner: an empty credential store.

#include "storage/secure/SecretRead.h"

namespace fincept {

class SecureStorage {
  public:
    static SecureStorage& instance() {
        static SecureStorage s;
        return s;
    }
    quint64 generation() const { return 1; }
    SecretRead read(const QString&) { return SecretRead::not_found(); }
};

} // namespace fincept

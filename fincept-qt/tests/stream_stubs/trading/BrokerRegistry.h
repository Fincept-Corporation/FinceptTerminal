#pragma once
// Stand-in for tst_account_data_stream: whatever broker the test puts here.
#include "trading/BrokerInterface.h"

namespace fincept::trading {

class BrokerRegistry {
  public:
    static BrokerRegistry& instance() {
        static BrokerRegistry registry;
        return registry;
    }
    IBroker* get(const QString&) const { return broker; }

    IBroker* broker = nullptr;
};

} // namespace fincept::trading

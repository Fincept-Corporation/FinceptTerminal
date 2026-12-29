#pragma once
// Stand-in: one signed-in account at the broker "fake".
#include "trading/BrokerAccount.h"

#include <atomic>

namespace fincept::trading {

class AccountManager {
  public:
    static AccountManager& instance() {
        static AccountManager manager;
        return manager;
    }
    BrokerAccount get_account(const QString& id) const {
        BrokerAccount account;
        account.account_id = id;
        account.broker_id = QStringLiteral("fake");
        account.trading_mode = live ? QStringLiteral("live") : QStringLiteral("paper");
        return account;
    }
    std::atomic<bool> live = true;
};

} // namespace fincept::trading

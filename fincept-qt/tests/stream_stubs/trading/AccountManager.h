#pragma once
// Stand-in for tst_account_data_stream: one account, no database, no secure storage.
#include "trading/BrokerAccount.h"
#include "trading/TradingTypes.h"

#include <QStringList>

namespace fincept::trading {

class AccountManager {
  public:
    static AccountManager& instance() {
        static AccountManager manager;
        return manager;
    }
    BrokerAccount get_account(const QString& account_id) const {
        BrokerAccount account;
        account.account_id = account_id;
        account.broker_id = QStringLiteral("fake");
        return account;
    }
    BrokerCredentials load_credentials(const QString&) const { return creds; }
    ConnectionState connection_state(const QString&) const { return state; }
    void set_connection_state(const QString&, ConnectionState s, const QString& = {}) { state = s; }
    void set_market_data_problem(const QString&, const QString& why) { problem = why; }
    void set_account_market_scope(const QString&, const AccountMarketScope&) {}

    BrokerCredentials creds;
    ConnectionState state = ConnectionState::Connecting;
    QString problem;
};

} // namespace fincept::trading

#pragma once
// Stand-in: the accounts a test puts in.
#include "trading/BrokerAccount.h"
#include "trading/TradingTypes.h"

#include <QObject>
#include <QVector>

namespace fincept::trading {

class AccountManager : public QObject {
    Q_OBJECT
  public:
    static AccountManager& instance() {
        static AccountManager manager;
        return manager;
    }
    QVector<BrokerAccount> list_accounts() const { return accounts; }
    BrokerAccount get_account(const QString& id) const {
        for (const BrokerAccount& a : accounts) {
            if (a.account_id == id)
                return a;
        }
        return {};
    }
    BrokerCredentials load_credentials(const QString&, QString* read_error = nullptr) const {
        if (read_error)
            *read_error = unreadable;
        return {};
    }

    QVector<BrokerAccount> accounts;
    QString unreadable;

  signals:
    void connection_state_changed(const QString& account_id, fincept::trading::ConnectionState state);
    void account_removed(const QString& account_id);
};

} // namespace fincept::trading

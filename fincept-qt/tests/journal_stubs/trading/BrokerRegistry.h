#pragma once
// Stand-in: "zerodha", whose list of executions the test sets, "ibkr", an American broker, and
// "silent", whose API has no such list (IBroker's own answer).
#include "trading/BrokerInterface.h"

#include <QMutex>

#include <atomic>

namespace fincept::trading {

class ListingBroker : public IBroker {
  public:
    ListingBroker(const QString& id, const QString& name, const QString& region, const QString& currency,
                  const QString& exchange) {
        can.id = id;
        can.display_name = name;
        can.region = region;
        can.currency = currency;
        can.default_exchange = exchange;
    }
    BrokerProfile can;
    BrokerProfile profile() const override { return can; }
    BrokerId id() const override { return BrokerId::Zerodha; }
    const char* name() const override { return "Fake"; }
    const char* base_url() const override { return ""; }
    TokenExchangeResponse exchange_token(const QString&, const QString&, const QString&) override { return {}; }
    OrderPlaceResponse place_order(const BrokerCredentials&, const UnifiedOrder&) override { return {}; }
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials&, const QString&) override { return {}; }
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials&) override { return {}; }
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials&, const QVector<QString>&) override {
        return {};
    }
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials&, const QString&, const QString&,
                                                   const QString&, const QString&) override {
        return {};
    }
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override { // on a worker
        ++asked;
        const QMutexLocker lock(&mutex);
        if (!lists)
            return IBroker::get_fills(creds);
        if (!error.isEmpty())
            return {false, std::nullopt, error};
        return {true, fills};
    }
    void now_lists(const QVector<BrokerFill>& executions, const QString& instead_error = {}) {
        const QMutexLocker lock(&mutex);
        fills = executions;
        error = instead_error;
    }
    bool lists = true;
    std::atomic<int> asked{0};

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials&) const override { return {}; }

  private:
    QMutex mutex;
    QVector<BrokerFill> fills;
    QString error;
};

class BrokerRegistry {
  public:
    static BrokerRegistry& instance() {
        static BrokerRegistry registry;
        return registry;
    }
    ListingBroker* get(const QString& id) {
        for (ListingBroker* b : {&zerodha, &ibkr, &silent}) {
            if (b->can.id == id)
                return b;
        }
        return nullptr;
    }
    ListingBroker zerodha{"zerodha", "Zerodha", "IN", "INR", "NSE"};
    ListingBroker ibkr{"ibkr", "Interactive Brokers", "US", "USD", "NASDAQ"};
    ListingBroker silent{"silent", "Silent Broker", "IN", "INR", "NSE"};
};

} // namespace fincept::trading

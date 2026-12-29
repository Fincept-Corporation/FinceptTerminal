#pragma once
// Stand-in: a broker that only has a profile; the test sets what it can do.
#include "trading/BrokerInterface.h"

namespace fincept::trading {

class ProfileBroker : public IBroker {
  public:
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

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials&) const override { return {}; }
};

class BrokerRegistry {
  public:
    static BrokerRegistry& instance() {
        static BrokerRegistry registry;
        return registry;
    }
    IBroker* get(const QString&) { return &broker; }
    ProfileBroker broker;
};

} // namespace fincept::trading

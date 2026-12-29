#pragma once
// Flattrade's API (https://pi.flattrade.in/docs), on the Noren platform. One signs in on its own
// page and brings the code it ends with; the session is cleared between 5 and 6 in the morning.
// It takes logins and orders only from the internet address registered for the API key.

#include "trading/brokers/NorenBroker.h"

namespace fincept::trading {

class FlattradeBroker : public NorenBroker {
  public:
    FlattradeBroker();

    BrokerId id() const override { return BrokerId::Flattrade; }
    const char* name() const override { return "Flattrade"; }
    const char* base_url() const override { return "https://piconnect.flattrade.in/PiConnectAPI"; }
    const char* ws_adapter_name() const override { return "flattrade"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "flattrade",
            .display_name = "Flattrade",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "CLIENT ID:::API KEY", "FZ00000:::your API key", false},
                    {CredentialField::ApiSecret, "API SECRET", "From wall.flattrade.in, Pi", true},
                    {CredentialField::AuthCode, "REQUEST CODE",
                     "Sign in at auth.flattrade.in/?app_key=<API key>, paste the address you end at", false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"},
            .product_types =
                {
                    {"Intraday (MIS)", ProductType::Intraday},
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                    {"MTF (Margin Trading Facility)", ProductType::MTF},
                },
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true,
            .trigger_orders_oco = true,
            .market_orders_as_limit = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "LT", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "Zero brokerage",
        };
    }

    // `api_key`: "client ID:::API key"; `auth_code`: the code, or the whole address the login page
    // ends at
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
};

} // namespace fincept::trading

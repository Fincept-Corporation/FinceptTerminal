#pragma once
// Shoonya's API (https://shoonya.com/api-documentation), on the Noren platform. One signs in on
// Shoonya's own page and brings the code it ends with; the session lasts 24 hours. It answers only
// the internet address registered with the client ID.

#include "trading/brokers/NorenBroker.h"

namespace fincept::trading {

class ShoonyaBroker : public NorenBroker {
  public:
    ShoonyaBroker();

    BrokerId id() const override { return BrokerId::Shoonya; }
    const char* name() const override { return "Shoonya"; }
    const char* base_url() const override { return "https://api.shoonya.com/NorenWClientAPI"; }
    const char* ws_adapter_name() const override { return "shoonya"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "shoonya",
            .display_name = "Shoonya",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "CLIENT ID", "On shoonya.com under your profile, API Key Generation",
                     false},
                    {CredentialField::ApiSecret, "SECRET CODE", "Shown next to the client ID", true},
                    {CredentialField::AuthCode, "LOGIN CODE",
                     "Sign in at api.shoonya.com/OAuthlogin/authorize/oauth?client_id=<client ID>, paste the address "
                     "you end at",
                     false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"},
            .product_types =
                {
                    {"Intraday (MIS)", ProductType::Intraday},
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                },
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true,
            .market_orders_as_limit = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "LT", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "₹5/order or 0.03%, delivery free",
        };
    }

    // `auth_code`: the code, or the whole address the login page ends at
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
};

} // namespace fincept::trading

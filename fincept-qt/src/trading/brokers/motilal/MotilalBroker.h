#pragma once
// Motilal Oswal's trading API (https://invest.motilaloswal.com/moapi/APIDocumentation/Introduction):
// shares of NSE and BSE, their futures and options, commodities of MCX. No market orders ("not
// permitted via API from 1st April 2026", so they go out as limit orders, MarketProtection.h), no
// price history, no trigger orders. It answers only the internet address registered for the API key.
//
// BrokerCredentials: api_key = "API key:::client code", api_secret = "password:::API secret key",
// access_token = "auth token:::access token" of the day, user_id = the client code,
// additional_data = JSON {token_expires_at, login}.

#include "trading/BrokerInterface.h"

namespace fincept::trading {

struct Instrument;

class MotilalBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Motilal; }
    const char* name() const override { return "Motilal"; }
    const char* base_url() const override { return "https://openapi.motilaloswal.com"; }
    const char* ws_adapter_name() const override { return "motilal"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "motilal",
            .display_name = "Motilal Oswal",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY AND CLIENT CODE", "API key:::client code", false},
                    {CredentialField::ApiSecret, "PASSWORD AND API SECRET KEY", "password:::API secret key", true},
                    {CredentialField::AuthCode, "SIGN-IN", "PAN or birth date (DD/MM/YYYY):::TOTP code or secret",
                     true},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX"},
            .product_types =
                {
                    {"Intraday (MIS)", ProductType::Intraday},
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                    {"Margin trading (MTF)", ProductType::MTF},
                },
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .market_orders_as_limit = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "LT", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "Depends on your Motilal Oswal plan",
        };
    }

    // `auth_code`: "PAN or birth date:::TOTP", the last either the six digits of now or the secret
    // behind them, with which the terminal signs in anew every day; or the address Motilal Oswal's
    // login page ends at, which has the auth token in it.
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override;
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials& creds) override;
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials& creds,
                                                 const QVector<QString>& symbols) override;
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // One question: the answer, or why there is none
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const QString& call,
                                 const QJsonObject& body = {}) const;
    // The rows of a book; none is no error
    ApiResponse<QVector<QJsonObject>> book(const BrokerCredentials& creds, const QString& call) const;
    // By its number or by the reference it was sent with
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order) const;

    // The terms of an order as its calls want them, or why there is no such order
    struct Terms {
        QString type{};
        double limit = 0;
        double trigger = 0;
        qint64 lots = 0;
        QString note{};
        QString problem{};
    };
    Terms terms_of(const BrokerCredentials& creds, const Instrument& listing, const UnifiedOrder& order);
};

} // namespace fincept::trading

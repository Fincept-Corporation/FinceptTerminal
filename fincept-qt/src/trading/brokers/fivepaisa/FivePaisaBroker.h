#pragma once
// 5paisa's Xstream API (https://xstream.5paisa.com/dev-docs): shares, futures and options of NSE,
// BSE and MCX. It takes no market orders from an API key ("Market order with Algo Id not allowed"):
// they go out as limit orders (MarketProtection.h).
//
// BrokerCredentials: api_key = "app key:::user id:::client code", api_secret = the encryption key,
// access_token = the day's token, user_id = the client code, additional_data = JSON
// {token_expires_at, login}.

#include "trading/BrokerInterface.h"

namespace fincept::trading {

struct Instrument;

class FivePaisaBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::FivePaisa; }
    const char* name() const override { return "5Paisa"; }
    const char* base_url() const override { return "https://Openapi.5paisa.com"; }
    const char* ws_adapter_name() const override { return "fivepaisa"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "fivepaisa",
            .display_name = "5Paisa",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "APP KEY", "app key:::user id:::client code", false},
                    {CredentialField::ApiSecret, "ENCRYPTION KEY", "From xstream.5paisa.com/dashboard", true},
                    {CredentialField::AuthCode, "SIGN-IN", "e-mail:::PIN:::TOTP code or secret", true},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"},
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
            .brokerage_info = "\u20B920/order, less on some plans",
        };
    }

    // `auth_code`: "e-mail or nothing:::PIN:::TOTP", the last either the six digits of now or the
    // secret behind them, with which the terminal signs in anew every day; or the request token of
    // 5paisa's sign-in page, alone or in the address it ends up at.
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;
    ProductType product_from_wire(const QString& wire_product) const override;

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
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // One question: the "body" of the answer, or why there is none
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const QString& call, QJsonObject body = {}) const;
    // The rows it calls `list`; none is no error
    ApiResponse<QVector<QJsonObject>> book(const BrokerCredentials& creds, const QString& call, const char* list) const;
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order_id) const;

    struct Prices {
        double limit = 0;
        double trigger = 0;
        QString note{};    // what the user should know about them
        QString problem{}; // why there is no such order
    };
    Prices prices_of(const BrokerCredentials& creds, const Instrument& listing, const UnifiedOrder& order);
};

} // namespace fincept::trading

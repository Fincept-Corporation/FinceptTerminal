#pragma once
// Fyers' API v3, https://fyers.in/api-docs/v3. Instruments go by their ticker ("NSE:RELIANCE-EQ"). It takes
// orders only from an app made for trading, whose App ID ends in 200, and from the internet address
// registered for it.

#include "trading/BrokerInterface.h"

#include <QHash>

namespace fincept::trading {

class FyersBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Fyers; }
    const char* name() const override { return "Fyers"; }
    const char* base_url() const override { return "https://api-t1.fyers.in"; }
    const char* ws_adapter_name() const override { return "fyers"; }

    // The page to sign in at. It ends at `redirect_uri`, the address the app was registered with.
    static QString fyers_login_url(const QString& client_id, const QString& redirect_uri);

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "fyers",
            .display_name = "Fyers",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "APP ID", "Of your app at myapi.fyers.in/dashboard: ABCXYZ-200", false},
                    {CredentialField::ApiSecret, "SECRET ID", "Of the same app", true},
                    {CredentialField::AuthCode, "LOGIN CODE", "The address your browser ends at after the login",
                     false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "CDS", "MCX"},
            .product_types =
                {
                    {"Intraday (MIS)", ProductType::Intraday},
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                    {"MTF (Margin Trading Facility)", ProductType::MTF},
                },
            .supports_intraday = true,
            .supports_bracket_order = false, // Fyers ended them in August 2026
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .trigger_orders = true,
            .trigger_orders_oco = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            // Shares of the Nifty 50
            .default_watchlist = {"ADANIENT",   "ADANIPORTS", "APOLLOHOSP", "ASIANPAINT", "AXISBANK",  "BAJAJ-AUTO",
                                  "BAJAJFINSV", "BAJFINANCE", "BEL",        "BHARTIARTL", "CIPLA",     "COALINDIA",
                                  "DIVISLAB",   "DRREDDY",    "EICHERMOT",  "GRASIM",     "HCLTECH",   "HDFCBANK",
                                  "HDFCLIFE",   "HEROMOTOCO", "HINDALCO",   "HINDUNILVR", "ICICIBANK", "INDUSINDBK",
                                  "INFY",       "ITC",        "JIOFIN",     "JSWSTEEL",   "KOTAKBANK", "LT",
                                  "M&M",        "MARUTI",     "NESTLEIND",  "NTPC",       "ONGC",      "POWERGRID",
                                  "RELIANCE",   "SBILIFE",    "SBIN",       "SHRIRAMFIN", "SUNPHARMA", "TATACONSUM",
                                  "TATASTEEL",  "TCS",        "TECHM",      "TITAN",      "TRENT",     "ULTRACEMCO",
                                  "WIPRO"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order, \u20B910 with Fyers Prime",
        };
    }

    // `auth_code`: the address the browser ended at after the login, or the code in it. A session ends at half
    // past six in the morning, and Fyers wants a login by the user every day.
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    SessionCheck validate_session(const BrokerCredentials& creds) override;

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
    // `underlying`: an index or a share by our name. Without an expiry, the chain of the next one
    ApiResponse<QVector<OptionChainEntry>> get_option_chain(const BrokerCredentials& creds, const QString& underlying,
                                                            const QString& exchange, const QString& expiry,
                                                            int strike_count = 0) override;
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;
    // Whether shares are being traded at the NSE
    ApiResponse<MarketClock> get_clock(const BrokerCredentials& creds) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

    // Waits until a question about prices may go to Fyers; whoever asks one past this adapter has to call it
    // too. False: that would take too long.
    bool wait_for_prices(const BrokerCredentials& creds) const;

    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // The answer to one call, or why there is none
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                 const QJsonObject& body = {}) const;
    // The list called `list` in the answer
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path, const char* list) const;
    // The quotes of these tickers, by ticker
    ApiResponse<QHash<QString, QJsonObject>> live_prices(const BrokerCredentials& creds,
                                                         const QStringList& tickers) const;
};

} // namespace fincept::trading

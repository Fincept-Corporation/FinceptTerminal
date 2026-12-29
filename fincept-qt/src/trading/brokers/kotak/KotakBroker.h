#pragma once
// Kotak Neo's Trade API (https://github.com/Kotak-Neo/Kotak-Neo/tree/main/docs). One signs in with
// the access token of the API dashboard, a TOTP code and the MPIN; the answer names the server that
// all other questions go to. Prices and history need the access token only. Orders are taken from
// the internet address registered at Kotak only, and none at the market: Kotak itself gives a market
// order a limit, a stop-market order gets its here (MarketProtection.h).
//
// BrokerCredentials: api_key = "access token|||mobile number|||client code", api_secret = the MPIN,
// access_token = "session token:::session id:::server:::access token:::data centre" (the instrument
// list and the live feed read it, too), user_id = the client code, additional_data = JSON
// {token_expires_at, totp_secret, feed_url}, the last being where live prices come from.

#include "trading/BrokerInterface.h"

namespace fincept::trading {

class KotakBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Kotak; }
    const char* name() const override { return "Kotak"; }
    const char* base_url() const override { return "https://mis.kotaksecurities.com"; } // of the sign-in
    const char* ws_adapter_name() const override { return "kotak"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "kotak",
            .display_name = "Kotak Neo",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "ACCESS TOKEN", "access token|||mobile number|||client code", false},
                    {CredentialField::ApiSecret, "MPIN", "The six digits you confirm orders with", true},
                    {CredentialField::AuthCode, "TOTP", "The setup key (signs in by itself) or a code", true},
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
            .brokerage_info = "\u20B90 on API orders with a Trade Free plan",
        };
    }

    // `auth_code`: the six digits a TOTP app shows now, or the setup key behind them, with which the
    // terminal signs in anew every day.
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
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // One question about the account: the answer, or why there is none. `fields` go as "jData".
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const QString& path,
                                 const QJsonObject& fields = {}) const;
    // The same about the market, which goes by the access token
    ApiResponse<QJsonValue> ask_market(const BrokerCredentials& creds, const QString& path) const;
    ApiResponse<QVector<QJsonObject>> rows(const BrokerCredentials& creds, const QString& path) const;
    // By its number or by the reference it was sent with
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order) const;
    // Changes or cancels the order of `row`
    ApiResponse<QJsonObject> act_on(const BrokerCredentials& creds, const QJsonObject& row, const QString& path,
                                    QJsonObject fields) const;
    // The quotes of "nse_cm|2885", "nse_cm|Nifty 50", …; what has none is left out
    ApiResponse<QHash<QString, QJsonObject>> quotes_of(const BrokerCredentials& creds, QStringList keys) const;
};

} // namespace fincept::trading

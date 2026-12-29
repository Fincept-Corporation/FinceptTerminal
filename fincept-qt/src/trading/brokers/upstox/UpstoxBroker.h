#pragma once
// Upstox's API, https://upstox.com/developer/api-documentation. Instruments go by their key
// ("NSE_EQ|INE002A01018"). It takes orders only from the internet address registered in the developer app.

#include "trading/BrokerInterface.h"

#include <QHash>

namespace fincept::trading {

struct Instrument;

class UpstoxBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Upstox; }
    const char* name() const override { return "Upstox"; }
    const char* base_url() const override { return "https://api.upstox.com"; }
    const char* ws_adapter_name() const override { return "upstox"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "upstox",
            .display_name = "Upstox",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "Of your app at account.upstox.com/developer/apps", false},
                    {CredentialField::ApiSecret, "PIN:::TOTP, OR API SECRET",
                     "Your PIN, ::: and the TOTP secret, to be signed in every day", true},
                    {CredentialField::AuthCode, "LOGIN CODE",
                     "Only with the API secret: the address your browser ends at", false},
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
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true, // one trigger each: its pairs always open a position first
            .trigger_orders_intraday = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order, less on small intraday and futures orders",
        };
    }

    // `api_secret`: "PIN:::TOTP", the last either the six digits of now or the secret the authenticator app
    // was set up with; with the secret the next session opens by itself. Or the secret of the app: then
    // `auth_code` is the address the browser ended at after the login, or the code in it. A session ends at
    // half past three in the morning.
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;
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
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // "data" of the answer to one call, or why there is none. `path` may be a whole address
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                const QJsonObject& body = {}) const;
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path) const;
    // The quotes of these listings with their depth, by instrument key
    ApiResponse<QHash<QString, QJsonObject>> live_prices(const BrokerCredentials& creds, const QStringList& keys) const;
};

} // namespace fincept::trading

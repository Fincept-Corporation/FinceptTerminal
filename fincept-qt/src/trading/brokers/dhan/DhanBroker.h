#pragma once
// DhanHQ's API v2, https://docs.dhanhq.co/api/v2. Instruments go by their segment and number. It takes
// orders only from the internet address registered at web.dhan.co; prices and charts need its data
// subscription.

#include "trading/BrokerInterface.h"

#include <QHash>

namespace fincept::trading {

struct Instrument;

class DhanBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Dhan; }
    const char* name() const override { return "Dhan"; }
    const char* base_url() const override { return "https://api.dhan.co"; }
    const char* ws_adapter_name() const override { return "dhan"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "dhan",
            .display_name = "Dhan",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "CLIENT ID", "Of your Dhan account", false},
                    {CredentialField::ApiSecret, "ACCESS TOKEN",
                     "From web.dhan.co, good for a day; or PIN:::TOTP secret to be signed in every day", true},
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
            .trigger_orders = true,     // CNC, MTF and NRML
            .trigger_orders_oco = true, // to sell
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "Delivery free, intraday \u20B920 or 0.03%, futures and options \u20B920/order",
        };
    }

    // `api_secret`: a token made at web.dhan.co, or "PIN:::TOTP", the last either the six digits of now or
    // the secret the authenticator app was set up with. A session lasts a day. With the secret the next one
    // opens by itself; a token is renewed while the app runs.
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

    // Dhan's "Forever Orders"
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // The answer to one call, an object or a list, or why there is none. GET and DELETE have no body
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                const QJsonObject& body = {}) const;
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path) const;
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order_id) const;
    // Whose `token` is, and how long it lasts
    TokenExchangeResponse session_of(const QString& client_id, const QString& token) const;
    // The quotes of these listings with their depth, by dhan_key()
    ApiResponse<QHash<QString, QJsonObject>> live_prices(const BrokerCredentials& creds,
                                                         const QVector<Instrument>& listings) const;
};

} // namespace fincept::trading

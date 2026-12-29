#pragma once
// Alice Blue's ANT API (https://ant.aliceblueonline.com/productdocumentation/). It allows 10 orders and
// 5 price calls a second, and 300 calls of either kind a minute. The user signs in once a day on its
// site; the address that ends at carries the code for the day's session.

#include "trading/BrokerInterface.h"

#include <QHash>
#include <QMap>

namespace fincept::trading {

struct Instrument;

class AliceBlueBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::AliceBlue; }
    const char* name() const override { return "AliceBlue"; }
    const char* base_url() const override { return "https://a3.aliceblueonline.com/open-api/od"; }
    const char* ws_adapter_name() const override { return "aliceblue"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "aliceblue",
            .display_name = "AliceBlue",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "USER ID", "Your Alice Blue client id", false},
                    {CredentialField::ApiSecret, "API SECRET", "From a3.aliceblueonline.com, My Apps", true},
                    {CredentialField::AuthCode, "AUTH CODE",
                     "Sign in at ant.aliceblueonline.com/?appcode=(your app code), paste the address it ends at",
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
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true, // not for intraday: one would still be there the next day
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order at most; delivery 2.5%, intraday and futures 0.05% if lower",
        };
    }

    // `api_key`: the client id; `auth_code`: the code, or the address with it (and the client id)
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;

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
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;

    // Trigger orders of one trigger; its API has no pairs
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // "result" of an answer, or why there is none. Without a body it is a GET request
    ApiResponse<QJsonArray> ask(const BrokerCredentials& creds, const QString& path, const QJsonValue& body = {}) const;
    // A book or a list; its "none found for this user" is an empty one
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path) const;
    // The entry about the one order a call is for, which may carry a refusal of its own
    ApiResponse<QJsonObject> ask_about_order(const BrokerCredentials& creds, const QString& path,
                                             const QJsonValue& body) const;
    // The same with `terms` of an order in the first of the `products` it accepts
    ApiResponse<QJsonObject> ask_in_product(const BrokerCredentials& creds, const QString& path, QJsonObject terms,
                                            const QStringList& products) const;

    using Tokens = QMap<QString, QStringList>; // by exchange, as its price calls name it
    // "NSE|22" → {ltp, close, …}; what has no price is missing
    ApiResponse<QHash<QString, QJsonObject>> prices(const BrokerCredentials& creds, const Tokens& tokens) const;

    // What a trigger order says of itself, or why there can be none
    ApiResponse<QJsonObject> trigger_terms(const BrokerCredentials& creds, const Instrument& listing,
                                           const GttOrder& order) const;
};

} // namespace fincept::trading

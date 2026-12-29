#pragma once
// IIFL's trading API, Symphony's "XTS" (https://ttblaze.iifl.com/doc/interactive): two of them in
// fact, one for the account and its orders, one for prices and the instrument list, each with keys
// and a session of its own.
//
// BrokerCredentials: api_key = "appKey:::secretKey" of the first, api_secret = those of the second,
// access_token = "<session>:::<session for prices>", user_id = the user the price feed knows,
// additional_data = JSON {token_expires_at, client_id, trade_url}.

#include "trading/BrokerInterface.h"

#include <QHash>
#include <QMutex>

namespace fincept::trading {

struct Instrument;
struct QuoteTarget;

class IIFLBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::IIFL; }
    const char* name() const override { return "IIFL"; }
    const char* base_url() const override { return "https://ttblaze.iifl.com/interactive"; }
    const char* ws_adapter_name() const override { return "iifl"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "iifl",
            .display_name = "IIFL",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "TRADING KEYS", "appKey:::secretKey of the Interactive API", true},
                    {CredentialField::ApiSecret, "PRICE KEYS", "appKey:::secretKey of the Binary Marketdata API", true},
                    {CredentialField::AuthCode, "ACCESS TOKEN", "Only if IIFL asks you to sign in on its site", false},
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
            .trigger_orders = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "LT", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "Depends on your IIFL plan",
        };
    }

    // `auth_code`: the access token of IIFL's sign-in page, or the whole address it ends up at. Without
    // one the keys are tried alone, as every later refresh does.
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

    // One trigger each, for delivery (CNC) and Margin (NRML), kept for a year.
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    using Prices = QHash<QString, QJsonObject>; // "segment|id" → XTS's message about it

    // One request about the account, or about prices: the "result" of the answer, or why there is none
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                const QJsonObject& body = {}) const;
    ApiResponse<QJsonValue> ask_prices(const BrokerCredentials& creds, const char* method, const QString& path,
                                       const QJsonObject& body = {});
    ApiResponse<QVector<QJsonObject>> book(const BrokerCredentials& creds, const QString& path) const;

    // XTS's messages with `code` about `instruments` ("segment|id")
    ApiResponse<Prices> prices_of(const BrokerCredentials& creds, const QStringList& instruments, int code);
    // Rupees per point and piece of a commodity or currency contract, beyond its "Multiplier"
    double point_value(const BrokerCredentials& creds, const QString& instrument);
    ApiResponse<QJsonObject> trigger_row(const BrokerCredentials& creds, const QString& gtt_id) const;

    QMutex mutex_;                           // for the two below
    QHash<QString, QString> price_sessions_; // the one signed in with → its successor
    QHash<QString, double> point_values_;
};

} // namespace fincept::trading

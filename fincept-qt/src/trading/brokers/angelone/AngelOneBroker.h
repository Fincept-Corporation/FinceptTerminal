#pragma once
// Angel One's SmartAPI (https://smartapi.angelone.in/docs). It takes orders only from the
// internet address registered for the API key, turns market orders into protected limit orders
// itself, and holds an order placed after hours for the next session.

#include "trading/BrokerInterface.h"

#include <QHash>
#include <QMutex>

namespace fincept::trading {

struct Instrument;

class AngelOneBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::AngelOne; }
    const char* name() const override { return "AngelOne"; }
    const char* base_url() const override { return "https://apiconnect.angelone.in"; }
    const char* ws_adapter_name() const override { return "angelone"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "angelone",
            .display_name = "Angel One",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ClientCode, "CLIENT CODE", "Your Angel One login ID, e.g. A123456", false},
                    {CredentialField::ApiKey, "API KEY", "From smartapi.angelone.in, My Apps", false},
                    {CredentialField::ApiSecret, "MPIN", "The PIN you open the Angel One app with", true},
                    {CredentialField::AuthCode, "TOTP SECRET",
                     "The key shown with the QR code at smartapi.angelone.in/enable-totp", true},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX"},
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
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BHARTIARTL",
                                  "ITC", "LT"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order flat",
        };
    }

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;

    // A session ends at midnight; the stored TOTP secret signs in again.
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;

    // Its "MARGIN" is margin trading (MTF), not a carried derivative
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

    // Rules of one trigger that send a limit order, for shares (delivery and MTF) only.
    // gtt_list() leaves out the cancelled ones.
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // One call (a POST when it has a body): `data` of the answer, or why there is none
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const QString& path,
                                const QJsonObject& body = {}) const;
    // The rows of one of its books; `none` is the error code that says it is empty
    ApiResponse<QJsonArray> book(const BrokerCredentials& creds, const QString& path, const char* none) const;
    // The full quotes of these listings: "NSE|2885" → quote
    ApiResponse<QHash<QString, QJsonObject>> full_quotes(const BrokerCredentials& creds,
                                                         const QVector<Instrument>& listings) const;
    // What the margin calculator says about `orders` together
    ApiResponse<QJsonObject> margin_of(const BrokerCredentials& creds, const QVector<UnifiedOrder>& orders) const;

    // The variety each order was placed under, which a change or a cancellation has to name.
    // Kept from the last look at the order book: that may be read once a second only.
    void remember_varieties(const QJsonArray& orders);
    QString variety_of(const BrokerCredentials& creds, const QString& order_id);
    QMutex varieties_mutex_;
    QHash<QString, QString> varieties_;
};

} // namespace fincept::trading

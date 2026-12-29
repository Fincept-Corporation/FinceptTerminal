#pragma once
// Paytm Money's open API (https://developer.paytmmoney.com/docs/, for those signed in; its official
// clients are at https://github.com/paytmmoney). Instruments go by their number there. A session ends at
// midnight, and only the user can open the next one.

#include "trading/BrokerInterface.h"

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QSet>

namespace fincept::trading {

struct Instrument;

class PaytmBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Paytm; }
    const char* name() const override { return "Paytm Money"; }
    const char* base_url() const override { return "https://developer.paytmmoney.com"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "paytm",
            .display_name = "Paytm Money",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "Of your app at developer.paytmmoney.com", false},
                    {CredentialField::ApiSecret, "API SECRET", "Of the same app", true},
                    {CredentialField::AuthCode, "REQUEST TOKEN",
                     "Sign in at login.paytmmoney.com/merchant-login?apiKey=(your API key), paste the address it "
                     "ends at",
                     false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO"},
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
            .trigger_orders = true,     // CNC and NRML
            .trigger_orders_oco = true, // to sell
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order; accounts opened before 25 August 2023 pay less",
        };
    }

    // `auth_code`: the request token, or the address with it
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
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    // Shares, indices and futures. From a call that only its official clients know: nothing says it stays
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
    // The answer to one call, or why there is none. GET and DELETE requests have no body
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                 const QJsonObject& body = {}) const;
    // The list "data" in the answer to `path`; "No data" is an empty one
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path) const;

    // Today's order as the book has it: whoever changes or cancels one has to repeat it
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order_id) const;
    // The number of today's order like `body`, placed at `sent` or later, if there is just one
    QString find_order(const BrokerCredentials& creds, const QJsonObject& body, const QDateTime& sent) const;

    // The prices of these listings (up to 100, no number twice), by number
    ApiResponse<QHash<QString, QJsonObject>> live_prices(const BrokerCredentials& creds,
                                                         const QVector<Instrument>& listings);
    // What a new trigger order says; `problem` instead when Paytm has no such order
    QJsonObject trigger_terms(const BrokerCredentials& creds, const GttOrder& order, QString& problem);

    QMutex mutex_;                              // for the two below
    QHash<QString, QVector<BrokerFill>> fills_; // by order: they are read one order at a time
    QSet<QString> traded_funds_;                // "NSE:2328": a kind of their own in its prices
};

} // namespace fincept::trading

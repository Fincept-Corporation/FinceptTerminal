#pragma once
// Samco's Trade API 3.2 (https://docs-tradeapi.samco.in/). It takes limit orders only, and only from
// the internet address registered for the app. A session lasts until eight in the morning; the key and
// the secret of the app open the next one without the user.

#include "trading/BrokerInterface.h"

#include <QDateTime>

namespace fincept::trading {

struct Instrument;

class SamcoBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Samco; }
    const char* name() const override { return "Samco"; }
    const char* base_url() const override { return "https://tradeapi.samco.in"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "samco",
            .display_name = "Samco",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "Of an app made at tradeapi.samco.in/app, sent by e-mail",
                     false},
                    {CredentialField::ApiSecret, "API SECRET", "Shown once, when the app is made", true},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "CDS", "MCX"},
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
            .trigger_orders = true, // CNC and NRML
            .trigger_orders_oco = true,
            .market_orders_as_limit = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order at most; delivery 2.5%, intraday 0.25% if lower",
        };
    }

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
    // Of futures and options; for shares it has no calculator
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

    // "GTT" and "OCO" orders. A changed one gets a new number
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // The answer to one call, or why there is none. GET requests have no body
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                 const QJsonObject& body = {}) const;
    // The list called `name` in the answer to `path`; "No data" is an empty one
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path, const char* name) const;

    // The type and the prices of an order. A market order gets a limit; `note` says which
    struct Terms {
        QString problem{}; // why there can be no such order; empty when there can
        QJsonObject fields{};
        QString note{};
    };
    Terms terms_of(const BrokerCredentials& creds, const Instrument& listing, OrderSide side, OrderType type,
                   double price, double stop_price) const;
    // The number of today's order like `body`, placed at `sent` or later, if there is just one
    QString find_order(const BrokerCredentials& creds, const Instrument& listing, const QJsonObject& body,
                       const QDateTime& sent) const;

    ApiResponse<QJsonObject> quote_of(const BrokerCredentials& creds, const Instrument& listing) const;
    ApiResponse<double> margin_of(const BrokerCredentials& creds, const QVector<UnifiedOrder>& orders) const;
};

} // namespace fincept::trading

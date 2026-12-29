#pragma once
#include "trading/BrokerInterface.h"

namespace fincept::trading {

class SaxoBankBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::SaxoBank; }
    const char* name() const override { return "SaxoBank"; }
    const char* base_url() const override { return "https://gateway.saxobank.com/openapi"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "saxobank",
            .display_name = "Saxo Bank",
            .region = "EU",
            .currency = "EUR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "APP KEY", "App Key of your app at developer.saxo", false},
                    {CredentialField::ApiSecret, "APP SECRET", "App Secret of that app", true},
                    {CredentialField::AuthCode, "SIGN-IN ADDRESS OR 24-HOUR TOKEN",
                     "The full address your browser lands on after signing in at Saxo", false},
                },
            .exchanges = {"NASDAQ", "NYSE",   "ARCA",   "AMEX",      "LSE",  "XETRA",    "EURONEXT",
                          "MILAN",  "BME",    "SIX",    "STOCKHOLM", "OSLO", "HELSINKI", "COPENHAGEN",
                          "VIE",    "WARSAW", "LISBON", "DUBLIN",    "TSX",  "ASX",      "HKEX",
                          "SGX",    "TSE",    "JSE",    "FOREX",     "CFD"},
            .product_types =
                {
                    {"Shares and funds", ProductType::Delivery},
                    {"CFD, FX, futures, options", ProductType::Margin},
                },
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .supports_bracket_sl_tp = true, // two related orders, which start to work as the entry fills
            .validities = {"DAY", "GTC", "IOC", "OPG", "CLS"},
            .after_market_orders = true, // "ExecuteAtTradingSession"
            .trigger_orders = true,      // stop and limit orders good till cancelled; one can cancel the other
            .trigger_orders_oco = true,
            .trigger_orders_intraday = true, // positions have no product
            .has_native_paper = true,
            .default_paper_balance = 50000.0,
            .default_watchlist = {"AAPL", "MSFT", "GOOGL", "AMZN", "NVDA", "META", "TSLA", "JPM", "V", "SPY"},
            .default_symbol = "AAPL",
            .default_exchange = "NASDAQ",
            .brokerage_info = "By exchange and account tier; see the prices in your Saxo account",
        };
    }

    // Saxo's simulation has a login and a gateway of its own.
    bool is_paper_environment(const BrokerCredentials& creds) const override;
    // Positions and orders show their asset type where other brokers have a product.
    ProductType product_from_wire(const QString& wire_product) const override;

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override;
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    ApiResponse<CancelAllResult> cancel_all_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;

    // Everything held is a position: Saxo has one book for shares, CFDs, currencies and the rest.
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials& creds) override;
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials& creds) override;
    OrderPlaceResponse close(const BrokerCredentials& creds, const BrokerPosition& position) override;

    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials& creds,
                                                 const QVector<QString>& symbols) override;
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;
};

} // namespace fincept::trading

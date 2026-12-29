#pragma once
#include "trading/BrokerInterface.h"

namespace fincept::trading {

/// How long IBKR has to be left in peace, in milliseconds: it shuts out for a quarter of an hour who
/// asks more often. Tests need not wait.
struct IbkrPace {
    int request = 110;   ///< between any two requests (it takes 10 a second)
    int list = 5'100;    ///< between two questions for the same list
    int settle = 600;    ///< until something that was just done or asked for shows
    int session = 2'000; ///< after a trading session was opened
};

/// Shares and options at Interactive Brokers, through the gateway program that the user runs and
/// signs in to on this computer.
class IBKRBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::IBKR; }
    const char* name() const override { return "IBKR"; }
    const char* base_url() const override { return "https://localhost:5000/v1/api"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "ibkr",
            .display_name = "IBKR",
            .region = "US",
            .currency = "USD",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "ACCOUNT ID", "Such as U1234567", false},
                    {CredentialField::ApiSecret, "GATEWAY URL", "https://localhost:5000", false},
                },
            .exchanges = {"NYSE",  "NASDAQ", "AMEX",      "ARCA",     "BATS",     "CBOE",       "LSE",
                          "XETRA", "PARIS",  "AMSTERDAM", "BRUSSELS", "MILAN",    "BME",        "LISBON",
                          "SIX",   "VIE",    "STOCKHOLM", "OSLO",     "HELSINKI", "COPENHAGEN", "WARSAW",
                          "TSX",   "TSXV",   "BMV",       "TSE",      "HKEX",     "ASX",        "SGX"},
            .product_types = {{"Carried overnight", ProductType::Margin}},
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .supports_bracket_sl_tp = true, // orders attached to the entry
            .validities = {"DAY", "GTC", "IOC", "OPG", "CLS"},
            .after_market_orders = true, // "outsideRTH"
            .trigger_orders = true,      // stop and limit orders good till cancelled; one can cancel the other
            .trigger_orders_oco = true,
            .has_native_paper = true,
            .default_paper_balance = 100000.0,
            .default_watchlist = {"AAPL", "MSFT", "GOOGL", "AMZN", "NVDA", "META", "TSLA", "JPM", "V", "JNJ"},
            .default_symbol = "AAPL",
            .default_exchange = "NASDAQ",
            .brokerage_info = "$0.005/share (min $1)",
        };
    }

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    SessionCheck validate_session(const BrokerCredentials& creds) override;
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;
    bool is_paper_environment(const BrokerCredentials& creds) const override;
    // What a position is held as is decided by the account alone.
    ProductType product_from_wire(const QString&) const override { return ProductType::Margin; }

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override;
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    ApiResponse<CancelAllResult> cancel_all_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;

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

    inline static IbkrPace pace;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;
};

} // namespace fincept::trading

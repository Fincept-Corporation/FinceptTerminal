#pragma once
#include "trading/brokers/metaapi/MetaTraderBroker.h"

namespace fincept::trading {

/// MetaTrader 4 through MetaApi (metaapi.cloud).
class MetaApiBroker : public MetaTraderBroker {
  public:
    BrokerId id() const override { return BrokerId::MetaTrader4; }
    const char* name() const override { return "MetaTrader 4"; }
    const char* base_url() const override { return "https://mt-client-api-v1.new-york.agiliumtrade.ai"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "metatrader4",
            .display_name = "MetaTrader 4",
            .region = "Global",
            .currency = "USD",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "METAAPI TOKEN", "Enter MetaAPI auth token...", true},
                    {CredentialField::UserId, "MT4 LOGIN", "Account number e.g. 12345678", false},
                    {CredentialField::Password, "MT4 PASSWORD", "Trading password", true},
                },
            .exchanges = {"FOREX"},
            .product_types = {{"Margin Trade", ProductType::Margin}},
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .supports_bracket_sl_tp = true, // the entry carries them, the position keeps them
            .validities = {"GTC", "DAY"},
            .trigger_orders = true, // the stop and target of a position
            .trigger_orders_oco = true,
            .trigger_orders_intraday = true,
            .has_native_paper = true,
            .default_paper_balance = 10000.0,
            .default_watchlist = {"EURUSD", "GBPUSD", "USDJPY", "XAUUSD", "US30", "NAS100", "SPX500"},
            .default_symbol = "EURUSD",
            .default_exchange = "FOREX",
            .quotes_per_minute = 60, // slows down what is read of the portfolio too (MetaApiRateLimiter.h)
            .brokerage_info = "Spread-based (varies by MT4 broker)",
        };
    }

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;

    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials& creds) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;

    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials& creds,
                                                 const QVector<QString>& symbols) override;
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;

    /// How long to wait before looking again whether MetaApi has got an account ready.
    static inline int ready_check_ms = 5'000;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

    ApiResponse<QVector<metatrader::Position>> read_positions(const BrokerCredentials& creds) override;
    ApiResponse<QVector<metatrader::Deal>> read_deals(const BrokerCredentials& creds) override;
    ApiResponse<metatrader::Rules> read_rules(const BrokerCredentials& creds, const QString& symbol) override;
    std::optional<metatrader::Days> read_days(const BrokerCredentials& creds, const QString& symbol) override;
    QStringList read_symbols(const BrokerCredentials& creds) override;
    QString own_currency(const BrokerCredentials& creds) override;
    bool may_net() const override { return false; }

    OrderPlaceResponse send_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse move_order(const BrokerCredentials& creds, const BrokerOrderInfo& order, double price) override;
    OrderPlaceResponse close_ticket(const BrokerCredentials& creds, const metatrader::Position& position,
                                    double lots) override;
    QString set_levels(const BrokerCredentials& creds, const metatrader::Position& position, double stop,
                       double target) override;
};

} // namespace fincept::trading

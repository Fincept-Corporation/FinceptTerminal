#pragma once
#include "trading/BrokerInterface.h"

namespace fincept::trading {

class AlpacaBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Alpaca; }
    const char* name() const override { return "Alpaca"; }
    const char* base_url() const override { return "https://paper-api.alpaca.markets"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "alpaca",
            .display_name = "Alpaca",
            .region = "US",
            .currency = "USD",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY ID", "Enter API Key ID...", false},
                    {CredentialField::ApiSecret, "API SECRET KEY", "Enter Secret Key...", true},
                    {CredentialField::Environment, "ENVIRONMENT", "", false},
                },
            .exchanges = {"NYSE", "NASDAQ", "AMEX", "ARCA", "BATS", "CRYPTO"},
            .product_types = {{"Carried overnight", ProductType::Margin}}, // nobody squares it off
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .supports_bracket_sl_tp = true, // order class "bracket" / "oto"
            .validities = {"DAY", "GTC", "IOC", "OPG", "CLS"},
            .after_market_orders = true, // "extended_hours"
            .trigger_orders = true,      // GTC exit orders; order class "oco" for two of them
            .trigger_orders_oco = true,
            .trigger_orders_intraday = true, // Alpaca's positions have no product
            .has_native_paper = true,
            .default_paper_balance = 100000.0,
            .default_watchlist = {"AAPL", "MSFT", "GOOGL", "AMZN", "NVDA", "META", "TSLA", "JPM", "V", "JNJ"},
            .default_symbol = "AAPL",
            .default_exchange = "NASDAQ",
            .brokerage_info = "$0 commission on US shares; Alpaca charges a fee on coins",
        };
    }

    // PK* paper keys (or credentials that authenticated against paper-api) — never live.
    bool is_paper_environment(const BrokerCredentials& creds) const override;
    // Alpaca has no products. Orders show their time in force in that place.
    ProductType product_from_wire(const QString& wire_product) const override;

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override;
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override;
    ApiResponse<CancelAllResult> cancel_all_orders(const BrokerCredentials& creds) override;

    // Everything held is a position: Alpaca has one list for shares, options and coins.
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
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;
    ApiResponse<QVector<BrokerTrade>> get_historical_trades_single(const BrokerCredentials& creds,
                                                                   const QString& symbol, const QString& start,
                                                                   const QString& end, int limit = 1000) override;
    ApiResponse<QVector<BrokerAuction>> get_historical_auctions_single(const BrokerCredentials& creds,
                                                                       const QString& symbol, const QString& start,
                                                                       const QString& end) override;
    ApiResponse<QVector<BrokerMetaEntry>> get_condition_codes(const BrokerCredentials& creds, const QString& ticktype,
                                                              const QString& tape) override;
    ApiResponse<QVector<MarketCalendarDay>> get_calendar(const BrokerCredentials& creds, const QString& start,
                                                         const QString& end) override;
    ApiResponse<MarketClock> get_clock(const BrokerCredentials& creds) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    static QString trading_url(const BrokerCredentials& creds);
    /// Sends `form` to /v2/orders. An order that is already there under the same reference (an
    /// earlier try whose answer was lost) counts as this one.
    OrderPlaceResponse send_order(const BrokerCredentials& creds, const QJsonObject& form) const;
};

} // namespace fincept::trading

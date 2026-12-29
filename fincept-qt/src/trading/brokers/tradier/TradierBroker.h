#pragma once
#include "trading/BrokerInterface.h"

namespace fincept::trading {

/// Shares and options at Tradier.
class TradierBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Tradier; }
    const char* name() const override { return "Tradier"; }
    const char* base_url() const override { return "https://api.tradier.com/v1"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "tradier",
            .display_name = "Tradier",
            .region = "US",
            .currency = "USD",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "ACCESS TOKEN", "Live or sandbox token from web.tradier.com/user/api",
                     true},
                },
            .exchanges = {"NYSE", "NASDAQ", "AMEX", "ARCA", "BATS"},
            .product_types = {{"Carried overnight", ProductType::Margin}},
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            // Its own bracket cannot start with a market order and protects nothing until the entry
            // has filled completely: the stop and target follow as a pair of orders instead.
            .supports_bracket_sl_tp = false,
            .validities = {"DAY", "GTC"},
            .after_market_orders = true, // the early and the late session
            .trigger_orders = true,
            .trigger_orders_oco = true,
            .has_native_paper = true,
            .default_paper_balance = 100000.0,
            .default_watchlist = {"AAPL", "MSFT", "GOOGL", "AMZN", "NVDA", "META", "TSLA", "JPM", "V", "JNJ"},
            .default_symbol = "AAPL",
            .default_exchange = "NASDAQ",
            .brokerage_info = "$0 commission (US equities)",
        };
    }

    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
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
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;
    ApiResponse<QVector<OptionChainEntry>> get_option_chain(const BrokerCredentials& creds, const QString& underlying,
                                                            const QString& exchange, const QString& expiry,
                                                            int strike_count = 0) override;
    ApiResponse<QVector<MarketCalendarDay>> get_calendar(const BrokerCredentials& creds, const QString& start,
                                                         const QString& end) override;
    ApiResponse<MarketClock> get_clock(const BrokerCredentials& creds) override;

    /// The session outside regular hours that takes orders at `new_york_time`: "pre", "post" or none.
    static QString extended_session(const QTime& new_york_time);

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;
};

} // namespace fincept::trading

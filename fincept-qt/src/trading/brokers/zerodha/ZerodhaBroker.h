#pragma once
// Zerodha's Kite Connect API (https://kite.trade/docs/connect/v3). Orders and the account work with
// any API key; prices and history need one with a paid subscription. One signs in on Kite's page and
// brings the request token it ends with. The session lasts until six the next morning.
//
// BrokerCredentials: api_key, api_secret, access_token = the day's token, user_id, additional_data =
// JSON {token_expires_at, password, totp_secret}; with the last two the terminal signs in by itself.

#include "trading/BrokerInterface.h"

#include <functional>

namespace fincept::trading {

struct BrokerHttpResponse;

class ZerodhaBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Zerodha; }
    const char* name() const override { return "Zerodha"; }
    const char* base_url() const override { return "https://api.kite.trade"; }
    const char* ws_adapter_name() const override { return "zerodha"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "zerodha",
            .display_name = "Zerodha",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "From developers.kite.trade, My apps", false},
                    {CredentialField::ApiSecret, "API SECRET", "Shown next to the API key", true},
                    {CredentialField::AuthCode, "REQUEST TOKEN", "Sign in on Kite, paste the address you end at",
                     false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"},
            .product_types =
                {
                    {"Intraday (MIS)", ProductType::Intraday},
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                    {"Margin trading (MTF)", ProductType::MTF},
                    {"Cover order (with a stop-loss)", ProductType::CoverOrder},
                },
            .supports_intraday = true,
            .supports_bracket_order = false,
            .supports_cover_order = true,
            .sl_tp_on_bracket_products = true, // the stop-loss of a cover order
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true,
            .trigger_orders_oco = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "KOTAKBANK", "AXISBANK", "TCS", "INFY", "RELIANCE",
                                  "LT", "BAJFINANCE"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920/order or 0.03% intraday, 0% delivery",
        };
    }

    // Where one signs in in the browser
    static QString kite_login_url(const QString& api_key);
    // `auth_code`: the request token, or the whole address with it
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;
    // Signs in without the user (ZerodhaAutoLogin.h). Worker threads only.
    TokenExchangeResponse login_with_totp(const QString& user_id, const QString& password, const QString& api_key,
                                          const QString& api_secret, const QString& totp_secret,
                                          std::function<void(const QString&)> progress = {});
    bool supports_silent_refresh() const override { return true; }
    TokenExchangeResponse refresh_session(const BrokerCredentials& creds) override;
    ProductType product_from_wire(const QString& wire_product) const override;

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override;
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials& creds, const QString& order_id) override;
    OrderPlaceResponse close(const BrokerCredentials& creds, const BrokerPosition& position) override;
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials& creds) override;
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials& creds) override;
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials& creds,
                                                 const QVector<QString>& symbols) override;
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    ApiResponse<QVector<OptionChainEntry>> get_option_chain(const BrokerCredentials& creds, const QString& underlying,
                                                            const QString& exchange, const QString& expiry,
                                                            int strike_count = 0) override;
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
    using Fields = QMap<QString, QString>;
    BrokerHttpResponse send(const BrokerCredentials& creds, const char* method, const QString& path,
                            const Fields& fields = {}) const;
    // One question: the "data" of the answer, or why there is none
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                const Fields& fields = {}) const;
    // The same for prices and history, of which Kite allows `a_second` questions
    ApiResponse<QJsonValue> ask_price(const BrokerCredentials& creds, const QString& path, int a_second) const;
    ApiResponse<QVector<QJsonObject>> rows(const BrokerCredentials& creds, const QString& path) const;
    // By its number or by the tag it was sent with
    ApiResponse<QJsonObject> order_row(const BrokerCredentials& creds, const QString& order) const;
    // The quotes of "NSE:INFY", "NFO:NIFTY26DECFUT", …; what has none is left out
    ApiResponse<QHash<QString, QJsonObject>> quotes_of(const BrokerCredentials& creds, const QStringList& keys) const;

    // A GTT order as Kite wants it, or why there is no such order
    struct Trigger {
        Fields fields{};
        QString problem{};
    };
    Trigger trigger_for(const BrokerCredentials& creds, const GttOrder& order) const;
};

} // namespace fincept::trading

#pragma once
// Groww's trading API (https://groww.in/trade-api/docs/curl): shares, futures and options of NSE and
// BSE. It takes orders only from the internet address registered for the API key, and holds an order
// placed after hours for the next session.

#include "trading/BrokerInterface.h"

#include <QHash>
#include <QMap>
#include <QMutex>
#include <QPair>
#include <QStringList>

namespace fincept::trading {

struct Instrument;
struct QuoteTarget;

class GrowwBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Groww; }
    const char* name() const override { return "Groww"; }
    const char* base_url() const override { return "https://api.groww.in"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "groww",
            .display_name = "Groww",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "Or TOTP token, from groww.in/trade-api/api-keys", false},
                    {CredentialField::ApiSecret, "API SECRET", "Or TOTP secret, which needs no daily approval", true},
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
            .after_market_orders = true,
            .trigger_orders = true,
            .trigger_orders_oco = true,
            .trigger_orders_intraday = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "\u20B920 or 0.1% per order, the lower (at least \u20B95)",
        };
    }

    // `api_secret` may be the secret of an API key, which has to be approved on Groww's site every
    // day, or that of a TOTP token, which signs in by itself.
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
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

    // Groww's "smart orders". One trigger works for every product; a stop and a target that cancel
    // each other only for intraday shares and NRML derivatives, and only for a position that is
    // open. gtt_list() names those still waiting.
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    using Rows = QVector<QPair<QString, QJsonObject>>; // (segment, row)
    using Names = QMap<QString, QStringList>;          // segment → "NSE_RELIANCE", …

    // One call: "payload" of the answer, or why there is none
    ApiResponse<QJsonObject> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                 const QJsonValue& body = QJsonValue()) const;
    // Whether `error`, from a question about `segment`, only means that there is nothing in it
    bool nothing_there(const BrokerCredentials& creds, const QString& segment, const QString& error) const;
    // The rows called `list` that `path` gives for shares and for derivatives; `page` rows at a time
    ApiResponse<Rows> book(const BrokerCredentials& creds, const char* path, const char* list, int page) const;
    ApiResponse<Rows> order_book(const BrokerCredentials& creds);
    ApiResponse<QVector<BrokerFill>> fills_of(const BrokerCredentials& creds, const QString& segment,
                                              const QJsonObject& order);

    // `what` ("ltp", "ohlc") of each: "NSE_RELIANCE" → its value
    ApiResponse<QJsonObject> live_data(const BrokerCredentials& creds, const char* what, const Names& names) const;
    // The same contracts from Groww's option chains: "NSE_NIFTY26DEC26000CE" → price, volume, open interest
    QHash<QString, QJsonObject> chain_quotes(const BrokerCredentials& creds, const QVector<QuoteTarget>& targets) const;
    ApiResponse<QJsonObject> full_quote(const BrokerCredentials& creds, const Instrument& listing) const;
    // What `orders` need together (the parts in `cash`, `var_margin`, …)
    ApiResponse<OrderMargin> margin_of(const BrokerCredentials& creds, const QVector<UnifiedOrder>& orders) const;
    // The body of a smart order, or the reason why Groww has no such one
    ApiResponse<QJsonObject> trigger_terms(const BrokerCredentials& creds, const GttOrder& order) const;

    // What Groww wants to hear along with an order's number: its segment ("FNO"), or the segment and
    // the kind of a smart order ("CASH/GTT"). Empty: not known.
    void remember_place(const QString& id, const QString& place);
    QString place_of(const QString& id) const;

    mutable QMutex mutex_; // for the three below
    QHash<QString, QString> places_;
    QHash<QString, QVector<BrokerFill>> fills_; // by order: they are read one order at a time
    QHash<QString, qint64> oldest_waiting_;     // account and kind → where gtt_list() has to start
};

} // namespace fincept::trading

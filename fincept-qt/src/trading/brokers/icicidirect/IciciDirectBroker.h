#pragma once
// ICICI Direct's Breeze API (https://api.icicidirect.com/breezeapi/documents). It allows 100 calls a
// minute and 5,000 a day, orders included. It takes orders only from the internet address registered
// for the API key, and neither market nor intraday ones. A session ends at midnight; the next one
// needs a sign-in on ICICI's site.

#include "trading/BrokerInterface.h"

#include <QHash>
#include <QMutex>
#include <QPair>

namespace fincept::trading {

struct Instrument;
struct QuoteTarget;

class IciciDirectBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::IciciDirect; }
    const char* name() const override { return "ICICI Direct"; }
    const char* base_url() const override { return "https://api.icicidirect.com/breezeapi/api/v1"; }
    const char* ws_adapter_name() const override { return "icicidirect"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "icicidirect",
            .display_name = "ICICI Direct",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "APP KEY", "From api.icicidirect.com, View Apps", false},
                    {CredentialField::ApiSecret, "SECRET KEY", "Shown there beside it", true},
                    {CredentialField::AuthCode, "API SESSION",
                     "Sign in at api.icicidirect.com/apiuser/login?api_key=..., paste the address it ends at", false},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO"},
            .product_types =
                {
                    {"Delivery (CNC)", ProductType::Delivery},
                    {"Margin (NRML)", ProductType::Margin},
                    {"MTF (Margin Trading Facility)", ProductType::MTF},
                },
            .supports_intraday = false,
            .supports_bracket_order = false,
            .supports_cover_order = false,
            .validities = {"DAY", "IOC"},
            .after_market_orders = true,
            .trigger_orders = true, // for derivatives of NSE
            .market_orders_as_limit = true,
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"ICICIBANK", "HDFCBANK", "SBIN", "RELIANCE", "TCS", "INFY", "AXISBANK", "KOTAKBANK",
                                  "TATASTEEL", "BAJFINANCE"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .quotes_per_minute = 8,
            .brokerage_info = "As in your ICICI Direct plan; the API is free",
        };
    }

    /// Where the user signs in to get an API session.
    static QString icici_login_url(const QString& api_key);

    // `auth_code`: the API session, or the address with it that the sign-in ends at
    TokenExchangeResponse exchange_token(const QString& api_key, const QString& api_secret,
                                         const QString& auth_code) override;

    // Contracts are "Futures" and "Options" there; its "Margin" is an intraday share position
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
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;

    // Orders of one trigger that send a limit order, for futures and options of NSE. (Its pairs of
    // a stop and a target come with an entry order of their own.)
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

  private:
    // One signed call: "Success" of the answer, or why there is none
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const char* path,
                                const QJsonObject& body) const;
    // A list it gives; "No Data Found" is an empty one
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const char* path, const QJsonObject& body) const;

    // Today's orders at one exchange, or at all of them the account uses
    ApiResponse<QJsonArray> orders_at(const BrokerCredentials& creds, const QString& exchange);
    ApiResponse<QJsonArray> order_book(const BrokerCredentials& creds);
    ApiResponse<QVector<BrokerFill>> fills_of(const BrokerCredentials& creds, const QJsonObject& order);

    // The price fields of an order. A market order gets a limit; `note` says which
    struct Terms {
        QString problem{}; // why there can be no such order; empty when there can
        QJsonObject fields{};
        QString note{};
    };
    Terms terms_of(const BrokerCredentials& creds, const Instrument& listing, OrderSide side, OrderType type,
                   double price, double stop_price) const;

    ApiResponse<QJsonObject> quote_of(const BrokerCredentials& creds, const Instrument& listing) const;
    // The options among `targets` that share an expiry, from the option chain: their symbol → quote
    QHash<QString, QJsonObject> chain_quotes(const BrokerCredentials& creds, const QVector<QuoteTarget>& targets) const;

    QMutex mutex_;                              // for the three below
    QHash<QString, QString> places_;            // order → its exchange, which a change has to name
    QHash<QString, QVector<BrokerFill>> fills_; // by order: they are read one order at a time
    QHash<QString, qint64> look_again_;         // account and exchange → see order_book()
};

} // namespace fincept::trading

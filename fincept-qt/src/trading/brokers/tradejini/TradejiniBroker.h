#pragma once
// Tradejini's API, https://developer.tradejini.com/docs. Instruments go by the ids of its list
// ("EQT_RELIANCE_EQ_NSE"). It quotes prices on its stream alone, which the app does not read yet; until
// then they come from its one-minute bars.

#include "trading/BrokerInterface.h"

#include <QDate>
#include <QHash>
#include <QMap>
#include <QMutex>

namespace fincept::trading {

class TradejiniBroker : public IBroker {
  public:
    BrokerId id() const override { return BrokerId::Tradejini; }
    const char* name() const override { return "Tradejini"; }
    const char* base_url() const override { return "https://api.tradejini.com/v2"; }

    BrokerProfile profile() const override {
        return BrokerProfile{
            .id = "tradejini",
            .display_name = "Tradejini",
            .region = "IN",
            .currency = "INR",
            .credential_fields =
                {
                    {CredentialField::ApiKey, "API KEY", "Of your app at developer.tradejini.com", false},
                    {CredentialField::ApiSecret, "PASSWORD", "Of your Tradejini account", true},
                    {CredentialField::AuthCode, "TOTP",
                     "The code your authenticator app shows, or its secret to be signed in again every day", true},
                },
            .exchanges = {"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"},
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
            .has_native_paper = false,
            .default_paper_balance = 1000000.0,
            .default_watchlist = {"HDFCBANK", "ICICIBANK", "SBIN", "TCS", "INFY", "RELIANCE", "TATASTEEL", "BAJFINANCE",
                                  "HINDUNILVR", "ITC"},
            .default_symbol = "RELIANCE",
            .default_exchange = "NSE",
            .brokerage_info = "At most \u20B920/order: delivery 0.1%, intraday and futures 0.05%",
        };
    }

    // `api_secret`: the account's password; `auth_code`: the six digits of now, or the secret the
    // authenticator app was set up with. A session lasts a day; with the secret the next one opens by itself.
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
    using Form = QMap<QString, QString>;

    // What the one-minute bars of an instrument add up to: its last session so far.
    struct Session {
        QDate day; // in India
        double open = 0, high = 0, low = 0, last = 0;
        double previous_close = 0; // the last price of the session before
        double volume = 0;         // up to the newest bar
        double newest_volume = 0;  // of that bar, which may still be running
        qint64 newest = 0;         // when it starts
    };

    // The "d" of the answer to one call, or why there is none; nothing for "no-data"
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const char* method, const QString& path,
                                const QByteArray& body = {},
                                const QString& kind = QStringLiteral("application/x-www-form-urlencoded")) const;
    ApiResponse<QJsonArray> rows(const BrokerCredentials& creds, const QString& path) const;
    // The entry of `order_id` in the order book, or among the trigger orders that wait
    ApiResponse<QJsonObject> entry(const BrokerCredentials& creds, const QString& path, const QString& order_id) const;

    // Adds the one-minute bars of an instrument between two times to `bars`; an error or nothing
    QString minutes(const BrokerCredentials& creds, const QString& id, qint64 from_seconds, qint64 to_seconds,
                    QVector<BrokerCandle>& bars) const;
    ApiResponse<Session> session_of(const BrokerCredentials& creds, const QString& id);

    // The address and the terms of a trigger order; `problem` instead when Tradejini has no such order
    Form trigger_terms(const BrokerCredentials& creds, const GttOrder& order, QString& problem);

    QMutex mutex_;
    QHash<QString, Session> sessions_; // by instrument, so that only new bars are asked for
};

} // namespace fincept::trading

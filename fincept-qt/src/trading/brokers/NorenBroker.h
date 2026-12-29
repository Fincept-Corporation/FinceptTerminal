#pragma once
// NorenBroker — the trading API of the Noren platform, which Shoonya and Flattrade both run: one
// POST per question with its fields as one JSON text; every number in the answers is text too; a
// refusal comes with HTTP 200 and {"stat":"Not_Ok","emsg":"why"}. How one signs in is each
// broker's own, in its own class.
//
// Neither takes market orders from an API: they go out as limit orders (MarketProtection.h).
// BrokerCredentials: access_token = the session, user_id = the user it belongs to.

#include "trading/BrokerInterface.h"

#include <QHash>

namespace fincept::trading {

struct BarRange;
struct BrokerHttpResponse;
struct Instrument;

class NorenBroker : public IBroker {
  public:
    // Its one-letter products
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
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials& creds, const QString& symbol,
                                              const QString& exchange) override;
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials& creds, const QString& symbol,
                                                   const QString& resolution, const QString& from_date,
                                                   const QString& to_date) override;
    ApiResponse<OrderMargin> get_order_margins(const BrokerCredentials& creds, const UnifiedOrder& order) override;
    ApiResponse<BasketMargin> get_basket_margins(const BrokerCredentials& creds,
                                                 const QVector<UnifiedOrder>& orders) override;

    // gtt_list() names the orders still waiting: the platform forgets them once they fire.
    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override;
    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override;
    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override;
    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override;
    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override;

  protected:
    // What the brokers on the platform do differently
    struct Site {
        bool session_in_header = false;      // else it goes into every request, as "jKey"
        bool mtf = false;                    // takes margin trading (MTF) orders
        bool intraday_on_bfo = true;         // takes intraday orders for BSE derivatives
        bool gtt_pairs = false;              // GTT orders can be changed, and come in pairs that cancel each other
        QStringList minutes{};               // its bar sizes below a day
        QHash<QString, QString> day_names{}; // indices whose daily bars go by another name than their prices
    };
    explicit NorenBroker(const Site& site) : site_(site) {}

    QMap<QString, QString> auth_headers(const BrokerCredentials& creds) const override;

    /// "jData=<fields>", the form of every request.
    static QByteArray request_text(const QJsonObject& fields);
    static QString sha256(const QString& text);
    /// Why the broker gave no session, as a sentence.
    QString login_refusal(const BrokerHttpResponse& resp) const;
    /// The login code in what the user pasted: the code itself, or the whole address with "`name`=<code>".
    static QString login_code(const QString& pasted, const QString& name);

  private:
    struct Terms; // the fields that say what is to be traded, how and at what price
    struct GttRequest;

    // What went wrong with a request made under a session; empty when nothing did
    QString trouble(const BrokerHttpResponse& resp) const;
    ApiResponse<QJsonValue> ask(const BrokerCredentials& creds, const QString& call, QJsonObject fields,
                                bool chart = false) const;
    // The rows of a book. An empty one is no error, though the platform calls it "no data"
    ApiResponse<QVector<QJsonObject>> book(const BrokerCredentials& creds, const QString& call,
                                           QJsonObject fields = {}) const;
    // The prices of one instrument, certainly of that one
    ApiResponse<QJsonObject> quote_of(const BrokerCredentials& creds, const QString& exchange, qint64 token) const;

    Terms terms_of(const BrokerCredentials& creds, const Instrument& listing, const UnifiedOrder& order) const;
    // The number of the order that carries `remarks`; empty if there is none
    QString order_with_remarks(const BrokerCredentials& creds, const QString& remarks) const;

    // Each adds its bars to `bars` and gives an error or nothing
    QString minute_bars(const BrokerCredentials& creds, const Instrument& listing, const QString& minutes,
                        const BarRange& range, QVector<BrokerCandle>& bars) const;
    QString day_bars(const BrokerCredentials& creds, const Instrument& listing, const BarRange& range,
                     QVector<BrokerCandle>& bars) const;

    GttRequest gtt_request(const BrokerCredentials& creds, const GttOrder& order, const QString& remarks) const;
    GttOrder gtt_order(const QJsonObject& row) const;
    // The GTT order that waits under this number, as the platform lists it
    ApiResponse<QJsonObject> gtt_row(const BrokerCredentials& creds, const QString& gtt_id) const;

    QString our_id() const { return QString::fromLatin1(broker_id_str(id())); }
    QString our_name() const { return QString::fromLatin1(name()); }

    const Site site_;
};

} // namespace fincept::trading

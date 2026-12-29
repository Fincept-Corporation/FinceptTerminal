// The ICICI Direct adapter against answers from https://api.icicidirect.com/breezeapi/documents.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/icicidirect/IciciDirectBroker.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QCryptographicHash>
#include <QTest>

using namespace fincept::trading;

namespace {

// Breeze has one address for several questions: the method and the body tell them apart.
class BreezeServer : public FakeBrokerServer {
  public:
    BreezeServer() {
        BrokerHttp::instance().set_request_handler([this](const QString& method, const QString& url,
                                                          const QByteArray& body, const QString&,
                                                          const QMap<QString, QString>& headers) {
            sent.append({method, url, body, headers});
            BrokerHttpResponse r;
            r.status_code = 599;
            r.error = "no answer prepared for " + method + ' ' + url + ' ' + QString::fromUtf8(body);
            for (auto it = rules_.crbegin(); it != rules_.crend(); ++it) {
                if (it->method != method || !url.contains(it->path) || !body.contains(it->in_body))
                    continue;
                r.status_code = it->status;
                r.success = it->status == 200;
                r.error = it->status == 0 ? QStringLiteral("Request timed out — outcome unknown") : QString();
                r.json = QJsonDocument::fromJson(it->answer).object();
                break;
            }
            return r;
        });
    }
    /// The whole answer to `method` `path` with `in_body` in its body; the one set last wins.
    void raw(const char* method, const char* path, const QByteArray& in_body, const QByteArray& answer,
             int status = 200) {
        rules_.append({method, path, in_body, answer, status});
    }
    void gives(const char* method, const char* path, const QByteArray& in_body, const QByteArray& success) {
        raw(method, path, in_body, R"({"Success":)" + success + R"(,"Status":200,"Error":null})");
    }
    void fails(const char* method, const char* path, const QByteArray& in_body, const QByteArray& error,
               int status = 500) {
        raw(method, path, in_body,
            R"({"Success":null,"Status":)" + QByteArray::number(status) + R"(,"Error":")" + error + R"("})");
    }

  private:
    struct Rule {
        QString method;
        QString path;
        QByteArray in_body;
        QByteArray answer;
        int status;
    };
    QVector<Rule> rules_;
};

} // namespace

class TstBrokerIciciDirect : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "icicidirect",
                             .api_key = "8g79=1",
                             .api_secret = "SECRET",
                             .access_token = "QUgzNzkzMDA6NDUwNTM0MjI="};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "RELIND", "NSE", 2885);
        add_listing("RELIANCE", "BSE", "RELIND", "BSE", 500325);
        add_listing("ITC", "NSE", "ITC", "NSE", 1660);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY", "NSE", 1, InstrumentType::INDEX);
        add_listing("BANKNIFTY", "NSE_INDEX", "CNXBAN", "NSE", 2, InstrumentType::INDEX);
        // Its short code is the ticker of another company.
        add_listing("MAHESHWARI", "NSE", "MAHLOG", "NSE", 3);
        add_listing("MAHLOG", "NSE", "MAHLO", "NSE", 4);
        contract("BANKNIFTY29DEC26FUT", 10, InstrumentType::FUT, 0);
        for (int strike = 60000; strike <= 60200; strike += 100)
            for (const InstrumentType type : {InstrumentType::CE, InstrumentType::PE})
                contract(QString("BANKNIFTY29DEC26%1").arg(strike) + (type == InstrumentType::CE ? "CE" : "PE"),
                         strike * 10 + int(type), type, strike);
    }

    static void contract(const QString& symbol, qint64 token, InstrumentType type, double strike) {
        Instrument& inst = add_listing(symbol, "NFO", "CNXBAN", "NFO", token, type);
        inst.name = "BANKNIFTY";
        inst.expiry = "29-DEC-26";
        inst.strike = strike;
        inst.lot_size = 30;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double price = 0,
                              double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.product_type = exchange == "NFO" ? ProductType::Margin : ProductType::Delivery;
        o.quantity = 30;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d90817";
        return o;
    }

    static void no_orders(BreezeServer& server) { server.fails("GET", "/order", {}, "No Data Found"); }

  private slots:
    void signs_in_with_the_address_the_sign_in_ends_at() {
        BreezeServer server;
        server.gives("GET", "/customerdetails", {},
                     R"({"segments_allowed":{"Trading":"Y","Equity":"Y","Derivatives":"N"},
            "idirect_userid":"379XTZ300","session_token":"QUgzNzkzMDA6NDUwNTM0MjI="})");
        IciciDirectBroker broker;
        const auto session = broker.exchange_token("8g79=1", "SECRET", "https://127.0.0.1/?apisession=58593");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.first().json(), (QJsonObject{{"SessionToken", "58593"}, {"AppKey", "8g79=1"}}));
        QCOMPARE(session.access_token, "QUgzNzkzMDA6NDUwNTM0MjI=");
        QCOMPARE(session.user_id, "AH379300");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(0, 0));

        // An account without derivatives is not asked for its orders there.
        no_orders(server);
        server.sent.clear();
        BrokerCredentials shares_only = creds_;
        shares_only.additional_data = session.additional_data;
        QCOMPARE(broker.get_orders(shares_only).data.value().size(), 0);
        QCOMPARE(server.sent.size(), 2);

        server.fails("GET", "/customerdetails", {}, "Resource not available.");
        const QString error = broker.exchange_token("8g79=1", "SECRET", "58593").error;
        QVERIFY(error.contains("api_key=8g79%3D1"));
        QVERIFY(!error.contains("[TOKEN_EXPIRED]"));
    }

    void sends_orders_as_breeze_names_them() {
        BreezeServer server;
        list_instruments();
        server.gives("POST", "/order", {},
                     R"({"order_id":"202502051400001234","message":"Successfully Placed the order",
            "user_remark":""})");
        IciciDirectBroker broker;
        const auto placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Limit, 1250));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "202502051400001234");
        QVERIFY(placed.note.isEmpty());
        const SentRequest sent = server.sent.last();
        QCOMPARE(sent.json(), (QJsonObject{{"stock_code", "RELIND"},
                                           {"exchange_code", "NSE"},
                                           {"product", "cash"},
                                           {"action", "buy"},
                                           {"order_type", "limit"},
                                           {"quantity", "30"},
                                           {"price", "1250.00"},
                                           {"stoploss", ""},
                                           {"validity", "day"},
                                           {"disclosed_quantity", "0"},
                                           {"user_remark", "fin7f3a9c1e4b2d90817"}}));
        QCOMPARE(sent.headers.value("X-AppKey"), "8g79=1");
        QCOMPARE(sent.headers.value("X-SessionToken"), "QUgzNzkzMDA6NDUwNTM0MjI=");
        const QString now = sent.headers.value("X-Timestamp");
        QVERIFY(now.endsWith(".000Z"));
        QCOMPARE(sent.headers.value("X-Checksum"),
                 "token " + QString::fromLatin1(QCryptographicHash::hash(now.toLatin1() + sent.body + "SECRET",
                                                                         QCryptographicHash::Sha256)
                                                    .toHex()));

        UnifiedOrder o = order("BANKNIFTY29DEC2660100PE", "NFO", OrderType::StopLossLimit, 98, 100.25);
        o.side = OrderSide::Sell;
        o.validity = "IOC";
        QVERIFY(broker.place_order(creds_, o).success);
        const QJsonObject option = server.sent.last().json();
        QCOMPARE(option.value("stock_code").toString(), "CNXBAN");
        QCOMPARE(option.value("exchange_code").toString(), "NFO");
        QCOMPARE(option.value("product").toString(), "options");
        QCOMPARE(option.value("expiry_date").toString(), "2026-12-29T06:00:00.000Z");
        QCOMPARE(option.value("right").toString(), "put");
        QCOMPARE(option.value("strike_price").toString(), "60100");
        QCOMPARE(option.value("order_type").toString(), "stoploss");
        QCOMPARE(option.value("price").toString(), "98.00");
        QCOMPARE(option.value("stoploss").toString(), "100.25");
        QCOMPARE(option.value("validity").toString(), "ioc");

        QVERIFY(broker.place_order(creds_, order("BANKNIFTY29DEC26FUT", "NFO", OrderType::Limit, 60150)).success);
        QCOMPARE(server.sent.last().json().value("product").toString(), "futures");
        QCOMPARE(server.sent.last().json().value("right").toString(), "others");
        QCOMPARE(server.sent.last().json().value("strike_price").toString(), "0");

        o = order("ITC", "NSE", OrderType::Limit, 420);
        o.product_type = ProductType::MTF;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().json().value("product").toString(), "mtf");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refused = [&](const UnifiedOrder& order) { return !broker.place_order(creds_, order).success; };
        o.side = OrderSide::Sell;
        QVERIFY(refused(o));
        o.product_type = ProductType::Intraday;
        QVERIFY(refused(o));
        o.product_type = ProductType::Delivery;
        o.validity = "GTC";
        QVERIFY(refused(o));
        o = order("BANKNIFTY29DEC2660100PE", "NFO", OrderType::Limit, 98);
        o.product_type = ProductType::Delivery;
        QVERIFY(refused(o));
        QVERIFY(refused(order("NOSUCH", "NSE", OrderType::Limit, 1)));
        QVERIFY(broker.place_order(creds_, order("NIFTY", "NSE", OrderType::Market)).error.contains("index"));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, (QStringList{"DAY", "IOC"})); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
        o = order("ITC", "NSE", OrderType::Limit, 420);
        o.amo = true;
        QCOMPARE(refused(o), broker_prices_move("NSE", QDateTime::currentDateTimeUtc()));
    }

    void a_market_order_goes_out_with_a_limit() {
        BreezeServer server;
        list_instruments();
        server.gives("POST", "/order", {}, R"({"order_id":"20250205N30001234"})");
        server.gives("GET", "/quotes", "ITC", R"([{"exchange_code":"NSE","stock_code":"ITC","ltp":420.0,
            "upper_circuit":462.0,"lower_circuit":378.0}])");
        IciciDirectBroker broker;
        QVERIFY(broker.profile().market_orders_as_limit);
        const auto market = broker.place_order(creds_, order("ITC", "NSE", OrderType::Market));
        QVERIFY2(market.success, qPrintable(market.error));
        QCOMPARE(server.sent.last().json().value("order_type").toString(), "limit");
        QCOMPARE(server.sent.last().json().value("price").toString(), "424.20"); // 1% above
        QVERIFY(market.note.contains("424.20"));

        UnifiedOrder stop = order("ITC", "NSE", OrderType::StopLoss, 0, 400);
        stop.side = OrderSide::Sell;
        const qsizetype before = server.sent.size();
        QVERIFY(broker.place_order(creds_, stop).success);
        QCOMPARE(server.sent.size(), before + 1); // its trigger is the price to go by
        QCOMPARE(server.sent.last().json().value("order_type").toString(), "stoploss");
        QCOMPARE(server.sent.last().json().value("stoploss").toString(), "400.00");
        QCOMPARE(server.sent.last().json().value("price").toString(), "396.00");

        // Without a price there is no order.
        server.fails("GET", "/quotes", "ITC", "No Data Found");
        const auto refused = broker.place_order(creds_, order("ITC", "NSE", OrderType::Market));
        QVERIFY(!refused.success);
        QCOMPARE(server.sent.last().method, "GET");
    }

    void looks_for_an_order_nobody_answered() {
        BreezeServer server;
        list_instruments();
        server.raw("POST", "/order", {}, {}, 0);
        server.gives("GET", "/order", "\"NSE\"", R"([{"order_id":"1","user_remark":"other"},
            {"order_id":"2","user_remark":"fin7f3a9c1e4b2d90817"}])");
        IciciDirectBroker broker;
        QCOMPARE(broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420)).order_id, "2");
        server.fails("POST", "/order", {}, "Internal Server Error");
        QCOMPARE(broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420)).order_id, "2");
        server.raw("POST", "/order", {}, {}, 0);
        no_orders(server);
        const auto lost = broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420));
        QVERIFY(!lost.success && lost.error.contains("outcome unknown"));
    }

    void tells_an_ended_session_from_a_refusal() {
        BreezeServer server;
        list_instruments();
        IciciDirectBroker broker;
        const auto error = [&](const QByteArray& text, int status = 500) {
            server.fails("POST", "/order", {}, text, status);
            return broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420)).error;
        };
        QCOMPARE(error("Incorrect Limit Rate received. Actual Rate: 33.00"),
                 "Incorrect Limit Rate received. Actual Rate: 33.00");
        QCOMPARE(error("Invalid User Details"), "Invalid User Details"); // comes and goes
        QCOMPARE(error("Limit exceed: API call per day: ", 5), "Limit exceed: API call per day:");
        QCOMPARE(error("Invalid session."), "[TOKEN_EXPIRED] Invalid session.");
        QCOMPARE(error("Authentication Fail :: Invalid Checksum.", 5),
                 "[TOKEN_EXPIRED] Authentication Fail :: Invalid Checksum.");
        QVERIFY(error("Unauthorized", 401).startsWith("[TOKEN_EXPIRED]"));
        // Forbidden: from this address, or altogether?
        server.raw("POST", "/order", {}, "{}", 403);
        server.gives("GET", "/funds", {}, "{}");
        QVERIFY(!broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420)).error.contains("TOKEN"));
        server.raw("GET", "/funds", {}, "{}", 403);
        QVERIFY(broker.place_order(creds_, order("ITC", "NSE", OrderType::Limit, 420)).error.contains("TOKEN"));
    }

    void reads_changes_and_cancels_orders() {
        BreezeServer server;
        list_instruments();
        no_orders(server);
        server.gives("GET", "/order", "\"NSE\"", R"([{"order_id":"20250205N300001234","exchange_order_id":null,
            "exchange_code":"NSE","stock_code":"MAHLOG","product_type":"Cash","action":"Buy","order_type":"Limit",
            "stoploss":"0.00","quantity":"10","price":"420.00","expiry_date":null,"right":null,"strike_price":0.0,
            "average_price":"0","cancelled_quantity":"0","pending_quantity":"10","status":"Ordered","user_remark":"",
            "order_datetime":"05-Feb-2025 09:26"},
            {"order_id":"2","exchange_code":"NSE","stock_code":"ITC","action":"Sell","order_type":"Limit","quantity":"10",
             "price":"420","pending_quantity":"4","cancelled_quantity":"0","status":"Partially Executed","average_price":"420.5"},
            {"order_id":"3","exchange_code":"NSE","stock_code":"ITC","action":"Buy","quantity":"10","pending_quantity":"0",
             "cancelled_quantity":"0","status":"Rejected"},
            {"order_id":"4","exchange_code":"NSE","stock_code":"ITC","action":"Buy","quantity":"10","pending_quantity":"0",
             "cancelled_quantity":"6","status":"Partially Executed And Cancelled"}])");
        server.gives("GET", "/order", "\"NFO\"",
                     R"([{"order_id":"202405134100027243","exchange_order_id":"1000000094076299",
            "exchange_code":"NFO","stock_code":"CNXBAN","product_type":"Options","action":"Buy","order_type":"StopLoss",
            "stoploss":"3.10","quantity":"30","price":"3.15","validity":"Day","expiry_date":"29-Dec-2026","right":"Call",
            "strike_price":60000.0,"average_price":"0","cancelled_quantity":"0","pending_quantity":"30","status":"Requested",
            "order_datetime":"13-May-2024 14:28:02"}])");
        IciciDirectBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 5);
        const BrokerOrderInfo limit = orders.data->at(0);
        QCOMPARE(limit.symbol, "MAHESHWARI"); // by ICICI's code, not by the ticker
        QCOMPARE(limit.side, "buy");
        QCOMPARE(limit.order_type, "limit");
        QCOMPARE(limit.status, "open");
        QCOMPARE(limit.filled_qty, 0.0);
        QCOMPARE(limit.timestamp, "2025-02-05T09:26:00+05:30");
        QCOMPARE(orders.data->at(1).status, "partial");
        QCOMPARE(orders.data->at(1).filled_qty, 6.0);
        QCOMPARE(orders.data->at(2).status, "rejected");
        QCOMPARE(orders.data->at(2).filled_qty, 0.0); // though nothing is pending
        QCOMPARE(orders.data->at(3).status, "cancelled");
        QCOMPARE(orders.data->at(3).filled_qty, 4.0);
        const BrokerOrderInfo stop = orders.data->at(4);
        QCOMPARE(stop.symbol, "BANKNIFTY29DEC2660000CE");
        QCOMPARE(stop.exchange, "NFO");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.trigger_price, 3.1);
        QCOMPARE(stop.stop_price, 3.1);
        QCOMPARE(stop.status, "pending");
        QCOMPARE(stop.timestamp, "2024-05-13T14:28:02+05:30");
        QCOMPARE(broker.product_from_wire(stop.product_type), ProductType::Margin);

        // BSE was empty: it is not asked again for a while.
        server.sent.clear();
        QVERIFY(broker.get_orders(creds_).success);
        QCOMPARE(server.sent.size(), 2);

        // A stop whose target is reached becomes a limit order there.
        server.gives("PUT", "/order", {},
                     R"({"message":"Successfully Modified the order","order_id":"202405134100027243"})");
        const auto changed = broker.change_order(creds_, {stop, OrderType::Limit, 30, 4.5, 0});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"order_id", "202405134100027243"},
                                                         {"exchange_code", "NFO"},
                                                         {"order_type", "limit"},
                                                         {"price", "4.50"},
                                                         {"stoploss", ""},
                                                         {"quantity", "30"},
                                                         {"validity", "day"},
                                                         {"disclosed_quantity", "0"}}));
        QVERIFY(!broker.change_order(creds_, {orders.data->at(1), OrderType::Limit, 10, 421, 0}).success);

        server.gives("DELETE", "/order", {},
                     R"({"order_id":"202405134100027243","message":"Your Order Canceled Successfully"})");
        server.sent.clear();
        QVERIFY(broker.cancel_order(creds_, "202405134100027243").success);
        QCOMPARE(server.sent.size(), 1);
        QCOMPARE(server.sent.last().json().value("exchange_code").toString(), "NFO");
        QVERIFY(!broker.cancel_order(creds_, "9").success);

        server.fails("GET", "/order", "\"NFO\"", "Internal error");
        QCOMPARE(broker.get_orders(creds_).error, "Internal error");
    }

    void reads_todays_trades_order_by_order() {
        BreezeServer server;
        list_instruments();
        no_orders(server);
        server.gives("GET", "/order", "\"NFO\"", R"([{"order_id":"77","exchange_code":"NFO","stock_code":"CNXBAN",
            "product_type":"Options","action":"Buy","quantity":"30","expiry_date":"29-Dec-2026","right":"Call",
            "strike_price":60000.0,"cancelled_quantity":"0","pending_quantity":"0","status":"Executed"}])");
        server.gives("GET", "/trades", "77", R"([{"settlement_id":"1234567","exchange_trade_id":"123456789",
            "executed_quantity":"30","action":"B","execution_price":"452.2","stock_code":"CNXBAN","exchange_code":"NFO",
            "trade_id":"2025/1234/12345678","exchange_trade_time":"05-Feb-2025 10:41:24"}])");
        IciciDirectBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.symbol, "BANKNIFTY29DEC2660000CE");
        QCOMPARE(fill.side, OrderSide::Buy);
        QCOMPARE(fill.quantity, 30.0);
        QCOMPARE(fill.price, 452.2);
        QCOMPARE(fill.timestamp, "2025-02-05T10:41:24+05:30");
        server.sent.clear();
        QCOMPARE(broker.get_fills(creds_).data->size(), 1);
        for (const SentRequest& request : std::as_const(server.sent))
            QVERIFY(!request.url.contains("trades"));
    }

    void reads_positions_holdings_and_funds() {
        BreezeServer server;
        list_instruments();
        server.gives("GET", "/portfoliopositions", {},
                     R"([{"segment":"fno","product_type":"Options","exchange_code":"NFO",
            "stock_code":"CNXBAN","expiry_date":"29-Dec-2026","strike_price":"60000","right":"Call","action":"NA",
            "quantity":"0","average_price":"0","ltp":"29.95","price":"28.85","pnl":null},
            {"segment":"fno","product_type":"Options","exchange_code":"NFO","stock_code":"CNXBAN","expiry_date":"29-Dec-2026",
             "strike_price":"60100","right":"Put","action":"Sell","quantity":"60","average_price":"120","ltp":"105","pnl":null},
            {"segment":"fno","product_type":"Futures","exchange_code":"NFO","stock_code":"CNXBAN","expiry_date":"29-Dec-2026",
             "strike_price":"0","right":"Others","action":"Buy","quantity":"30","average_price":"60000","ltp":"60100"}])");
        IciciDirectBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 2);
        const BrokerPosition sold = positions.data->at(0);
        QCOMPARE(sold.symbol, "BANKNIFTY29DEC2660100PE");
        QCOMPARE(sold.quantity, -60.0);
        QCOMPARE(sold.side, "SHORT");
        QCOMPARE(sold.pnl, 900.0);
        QCOMPARE(sold.pnl_pct, 12.5);
        QCOMPARE(sold.multiplier, 1.0);
        QVERIFY(!sold.day_pnl);
        QCOMPARE(positions.data->at(1).symbol, "BANKNIFTY29DEC26FUT");
        QCOMPARE(positions.data->at(1).pnl, 3000.0);
        QCOMPARE(broker.closing_order(sold).product_type, ProductType::Margin);
        server.fails("GET", "/portfoliopositions", {}, "No Data Found");
        QCOMPARE(broker.get_positions(creds_).data.value().size(), 0);
        server.fails("GET", "/portfoliopositions", {}, "Object reference not set to an instance of an object.");
        QVERIFY(!broker.get_positions(creds_).success);

        server.gives("GET", "/portfolioholdings", {}, R"([{"stock_code":"RELIND","exchange_code":"NSE","quantity":"10",
            "average_price":"1200","current_market_price":"1260.5"},{"stock_code":"ITC","exchange_code":"NSE","quantity":"0"},
            {"stock_code":"ITC","exchange_code":"NSE","quantity":"2","average_price":"0",
            "current_market_price":"420"}])");
        const auto holdings = broker.get_holdings(creds_);
        QCOMPARE(holdings.data.value().size(), 2);
        QCOMPARE(holdings.data->last().current_value, 840.0);
        QCOMPARE(holdings.data->last().pnl, 0.0); // shares that were given: what they made is not known
        QCOMPARE(holdings.data->first().symbol, "RELIANCE");
        QCOMPARE(holdings.data->first().quantity, 10.0);
        QCOMPARE(holdings.data->first().pnl, 605.0);

        server.gives("GET", "/funds", {}, R"({"bank_account":"123456789012","total_bank_balance":900.0,
            "allocated_equity":200.0,"allocated_fno":300.0,"allocated_commodity":0.0,"allocated_currency":0.0,
            "block_by_trade_equity":0.0,"block_by_trade_fno":125.5,"block_by_trade_balance":125.5,
            "unallocated_balance":"400"})");
        const auto funds = broker.get_funds(creds_);
        QCOMPARE(funds.data->available_balance, 374.5); // not what waits in the bank account
        QCOMPARE(funds.data->used_margin, 125.5);
        QCOMPARE(funds.data->total_balance, 900.0);
    }

    void quotes_come_back_as_asked() {
        BreezeServer server;
        list_instruments();
        // For a share on BSE it gives NSE's quote, too.
        server.gives("GET", "/quotes", "\"BSE\"", R"([{"exchange_code":"NSE","stock_code":"RELIND","ltp":1260.0},
            {"exchange_code":"BSE","stock_code":"RELIND","ltp":1261.5,"previous_close":1250.0}])");
        server.gives("GET", "/quotes", "\"NFO\"",
                     R"([{"exchange_code":"NFO","product_type":"Future","stock_code":"CNXBAN",
            "ltp":60100,"ltt":"05-Feb-2025 09:36:56","best_bid_price":60099.5,"best_bid_quantity":"1500",
            "best_offer_price":60101,"best_offer_quantity":"150","open":59900,"high":60200,"low":59850,
            "previous_close":60000,"total_quantity_traded":"623325"}])");
        IciciDirectBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"BSE:RELIANCE", "BANKNIFTY29DEC26FUT", "ITC"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 2);
        QCOMPARE(quotes.data->at(0).symbol, "BSE:RELIANCE");
        QCOMPARE(quotes.data->at(0).ltp, 1261.5);
        QCOMPARE(quotes.data->at(0).change, 11.5);
        const BrokerQuote future = quotes.data->at(1);
        QCOMPARE(future.bid_size, 1500.0);
        QCOMPARE(future.volume, 623325.0);
        QCOMPARE(future.timestamp, 1738728416000LL);
        QCOMPARE(server.sent.first().json().value("product_type").toString(), "cash");
        QCOMPARE(server.sent.first().json().value("strike_price"), QJsonValue(""));
    }

    void an_expiry_is_quoted_with_two_calls() {
        BreezeServer server;
        list_instruments();
        server.gives("GET", "/optionchain", "\"call\"",
                     R"([{"exchange_code":"NFO","product_type":"Options","stock_code":"CNXBAN",
            "expiry_date":"29-Dec-2026","right":"Call","strike_price":60000.0,"ltp":450.0,"previous_close":400.0,
            "open_interest":1200.0,"chnge_oi":200.0,"total_quantity_traded":"90"},
            {"strike_price":60100.0,"ltp":400.0},{"strike_price":60200.0,"ltp":350.0},{"strike_price":60300.0,"ltp":300.0}])");
        server.gives(
            "GET", "/optionchain", "\"put\"",
            R"([{"strike_price":60000.0,"ltp":300.0},{"strike_price":60100.0,"ltp":350.0},{"strike_price":60200.0,"ltp":400.0}])");
        IciciDirectBroker broker;
        QVector<QString> names;
        for (int strike = 60000; strike <= 60200; strike += 100)
            names << QString("BANKNIFTY29DEC26%1CE").arg(strike) << QString("BANKNIFTY29DEC26%1PE").arg(strike);
        const auto quotes = broker.get_quotes(creds_, names);
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(server.sent.size(), 2);
        QVERIFY(!server.sent.first().json().contains("strike_price"));
        QCOMPARE(server.sent.first().json().value("expiry_date").toString(), "2026-12-29T06:00:00.000Z");
        QCOMPARE(quotes.data->size(), 6);
        QCOMPARE(quotes.data->at(0).oi, 1200);
        QCOMPARE(quotes.data->at(0).oi_change_pct, 20.0);
        QCOMPARE(quotes.data->at(0).change_pct, 12.5);
        QCOMPARE(quotes.data->at(3).ltp, 350.0); // the 60100 put
    }

    void history_is_that_of_version_2() {
        BreezeServer server;
        list_instruments();
        server.raw("GET", "api/v2/historicalcharts", {}, R"({"Error":null,"Status":200,"Success":[
            {"close":1250.0,"datetime":"2025-02-03 09:15:00","high":1250.9,"low":1248.2,"open":1248.2,"volume":47317},
            {"close":1249.15,"datetime":"2025-02-03 09:20:00","high":1250.5,"low":1248.95,"open":1250.0,"volume":54277},
            {"close":1248.9,"datetime":"2025-02-03 09:30:00","high":1249.7,"low":1247.95,"open":1248.95,"volume":38527}]})");
        IciciDirectBroker broker;
        const auto five = broker.get_history(creds_, "RELIANCE", "5m", "2025-02-03", "2025-02-03");
        QVERIFY2(five.success, qPrintable(five.error));
        QCOMPARE(five.data->size(), 3);
        QCOMPARE(five.data->first().timestamp, 1738554300000LL); // 09:15 in India
        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.query("stock_code"), "RELIND");
        QCOMPARE(sent.query("exch_code"), "NSE");
        QCOMPARE(sent.query("interval"), "5minute");
        QCOMPARE(sent.query("product_type"), "cash");
        QCOMPARE(sent.query("from_date"), "2025-02-03T00:00:00.000Z");
        QCOMPARE(sent.headers.value("apikey"), "8g79=1");
        QCOMPARE(broker.get_history(creds_, "RELIANCE", "15", "2025-02-03", "2025-02-03").data->size(), 2);

        server.sent.clear();
        QVERIFY(broker.get_history(creds_, "NFO:BANKNIFTY29DEC2660000CE", "1", "2026-12-01", "2026-12-04").success);
        QCOMPARE(server.sent.size(), 2); // two days each
        QCOMPARE(server.sent.first().query("right"), "call");
        QCOMPARE(server.sent.first().query("strike_price"), "60000");
        server.raw("GET", "api/v2/historicalcharts", {}, R"({"Success":null,"Status":500,"Error":"No Data Found"})");
        QCOMPARE(broker.get_history(creds_, "ITC", "D", "2025-02-01", "2025-02-02").data.value().size(), 0);
        server.raw("GET", "api/v2/historicalcharts", {},
                   R"({"Success":null,"Status":500,"Error":"Historical Data Fail"})");
        QCOMPARE(broker.get_history(creds_, "ITC", "D", "2025-02-01", "2025-02-02").error, "Historical Data Fail");
    }

    void one_trigger_waits_at_icici() {
        BreezeServer server;
        list_instruments();
        server.gives("POST", "/gttorder", {},
                     R"({"gtt_order_id":"2025020500001234","message":"Your GTT Order Request Placed Successfully"})");
        IciciDirectBroker broker;
        GttOrder gtt;
        gtt.symbol = "BANKNIFTY29DEC2660000CE";
        gtt.exchange = "NFO";
        gtt.triggers = {{95, 93.1, 30, OrderSide::Sell, OrderType::Limit, ProductType::Margin}};
        const auto placed = broker.gtt_place(creds_, gtt);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "2025020500001234");
        const QJsonObject body = server.sent.last().json();
        QCOMPARE(body.value("gtt_type").toString(), "single");
        QCOMPARE(body.value("index_or_stock").toString(), "index");
        QCOMPARE(body.value("quantity").toString(), "30");
        QCOMPARE(body.value("product").toString(), "options");
        const QJsonObject leg{{"action", "sell"}, {"limit_price", "93.10"}, {"trigger_price", "95.00"}};
        QCOMPARE(body.value("order_details").toArray(), (QJsonArray{leg}));

        server.gives("GET", "/gttorder", {},
                     R"([{"order_details":[{"gtt_leg_type":null,"action":"Sell","trigger_price":95.0,
            "limit_price":93.1,"status":"Ordered","gtt_order_id":"2025020500001234"}],"exchange_code":"NFO",
            "product_type":"Options","stock_code":"CNXBAN","expiry_date":"29-Dec-2026","strike_price":60000.0,"right":"Call",
            "quantity":30,"index_or_stock":"Index","gtt_type":"Single","order_datetime":"05-FEB-2025 11:19:32"},
            {"order_details":[{"gtt_leg_type":"Target","action":"Sell","trigger_price":11.5,"limit_price":12.0,
             "status":"Cancelled","gtt_order_id":"7"}],"exchange_code":"NFO","stock_code":"CNXBAN",
             "expiry_date":"29-Dec-2026","strike_price":60100.0,"right":"Put","quantity":30,"gtt_type":"Single"}])");
        const auto list = broker.gtt_list(creds_);
        QCOMPARE(list.data->size(), 2);
        QCOMPARE(list.data->at(0).gtt_id, "2025020500001234");
        QCOMPARE(list.data->at(0).symbol, "BANKNIFTY29DEC2660000CE");
        QCOMPARE(list.data->at(0).status, "active");
        QCOMPARE(list.data->at(0).triggers.first().limit_price, 93.1);
        QCOMPARE(list.data->at(1).status, "cancelled");

        server.gives("PUT", "/gttorder", {},
                     R"({"gtt_order_id":"2025020500001234","message":"Order Modified Successfully"})");
        gtt.triggers.first().trigger_price = 97;
        QVERIFY(broker.gtt_modify(creds_, "2025020500001234", gtt).success);
        QCOMPARE(server.sent.last()
                     .json()
                     .value("order_details")
                     .toArray()
                     .at(0)
                     .toObject()
                     .value("trigger_price")
                     .toString(),
                 "97.00");
        gtt.triggers.first().quantity = 60;
        QVERIFY(!broker.gtt_modify(creds_, "2025020500001234", gtt).success);
        server.gives("DELETE", "/gttorder", {}, R"({"gtt_order_id":"2025020500001234","message":"submitted"})");
        QVERIFY(broker.gtt_cancel(creds_, "2025020500001234").success);

        // No pair, and nothing for shares.
        gtt.type = GttOrderType::OCO;
        gtt.triggers.append(gtt.triggers.first());
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
        GttOrder share;
        share.symbol = "ITC";
        share.exchange = "NSE";
        share.triggers = {{400, 399, 1, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        QVERIFY(broker.gtt_place(creds_, share).error.contains("futures and options"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerIciciDirect)
#include "tst_broker_icicidirect.moc"

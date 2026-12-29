// The Fyers adapter against answers from https://fyers.in/api-docs/v3.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/fyers/FyersBroker.h"
#include "trading/brokers/fyers/FyersPace.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerFyers : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "fyers", .access_token = "SESSION"};
    int app_ = 0;

    static void list_instruments() {
        add_listing("SBIN", "NSE", "SBIN-EQ", "NSE", 10100000003045);
        add_listing("M&M", "NSE", "M&M-EQ", "NSE", 10100000002031);
        add_listing("SBIN", "BSE", "SBIN-A", "BSE", 1210000000500112);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY50-INDEX", "NSE", 101000000026000, InstrumentType::INDEX);
        add_listing("TCS", "NSE", "TCS-EQ", "NSE", 101000000011536);
        add_listing("TCS25APR243880CE", "NFO", "TCS24APR3880CE", "NSE", 1011240425133432, InstrumentType::CE).lot_size =
            175;
        add_listing("TCS25APR243880PE", "NFO", "TCS24APR3880PE", "NSE", 1011240425133433, InstrumentType::PE);
        add_listing("SENSEX31DEC26FUT", "BFO", "SENSEX26DECFUT", "BSE", 12112612311145756, InstrumentType::FUT);
        add_listing("SILVERMIC31AUG20FUT", "MCX", "SILVERMIC20AUGFUT", "MCX", 1120200831217406, InstrumentType::FUT)
            .tick_size = 1;
        add_listing("USDINR29DEC26FUT", "CDS", "USDINR26DECFUT", "NSE", 10122612291255, InstrumentType::FUT).tick_size =
            0.0025;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, ProductType product,
                              double quantity, double price = 0, double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.product_type = product;
        o.quantity = quantity;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d90817";
        return o;
    }

    static QByteArray refusal(int code, const QString& message) {
        const QString text = R"({"s":"error","code":%1,"message":"%2"})";
        return text.arg(QString::number(code), message).toUtf8();
    }

    static qint64 seconds(const QString& time) {
        return QDateTime::fromString(ist_iso_time(time, "yyyy-MM-dd HH:mm"), Qt::ISODate).toSecsSinceEpoch();
    }

    static GttTrigger leg(double trigger, double limit, OrderSide side, double quantity = 3) {
        return {.trigger_price = trigger, .limit_price = limit, .quantity = quantity, .side = side};
    }

  private slots:
    void init() { // the questions about prices are counted by app
        creds_.api_key = QString("APP%1-200").arg(++app_);
    }

    void signs_in_with_a_login_code() {
        FakeBrokerServer server;
        server.answer("/api/v3/validate-authcode", R"({"s":"ok","code":200,"message":"","access_token":"NEW",
            "refresh_token":"UNUSED"})");
        server.answer("/api/v3/profile",
                      R"({"s":"ok","code":200,"message":"","data":{"fy_id":"XX086","name":"JOHN"}})");
        FyersBroker broker;
        const auto session = broker.exchange_token(
            " app_id ", "app_secret", "http://127.0.0.1:5011/?s=ok&code=200&auth_code=eyJ0.eyJp-c3_Mi&state=None");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "NEW");
        QCOMPARE(session.user_id, "XX086");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 30));
        QCOMPARE(server.sent.first().url, "https://api-t1.fyers.in/api/v3/validate-authcode");
        QCOMPARE(server.sent.first().json(), // the hash as its documentation has it
                 (QJsonObject{{"grant_type", "authorization_code"},
                              {"appIdHash", "7c7120d2b5004f8de22d8dc2da0453b4d7e6211e37a4108b8371266ecff00498"},
                              {"code", "eyJ0.eyJp-c3_Mi"}}));
        QCOMPARE(server.sent.last().headers.value("Authorization"), "app_id:NEW");
        QVERIFY(broker.exchange_token("app_id", "app_secret", "eyJ0.eyJp-c3_Mi").success);
        QCOMPARE(server.sent.at(2).json().value("code").toString(), "eyJ0.eyJp-c3_Mi");
        QVERIFY(!broker.supports_silent_refresh()); // it wants a login by the user every day

        const qsizetype before = server.sent.size();
        QVERIFY(broker.exchange_token("app_id", "app_secret", {}).error.contains("paste the address"));
        QVERIFY(!broker.exchange_token({}, "app_secret", "code").success);
        QCOMPARE(server.sent.size(), before);
        server.answer("/api/v3/validate-authcode", refusal(-413, "invalid auth code"), 400);
        QCOMPARE(broker.exchange_token("app_id", "app_secret", "old").error, "invalid auth code (-413)");

        const QUrlQuery page(QUrl(FyersBroker::fyers_login_url("AB-200", "http://127.0.0.1:5011/")));
        QCOMPARE(page.queryItemValue("client_id"), "AB-200");
        QCOMPARE(page.queryItemValue("redirect_uri", QUrl::FullyDecoded), "http://127.0.0.1:5011/");
        QCOMPARE(page.queryItemValue("response_type"), "code");
    }

    void tells_an_ended_session_from_a_refusal() {
        FakeBrokerServer server;
        list_instruments();
        FyersBroker broker;
        server.answer("/api/v3/profile", R"({"s":"ok","code":200,"data":{"fy_id":"XX086"}})");
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Valid);
        for (const int code : {-8, -15, -16, -17}) {
            server.answer("/api/v3/profile", refusal(code, "Could not authenticate the user"));
            QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
        }
        server.answer("/api/v3/profile", "{}", 401);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
        server.answer("/api/v3/profile", "{}", 503);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Inconclusive);

        const auto place = [&](const QByteArray& answer, int status) {
            server.answer("/api/v3/orders/sync", answer, status);
            server.answer("/api/v3/orders?order_tag", R"({"s":"ok","code":200,"message":"","orderBook":[]})");
            return broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market, ProductType::Delivery, 1)).error;
        };
        QVERIFY(place(refusal(-16, "Could not authenticate the user"), 401).startsWith("[TOKEN_EXPIRED]"));
        // The adapter used to end the session on any 403.
        QCOMPARE(place(refusal(-50, "App has no permission for orders"), 403),
                 "App has no permission for orders (-50)");
        QCOMPARE(place(refusal(-99, "RED:Margin Shortfall:INR 1,234.56"), 200),
                 "RED:Margin Shortfall:INR 1,234.56 (-99)");
        QVERIFY(place(refusal(-50, "Order placement restricted. Algo orders are not allowed from this app"), 400)
                    .startsWith("Fyers takes orders only from an app made for trading"));
        QVERIFY(place(refusal(-50, "Orders are only allowed from whitelisted IP addresses."), 400)
                    .contains("myapi.fyers.in"));
        QVERIFY(place("{}", 429).contains("too many requests"));
        QCOMPARE(place("<html>Bad gateway</html>", 502), "HTTP 502");
        QVERIFY(
            place(R"({"s":"ok","code":1101,"message":"Successfully placed order"})", 200).contains("outcome unknown"));
        QVERIFY(place("<html>Busy</html>", 200).contains("outcome unknown"));

        // The order got through all the same: it is found by our reference.
        server.answer("/api/v3/orders/sync", "{}", 504);
        server.answer("/api/v3/orders?order_tag=1:fin7f3a9c1e4b2d90817", R"({"s":"ok","code":200,"message":"",
            "orderBook":[{"id":"23030900015105","status":6,"orderTag":"1:fin7f3a9c1e4b2d90817"}]})");
        const auto market = order("SBIN", "NSE", OrderType::Market, ProductType::Delivery, 1);
        QCOMPARE(broker.place_order(creds_, market).order_id, "23030900015105");
        // Taken, but not acknowledged by the exchange yet.
        server.answer("/api/v3/orders/sync", R"({"s":"ok","code":201,"message":"","id":"808058117761"})");
        QCOMPARE(broker.place_order(creds_, market).order_id, "23030900015105");
        server.answer("/api/v3/orders?order_tag", R"({"s":"ok","code":200,"message":"","orderBook":[]})");
        const auto on_its_way = broker.place_order(creds_, market);
        QCOMPARE(on_its_way.order_id, "808058117761");
        QVERIFY(on_its_way.note.contains("not confirmed"));
    }

    void sends_each_kind_of_order() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/orders/sync", R"({"s":"ok","code":1101,
            "message":"Order submitted successfully. Your Order Ref. No.808058117761","id":"808058117761"})");
        FyersBroker broker;
        const auto place = [&](const UnifiedOrder& o) { return broker.place_order(creds_, o); };
        const auto body = [&] { return server.sent.last().json(); };

        const auto placed = place(order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 4, 800.55));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "808058117761");
        QVERIFY(placed.note.isEmpty());
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().url, "https://api-t1.fyers.in/api/v3/orders/sync");
        QCOMPARE(server.sent.last().headers.value("Authorization"), creds_.api_key + ":SESSION");
        QCOMPARE(body(), (QJsonObject{{"symbol", "NSE:SBIN-EQ"},
                                      {"qty", 4},
                                      {"type", 1},
                                      {"side", 1},
                                      {"productType", "CNC"},
                                      {"limitPrice", 800.55},
                                      {"stopPrice", 0},
                                      {"disclosedQty", 0},
                                      {"validity", "DAY"},
                                      {"offlineOrder", false},
                                      {"isSliceOrder", false},
                                      {"orderTag", "fin7f3a9c1e4b2d90817"}}));

        UnifiedOrder market = order("TCS25APR243880CE", "NFO", OrderType::Market, ProductType::Margin, 175);
        market.side = OrderSide::Sell;
        market.validity = "IOC";
        QVERIFY(place(market).success);
        QCOMPARE(body().value("symbol").toString(), "NSE:TCS24APR3880CE");
        QCOMPARE(body().value("type").toInt(), 2);
        QCOMPARE(body().value("side").toInt(), -1);
        QCOMPARE(body().value("productType").toString(), "MARGIN");
        QCOMPARE(body().value("validity").toString(), "IOC");
        QCOMPARE(body().value("limitPrice").toDouble(), 0.0);
        QVERIFY(place(order("SBIN", "BSE", OrderType::StopLoss, ProductType::Intraday, 1, 0, 790)).success);
        QCOMPARE(body().value("symbol").toString(), "BSE:SBIN-A");
        QCOMPARE(body().value("type").toInt(), 3);
        QCOMPARE(body().value("stopPrice").toDouble(), 790.0);
        QCOMPARE(body().value("limitPrice").toDouble(), 0.0);
        QCOMPARE(body().value("productType").toString(), "INTRADAY");
        QVERIFY(
            place(order("USDINR29DEC26FUT", "CDS", OrderType::StopLossLimit, ProductType::Margin, 2, 90.0075, 90.005))
                .success);
        QCOMPARE(body().value("type").toInt(), 4);
        QCOMPARE(body().value("limitPrice").toDouble(), 90.0075);
        QCOMPARE(body().value("stopPrice").toDouble(), 90.005);
        QVERIFY(place(order("M&M", "NSE", OrderType::Market, ProductType::MTF, 1)).success);
        QCOMPARE(body().value("symbol").toString(), "NSE:M&M-EQ");
        QCOMPARE(body().value("productType").toString(), "MTF");
        QVERIFY(place(order("SILVERMIC31AUG20FUT", "MCX", OrderType::Limit, ProductType::Margin, 2, 72000)).success);
        QCOMPARE(body().value("qty").toInt(), 2); // by the lot, there as here

        const qsizetype before = server.sent.size();
        QVERIFY(
            place(order("NIFTY", "NSE_INDEX", OrderType::Market, ProductType::Intraday, 1)).error.contains("index"));
        QVERIFY(place(order("TCS25APR243880CE", "NFO", OrderType::Market, ProductType::Delivery, 175))
                    .error.contains("NRML"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::Margin, 1)).error.contains("CNC"));
        for (const ProductType ended : {ProductType::CoverOrder, ProductType::BracketOrder})
            QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ended, 1)).error.contains("ended"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::StopLoss, ProductType::Intraday, 1)).error.contains("trigger"));
        QVERIFY(place(order("NOSUCH", "NSE", OrderType::Market, ProductType::Delivery, 1)).error.contains("NOSUCH"));
        UnifiedOrder later = order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 1, 800);
        later.amo = true;
        QVERIFY(place(later).error.contains("next session"));
        UnifiedOrder standing = order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 1, 800);
        standing.validity = "GTC";
        QVERIFY(place(standing).error.contains("not GTC"));
        QCOMPARE(server.sent.size(), before);
        QVERIFY(!broker.profile().after_market_orders && !broker.profile().supports_bracket_order);
        QCOMPARE(broker.profile().validities, QStringList({"DAY", "IOC"}));
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/orders", R"({"s":"ok","code":200,"message":"","orderBook":[
            {"clientId":"X","id":"23030900015105","exchOrdId":"1100000001089341","qty":1,"remainingQuantity":0,
             "filledQty":1,"discloseQty":0,"limitPrice":6.95,"stopPrice":0,"tradedPrice":6.95,"type":1,
             "fyToken":"10100000003045","exchange":10,"segment":10,"symbol":"NSE:SBIN-EQ","instrument":0,"message":"",
             "offlineOrder":false,"orderDateTime":"09-Mar-2023 09:34:38","orderValidity":"DAY","pan":"",
             "productType":"CNC","side":-1,"status":2,"source":"W","orderTag":"1:Ordertag"},
            {"id":"2","qty":175,"filledQty":0,"limitPrice":0,"stopPrice":57,"tradedPrice":0,"type":3,
             "fyToken":"1011240425133432","symbol":"NSE:TCS24APR3880CE","message":"RED:Margin Shortfall","side":1,
             "productType":"MARGIN","status":5},
            {"id":"3","qty":10,"filledQty":0,"limitPrice":790,"stopPrice":791,"type":4,"fyToken":"10100000003045",
             "symbol":"NSE:SBIN-EQ","side":-1,"productType":"INTRADAY","status":6},
            {"id":"4","qty":10,"filledQty":4,"limitPrice":800,"type":1,"symbol":"BSE:SBIN-A",
             "fyToken":"1210000000500112","side":1,"productType":"MTF","status":6},
            {"id":"5","qty":1,"filledQty":0,"limitPrice":800,"type":1,"symbol":"NSE:SBIN-EQ","side":1,"status":6},
            {"id":"6","qty":1,"filledQty":0,"type":2,"symbol":"NSE:SBIN-EQ","side":1,"status":4},
            {"id":"7","qty":1,"filledQty":0,"type":1,"symbol":"NSE:SBIN-EQ","side":1,"status":1},
            {"id":"8","qty":1,"filledQty":0,"type":1,"symbol":"MCX:GONE20OCTFUT","fyToken":"1120201020000001",
             "side":1,"status":7}]})");
        FyersBroker broker;
        const auto orders = broker.get_orders(creds_).data.value();
        QCOMPARE(orders.size(), 8);
        QCOMPARE(orders.at(0).symbol, "SBIN");
        QCOMPARE(orders.at(0).exchange, "NSE");
        QCOMPARE(orders.at(0).side, "sell");
        QCOMPARE(orders.at(0).status, "filled");
        QCOMPARE(orders.at(0).product_type, "CNC");
        QCOMPARE(orders.at(0).avg_price, 6.95);
        QCOMPARE(orders.at(0).timestamp, "2023-03-09T09:34:38+05:30");
        QCOMPARE(orders.at(1).symbol, "TCS25APR243880CE");
        QCOMPARE(orders.at(1).exchange, "NFO");
        QCOMPARE(orders.at(1).status, "rejected");
        QCOMPARE(orders.at(1).message, "RED:Margin Shortfall");
        QCOMPARE(orders.at(1).product_type, "NRML");
        QCOMPARE(orders.at(1).order_type, order_type_str(OrderType::StopLoss));
        QCOMPARE(orders.at(2).status, "trigger_pending");
        QCOMPARE(orders.at(2).order_type, order_type_str(OrderType::StopLossLimit));
        QCOMPARE(orders.at(2).price, 790.0);
        QCOMPARE(orders.at(2).trigger_price, 791.0);
        QCOMPARE(orders.at(2).stop_price, 791.0);
        QCOMPARE(orders.at(2).product_type, "MIS");
        QCOMPARE(orders.at(3).status, "partial");
        QCOMPARE(orders.at(3).exchange, "BSE");
        QCOMPARE(orders.at(4).status, "open");
        QCOMPARE(orders.at(5).status, "pending");
        QCOMPARE(orders.at(6).status, "cancelled");
        QCOMPARE(orders.at(7).status, "expired");
        QCOMPARE(orders.at(7).symbol, "GONE20OCTFUT"); // no longer in the list
        QCOMPARE(orders.at(7).exchange, "MCX");

        server.answer("/api/v3/orders", R"({"s":"ok","code":200,"message":"","orderBook":[]})");
        const auto empty = broker.get_orders(creds_);
        QVERIFY(empty.success && empty.data->isEmpty());
        server.answer("/api/v3/orders", refusal(-99, "Something went wrong"), 500);
        QCOMPARE(broker.get_orders(creds_).error, "HTTP 500: Something went wrong (-99)");
        server.answer("/api/v3/orders", "<html>Down for maintenance</html>");
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/orders/sync", R"({"s":"ok","code":1102,"message":"Successfully modified order"})");
        FyersBroker broker;
        BrokerOrderInfo stop;
        stop.order_id = "3";
        stop.symbol = "SBIN";
        stop.exchange = "NSE";
        stop.quantity = 10;
        // The stop becomes a plain limit order; what is not to change, Fyers is not told.
        const auto changed =
            broker.change_order(creds_, {.now = stop, .type = OrderType::Limit, .quantity = 10, .price = 789.5});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "3");
        QCOMPARE(server.sent.last().method, "PATCH");
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"id", "3"}, {"type", 1}, {"limitPrice", 789.5}, {"stopPrice", 0}}));

        const OrderChange smaller{
            .now = stop, .type = OrderType::StopLossLimit, .quantity = 8, .price = 789, .stop_price = 790};
        server.answer("/api/v3/orders?id=3",
                      R"({"s":"ok","orderBook":[{"id":"3","qty":10,"filledQty":0,"status":6}]})");
        QVERIFY(broker.change_order(creds_, smaller).success);
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"id", "3"}, {"type", 4}, {"limitPrice", 789}, {"stopPrice", 790}, {"qty", 8}}));
        const qsizetype before = server.sent.size();
        server.answer("/api/v3/orders?id=3",
                      R"({"s":"ok","orderBook":[{"id":"3","qty":10,"filledQty":4,"status":6}]})");
        QVERIFY(broker.change_order(creds_, smaller).error.contains("has filled"));
        QCOMPARE(server.sent.size(), before + 1);
        server.answer("/api/v3/orders?id=3", "{}", 503);
        QVERIFY(!broker.change_order(creds_, smaller).success);
        server.answer("/api/v3/orders/sync", refusal(-51, "Invalid order id"), 400);
        QCOMPARE(broker.change_order(creds_, {.now = stop, .quantity = 10, .price = 1}).error,
                 "Invalid order id (-51)");
        server.answer("/api/v3/orders/sync", R"({"s":"ok","code":201,"message":""})");
        QVERIFY(broker.change_order(creds_, {.now = stop, .quantity = 10, .price = 1}).note.contains("not confirmed"));

        // A cancellation that the exchange has not confirmed is one only once the book says so.
        QVERIFY(broker.cancel_order(creds_, "3").error.contains("outcome unknown"));
        server.answer("/api/v3/orders?id=3", R"({"s":"ok","orderBook":[{"id":"3","status":1}]})");
        QVERIFY(broker.cancel_order(creds_, "3").success);
        server.answer("/api/v3/orders/sync", R"({"s":"ok","code":1103,"message":"Successfully cancelled order"})");
        QVERIFY(broker.cancel_order(creds_, "3").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"id", "3"}}));
    }

    void reads_fills() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/tradebook", R"({"s":"ok","code":200,"message":"","tradeBook":[{"clientId":"FXXXXX",
            "orderDateTime":"07-Aug-2020 13:51:12","orderNumber":"120080789075","exchangeOrderNo":"1200000009204725",
            "exchange":10,"side":1,"segment":10,"orderType":2,"fyToken":"10100000003045","productType":"CNC",
            "tradedQty":10,"tradePrice":32.7,"tradeValue":327.0,"tradeNumber":"52605023","row":52605023,
            "symbol":"NSE:SBIN-EQ","orderTag":"1:Ordertag"},{"side":-1,"fyToken":"1011240425133433","tradedQty":175,
            "tradePrice":29.2,"symbol":"NSE:TCS24APR3880PE","productType":"INTRADAY"}]})");
        FyersBroker broker;
        const auto fills = broker.get_fills(creds_).data.value();
        QCOMPARE(fills.size(), 2);
        QCOMPARE(fills.first().fill_id, "52605023");
        QCOMPARE(fills.first().order_id, "120080789075");
        QCOMPARE(fills.first().symbol, "SBIN");
        QCOMPARE(fills.first().quantity, 10.0);
        QCOMPARE(fills.first().price, 32.7);
        QCOMPARE(fills.first().timestamp, "2020-08-07T13:51:12+05:30");
        QCOMPARE(fills.last().side, OrderSide::Sell);
        QCOMPARE(fills.last().symbol, "TCS25APR243880PE");
        QCOMPARE(fills.last().exchange, "NFO");
        QCOMPARE(fills.last().product_type, "MIS");
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        // The first one as in its documentation.
        server.answer("/api/v3/positions", R"({"s":"ok","code":200,"message":"","netPositions":[
            {"netQty":1,"qty":1,"avgPrice":72256.0,"netAvg":71856.0,"side":1,"productType":"MARGIN",
             "realized_profit":400.0,"unrealized_profit":461.0,"pl":861.0,"ltp":72717.0,"buyQty":2,"buyAvg":72256.0,
             "buyVal":144512.0,"sellQty":1,"sellAvg":72656.0,"sellVal":72656.0,"slNo":0,
             "fyToken":"1120200831217406","crossCurrency":"N","rbiRefRate":1.0,"qtyMulti_com":1.0,"segment":20,
             "symbol":"MCX:SILVERMIC20AUGFUT","id":"MCX:SILVERMIC20AUGFUT-MARGIN","cfBuyQty":0,"cfSellQty":0,
             "dayBuyQty":0,"daySellQty":1,"exchange":10},
            {"netQty":-175,"productType":"INTRADAY","pl":350.0,"ltp":33.0,"buyQty":0,"buyAvg":0,"sellQty":175,
             "sellAvg":35.0,"netAvg":35.0,"fyToken":"1011240425133432","crossCurrency":"N","rbiRefRate":1.0,
             "qtyMulti_com":1.0,"symbol":"NSE:TCS24APR3880CE","cfBuyQty":0,"cfSellQty":0,"dayBuyQty":0,
             "daySellQty":175},
            {"netQty":0,"productType":"INTRADAY","pl":-12.5,"ltp":800,"buyQty":5,"buyAvg":802.5,"sellQty":5,
             "sellAvg":800,"fyToken":"10100000003045","qtyMulti_com":1.0,"symbol":"NSE:SBIN-EQ","cfBuyQty":0,
             "cfSellQty":0,"dayBuyQty":5,"daySellQty":5},
            {"netQty":2,"productType":"MARGIN","pl":500,"ltp":90.5,"buyQty":2,"buyAvg":90.25,"sellQty":0,
             "fyToken":"10122612291255","crossCurrency":"N","qtyMulti_com":1.0,"symbol":"NSE:USDINR26DECFUT",
             "cfBuyQty":2,"cfSellQty":0,"dayBuyQty":0,"daySellQty":0},
            {"netQty":1,"productType":"MARGIN","pl":-300,"ltp":5997,"buyQty":1,"buyAvg":6000,"sellQty":0,
             "fyToken":"1120270119580377","qtyMulti_com":100.0,"symbol":"MCX:CRUDEOIL27JANFUT","cfBuyQty":0,
             "cfSellQty":0,"dayBuyQty":1,"daySellQty":0},
            {"netQty":0,"productType":"CNC","pl":0,"buyQty":0,"sellQty":0,"symbol":"NSE:SBIN-EQ"}],
            "overall":{"count_total":1,"count_open":1,"pl_total":861.0}})");
        FyersBroker broker;
        const auto positions = broker.get_positions(creds_).data.value();
        QCOMPARE(positions.size(), 5); // the flat one that nobody traded today is left out
        const BrokerPosition& silver = positions.at(0);
        QCOMPARE(silver.symbol, "SILVERMIC31AUG20FUT");
        QCOMPARE(silver.exchange, "MCX");
        QCOMPARE(silver.product_type, "NRML");
        QCOMPARE(silver.side, "LONG");
        QCOMPARE(silver.avg_price, 72256.0); // not the 71856 with the booked profit in it
        QCOMPARE(silver.pnl, 861.0);
        QCOMPARE(silver.multiplier, 1.0);
        QVERIFY(!silver.day_pnl); // two bought, none of them today or before: it does not say
        const BrokerPosition& call = positions.at(1);
        QCOMPARE(call.quantity, -175.0);
        QCOMPARE(call.side, "SHORT");
        QCOMPARE(call.avg_price, 35.0);
        QCOMPARE(call.product_type, "MIS");
        QCOMPARE(call.day_pnl.value(), 350.0);
        QVERIFY(call.pnl_pct > 5.71 && call.pnl_pct < 5.72);
        QCOMPARE(positions.at(2).quantity, 0.0);
        QCOMPARE(positions.at(2).pnl, -12.5);
        QCOMPARE(positions.at(2).day_pnl.value(), -12.5);
        QCOMPARE(positions.at(3).exchange, "CDS");
        QCOMPARE(positions.at(3).multiplier, 0.0); // it gives that for commodities only
        QVERIFY(!positions.at(3).day_pnl);         // from yesterday
        QCOMPARE(positions.at(4).symbol, "CRUDEOIL27JANFUT");
        QCOMPARE(positions.at(4).multiplier, 100.0); // one lot of a hundred barrels
        QCOMPARE(positions.at(4).day_pnl.value(), -300.0);

        server.answer("/api/v3/positions", R"({"s":"ok","code":200,"message":"","netPositions":[]})");
        QVERIFY(broker.get_positions(creds_).data.value().isEmpty());
        server.answer("/api/v3/positions", refusal(-17, "Your token has expired"), 401);
        QVERIFY(broker.get_positions(creds_).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/holdings", R"({"code":200,"message":"","s":"ok","overall":{"count_total":1},"holdings":[
            {"costPrice":6.48,"id":0,"fyToken":"10100000003045","symbol":"NSE:SBIN-EQ","isin":"INE062A01020",
             "quantity":3,"exchange":10,"segment":10,"qty_t1":0,"remainingQuantity":1,"collateralQuantity":0,
             "remainingPledgeQuantity":3,"pl":4.26,"ltp":7.9,"marketVal":23.7,"holdingType":"HLD"},
            {"costPrice":100,"fyToken":"1210000000500112","symbol":"BSE:SBIN-A","quantity":10,"qty_t1":0,"ltp":110,
             "holdingType":"HLD"},
            {"costPrice":130,"fyToken":"1210000000500112","symbol":"BSE:SBIN-A","quantity":0,"qty_t1":5,"ltp":110,
             "holdingType":"T1"},
            {"costPrice":0,"fyToken":"10100000002031","symbol":"NSE:M&M-EQ","quantity":2,"ltp":3000},
            {"costPrice":5,"symbol":"NSE:TCS-EQ","quantity":0,"qty_t1":0,"ltp":3000}]})");
        FyersBroker broker;
        const auto holdings = broker.get_holdings(creds_).data.value();
        QCOMPARE(holdings.size(), 3);
        const BrokerHolding& two_rows = holdings.at(0);
        QCOMPARE(two_rows.exchange, "BSE");
        QCOMPARE(two_rows.quantity, 15.0); // ten delivered, and five from yesterday
        QCOMPARE(two_rows.avg_price, 110.0);
        QCOMPARE(two_rows.pnl, 0.0);
        QCOMPARE(holdings.at(1).symbol, "M&M");
        QCOMPARE(holdings.at(1).current_value, 6000.0);
        QCOMPARE(holdings.at(1).pnl, 0.0); // received, not bought
        QCOMPARE(holdings.at(2).symbol, "SBIN");
        QCOMPARE(holdings.at(2).quantity, 3.0); // with the two sold today
        QCOMPARE(qRound(holdings.at(2).pnl * 100), 426);

        server.answer("/api/v3/funds", R"({"code":200,"message":"","s":"ok","fund_limit":[
            {"id":1,"title":"Total Balance","equityAmount":58.15,"commodityAmount":100},
            {"id":2,"title":"Utilized Amount","equityAmount":0.3,"commodityAmount":0},
            {"id":5,"title":"Collaterals","equityAmount":20,"commodityAmount":0},
            {"id":9,"title":"Limit at start of the day","equityAmount":58.45,"commodityAmount":0},
            {"id":10,"title":"Available Balance","equityAmount":57.85,"commodityAmount":100}]})");
        const auto funds = broker.get_funds(creds_).data.value();
        QCOMPARE(funds.available_balance, 157.85);
        QCOMPARE(funds.used_margin, 0.3);
        QCOMPARE(funds.collateral, 20.0);
        QCOMPARE(funds.total_balance, 158.15);
        server.answer("/api/v3/funds", R"({"code":200,"message":"","s":"ok","fund_limit":[]})");
        QCOMPARE(broker.get_funds(creds_).error, "Fyers gave no funds.");
    }

    void quotes_prices_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/data/quotes", R"({"code":200,"d":[{"n":"NSE:SBIN-EQ","s":"ok","v":{"ask":590.55,"bid":590.5,
            "ch":-7.95,"chp":-1.33,"description":"NSE:SBIN-EQ","exchange":"NSE","fyToken":"10100000003045",
            "high_price":600.85,"low_price":585,"lp":590.5,"open_price":598.7,"original_name":"NSE:SBIN-EQ",
            "prev_close_price":598.45,"atp":428.07,"short_name":"SBIN-EQ","spread":0.05,"symbol":"NSE:SBIN-EQ",
            "tt":"1691020800","volume":27774877}},{"n":"NSE:NIFTY50-INDEX","s":"ok","v":{"lp":25000,
            "prev_close_price":24900}},{"n":"NSE:M&M-EQ","s":"error","v":{"code":-300,"errmsg":"Invalid symbol"}}],
            "message":"","s":"ok"})");
        FyersBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NSE:SBIN", "NIFTY", "NOSUCH", "SBIN", "M&M"}).data.value();
        QCOMPARE(server.sent.size(), 1);
        QVERIFY(server.sent.first().url.endsWith(
            "/data/quotes?symbols=NSE%3ASBIN-EQ%2CNSE%3ANIFTY50-INDEX%2CNSE%3AM%26M-EQ"));
        QCOMPARE(quotes.size(), 3);
        const BrokerQuote& sbin = quotes.at(0);
        QCOMPARE(sbin.symbol, "NSE:SBIN");
        QCOMPARE(sbin.ltp, 590.5);
        QCOMPARE(sbin.close, 598.45);
        QCOMPARE(qRound(sbin.change * 100), -795);
        QCOMPARE(sbin.high, 600.85);
        QCOMPARE(sbin.ask, 590.55);
        QCOMPARE(sbin.timestamp, 0); // "tt" is the day
        QCOMPARE(quotes.at(1).symbol, "NIFTY");
        QCOMPARE(quotes.at(1).ltp, 25000.0);
        QCOMPARE(quotes.at(2).symbol, "SBIN");

        server.answer("/data/depth", R"({"s":"ok","d":{"NSE:SBIN-EQ":{"totalbuyqty":2396063,"totalsellqty":4990001,
            "bids":[{"price":427.25,"volume":4738,"ord":5},{"price":0,"volume":0,"ord":0}],
            "ask":[{"price":427.4,"volume":2193,"ord":4}],"o":430.5,"h":433.65,"l":423.6,"c":425.2,"ltp":427.25,
            "v":39163870,"oi":12}},"message":""})");
        const auto depth = broker.get_market_depth(creds_, "SBIN", "NSE").data.value();
        QCOMPARE(server.sent.last().query("symbol"), "NSE:SBIN-EQ");
        QCOMPARE(depth.bids.size(), 1);
        QCOMPARE(depth.bids.first().quantity, 4738);
        QCOMPARE(depth.bids.first().orders, 5);
        QCOMPARE(depth.asks.first().price, 427.4);
        QCOMPARE(depth.ltp, 427.25);
        QCOMPARE(depth.volume, 39163870.0);
        QCOMPARE(depth.oi, 12.0);
        QVERIFY(broker.get_market_depth(creds_, "SBIN", "BSE").error.contains("no prices of SBIN"));

        // More than fifty go in two requests.
        QVector<QString> many;
        for (int i = 0; i < 51; ++i) {
            const QString name = QString("CO%1").arg(i);
            add_listing(name, "NSE", name + "-EQ", "NSE", 10100000100000 + i);
            many << name;
        }
        server.sent.clear();
        QVERIFY(broker.get_quotes(creds_, many).data.value().isEmpty());
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent.last().query("symbols"), "NSE:CO50-EQ");
        init(); // another app, so that nothing has to wait
        server.answer("/data/quotes",
                      R"({"code":200,"d":[{"n":"NSE:CO0-EQ","s":"ok","v":{"lp":10}}],"message":"","s":"ok"})");
        server.answer("symbols=NSE%3ACO50-EQ", refusal(-50, "Internal error"), 500);
        QCOMPARE(broker.get_quotes(creds_, many).data.value().size(), 1); // the ones that came are kept
    }

    void waits_when_fyers_wants_it() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/data/quotes", refusal(-429, "request limit reached"), 429);
        server.answer("/api/v3/profile", R"({"s":"ok","code":200,"data":{"fy_id":"XX086","is_prime":false}})");
        FyersBroker broker;
        QVERIFY(broker.get_quotes(creds_, {"SBIN"}).error.contains("too many requests"));
        server.sent.clear();
        // Asking on would shut the account out for the day. Whether it has the paid plan is looked up once.
        for (int i = 0; i < 3; ++i)
            QVERIFY(broker.get_quotes(creds_, {"SBIN"}).error.contains("Try again in a minute"));
        QCOMPARE(server.sent.size(), 1);
        QVERIFY(server.sent.first().url.endsWith("/api/v3/profile"));

        FyersPace pace;
        for (int i = 0; i < 5; ++i)
            QCOMPARE(pace.take_turn(1'000, 0).value(), 1'000);
        QVERIFY(!pace.take_turn(1'500, 0)); // a sixth within the second
        QCOMPARE(pace.take_turn(1'500, 1'000).value(), 2'050);
        qint64 now = 3'000;
        for (int i = 6; i < 50; ++i, now += 1'000)
            QCOMPARE(pace.take_turn(now, 0).value(), now);
        QVERIFY(!pace.take_turn(now, 10'000)); // the fifty-first within the minute
        QCOMPARE(pace.take_turn(now, 60'000).value(), 62'000);
        pace.set_allowance(10, 500);
        QCOMPARE(pace.take_turn(now, 0).value(), now);
        pace.turned_away(now);
        QVERIFY(!pace.take_turn(now + 1'000, 20'000));
        QCOMPARE(pace.take_turn(now + 61'000, 0).value(), now + 61'000);
    }

    void reads_the_option_chain() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray chain = R"({"code":200,"data":{"callOi":10038175,"expiryData":[
            {"date":"25-04-2024","expiry":"1714039200"},{"date":"30-05-2024","expiry":"1717063200"}],
            "optionsChain":[{"ask":3880.15,"bid":3880.05,"description":"TATA CONSULTANCY SERV LT","ex_symbol":"TCS",
            "exchange":"NSE","fp":3876.65,"fyToken":"101000000011536","ltp":3880.15,"ltpch":15.55,"option_type":"",
            "strike_price":-1,"symbol":"NSE:TCS-EQ"},
            {"ask":34.9,"bid":34.35,"fyToken":"1011240425139431","ltp":34.8,"ltpch":2.7,"oi":99575,"oichp":-3.23,
             "option_type":"CE","strike_price":3860,"symbol":"NSE:TCS24APR3860CE","volume":202650},
            {"ask":24.85,"bid":24.55,"fyToken":"1011240425133432","ltp":24.95,"ltpch":-0.55,"oi":165900,"oichp":6.4,
             "option_type":"CE","strike_price":3880,"symbol":"NSE:TCS24APR3880CE","volume":543025},
            {"ask":29.35,"bid":28.8,"fyToken":"1011240425133433","ltp":29.2,"ltpch":-14.1,"oi":98175,
             "option_type":"PE","strike_price":3880,"symbol":"NSE:TCS24APR3880PE","volume":199500},
            {"ask":17.8,"bid":17.6,"fyToken":"1011240425139433","ltp":17.75,"option_type":"CE","strike_price":3900}],
            "putOi":3875200},"message":"","s":"ok"})";
        server.answer("/data/options-chain-v3", chain);
        FyersBroker broker;
        const auto all = broker.get_option_chain(creds_, "TCS", "NFO", {});
        QVERIFY2(all.success, qPrintable(all.error));
        QVERIFY(server.sent.last().url.endsWith("?symbol=NSE%3ATCS-EQ&strikecount=50")); // a share is no index
        QCOMPARE(all.data->size(), 3);
        const OptionChainEntry& middle = all.data->at(1);
        QCOMPARE(middle.strike_price, 3880.0);
        QCOMPARE(middle.ce_symbol, "TCS25APR243880CE"); // one can trade it by this name
        QCOMPARE(middle.pe_symbol, "TCS25APR243880PE");
        QCOMPARE(middle.ce_quote.ltp, 24.95);
        QCOMPARE(middle.ce_quote.close, 25.5);
        QCOMPARE(middle.ce_quote.oi, 165900);
        QCOMPARE(middle.ce_quote.oi_change_pct, 6.4);
        QVERIFY(all.data->first().ce_symbol.isEmpty()); // not in the list

        const auto one = broker.get_option_chain(creds_, "TCS", "NSE", "25-APR-24", 1);
        QCOMPARE(one.data.value().size(), 1); // around the price of the share
        QCOMPARE(one.data->first().strike_price, 3880.0);
        QCOMPARE(server.sent.last().query("strikecount"), "1");
        QCOMPARE(server.sent.size(), 2); // the next expiry needs no second question
        QVERIFY(broker.get_option_chain(creds_, "NIFTY", {}, "2024-05-30", 5).success);
        QCOMPARE(server.sent.size(), 4);
        QCOMPARE(server.sent.last().query("symbol"), "NSE:NIFTY50-INDEX");
        QCOMPARE(server.sent.last().query("strikecount"), "3");
        QCOMPARE(server.sent.last().query("timestamp"), "1717063200");
        QVERIFY(broker.get_option_chain(creds_, "TCS", "NFO", "2024-05-31").error.contains("2024-05-31"));

        const qsizetype before = server.sent.size();
        QVERIFY(broker.get_option_chain(creds_, "NOSUCH", "NFO", {}).error.contains("NOSUCH"));
        QVERIFY(broker.get_option_chain(creds_, "TCS25APR243880CE", "NFO", {}).error.contains("contract"));
        QVERIFY(broker.get_option_chain(creds_, "CRUDEOIL", "MCX", {}).error.contains("indices and shares only"));
        QCOMPARE(server.sent.size(), before);
    }

    void reads_price_history() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/data/history", R"({"candles":[[1691020800,598.7,600.85,585,590.5,27774877],
            [1690934400,609.85,610.5,594.1,598.45,14977497]],"code":200,"message":"","s":"ok"})");
        FyersBroker broker;
        const auto days = broker.get_history(creds_, "NSE:SBIN", "1D", "2023-08-01", "2023-08-03").data.value();
        QCOMPARE(days.size(), 2);
        QCOMPARE(days.first().close, 598.45); // oldest first
        QCOMPARE(days.first().timestamp, seconds("2023-08-02 00:00") * 1000);
        QCOMPARE(days.last().volume, 27774877.0);
        const QString range = "&range_from=%1&range_to=%2";
        const auto between = [&range](const char* from, const char* to) {
            return range.arg(seconds(from)).arg(seconds(to) + 59);
        };
        QVERIFY(server.sent.last().url.endsWith("/data/history?symbol=NSE%3ASBIN-EQ&resolution=1D&date_format=0" +
                                                between("2023-08-01 00:00", "2023-08-03 23:59")));

        const QString bars = R"({"candles":[[%1,100,110,90,101,10,500],[%2,101,111,91,102,20,600]],"s":"ok"})";
        server.answer("/data/history", bars.arg(seconds("2026-12-24 09:15")).arg(seconds("2026-12-24 09:20")).toUtf8());
        const auto five = broker.get_history(creds_, "NFO:TCS25APR243880CE", "5m", "2026-12-24", "2026-12-24");
        QCOMPARE(five.data.value().size(), 2);
        QCOMPARE(five.data->first().timestamp, seconds("2026-12-24 09:15") * 1000);
        QCOMPARE(five.data->first().oi, 500.0);
        QCOMPARE(server.sent.last().query("resolution"), "5");
        QCOMPARE(server.sent.last().query("symbol"), "NSE:TCS24APR3880CE");
        QCOMPARE(server.sent.last().query("oi_flag"), "1");
        QCOMPARE(broker.get_history(creds_, "SBIN", "W", "2026-12-21", "2026-12-24").data.value().size(), 1);
        QCOMPARE(server.sent.last().query("resolution"), "1D");
        QCOMPARE(broker.get_history(creds_, "SBIN", "7x", "2026-12-24", "2026-12-24").error,
                 "Fyers has no \"7x\" bars.");
    }

    void asks_for_long_histories_in_pieces() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/data/history", R"({"candles":[],"code":200,"message":"","s":"no_data"})"); // a holiday
        FyersBroker broker;
        const auto quiet = broker.get_history(creds_, "SBIN", "1h", "2026-01-01", "2026-07-01");
        QVERIFY(quiet.success && quiet.data->isEmpty());
        QCOMPARE(server.sent.size(), 2); // ninety-nine days each
        QCOMPARE(server.sent.last().query("resolution"), "60");
        QCOMPARE(server.sent.last().query("range_from").toLongLong(), seconds("2026-04-10 00:00"));
        server.answer("/data/history", refusal(-300, "Invalid symbol"), 400);
        QCOMPARE(broker.get_history(creds_, "SBIN", "5", "2026-01-01", "2026-07-01").error, "Invalid symbol (-300)");
    }

    void tells_whether_the_market_is_open() {
        FakeBrokerServer server;
        const QString states = R"({"code":200,"s":"ok","message":"","marketStatus":[
            {"exchange":10,"market_type":"NORMAL","segment":10,"status":"%1"},
            {"exchange":10,"market_type":"ODD_LOT","segment":10,"status":"CLOSED"},
            {"exchange":11,"market_type":"NORMAL","segment":20,"status":"OPEN"}]})";
        server.answer("/data/marketStatus", states.arg("POSTCLOSE_CLOSED").toUtf8());
        FyersBroker broker;
        QVERIFY(!broker.get_clock(creds_).data.value().is_open); // commodities trade in the evening
        server.answer("/data/marketStatus", states.arg("OPEN").toUtf8());
        QVERIFY(broker.get_clock(creds_).data.value().is_open);
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/multiorder/margin", R"({"code":200,"message":"","data":{"margin_avail":294393.52,
            "margin_total":138675.84,"margin_new_order":188675.84,"prevMargin":50000},"s":"ok"})");
        FyersBroker broker;
        const auto call = order("TCS25APR243880CE", "NFO", OrderType::Limit, ProductType::Margin, 175, 24.95);
        const auto shares = order("SBIN", "NSE", OrderType::Market, ProductType::Intraday, 1, 800);
        const auto basket = broker.get_basket_margins(creds_, {call, shares}).data.value();
        QCOMPARE(basket.final_margin, 138675.84); // without the 50000 in use already
        const QJsonArray legs = server.sent.last().json().value("data").toArray();
        QCOMPARE(legs.at(0).toObject(), (QJsonObject{{"symbol", "NSE:TCS24APR3880CE"},
                                                     {"qty", 175},
                                                     {"side", 1},
                                                     {"type", 1},
                                                     {"productType", "MARGIN"},
                                                     {"limitPrice", 24.95},
                                                     {"stopPrice", 0},
                                                     {"stopLoss", 0},
                                                     {"takeProfit", 0}}));
        QCOMPARE(legs.at(1).toObject().value("limitPrice").toDouble(), 0.0); // it refuses one on a market order
        QCOMPARE(broker.get_order_margins(creds_, call).data.value().total, 138675.84);
        QVERIFY(!broker.get_order_margins(creds_, order("NOSUCH", "NSE", OrderType::Limit, ProductType::Delivery, 1, 1))
                     .success);
        server.answer("/api/v3/multiorder/margin", refusal(-50, "qty: Must be greater than or equal to 1"));
        QVERIFY(broker.get_order_margins(creds_, call).error.startsWith("qty:"));
    }

    void keeps_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/gtt/orders/sync", R"({"code":1101,"message":"Successfully placed order","s":"ok",
            "id":"25012400002100"})");
        FyersBroker broker;
        QVERIFY(broker.profile().trigger_orders && broker.profile().trigger_orders_oco);
        QVERIFY(!broker.profile().trigger_orders_intraday);
        GttOrder stop;
        stop.symbol = "SBIN";
        stop.exchange = "NSE";
        stop.triggers = {leg(780, 776.1, OrderSide::Sell)};
        const auto placed = broker.gtt_place(creds_, stop);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "25012400002100");
        QCOMPARE(server.sent.last().method, "POST");
        const QJsonObject low{{"type", 1}, {"price", 776.1}, {"triggerPrice", 780}, {"qty", 3}};
        const QJsonObject high{{"type", 1}, {"price", 850}, {"triggerPrice", 850}, {"qty", 3}};
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"symbol", "NSE:SBIN-EQ"},
                                                         {"side", -1},
                                                         {"productType", "CNC"},
                                                         {"orderInfo", QJsonObject{{"leg1", low}}}}));
        // Of a pair, Fyers wants the leg above the price first: here the target, and the stop of a purchase.
        GttOrder pair = stop;
        pair.type = GttOrderType::OCO;
        pair.triggers = {leg(780, 776.1, OrderSide::Sell), leg(850, 850, OrderSide::Sell)};
        QVERIFY(broker.gtt_place(creds_, pair).success);
        const auto legs = [&] { return server.sent.last().json().value("orderInfo").toObject(); };
        QCOMPARE(legs(), (QJsonObject{{"leg1", high}, {"leg2", low}}));
        GttOrder cover = pair;
        cover.triggers = {leg(850, 854, OrderSide::Buy), leg(780, 780, OrderSide::Buy)};
        QVERIFY(broker.gtt_place(creds_, cover).success);
        QCOMPARE(server.sent.last().json().value("side").toInt(), 1);
        QCOMPARE(legs().value("leg1").toObject().value("price").toDouble(), 854.0);
        QCOMPARE(legs().value("leg2").toObject().value("triggerPrice").toDouble(), 780.0);
        GttOrder at_market = stop;
        at_market.triggers = {leg(780, 0, OrderSide::Sell)};
        QVERIFY(broker.gtt_place(creds_, at_market).success);
        QCOMPARE(legs().value("leg1").toObject().value("type").toInt(), 2);

        const qsizetype before = server.sent.size();
        const auto refused = [&](GttOrder wrong, const char* word) {
            const QString error = broker.gtt_place(creds_, wrong).error;
            return error.contains(QLatin1String(word)) && server.sent.size() == before;
        };
        GttOrder wrong = stop;
        wrong.triggers.first().product = ProductType::Intraday;
        QVERIFY(refused(wrong, "intraday"));
        wrong = stop;
        wrong.triggers.first().trigger_price = 0;
        QVERIFY(refused(wrong, "trigger price"));
        wrong = pair;
        wrong.triggers.last().side = OrderSide::Buy;
        QVERIFY(refused(wrong, "same side"));
        wrong = pair;
        wrong.triggers.last().trigger_price = 780;
        QVERIFY(refused(wrong, "different"));
        wrong = pair;
        wrong.triggers.removeLast();
        QVERIFY(refused(wrong, "a stop and a target"));
        wrong = at_market;
        wrong.symbol = "SENSEX31DEC26FUT";
        wrong.exchange = "BFO";
        wrong.triggers.first().product = ProductType::Margin;
        QVERIFY(refused(wrong, "limit price"));

        server.answer("/api/v3/gtt/orders/sync", refusal(-50, "Leg1 trigger price should be greater than LTP"), 400);
        QCOMPARE(broker.gtt_place(creds_, pair).error, "Leg1 trigger price should be greater than LTP (-50)");
        server.answer("/api/v3/gtt/orders/sync", R"({"s":"ok","code":1101})");
        QVERIFY(broker.gtt_place(creds_, pair).error.contains("outcome unknown"));
    }

    void lists_and_changes_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/v3/gtt/orders", R"({"s":"ok","code":200,"message":"","orderBook":[
            {"clientId":"X","exchange":10,"fy_token":"10100000003045","id_fyers":"c6697c04","id":"25012400002074",
             "instrument":0,"lot_size":1,"multiplier":0,"ord_status":6,"precision":2,"price_limit":1020,
             "price2_limit":620,"price_trigger":1020,"price2_trigger":625,"product_type":"CNC","qty":5,"qty2":5,
             "report_type":"PLACED","segment":10,"symbol":"NSE:SBIN-EQ","tick_size":0.05,"tran_side":-1,
             "gtt_oco_ind":2,"create_time":"24-Jan-2025 16:13:31","create_time_epoch":1737715411,"oms_msg":"",
             "ltp":800,"ord_type":1,"ord_type2":1},
            {"id":"2","fy_token":"1011240425133432","symbol":"NSE:TCS24APR3880CE","ord_status":2,"price_limit":0,
             "price_trigger":20,"product_type":"MARGIN","qty":175,"tran_side":1,"gtt_oco_ind":1,"ord_type":2},
            {"id":"3","symbol":"NSE:SBIN-EQ","ord_status":4,"price_trigger":1,"qty":1,"tran_side":1,"gtt_oco_ind":1},
            {"id":"4","symbol":"NSE:SBIN-EQ","ord_status":1,"price_trigger":1,"qty":1,"tran_side":1,"gtt_oco_ind":1},
            {"id":"5","symbol":"NSE:SBIN-EQ","ord_status":5,"price_trigger":1,"qty":1,"tran_side":1,"gtt_oco_ind":1}
            ]})");
        server.answer("/api/v3/gtt/orders/sync", R"({"code":1102,"message":"Successfully modified order","s":"ok",
            "id":"25012400002074"})");
        FyersBroker broker;
        const auto orders = broker.gtt_list(creds_).data.value();
        QCOMPARE(orders.size(), 5);
        const GttOrder& pair = orders.at(0);
        QCOMPARE(pair.gtt_id, "25012400002074");
        QCOMPARE(pair.symbol, "SBIN");
        QCOMPARE(pair.exchange, "NSE");
        QCOMPARE(pair.type, GttOrderType::OCO);
        QCOMPARE(pair.status, "active");
        QCOMPARE(pair.created_at, "2025-01-24T16:13:31+05:30");
        QCOMPARE(pair.triggers.size(), 2);
        QCOMPARE(pair.triggers.at(0).trigger_price, 625.0); // the stop first
        QCOMPARE(pair.triggers.at(0).limit_price, 620.0);
        QCOMPARE(pair.triggers.at(1).trigger_price, 1020.0);
        QCOMPARE(pair.triggers.at(1).side, OrderSide::Sell);
        QCOMPARE(pair.triggers.at(1).product, ProductType::Delivery);
        QCOMPARE(orders.at(1).symbol, "TCS25APR243880CE");
        QCOMPARE(orders.at(1).status, "triggered");
        QCOMPARE(orders.at(1).type, GttOrderType::Single);
        QCOMPARE(orders.at(1).triggers.first().order_type, OrderType::Market);
        QCOMPARE(orders.at(1).triggers.first().product, ProductType::Margin);
        QCOMPARE(orders.at(2).status, "active"); // on its way
        QCOMPARE(orders.at(3).status, "cancelled");
        QCOMPARE(orders.at(4).status, "rejected");
        QCOMPARE(broker.gtt_get(creds_, "2").data.value().symbol, "TCS25APR243880CE");
        QVERIFY(broker.gtt_get(creds_, "99").error.contains("99"));

        GttOrder moved = pair;
        moved.triggers[0].trigger_price = 640;
        moved.triggers[0].limit_price = 636;
        const auto changed = broker.gtt_modify(creds_, pair.gtt_id, moved);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "25012400002074");
        QCOMPARE(server.sent.last().method, "PATCH");
        QCOMPARE(server.sent.last().json().value("id").toString(), "25012400002074");
        const QJsonObject info = server.sent.last().json().value("orderInfo").toObject();
        QCOMPARE(info.value("leg1").toObject().value("triggerPrice").toDouble(), 1020.0);
        QCOMPARE(info.value("leg2").toObject(),
                 (QJsonObject{{"type", 1}, {"price", 636}, {"triggerPrice", 640}, {"qty", 5}}));
        moved.type = GttOrderType::Single;
        moved.triggers.removeLast();
        QVERIFY(broker.gtt_modify(creds_, pair.gtt_id, moved).error.contains("nothing else"));
        QVERIFY(broker.gtt_modify(creds_, "4", moved).error.contains("does not wait"));

        server.answer("/api/v3/gtt/orders/sync", R"({"code":1103,"message":"Successfully cancelled order","s":"ok",
            "id":"25012400002099"})");
        QVERIFY(broker.gtt_cancel(creds_, "25012400002099").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"id", "25012400002099"}}));
        server.answer("/api/v3/gtt/orders", refusal(-16, "Could not authenticate the user"), 401);
        QVERIFY(broker.gtt_list(creds_).error.startsWith("[TOKEN_EXPIRED]"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerFyers)
#include "tst_broker_fyers.moc"

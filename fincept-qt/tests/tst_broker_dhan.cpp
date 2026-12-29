// The Dhan adapter against answers from https://docs.dhanhq.co/api/v2.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/dhan/DhanBroker.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerDhan : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "dhan", .api_key = "1000000132", .access_token = "SESSION"};

    static void list_instruments() {
        add_listing("IDEA", "NSE", "IDEA", "NSE", 14366);
        add_listing("IDEA", "BSE", "IDEA", "BSE", 532822);
        add_listing("ABB", "NSE", "ABB", "NSE", 13);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY", "NSE", 13, InstrumentType::INDEX).name = "NIFTY 50";
        add_listing("SENSEX", "BSE_INDEX", "SENSEX", "BSE", 51, InstrumentType::INDEX);
        contract("NIFTY29DEC2625800CE", "NFO", 42528, InstrumentType::CE, "NIFTY");
        contract("NIFTY29DEC2625800PE", "NFO", 42529, InstrumentType::PE, "NIFTY");
        contract("IDEA29DEC26FUT", "NFO", 58992, InstrumentType::FUT, "IDEA").tick_size = 0.01;
        contract("CRUDEOIL19JAN27FUT", "MCX", 580377, InstrumentType::FUT, "CRUDEOIL").tick_size = 1;
        contract("MCXBULLDEX28JAN27FUT", "MCX", 581000, InstrumentType::FUT, "MCXBULLDEX");
        contract("USDINR29DEC26FUT", "CDS", 1026077, InstrumentType::FUT, "USDINR").tick_size = 0.0025;
    }

    static Instrument& contract(const QString& symbol, const QString& exchange, qint64 number, InstrumentType type,
                                const QString& name) {
        Instrument& inst = add_listing(symbol, exchange, symbol, exchange == "MCX" ? "MCX" : "NSE", number, type);
        inst.name = name;
        return inst;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, ProductType product,
                              double price = 0, double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.product_type = product;
        o.quantity = 75;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d90817";
        return o;
    }

    static GttTrigger leg(double trigger, double limit, ProductType product = ProductType::Delivery,
                          OrderSide side = OrderSide::Sell) {
        GttTrigger t;
        t.trigger_price = trigger;
        t.limit_price = limit;
        t.quantity = 10;
        t.side = side;
        t.order_type = OrderType::Limit;
        t.product = product;
        return t;
    }

    static qint64 seconds(const QString& time) {
        return QDateTime::fromString(ist_iso_time(time, "yyyy-MM-dd HH:mm"), Qt::ISODate).toSecsSinceEpoch();
    }

    // One bar in the columns of a price history
    static QByteArray bars(const QStringList& times, double open, double high, double low, double close) {
        QJsonArray at, opens, highs, lows, closes, volumes, interests;
        for (const QString& time : times) {
            at.append(seconds(time));
            opens.append(open);
            highs.append(high);
            lows.append(low);
            closes.append(close);
            volumes.append(10);
            interests.append(500);
        }
        return QJsonDocument(QJsonObject{{"timestamp", at},
                                         {"open", opens},
                                         {"high", highs},
                                         {"low", lows},
                                         {"close", closes},
                                         {"volume", volumes},
                                         {"open_interest", interests}})
            .toJson();
    }

  private slots:
    void signs_in_with_a_token_or_a_pin() {
        FakeBrokerServer server;
        server.answer("/v2/profile", R"({"dhanClientId":"1000000132","tokenValidity":"30/03/2027 15:37",
            "activeSegment":"Equity, Derivative","dataPlan":"Active"})");
        DhanBroker broker;
        auto session = broker.exchange_token(" 1000000132 ", " eyJ0eXAi ", {});
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.first().headers.value("access-token"), "eyJ0eXAi");
        QCOMPARE(session.access_token, "eyJ0eXAi");
        QCOMPARE(token_expires_at_of(session.additional_data), seconds("2027-03-30 15:37"));
        QVERIFY(broker.exchange_token("1000000999", "eyJ0eXAi", {}).error.contains("client id 1000000132"));

        // A token made on its site is renewed as long as it is good.
        BrokerCredentials creds = creds_;
        creds.api_secret = "eyJ0eXAi";
        server.answer("/v2/RenewToken", R"({"dhanClientId":"1000000132","accessToken":"NEW",
            "expiryTime":"2027-01-01T09:00:00.000"})");
        QVERIFY(broker.supports_silent_refresh());
        session = broker.refresh_session(creds);
        QCOMPARE(session.access_token, "NEW");
        QCOMPARE(token_expires_at_of(session.additional_data), seconds("2027-01-01 09:00"));
        QCOMPARE(server.sent.last().headers.value("dhanClientId"), "1000000132");

        // The PIN and the authenticator's secret open the next session by themselves.
        server.answer("auth.dhan.co/app/generateAccessToken", R"({"dhanClientId":"1000000132","accessToken":"PINNED",
            "expiryTime":"2027-01-01T09:00:00.000"})");
        session = broker.exchange_token("1000000132", "4711:::JBSW Y3DP EHPK 3PXP", {});
        QCOMPARE(session.access_token, "PINNED");
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().query("dhanClientId"), "1000000132");
        QCOMPARE(server.sent.last().query("pin"), "4711");
        QCOMPARE(server.sent.last().query("totp").size(), 6);
        creds.api_secret = "4711:::JBSWY3DPEHPK3PXP";
        QCOMPARE(broker.refresh_session(creds).access_token, "PINNED");
        creds.api_secret = "4711:::123456"; // a code of that moment
        QVERIFY(broker.refresh_session(creds).error.contains("new code"));
        QVERIFY(broker.exchange_token("1000000132", "4711:::12", {}).error.contains("six digits"));

        const QByteArray over = R"({"errorType":"Invalid_Authentication","errorCode":"DH-901",
            "errorMessage":"Client ID or user generated access token is invalid or expired."})";
        server.answer("/v2/profile", over, 401);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
        QVERIFY(broker.exchange_token("1000000132", "OLD", {}).error.contains("Make a new one"));
        server.answer("/v2/profile", R"({"errorCode":"DH-908","errorMessage":"Internal error"})", 500);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Inconclusive);
    }

    void sends_each_kind_of_order() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/orders", R"({"orderId":"112111182198","orderStatus":"PENDING"})");
        DhanBroker broker;
        const auto place = [&](const UnifiedOrder& o) { return broker.place_order(creds_, o); };
        const auto body = [&] { return server.sent.last().json(); };

        const auto limit = place(order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 12.9));
        QVERIFY2(limit.success, qPrintable(limit.error));
        QCOMPARE(limit.order_id, "112111182198");
        QVERIFY(limit.note.isEmpty());
        QCOMPARE(server.sent.last().url, "https://api.dhan.co/v2/orders");
        QCOMPARE(server.sent.last().headers.value("access-token"), "SESSION");
        QCOMPARE(body(), (QJsonObject{{"dhanClientId", "1000000132"},
                                      {"correlationId", "fin7f3a9c1e4b2d90817"},
                                      {"transactionType", "BUY"},
                                      {"exchangeSegment", "NSE_EQ"},
                                      {"productType", "CNC"},
                                      {"orderType", "LIMIT"},
                                      {"validity", "DAY"},
                                      {"securityId", "14366"},
                                      {"quantity", 75},
                                      {"disclosedQuantity", 0},
                                      {"price", 12.9},
                                      {"triggerPrice", 0},
                                      {"afterMarketOrder", false}}));

        UnifiedOrder market = order("NIFTY29DEC2625800CE", "NFO", OrderType::Market, ProductType::Margin);
        market.side = OrderSide::Sell;
        market.validity = "IOC";
        market.amo = true;
        QVERIFY(place(market).success); // Dhan itself makes a limit order of it
        QCOMPARE(body().value("orderType").toString(), "MARKET");
        QCOMPARE(body().value("price").toDouble(), 0.0);
        QCOMPARE(body().value("transactionType").toString(), "SELL");
        QCOMPARE(body().value("exchangeSegment").toString(), "NSE_FNO");
        QCOMPARE(body().value("securityId").toString(), "42528");
        QCOMPARE(body().value("productType").toString(), "MARGIN");
        QCOMPARE(body().value("validity").toString(), "IOC");
        QCOMPARE(body().value("afterMarketOrder").toBool(), true);
        QCOMPARE(body().value("amoTime").toString(), "OPEN");

        // Its own stop-market orders lose their trigger: they go out with a limit beyond it.
        UnifiedOrder stop = order("IDEA", "NSE", OrderType::StopLoss, ProductType::Intraday, 0, 12.0);
        stop.side = OrderSide::Sell;
        const auto stopped = place(stop);
        QVERIFY(stopped.success && stopped.note.contains("limit 11.75"));
        QCOMPARE(body().value("orderType").toString(), "STOP_LOSS");
        QCOMPARE(body().value("triggerPrice").toDouble(), 12.0);
        QCOMPARE(body().value("price").toDouble(), 11.75);
        QCOMPARE(body().value("productType").toString(), "INTRADAY");
        QVERIFY(place(order("USDINR29DEC26FUT", "CDS", OrderType::StopLossLimit, ProductType::Margin, 90.1225, 90.12))
                    .success);
        QCOMPARE(body().value("orderType").toString(), "STOP_LOSS");
        QCOMPARE(body().value("price").toDouble(), 90.1225);
        QCOMPARE(body().value("triggerPrice").toDouble(), 90.12);
        QVERIFY(place(order("IDEA", "BSE", OrderType::Limit, ProductType::MTF, 12.9)).success);
        QCOMPARE(body().value("exchangeSegment").toString(), "BSE_EQ");
        QCOMPARE(body().value("productType").toString(), "MTF");

        // What it does not take is not sent.
        const qsizetype before = server.sent.size();
        QVERIFY(place(order("NIFTY", "NSE_INDEX", OrderType::Market, ProductType::Intraday)).error.contains("index"));
        QVERIFY(place(order("IDEA29DEC26FUT", "NFO", OrderType::Market, ProductType::Delivery)).error.contains("NRML"));
        QVERIFY(place(order("IDEA", "NSE", OrderType::Market, ProductType::Margin)).error.contains("CNC"));
        QVERIFY(place(order("IDEA", "NSE", OrderType::Market, ProductType::BracketOrder)).error.contains("no bracket"));
        QVERIFY(place(order("IDEA", "NSE", OrderType::StopLoss, ProductType::Intraday)).error.contains("trigger"));
        QVERIFY(place(order("NOSUCH", "NSE", OrderType::Market, ProductType::Delivery)).error.contains("NOSUCH"));
        UnifiedOrder standing = order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 12);
        standing.validity = "GTC";
        QVERIFY(place(standing).error.contains("not GTC"));
        QCOMPARE(server.sent.size(), before);
    }

    void tells_an_ended_session_from_a_refusal_and_a_lost_answer() {
        FakeBrokerServer server;
        list_instruments();
        DhanBroker broker;
        const auto place = [&](const QByteArray& answer, int status) {
            server.answer("/v2/orders", answer, status);
            server.answer("/v2/orders/external/", R"({"errorCode":"DH-906","errorMessage":"No such order"})", 400);
            return broker.place_order(creds_, order("IDEA", "NSE", OrderType::Market, ProductType::Delivery));
        };
        QCOMPARE(
            place(R"({"errorType":"Order_Error","errorCode":"DH-906","errorMessage":"Invalid token quantity"})", 400)
                .error,
            "Invalid token quantity (DH-906)");
        QVERIFY(place(R"({"errorType":"Invalid_IP","errorCode":"DH-911","errorMessage":"Invalid IP"})", 401)
                    .error.startsWith("Dhan takes orders only from"));
        QVERIFY(place(R"({"errorCode":"DH-901","errorMessage":"Expired"})", 401).error.startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(place("{}", 401).error.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(place(R"({"message":"Endpoint request timed out"})", 504).error,
                 "HTTP 504: Endpoint request timed out");
        QVERIFY(place(R"({"errorCode":"DH-909","errorMessage":"No answer"})", 400).error.contains("outcome unknown"));
        QVERIFY(place(R"({"orderStatus":"TRANSIT"})", 200).error.contains("outcome unknown"));
        QVERIFY(place("<html>Busy</html>", 200).error.contains("outcome unknown"));

        // The order got through: it is found by our reference.
        server.answer("/v2/orders", R"({"message":"Endpoint request timed out"})", 504);
        server.answer("/v2/orders/external/fin7f3a9c1e4b2d90817", R"({"orderId":"77","orderStatus":"PENDING"})");
        QCOMPARE(broker.place_order(creds_, order("IDEA", "NSE", OrderType::Market, ProductType::Delivery)).order_id,
                 "77");

        // Rejected at once: the order says why.
        server.answer("/v2/orders", R"({"orderId":"78","orderStatus":"REJECTED"})");
        server.answer("/v2/orders/78", R"({"orderId":"78","orderStatus":"REJECTED",
            "omsErrorDescription":"RMS: insufficient funds"})");
        const auto rejected =
            broker.place_order(creds_, order("IDEA", "NSE", OrderType::Market, ProductType::Delivery));
        QVERIFY(!rejected.success);
        QCOMPARE(rejected.error, "RMS: insufficient funds");
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray stop = R"({"dhanClientId":"1000000132","orderId":"1","exchangeOrderId":"1100000012345678",
            "correlationId":"x","orderStatus":"PENDING","transactionType":"SELL","exchangeSegment":"NSE_EQ",
            "productType":"INTRADAY","orderType":"STOP_LOSS","validity":"DAY","tradingSymbol":"IDEA",
            "securityId":"14366","quantity":100,"disclosedQuantity":40,"price":11.9,"triggerPrice":12.0,
            "afterMarketOrder":false,"legName":"NA","createTime":"2026-11-13 09:15:02","omsErrorCode":"",
            "omsErrorDescription":"CONFIRMED","averageTradedPrice":0,"filledQty":0})";
        server.answer("/v2/orders", "[" + stop + R"(,
            {"orderId":"2","orderStatus":"PART_TRADED","transactionType":"BUY","exchangeSegment":"NSE_FNO",
             "productType":"MARGIN","orderType":"LIMIT","tradingSymbol":"NIFTY-Dec2026-25800-CE","securityId":"42528",
             "quantity":150,"price":101.5,"filledQty":75,"averageTradedPrice":101.45},
            {"orderId":"3","orderStatus":"REJECTED","transactionType":"BUY","exchangeSegment":"NSE_EQ",
             "productType":"CNC","orderType":"MARKET","securityId":"14366","quantity":1,
             "omsErrorDescription":"RMS: insufficient funds"},
            {"orderId":"4","orderStatus":"PENDING","transactionType":"BUY","exchangeSegment":"NSE_EQ",
             "productType":"CNC","orderType":"LIMIT","securityId":"14366","quantity":1,"price":12,
             "afterMarketOrder":true},
            {"orderId":"5","orderStatus":"TRADED","transactionType":"BUY","exchangeSegment":"MCX_COMM",
             "productType":"MARGIN","orderType":"MARKET","securityId":"580377","quantity":1,"filledQty":1},
            {"orderId":"6","orderStatus":"PENDING","transactionType":"BUY","exchangeSegment":"NSE_EQ",
             "productType":"MTF","orderType":"LIMIT","tradingSymbol":"OLDCO","securityId":"999999","quantity":1}])");
        DhanBroker broker;
        const auto orders = broker.get_orders(creds_).data.value();
        QCOMPARE(orders.size(), 6);
        const BrokerOrderInfo& waiting = orders.at(0);
        QCOMPARE(waiting.symbol, "IDEA");
        QCOMPARE(waiting.exchange, "NSE");
        QCOMPARE(waiting.side, "sell");
        QCOMPARE(waiting.order_type, order_type_str(OrderType::StopLossLimit));
        QCOMPARE(waiting.product_type, "MIS");
        QCOMPARE(waiting.status, "trigger_pending");
        QCOMPARE(waiting.price, 11.9);
        QCOMPARE(waiting.trigger_price, 12.0);
        QCOMPARE(waiting.stop_price, 12.0);
        QCOMPARE(waiting.timestamp, "2026-11-13T09:15:02+05:30");
        QVERIFY(waiting.message.isEmpty());
        QCOMPARE(orders.at(1).symbol, "NIFTY29DEC2625800CE");
        QCOMPARE(orders.at(1).exchange, "NFO");
        QCOMPARE(orders.at(1).product_type, "NRML");
        QCOMPARE(orders.at(1).status, "partial");
        QCOMPARE(orders.at(1).filled_qty, 75.0);
        QCOMPARE(orders.at(1).avg_price, 101.45);
        QCOMPARE(orders.at(2).status, "rejected");
        QCOMPARE(orders.at(2).message, "RMS: insufficient funds");
        QCOMPARE(orders.at(3).status, "pending"); // for the next session
        QCOMPARE(orders.at(4).status, "filled");
        QCOMPARE(orders.at(4).symbol, "CRUDEOIL19JAN27FUT");
        QCOMPARE(orders.at(5).status, "open");
        QCOMPARE(orders.at(5).symbol, "OLDCO"); // no longer in the list

        // The stop, triggered by hand: a plain limit order now.
        server.answer("/v2/orders/1", stop);
        const auto changed =
            broker.change_order(creds_, {.now = waiting, .type = OrderType::Limit, .quantity = 90, .price = 11.95});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "1");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"dhanClientId", "1000000132"},
                                                         {"orderId", "1"},
                                                         {"orderType", "LIMIT"},
                                                         {"legName", "NA"},
                                                         {"quantity", 90},
                                                         {"price", 11.95},
                                                         {"disclosedQuantity", 40},
                                                         {"triggerPrice", 0},
                                                         {"validity", "DAY"}}));
        const auto moved = broker.change_order(
            creds_, {.now = waiting, .type = OrderType::StopLoss, .quantity = 100, .stop_price = 11.5});
        QVERIFY(moved.success && !moved.note.isEmpty());
        QCOMPARE(server.sent.last().json().value("orderType").toString(), "STOP_LOSS");
        QCOMPARE(server.sent.last().json().value("price").toDouble(), 11.25);
        server.answer("/v2/orders/1", R"([{"orderId":"1","transactionType":"SELL","legName":"TARGET_LEG"}])");
        QVERIFY(broker.change_order(creds_, {.now = waiting, .quantity = 1, .price = 1}).error.contains("super order"));
        QCOMPARE(server.sent.last().method, "GET");

        server.answer("/v2/orders/1", R"({"orderId":"1","orderStatus":"CANCELLED"})");
        QVERIFY(broker.cancel_order(creds_, "1").success);
        QCOMPARE(server.sent.last().method, "DELETE");

        server.answer("/v2/orders", "[]");
        const auto none = broker.get_orders(creds_);
        QVERIFY(none.success && none.data->isEmpty());
        // An error is no empty book, whatever it looks like.
        server.answer("/v2/orders", R"({"errorCode":"DH-907","errorMessage":"No data present"})", 400);
        QVERIFY(!broker.get_orders(creds_).success);
        server.answer("/v2/orders", "{}");
        QVERIFY(!broker.get_orders(creds_).success);
        server.answer("/v2/orders", "<html>Down for maintenance</html>");
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_fills() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/trades", R"([{"dhanClientId":"1000000132","orderId":"112111182198",
            "exchangeOrderId":"1100000012345678","exchangeTradeId":"50012345","transactionType":"BUY",
            "exchangeSegment":"NSE_EQ","productType":"CNC","orderType":"MARKET","tradingSymbol":"IDEA",
            "customSymbol":"Vodafone Idea","securityId":"14366","tradedQuantity":1,"tradedPrice":12.97,
            "createTime":"2026-11-13 09:15:02","updateTime":"2026-11-13 09:15:03",
            "exchangeTime":"2026-11-13 09:15:03"}])");
        DhanBroker broker;
        const auto fills = broker.get_fills(creds_).data.value();
        QCOMPARE(fills.size(), 1);
        QCOMPARE(fills.first().fill_id, "50012345");
        QCOMPARE(fills.first().order_id, "112111182198");
        QCOMPARE(fills.first().symbol, "IDEA");
        QCOMPARE(fills.first().quantity, 1.0);
        QCOMPARE(fills.first().price, 12.97);
        QCOMPARE(fills.first().timestamp, "2026-11-13T09:15:03+05:30");
    }

    void reads_positions_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/positions", R"([
            {"tradingSymbol":"IDEA","securityId":"14366","positionType":"LONG","exchangeSegment":"NSE_EQ",
             "productType":"INTRADAY","buyAvg":12.97,"buyQty":10,"costPrice":12.97,"sellAvg":0.0,"sellQty":0,
             "netQty":10,"realizedProfit":0.0,"unrealizedProfit":0.3,"multiplier":1,"carryForwardBuyQty":0,
             "carryForwardSellQty":0,"dayBuyQty":10,"dayBuyValue":129.7,"daySellValue":0.0},
            {"tradingSymbol":"NIFTY-Dec2026-25800-CE","securityId":"42528","positionType":"SHORT",
             "exchangeSegment":"NSE_FNO","productType":"MARGIN","buyAvg":100,"buyQty":75,"sellAvg":120,"sellQty":150,
             "netQty":-75,"realizedProfit":1500,"unrealizedProfit":-750,"multiplier":75,"carryForwardBuyQty":0,
             "carryForwardSellQty":150},
            {"tradingSymbol":"CRUDEOIL-19Jan2027-FUT","securityId":"580377","positionType":"LONG",
             "exchangeSegment":"MCX_COMM","productType":"MARGIN","buyAvg":6000,"netQty":2,"realizedProfit":0,
             "unrealizedProfit":2000,"multiplier":100,"carryForwardBuyQty":0,"carryForwardSellQty":0},
            {"securityId":"532822","positionType":"CLOSED","exchangeSegment":"BSE_EQ","productType":"INTRADAY",
             "netQty":0,"realizedProfit":-25.5,"unrealizedProfit":0,"carryForwardBuyQty":0,"carryForwardSellQty":0},
            {"securityId":"13","positionType":"CLOSED","exchangeSegment":"NSE_EQ","productType":"CNC","netQty":0,
             "realizedProfit":0}])");
        DhanBroker broker;
        const auto positions = broker.get_positions(creds_).data.value();
        QCOMPARE(positions.size(), 4); // the last one is flat and made nothing
        QCOMPARE(positions.at(0).symbol, "IDEA");
        QCOMPARE(positions.at(0).product_type, "MIS");
        QCOMPARE(positions.at(0).side, "LONG");
        QCOMPARE(positions.at(0).ltp, 13.0); // what it has made says at which price
        QCOMPARE(positions.at(0).pnl, 0.3);
        QCOMPARE(positions.at(0).day_pnl.value(), 0.3);
        QCOMPARE(positions.at(0).multiplier, 1.0);
        const BrokerPosition& carried = positions.at(1);
        QCOMPARE(carried.symbol, "NIFTY29DEC2625800CE");
        QCOMPARE(carried.quantity, -75.0);
        QCOMPARE(carried.side, "SHORT");
        QCOMPARE(carried.avg_price, 120.0);
        QCOMPARE(carried.ltp, 130.0);
        QCOMPARE(carried.pnl, 750.0);
        QCOMPARE(carried.multiplier, 1.0);
        QVERIFY(!carried.day_pnl);               // Dhan does not say what it made today: not known, not zero
        QCOMPARE(positions.at(2).quantity, 2.0); // lots
        QCOMPARE(positions.at(2).multiplier, 100.0);
        QCOMPARE(positions.at(2).ltp, 6010.0);
        QCOMPARE(positions.at(3).exchange, "BSE");
        QCOMPARE(positions.at(3).quantity, 0.0);
        QCOMPARE(positions.at(3).day_pnl.value(), -25.5);
        server.answer("/v2/positions", R"({"errorCode":"DH-908","errorMessage":"Internal error"})", 500);
        QVERIFY(!broker.get_positions(creds_).success);

        server.answer("/v2/holdings", R"([
            {"exchange":"ALL","tradingSymbol":"IDEA","securityId":"14366","isin":"INE669E01016","totalQty":10,"dpQty":10,
             "t1Qty":0,"mtf_t1_qty":0,"mtf_qty":0,"availableQty":4,"collateralQty":6,"avgCostPrice":12.5,
             "lastTradedPrice":13.0},
            {"exchange":"BSE","tradingSymbol":"IDEA","securityId":"532822","totalQty":0,"mtf_t1_qty":1,"mtf_qty":2,
             "avgCostPrice":10,"lastTradedPrice":0},
            {"exchange":"ALL","tradingSymbol":"IDEA","securityId":"14366","totalQty":2,"avgCostPrice":0,
             "lastTradedPrice":13.0},
            {"exchange":"ALL","tradingSymbol":"ABB","securityId":"13","totalQty":0,"mtf_qty":0}])");
        const auto holdings = broker.get_holdings(creds_).data.value();
        QCOMPARE(holdings.size(), 3);
        QCOMPARE(holdings.at(2).current_value, 26.0);
        QCOMPARE(holdings.at(2).pnl, 0.0); // shares that were given: what they made is not known
        QCOMPARE(holdings.at(0).symbol, "IDEA");
        QCOMPARE(holdings.at(0).exchange, "NSE");
        QCOMPARE(holdings.at(0).quantity, 10.0); // six of them pledged
        QCOMPARE(holdings.at(0).pnl, 5.0);
        QCOMPARE(holdings.at(0).pnl_pct, 4.0);
        QCOMPARE(holdings.at(1).exchange, "BSE");
        QCOMPARE(holdings.at(1).quantity, 3.0);
        QCOMPARE(holdings.at(1).pnl, 0.0);    // without a price
        for (const int status : {400, 500}) { // to have none is an error there
            server.answer("/v2/holdings", R"({"errorType":"HOLDING_ERROR","errorCode":"DH-1111",
                "errorMessage":"No holdings available"})",
                          status);
            const auto none = broker.get_holdings(creds_);
            QVERIFY(none.success && none.data->isEmpty());
        }

        server.answer("/v2/fundlimit", R"({"dhanClientId":"1000000132","availabelBalance":25000.0,"sodLimit":25000.0,
            "collateralAmount":500.0,"receiveableAmount":0.0,"utilizedAmount":12.97,"withdrawableBalance":24987.03})");
        const auto funds = broker.get_funds(creds_).data.value();
        QCOMPARE(funds.available_balance, 25000.0);
        QCOMPARE(funds.used_margin, 12.97);
        QCOMPARE(funds.collateral, 500.0);
        server.answer("/v2/fundlimit", R"({"status":"success"})");
        QVERIFY(!broker.get_funds(creds_).success);
    }

    void quotes_prices_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/marketfeed/quote", R"({"data":{"NSE_EQ":{"14366":{"average_price":12.95,"last_price":12.97,
            "last_trade_time":"13/11/2026 15:29:59","net_change":0.09,"volume":312450000,"oi":0,
            "ohlc":{"open":12.88,"high":13.05,"low":12.84,"close":12.97},
            "depth":{"buy":[{"quantity":125000,"price":12.96,"orders":42},{"quantity":310000,"price":12.95,"orders":88},
            {"quantity":0,"price":0,"orders":0}],"sell":[{"quantity":98000,"price":12.97,"orders":31}]}},
            "13":{"last_price":5000,"last_trade_time":"01/01/1980 00:00:00","net_change":0,"ohlc":{"close":4950}}},
            "IDX_I":{"13":{"last_price":25812.4,"net_change":-100,"ohlc":{"open":25900,"close":25912.4}}},
            "NSE_FNO":{"58992":{"last_price":13.05,"net_change":0.09,"oi":98456250,"ohlc":{"close":12.96}}}},
            "status":"success"})");
        DhanBroker broker;
        const auto quotes =
            broker.get_quotes(creds_, {"IDEA", "NIFTY", "NOSUCH", "ABB", "NFO:IDEA29DEC26FUT", "NSE:IDEA"})
                .data.value();
        QCOMPARE(server.sent.size(), 1);
        QCOMPARE(server.sent.first().json(), (QJsonObject{{"NSE_EQ", QJsonArray{14366, 13, 14366}},
                                                          {"IDX_I", QJsonArray{13}},
                                                          {"NSE_FNO", QJsonArray{58992}}}));
        QCOMPARE(server.sent.first().headers.value("client-id"), "1000000132");
        QCOMPARE(quotes.size(), 5);
        const BrokerQuote& idea = quotes.at(0);
        QCOMPARE(idea.symbol, "IDEA");
        QCOMPARE(idea.ltp, 12.97);
        QCOMPARE(idea.close, 12.88); // the day before, although its "close" is the day's own by now
        QVERIFY(idea.change > 0.0899 && idea.change < 0.0901);
        QCOMPARE(idea.volume, 312450000.0);
        QCOMPARE(idea.bid, 12.96);
        QCOMPARE(idea.ask_size, 98000.0);
        QCOMPARE(idea.timestamp, (seconds("2026-11-13 15:29") + 59) * 1000);
        QCOMPARE(quotes.at(1).symbol, "NIFTY"); // the same number as ABB
        QCOMPARE(quotes.at(1).ltp, 25812.4);
        QCOMPARE(quotes.at(1).close, 25912.4);
        QCOMPARE(quotes.at(2).ltp, 5000.0);
        QCOMPARE(quotes.at(2).close, 4950.0);
        QCOMPARE(quotes.at(2).timestamp, 0);
        QCOMPARE(quotes.at(3).symbol, "NFO:IDEA29DEC26FUT");
        QCOMPARE(quotes.at(3).oi, 98456250);
        QCOMPARE(quotes.at(4).symbol, "NSE:IDEA");

        const auto depth = broker.get_market_depth(creds_, "IDEA", "NSE").data.value();
        QCOMPARE(depth.bids.size(), 2);
        QCOMPARE(depth.bids.at(1).quantity, 310000);
        QCOMPARE(depth.asks.first().orders, 31);
        QCOMPARE(depth.ltp, 12.97);

        // Currencies by themselves: a refusal costs no other price.
        server.sent.clear();
        QCOMPARE(broker.get_quotes(creds_, {"USDINR29DEC26FUT", "IDEA"}).data.value().size(), 1);
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"NSE_CURRENCY", QJsonArray{1026077}}}));

        server.answer("/v2/marketfeed/quote", R"({"status":"failed","data":{"806":"Data APIs not subscribed"}})", 401);
        QVERIFY(
            broker.get_quotes(creds_, {"IDEA"}).error.startsWith("Dhan's prices and charts need")); // not signed out
        server.answer("/v2/marketfeed/quote", R"({"status":"failed","data":{"807":"Access token is expired"}})", 400);
        QCOMPARE(broker.get_quotes(creds_, {"IDEA"}).error, "[TOKEN_EXPIRED] Access token is expired (807)");
    }

    void reads_the_option_chain() {
        FakeBrokerServer server;
        list_instruments();
        const QString strike = R"("%1.000000":{"ce":{"last_price":140.2,"oi":6234500,"previous_close_price":151.3,
            "previous_oi":6000000,"security_id":42528,"top_ask_price":140.3,"top_ask_quantity":750,
            "top_bid_price":140.1,"top_bid_quantity":1125,"volume":112345000},
            "pe":{"last_price":124.8,"security_id":42529}})";
        QStringList strikes;
        for (const char* at : {"24800", "25300", "25800", "26300", "26800"})
            strikes << strike.arg(at);
        const QString chain = R"({"data":{"last_price":25812.4,"oc":{%1}},"status":"success"})";
        server.answer("/v2/optionchain", chain.arg(strikes.join(',')).toUtf8());
        server.answer("/v2/optionchain/expirylist",
                      R"({"data":["2020-01-01","2099-12-29","2099-12-22"],"status":"success"})");
        DhanBroker broker;
        const auto three = broker.get_option_chain(creds_, "NIFTY", "NFO", "29-DEC-26", 3);
        QVERIFY2(three.success, qPrintable(three.error));
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"UnderlyingScrip", 13}, {"UnderlyingSeg", "IDX_I"}, {"Expiry", "2026-12-29"}}));
        QCOMPARE(three.data->size(), 3); // around the index
        QCOMPARE(three.data->first().strike_price, 25300.0);
        const OptionChainEntry& middle = three.data->at(1);
        QCOMPARE(middle.strike_price, 25800.0);
        QCOMPARE(middle.ce_symbol, "NIFTY29DEC2625800CE"); // by its number: one can trade it
        QCOMPARE(middle.pe_symbol, "NIFTY29DEC2625800PE");
        QCOMPARE(middle.ce_quote.symbol, "NIFTY29DEC2625800CE");
        QCOMPARE(middle.ce_quote.ltp, 140.2);
        QCOMPARE(middle.ce_quote.close, 151.3);
        QCOMPARE(middle.ce_quote.bid_size, 1125.0);
        QCOMPARE(middle.ce_quote.oi, 6234500);
        QVERIFY(middle.ce_quote.oi_change_pct > 3.9 && middle.ce_quote.oi_change_pct < 3.92);

        // Without a date, the next expiry; a share by its number at the exchange
        QVERIFY(broker.get_option_chain(creds_, "IDEA", {}, {}).success);
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"UnderlyingScrip", 14366}, {"UnderlyingSeg", "NSE_EQ"}, {"Expiry", "2099-12-22"}}));
        const qsizetype before = server.sent.size();
        QVERIFY(broker.get_option_chain(creds_, "NOSUCH", "NFO", "2026-12-29").error.contains("NOSUCH"));
        QVERIFY(broker.get_option_chain(creds_, "NIFTY29DEC2625800CE", "NFO", "2026-12-29").error.contains("contract"));
        QVERIFY(broker.get_option_chain(creds_, "CRUDEOIL", "MCX", "2027-01-14").error.contains("none of commodities"));
        QCOMPARE(server.sent.size(), before);
        server.answer("/v2/optionchain", R"({"data":{"last_price":0,"oc":{}},"status":"success"})");
        QVERIFY(!broker.get_option_chain(creds_, "SENSEX", "BFO", "2026-12-24").success);
        QCOMPARE(server.sent.last().json().value("UnderlyingScrip").toInt(), 51);
    }

    void reads_price_history() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/charts/intraday", bars({"2026-12-24 09:15", "2026-12-24 09:20"}, 100, 103, 99, 104));
        server.answer("/v2/charts/historical", bars({"2026-12-23 00:00", "2026-12-24 00:00"}, 100, 103, 99, 101));
        DhanBroker broker;
        const auto history = [&](const char* symbol, const char* size, const char* from = "2026-12-23",
                                 const char* to = "2026-12-24") {
            return broker.get_history(creds_, symbol, size, from, to);
        };
        const auto five = history("NFO:IDEA29DEC26FUT", "5m");
        QVERIFY2(five.success, qPrintable(five.error));
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"securityId", "58992"},
                                                         {"exchangeSegment", "NSE_FNO"},
                                                         {"instrument", "FUTSTK"},
                                                         {"expiryCode", 0},
                                                         {"oi", true},
                                                         {"interval", "5"},
                                                         {"fromDate", "2026-12-23"},
                                                         {"toDate", "2026-12-25"}})); // not included
        QCOMPARE(five.data->size(), 2);
        QCOMPARE(five.data->first().timestamp, seconds("2026-12-24 09:15") * 1000);
        QCOMPARE(five.data->first().high, 104.0); // it closed above the range it gives
        QCOMPARE(five.data->first().oi, 500.0);
        const auto ten = history("IDEA", "10").data.value(); // made of two of five minutes
        QCOMPARE(server.sent.last().json().value("interval").toString(), "5");
        QCOMPARE(ten.size(), 1);
        QCOMPARE(ten.first().volume, 20.0);

        const auto days = history("NSE:ABB:13", "D").data.value();
        QCOMPARE(days.size(), 2);
        QVERIFY(server.sent.last().url.endsWith("/v2/charts/historical"));
        QCOMPARE(server.sent.last().json().value("exchangeSegment").toString(), "NSE_EQ");
        QCOMPARE(server.sent.last().json().value("instrument").toString(), "EQUITY");
        QVERIFY(history("NIFTY", "1D").success);
        QCOMPARE(server.sent.last().json().value("exchangeSegment").toString(), "IDX_I");
        QCOMPARE(server.sent.last().json().value("instrument").toString(), "INDEX");
        const auto kind = [&](const char* symbol) {
            history(symbol, "D");
            return server.sent.last().json().value("instrument").toString();
        };
        QCOMPARE(kind("NIFTY29DEC2625800CE"), "OPTIDX");
        QCOMPARE(kind("CRUDEOIL19JAN27FUT"), "FUTCOM");
        QCOMPARE(kind("MCXBULLDEX28JAN27FUT"), "FUTIDX");
        QCOMPARE(kind("USDINR29DEC26FUT"), "FUTCUR");

        // Minutes in pieces of 90 days
        server.sent.clear();
        QVERIFY(history("IDEA", "1", "2026-07-01", "2026-12-24").success);
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent.first().json().value("toDate").toString(), "2026-09-28");
        QCOMPARE(server.sent.last().json().value("fromDate").toString(), "2026-09-28");

        // The empty bar it adds to an index after the close is none.
        server.answer("/v2/charts/intraday", bars({"2026-12-24 15:15", "2026-12-24 16:00"}, 100, 100, 100, 100));
        QCOMPARE(history("NIFTY", "15").data.value().size(), 1);
        QCOMPARE(history("IDEA", "15").data.value().size(), 2);

        QCOMPARE(history("IDEA", "7x").error, "Dhan has no \"7x\" bars.");
        server.answer("/v2/charts/intraday", R"({"errorCode":"DH-907","errorMessage":"No data present"})", 400);
        QCOMPARE(history("IDEA", "5").error, "No data present (DH-907)");
        server.answer("/v2/charts/intraday", R"({"errorCode":"DH-905","errorMessage":"Bad request"})", 400);
        QCOMPARE(history("IDEA", "5").error, "Bad request (DH-905)");
    }

    void adds_the_day_that_is_still_running() {
        FakeBrokerServer server;
        list_instruments();
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const QString yesterday = today.addDays(-1).toString(Qt::ISODate), now = today.toString(Qt::ISODate);
        server.answer("/v2/charts/historical", bars({yesterday + " 00:00"}, 100, 103, 99, 101));
        server.answer("/v2/charts/intraday", bars({now + " 09:15", now + " 10:15"}, 102, 105, 101, 104));
        DhanBroker broker;
        const auto days = broker.get_history(creds_, "IDEA", "D", yesterday, now).data.value();
        QCOMPARE(days.size(), 2);
        QCOMPARE(days.last().timestamp, seconds(now + " 00:00") * 1000);
        QCOMPARE(days.last().close, 104.0);
        QCOMPARE(days.last().volume, 20.0);
        server.answer("/v2/charts/historical", bars({yesterday + " 00:00", now + " 00:00"}, 100, 103, 99, 101));
        QCOMPARE(broker.get_history(creds_, "IDEA", "D", yesterday, now).data.value().last().close, 101.0);
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/margincalculator", R"({"totalMargin":967.5,"spanMargin":0.0,"exposureMargin":0.0,
            "availableBalance":25000.0,"variableMargin":967.5,"insufficientBalance":0.0,"brokerage":0.0,
            "leverage":"1.00"})");
        DhanBroker broker;
        const auto shares = order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 12.9);
        const auto margin = broker.get_order_margins(creds_, shares);
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 967.5);
        QCOMPARE(margin.data->leverage, 1.0);
        QCOMPARE(server.sent.last().json().value("securityId").toString(), "14366");
        QCOMPARE(server.sent.last().json().value("dhanClientId").toString(), "1000000132");

        server.answer("/v2/margincalculator/multi",
                      R"({"clientId":"1000000132","totalMargin":90000.5,"spanMargin":80000,
            "exposure":10000.5,"equityMargin":0.0,"foMargin":90000.5,"commodity":0.0,"currency":0.0})");
        const auto call = order("NIFTY29DEC2625800CE", "NFO", OrderType::Limit, ProductType::Margin, 140);
        QCOMPARE(broker.get_basket_margins(creds_, {call, shares}).data.value().final_margin, 90000.5);
        QCOMPARE(server.sent.last().json().value("scripList").toArray().size(), 2);
        QVERIFY(!broker.get_basket_margins(creds_, {order("NOSUCH", "NSE", OrderType::Limit, ProductType::Delivery, 1)})
                     .success);
    }

    void keeps_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/forever/orders", R"({"orderId":"5132208051112","orderStatus":"PENDING"})");
        DhanBroker broker;
        QVERIFY(broker.profile().trigger_orders && broker.profile().trigger_orders_oco);
        QVERIFY(!broker.profile().trigger_orders_intraday);

        GttOrder single;
        single.symbol = "IDEA";
        single.exchange = "NSE";
        single.triggers = {leg(12, 11.9)};
        QCOMPARE(broker.gtt_place(creds_, single).gtt_id, "5132208051112");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"dhanClientId", "1000000132"},
                                                         {"orderFlag", "SINGLE"},
                                                         {"transactionType", "SELL"},
                                                         {"exchangeSegment", "NSE_EQ"},
                                                         {"productType", "CNC"},
                                                         {"orderType", "LIMIT"},
                                                         {"validity", "DAY"},
                                                         {"securityId", "14366"},
                                                         {"quantity", 10},
                                                         {"disclosedQuantity", 0},
                                                         {"price", 11.9},
                                                         {"triggerPrice", 12}}));
        GttOrder pair = single;
        pair.type = GttOrderType::OCO;
        pair.triggers = {leg(12, 11.9), leg(15, 14.95)}; // the stop, then the target; Dhan wants the target first
        QVERIFY(broker.gtt_place(creds_, pair).success);
        const QJsonObject sent = server.sent.last().json();
        QCOMPARE(sent.value("orderFlag").toString(), "OCO");
        QCOMPARE(sent.value("triggerPrice").toDouble(), 15.0);
        QCOMPARE(sent.value("price").toDouble(), 14.95);
        QCOMPARE(sent.value("triggerPrice1").toDouble(), 12.0);
        QCOMPARE(sent.value("price1").toDouble(), 11.9);
        QCOMPARE(sent.value("quantity1").toInt(), 10);

        // What it does not have, or what is not clear, is not sent.
        const qsizetype before = server.sent.size();
        pair.triggers = {leg(15, 15.1, ProductType::Delivery, OrderSide::Buy),
                         leg(12, 12.1, ProductType::Delivery, OrderSide::Buy)};
        QVERIFY(broker.gtt_place(creds_, pair).error.contains("selling only"));
        single.triggers = {leg(12, 11.9, ProductType::Intraday)};
        QVERIFY(broker.gtt_place(creds_, single).error.contains("MIS"));
        QCOMPARE(server.sent.size(), before);

        server.answer("/v2/forever/orders", R"([
            {"dhanClientId":"1000000132","orderId":"1","orderStatus":"CONFIRM","transactionType":"SELL",
             "exchangeSegment":"NSE_EQ","productType":"CNC","orderType":"SINGLE","tradingSymbol":"IDEA",
             "securityId":"14366","quantity":10,"price":11.9,"triggerPrice":12,"legName":"ENTRY_LEG",
             "createTime":"2026-08-05 12:41:19","updateTime":null},
            {"orderId":"2","orderStatus":"CONFIRM","transactionType":"SELL","exchangeSegment":"NSE_FNO",
             "productType":"MARGIN","orderType":"OCO","securityId":"42528","quantity":75,"price":199,"triggerPrice":200,
             "legName":"TARGET_LEG"},
            {"orderId":"2","orderStatus":"CONFIRM","transactionType":"SELL","exchangeSegment":"NSE_FNO",
             "productType":"MARGIN","orderType":"OCO","securityId":"42528","quantity":75,"price":79,"triggerPrice":80,
             "legName":"STOP_LOSS_LEG"},
            {"orderId":"3","orderStatus":"TRADED","transactionType":"SELL","exchangeSegment":"NSE_EQ",
             "productType":"MTF","orderType":"SINGLE","securityId":"14366","quantity":1,"price":1,"triggerPrice":1}])");
        const auto list = broker.gtt_list(creds_).data.value();
        QCOMPARE(list.size(), 3);
        QCOMPARE(list.at(0).symbol, "IDEA");
        QCOMPARE(list.at(0).status, "active");
        QCOMPARE(list.at(0).type, GttOrderType::Single);
        QCOMPARE(list.at(0).created_at, "2026-08-05T12:41:19+05:30");
        QCOMPARE(list.at(1).gtt_id, "2");
        QCOMPARE(list.at(1).symbol, "NIFTY29DEC2625800CE");
        QCOMPARE(list.at(1).type, GttOrderType::OCO);
        QCOMPARE(list.at(1).triggers.at(0).trigger_price, 80.0); // the stop first
        QCOMPARE(list.at(1).triggers.at(1).limit_price, 199.0);
        QCOMPARE(list.at(1).triggers.at(0).product, ProductType::Margin);
        QCOMPARE(list.at(2).status, "triggered");
        QVERIFY(broker.gtt_get(creds_, "77").error.contains("no trigger order 77"));

        // One call for each leg that is to change
        server.answer("/v2/forever/orders/2", R"({"orderId":"2","orderStatus":"PENDING"})");
        server.sent.clear();
        GttOrder moved = list.at(1);
        moved.triggers[0].trigger_price = 85;
        const auto changed = broker.gtt_modify(creds_, "2", moved);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "2");
        QCOMPARE(server.sent.size(), 2); // the list, then the stop
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json().value("legName").toString(), "STOP_LOSS_LEG");
        QCOMPARE(server.sent.last().json().value("triggerPrice").toDouble(), 85.0);
        QCOMPARE(server.sent.last().json().value("price").toDouble(), 79.0);
        QCOMPARE(server.sent.last().json().value("orderFlag").toString(), "OCO");
        moved.triggers[1].quantity = 150;
        moved.triggers[0].product = moved.triggers[1].product = ProductType::Intraday;
        QVERIFY(!broker.gtt_modify(creds_, "2", moved).success);

        server.answer("/v2/forever/orders/1", R"({"orderId":"1","orderStatus":"CANCELLED"})");
        QVERIFY(broker.gtt_cancel(creds_, "1").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        server.answer("/v2/forever/orders", R"({"errorCode":"DH-908","errorMessage":"Internal error"})", 500);
        QVERIFY(!broker.gtt_list(creds_).success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerDhan)
#include "tst_broker_dhan.moc"

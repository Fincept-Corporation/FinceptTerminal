// The Angel One adapter against answers from https://smartapi.angelone.in/docs, and BrokerBars.h.

#include "BrokerTestKit.h"
#include "trading/brokers/angelone/AngelOneBroker.h"
#include "trading/brokers/angelone/BrokerBars.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerAngelOne : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{
        .broker_id = "angelone", .api_key = "KEY", .api_secret = "1234", .access_token = "JWT", .user_id = "A123456"};

    static void list_instruments() {
        add_listing("SBIN", "NSE", "SBIN-EQ", "NSE", 3045);
        add_listing("RELIANCE", "NSE", "RELIANCE-EQ", "NSE", 2885);
        add_listing("LIQUIDBEES", "NSE", "LIQUIDBEES-EQ", "NSE", 11006);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 99926000, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY29DEC2626000CE", "NFO", 58662, InstrumentType::CE);
        add_listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL19JAN27FUT", "MCX", 580377, InstrumentType::FUT);
        add_listing("USDINR29JAN27FUT", "CDS", "USDINR27JANFUT", "CDS", 1018, InstrumentType::FUT).tick_size = 0.0025;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double price = 0,
                              double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.quantity = 5;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d9081"; // 19 characters, all it takes
        return o;
    }

  private slots:
    void signs_in_with_a_one_time_code() {
        FakeBrokerServer server;
        server.answer("loginByPassword", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{
            "jwtToken":"head.eyJleHAiOjk5OTk5OTk5OTl9.sig","refreshToken":"REFRESH","feedToken":"FEED"}})");
        AngelOneBroker broker;
        const auto session =
            broker.exchange_token("KEY", "1234", R"({"client_code":"A123456","totp_secret":"JBSWY3DPEHPK3PXP"})");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "head.eyJleHAiOjk5OTk5OTk5OTl9.sig");
        QCOMPARE(session.user_id, "A123456");
        const QJsonObject extra = QJsonDocument::fromJson(session.additional_data.toUtf8()).object();
        QCOMPARE(extra.value("feed_token").toString(), "FEED");
        QCOMPARE(extra.value("totp_secret").toString(), "JBSWY3DPEHPK3PXP");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(0, 0)); // not the year 2286

        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.headers.value("X-PrivateKey"), "KEY");
        QCOMPARE(sent.json().value("clientcode").toString(), "A123456");
        QCOMPARE(sent.json().value("password").toString(), "1234");
        QCOMPARE(sent.json().value("totp").toString().size(), 6);

        // The stored secret signs in again.
        BrokerCredentials old = creds_;
        old.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(old).success);

        server.answer("loginByPassword",
                      R"({"status":false,"message":"Invalid totp","errorcode":"AB1050","data":null})");
        QCOMPARE(broker.refresh_session(old).error, "Invalid totp (AB1050)");
        QVERIFY(!broker.exchange_token("KEY", "1234", {}).success);
        QVERIFY(broker.supports_silent_refresh());
    }

    void sends_every_kind_of_order_as_angel_names_it() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("placeOrder", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"script":"SBIN-EQ",
            "orderid":"200910000000111","uniqueorderid":"34reqfachdfih"}})");
        AngelOneBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().json() : QJsonObject{{"error", answer.error}};
        };

        const auto placed = broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "200910000000111");
        const QJsonObject market = server.sent.last().json();
        QCOMPARE(market.value("tradingsymbol").toString(), "SBIN-EQ");
        QCOMPARE(market.value("symboltoken").toString(), "3045");
        QCOMPARE(market.value("exchange").toString(), "NSE");
        QCOMPARE(market.value("transactiontype").toString(), "BUY");
        QCOMPARE(market.value("variety").toString(), "NORMAL");
        QCOMPARE(market.value("ordertype").toString(), "MARKET");
        QCOMPARE(market.value("producttype").toString(), "INTRADAY");
        QCOMPARE(market.value("duration").toString(), "DAY");
        QCOMPARE(market.value("price").toString(), "0");
        QCOMPARE(market.value("triggerprice").toString(), "0");
        QCOMPARE(market.value("quantity").toString(), "5");
        QCOMPARE(market.value("ordertag").toString(), "fin7f3a9c1e4b2d9081");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer JWT");

        UnifiedOrder o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 101.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("variety").toString(), "STOPLOSS");
        QCOMPARE(stop_limit.value("ordertype").toString(), "STOPLOSS_LIMIT");
        QCOMPARE(stop_limit.value("price").toString(), "101.50");
        QCOMPARE(stop_limit.value("triggerprice").toString(), "100.25");
        QCOMPARE(stop_limit.value("producttype").toString(), "CARRYFORWARD");
        QCOMPARE(stop_limit.value("transactiontype").toString(), "SELL");

        o = order("RELIANCE", "NSE", OrderType::StopLoss, 0, 1190);
        o.product_type = ProductType::MTF;
        const QJsonObject stop_market = sent(o);
        QCOMPARE(stop_market.value("ordertype").toString(), "STOPLOSS_MARKET");
        QCOMPARE(stop_market.value("price").toString(), "0");
        QCOMPARE(stop_market.value("triggerprice").toString(), "1190.00");
        QCOMPARE(stop_market.value("producttype").toString(), "MARGIN");

        o = order("USDINR29JAN27FUT", "CDS", OrderType::Limit, 91.2575);
        o.validity = "IOC";
        const QJsonObject currency = sent(o);
        QCOMPARE(currency.value("price").toString(), "91.2575");
        QCOMPARE(currency.value("duration").toString(), "IOC");
        QCOMPARE(currency.value("tradingsymbol").toString(), "USDINR27JANFUT");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        QVERIFY(sent(order("NOSUCH", "NSE", OrderType::Market)).value("error").toString().contains("NOSUCH on NSE"));
        QVERIFY(sent(order("NIFTY", "NSE", OrderType::Market)).value("error").toString().contains("index"));
        o = order("SBIN", "NSE", OrderType::Limit, 800);
        o.product_type = ProductType::BracketOrder;
        QVERIFY(sent(o).contains("error"));
        o.product_type = ProductType::Delivery;
        o.validity = "GTC";
        QVERIFY(sent(o).value("error").toString().contains("GTC"));
        o = order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, 5200);
        o.validity = "IOC";
        QVERIFY(sent(o).contains("error"));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, (QStringList{"DAY", "IOC"})); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
        o = order("SBIN", "NSE", OrderType::Limit, 800);
        o.amo = true; // in the session it would trade at once
        QCOMPARE(sent(o).contains("error"), broker_prices_move("NSE", QDateTime::currentDateTimeUtc()));
    }

    void tells_a_refused_order_from_an_ended_session() {
        FakeBrokerServer server;
        list_instruments();
        AngelOneBroker broker;
        const auto error = [&](const QByteArray& body, int status) {
            server.answer("placeOrder", body, status);
            return broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market)).error;
        };
        QCOMPARE(error(R"({"status":false,"message":"Invalid Product Type","errorcode":"AB1012","data":null})", 200),
                 "Invalid Product Type (AB1012)");
        QCOMPARE(error(R"({"success":false,"message":"Invalid Token","errorCode":"AG8001","data":""})", 200),
                 "[TOKEN_EXPIRED] Invalid Token (AG8001)");
        // An address that is not registered, answered like an ended session.
        const QString address =
            error(R"({"success":false,"message":"Access denied: unregistered IP","errorCode":"AG7002"})", 403);
        QCOMPARE(address, "Access denied: unregistered IP (AG7002)");
        const qsizetype before = server.sent.size();
        QVERIFY(error("Access denied because of exceeding access rate", 403).contains("too many requests"));
        QCOMPARE(server.sent.size(), before + 2); // asked once more
    }

    void looks_for_an_order_nobody_answered() {
        FakeBrokerServer server;
        list_instruments();
        QByteArray orders = R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            {"orderid":"1","ordertag":"other"},{"orderid":"2","ordertag":"fin7f3a9c1e4b2d9081"}]})";
        BrokerHttp::instance().set_request_handler(
            [&](const QString&, const QString& url, const QByteArray&, const QString&, const QMap<QString, QString>&) {
                BrokerHttpResponse r;
                if (url.contains("placeOrder")) {
                    r.error = "Request timed out after 8000 ms — outcome unknown, the request may have been accepted";
                    return r;
                }
                r.status_code = 200;
                r.success = true;
                r.json = QJsonDocument::fromJson(orders).object();
                return r;
            });
        AngelOneBroker broker;
        const auto found = broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market));
        QVERIFY(found.success);
        QCOMPARE(found.order_id, "2");
        orders = R"({"status":true,"message":"SUCCESS","errorcode":"","data":null})";
        const auto lost = broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market));
        QVERIFY(!lost.success);
        QVERIFY(lost.error.contains("outcome unknown"));
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getOrderBook", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            {"variety":"NORMAL","ordertype":"LIMIT","producttype":"INTRADAY","duration":"DAY","price":"194.00",
             "triggerprice":"0","quantity":"1","tradingsymbol":"SBIN-EQ","transactiontype":"BUY","exchange":"NSE",
             "symboltoken":null,"averageprice":"0","filledshares":"0","unfilledshares":"1","orderid":"201020000000080",
             "text":"","status":"cancelled","orderstatus":"cancelled","updatetime":"20-Oct-2020 13:10:59",
             "exchangeorderid":"1100000000048358"},
            {"variety":"STOPLOSS","ordertype":"STOPLOSS_LIMIT","producttype":"CARRYFORWARD","price":101.5,
             "triggerprice":100.25,"quantity":"65","tradingsymbol":"NIFTY29DEC2626000CE","transactiontype":"SELL",
             "exchange":"NFO","symboltoken":"58662","averageprice":0.0,"filledshares":"0","orderid":"2",
             "status":"trigger pending","updatetime":"28-Dec-2026 10:00:00","text":""},
            {"variety":"NORMAL","ordertype":"MARKET","producttype":"DELIVERY","price":0.0,"triggerprice":0.0,
             "quantity":"1000","tradingsymbol":"SBIN-EQ","transactiontype":"BUY","exchange":"NSE","symboltoken":"3045",
             "averageprice":584.7,"filledshares":"74","orderid":"3","status":"open"},
            {"tradingsymbol":"SBIN-EQ","exchange":"NSE","quantity":"1","filledshares":"1","orderid":"4","status":"complete"},
            {"tradingsymbol":"SBIN-EQ","exchange":"NSE","quantity":"1","filledshares":"0","orderid":"5",
             "status":"after market order req received"},
            {"tradingsymbol":"SBIN-EQ","exchange":"NSE","quantity":"1","filledshares":"0","orderid":"6",
             "status":"cancelled after market order"},
            {"tradingsymbol":"SBIN-EQ","exchange":"NSE","quantity":"1","filledshares":"0","orderid":"7",
             "status":"rejected","text":"Insufficient Funds"}]})");
        AngelOneBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY(orders.success);
        QCOMPARE(orders.data->size(), 7);
        const BrokerOrderInfo limit = orders.data->at(0);
        QCOMPARE(limit.symbol, "SBIN"); // by its name: this row has no number
        QCOMPARE(limit.exchange_order_id, "1100000000048358");
        QCOMPARE(limit.side, "buy");
        QCOMPARE(limit.order_type, "limit");
        QCOMPARE(limit.price, 194.0);
        QCOMPARE(limit.status, "cancelled");
        QCOMPARE(limit.timestamp, "2020-10-20T13:10:59+05:30");
        const BrokerOrderInfo stop = orders.data->at(1);
        QCOMPARE(stop.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(stop.exchange, "NFO");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.trigger_price, 100.25);
        QCOMPARE(stop.stop_price, 100.25);
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(orders.data->at(2).status, "partial");
        QCOMPARE(orders.data->at(2).avg_price, 584.7);
        QCOMPARE(orders.data->at(3).status, "filled");
        QCOMPARE(orders.data->at(4).status, "pending");
        QCOMPARE(orders.data->at(5).status, "cancelled");
        QCOMPARE(orders.data->at(6).status, "rejected");
        QCOMPARE(orders.data->at(6).message, "Insufficient Funds");

        // A change and a cancellation name the variety the order was placed under.
        server.answer("modifyOrder", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"orderid":"2"}})");
        OrderChange change{stop, OrderType::StopLossLimit, 130, 99, 98.5};
        const auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "2");
        const QJsonObject sent = server.sent.last().json();
        QCOMPARE(sent.value("variety").toString(), "STOPLOSS");
        QCOMPARE(sent.value("orderid").toString(), "2");
        QCOMPARE(sent.value("ordertype").toString(), "STOPLOSS_LIMIT");
        QCOMPARE(sent.value("producttype").toString(), "CARRYFORWARD");
        QCOMPARE(sent.value("quantity").toString(), "130");
        QCOMPARE(sent.value("price").toString(), "99.00");
        QCOMPARE(sent.value("triggerprice").toString(), "98.50");
        QCOMPARE(sent.value("symboltoken").toString(), "58662");
        QVERIFY(!broker.change_order(creds_, {orders.data->at(2), OrderType::Limit, 1000, 580, 0}).success);
        QCOMPARE(server.sent.size(), 2); // one partly filled is left alone

        server.answer("cancelOrder", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"orderid":"2"}})");
        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().json().value("variety").toString(), "STOPLOSS");
        QCOMPARE(server.sent.size(), 3); // the book was not read again

        // A stop becomes a plain order when its target is reached: it counts when the book says so.
        change = {stop, OrderType::Limit, 65, 140, 0};
        QVERIFY(broker.change_order(creds_, change).error.contains("left this order as it was"));
        QCOMPARE(server.sent.at(3).json().value("ordertype").toString(), "LIMIT");
        QCOMPARE(server.sent.at(3).json().value("price").toString(), "140.00");
        QCOMPARE(server.sent.at(3).json().value("triggerprice").toString(), "0");
        server.answer("getOrderBook", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            {"orderid":"2","variety":"STOPLOSS","ordertype":"LIMIT","status":"open"}]})");
        QVERIFY(broker.change_order(creds_, change).success);

        server.answer("getOrderBook", R"({"status":true,"message":"SUCCESS","errorcode":"","data":null})");
        QCOMPARE(broker.get_orders(creds_).data->size(), 0);
        server.answer("getOrderBook",
                      R"({"status":false,"message":"Internal Error","errorcode":"AB2001","data":null})");
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_todays_trades() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getTradeBook", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[{"exchange":"NSE",
            "producttype":"DELIVERY","tradingsymbol":"SBIN-EQ","instrumenttype":"","symbolgroup":"EQ","strikeprice":"-1",
            "marketlot":"1","precision":"2","multiplier":"-1","tradevalue":"350.00","transactiontype":"SELL",
            "fillprice":"175.00","fillsize":"2","orderid":"201020000000095","fillid":"50005750","filltime":"13:27:53"}]})");
        AngelOneBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY(fills.success);
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.symbol, "SBIN");
        QCOMPARE(fill.side, OrderSide::Sell);
        QCOMPARE(fill.quantity, 2.0);
        QCOMPARE(fill.price, 175.0);
        QCOMPARE(fill.fill_id, "50005750");
        QCOMPARE(fill.order_id, "201020000000095");
        QVERIFY(fill.timestamp.endsWith("T13:27:53+05:30"));
        QCOMPARE(QDateTime::fromString(fill.timestamp, Qt::ISODate).toTimeZone(ist_zone()).date(),
                 QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date());
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getPosition", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            {"symboltoken":"11006","exchange":"NSE","producttype":"DELIVERY","tradingsymbol":"LIQUIDBEES-EQ",
             "cfbuyqty":"0","cfsellqty":"0","buyavgprice":"1000.00","sellavgprice":"0.00","avgnetprice":"1000.00",
             "netqty":"1","buyqty":"1","sellqty":"0","buyamount":"1000.00","sellamount":"0.00","pnl":"-0.01",
             "realised":"-0.00","unrealised":"-0.01","ltp":"999.99","close":"999.99"},
            {"symboltoken":"58662","exchange":"NFO","producttype":"CARRYFORWARD","tradingsymbol":"NIFTY29DEC2626000CE",
             "cfbuyqty":"0","cfsellqty":"130","avgnetprice":"120.00","netqty":"-65","buyqty":"65","sellqty":"0",
             "buyamount":"6500.00","sellamount":"0.00","pnl":"2275.00","ltp":"105.00","close":"110.00"},
            {"symboltoken":"3045","exchange":"NSE","producttype":"INTRADAY","tradingsymbol":"SBIN-EQ","cfbuyqty":"0",
             "cfsellqty":"0","netqty":"0","avgnetprice":"0.00","pnl":"-350.50","ltp":"800.00","close":"805.00"},
            {"symboltoken":"2885","exchange":"NSE","producttype":"INTRADAY","tradingsymbol":"RELIANCE-EQ",
             "netqty":"0","pnl":"0.00"},
            {"symboltoken":"580377","exchange":"MCX","producttype":"CARRYFORWARD","tradingsymbol":"CRUDEOIL19JAN27FUT",
             "cfbuyqty":"100","cfsellqty":"0","netqty":"100","avgnetprice":"5000.00","pnl":"3000.00","ltp":"5030.00",
             "close":"5010.00","buyamount":"0.00","sellamount":"0.00"}]})");
        AngelOneBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY(positions.success);
        QCOMPARE(positions.data->size(), 4); // without the one that is flat and made nothing
        const BrokerPosition bought = positions.data->at(0);
        QCOMPARE(bought.symbol, "LIQUIDBEES");
        QCOMPARE(bought.side, "LONG");
        QCOMPARE(bought.avg_price, 1000.0);
        QCOMPARE(bought.ltp, 999.99);
        QCOMPARE(bought.pnl, -0.01);
        QCOMPARE(bought.day_pnl.value(), -0.01);
        QCOMPARE(bought.multiplier, 1.0);
        const BrokerPosition carried = positions.data->at(1);
        QCOMPARE(carried.quantity, -65.0);
        QCOMPARE(carried.side, "SHORT");
        QCOMPARE(carried.pnl, 2275.0);
        QCOMPARE(carried.pnl_pct, 12.5);
        QCOMPARE(carried.day_pnl.value(), 65 * (110.0 - 100) + 65 * (110.0 - 105)); // one lot bought back at 100
        QCOMPARE(broker.closing_order(carried).product_type, ProductType::Margin);
        const BrokerPosition closed = positions.data->at(2);
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.day_pnl.value(), -350.5);
        QVERIFY(!positions.data->at(3).day_pnl); // a barrel is not a unit of quantity everywhere on MCX
        QCOMPARE(positions.data->at(3).multiplier, 0.0);
        server.answer("getPosition", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            {"symboltoken":"3045","exchange":"NSE","producttype":"INTRADAY","tradingsymbol":"SBIN-EQ","cfbuyqty":"0",
             "cfsellqty":"0","netqty":"5","avgnetprice":"800.00","pnl":"0.00","ltp":"0.00"}]})");
        QVERIFY(!broker.get_positions(creds_).data.value().first().day_pnl); // without a price: not known, not zero

        server.answer("getPosition",
                      R"({"status":false,"message":"Position not found","errorcode":"AB1016","data":null})");
        QVERIFY(broker.get_positions(creds_).success);
        server.answer("getPosition", R"({"status":false,"message":"Token Expired","errorcode":"AG8002","data":null})");
        const auto over = broker.get_positions(creds_);
        QVERIFY(!over.success && over.error.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(broker.product_from_wire("MARGIN"), ProductType::MTF);
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getAllHolding", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"holdings":[
            {"tradingsymbol":"SBIN-EQ","exchange":"NSE","isin":"INE062A01020","t1quantity":0,"realisedquantity":8,
             "quantity":8,"product":"DELIVERY","averageprice":573.1,"ltp":579.05,"symboltoken":"3045","close":570.5,
             "profitandloss":48,"pnlpercentage":1.04},{"tradingsymbol":"SBIN-EQ","exchange":"NSE","quantity":2,
             "product":"DELIVERY","averageprice":0,"ltp":579.05,"symboltoken":"3045"}],"totalholding":{"totalholdingvalue":5294}}})");
        AngelOneBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY(holdings.success);
        const BrokerHolding h = holdings.data->first();
        QCOMPARE(h.symbol, "SBIN");
        QCOMPARE(h.quantity, 8.0);
        QCOMPARE(h.prev_close, 570.5);
        QCOMPARE(h.pnl, 8 * 579.05 - 8 * 573.1); // to the paisa, unlike "profitandloss"
        QCOMPARE(holdings.data->last().current_value, 2 * 579.05);
        QCOMPARE(holdings.data->last().pnl, 0.0); // shares that were given: what they made is not known
        server.answer(
            "getAllHolding",
            R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"holdings":null,"totalholding":null}})");
        QCOMPARE(broker.get_holdings(creds_).data->size(), 0);

        server.answer("getRMS", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"net":"2198702.25",
            "availablecash":"2198702.2500","collateral":"156600.22","m2mrealized":"0","utiliseddebits":"1697.17",
            "utilisedspan":"1200","utilisedoptionpremium":"497.17","utilisedexposure":"0"}})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY(funds.success);
        QCOMPARE(funds.data->available_balance, 2198702.25);
        QCOMPARE(funds.data->used_margin, 1697.17); // its parts are not added again
        QCOMPARE(funds.data->collateral, 156600.22);
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("market/v1/quote", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"fetched":[
            {"exchange":"NSE","tradingSymbol":"SBIN-EQ","symbolToken":"3045","ltp":568.2,"open":567.4,"high":569.35,
             "low":566.1,"close":567.4,"lastTradeQty":1,"exchFeedTime":"21-Jun-2023 10:46:10",
             "exchTradeTime":"21-Jun-2023 10:46:09","netChange":0.8,"percentChange":0.14,"tradeVolume":3556150,
             "opnInterest":0,"depth":{"buy":[{"price":568.2,"quantity":511,"orders":2},{"price":568.15,"quantity":411,
             "orders":2}],"sell":[{"price":568.25,"quantity":3348,"orders":5},{"price":0,"quantity":0,"orders":0}]}},
            {"exchange":"NFO","symbolToken":"58662","ltp":105,"close":110,"opnInterest":166100}],"unfetched":[]}})");
        AngelOneBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NSE:SBIN", "NIFTY29DEC2626000CE", "NOSUCH"});
        QVERIFY(quotes.success);
        QCOMPARE(quotes.data->size(), 2);
        const BrokerQuote q = quotes.data->at(0);
        QCOMPARE(q.symbol, "NSE:SBIN");
        QCOMPARE(q.ltp, 568.2);
        QVERIFY(qAbs(q.change - 0.8) < 1e-9);
        QCOMPARE(q.bid, 568.2);
        QCOMPARE(q.ask_size, 3348.0);
        QCOMPARE(q.timestamp, 1687324569000LL); // 21 Jun 2023, 10:46:09 in India
        QCOMPARE(quotes.data->at(1).oi, 166100);
        const QJsonObject tokens = server.sent.first().json().value("exchangeTokens").toObject();
        QCOMPARE(tokens.value("NSE").toArray(), (QJsonArray{"3045"}));
        QCOMPARE(tokens.value("NFO").toArray(), (QJsonArray{"58662"}));

        const auto depth = broker.get_market_depth(creds_, "SBIN", "NSE");
        QVERIFY(depth.success);
        QCOMPARE(depth.data->bids.size(), 2);
        QCOMPARE(depth.data->bids.first().orders, 2);
        QCOMPARE(depth.data->asks.size(), 1);
    }

    void history_comes_in_pieces_of_the_size_angel_gives() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getCandleData", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            ["2023-09-06T11:15:00+05:30",19571.2,19573.35,19534.4,19552.05,0]]})");
        AngelOneBroker broker;
        const auto hours = broker.get_history(creds_, "NIFTY", "1h", "2023-09-06", "2023-09-06");
        QVERIFY2(hours.success, qPrintable(hours.error));
        QCOMPARE(hours.data->size(), 1);
        QCOMPARE(hours.data->first().timestamp, 1693979100000LL);
        QCOMPARE(hours.data->first().close, 19552.05);
        QJsonObject sent = server.sent.first().json();
        QCOMPARE(sent.value("exchange").toString(), "NSE");
        QCOMPARE(sent.value("symboltoken").toString(), "99926000");
        QCOMPARE(sent.value("interval").toString(), "ONE_HOUR");
        QCOMPARE(sent.value("fromdate").toString(), "2023-09-06 00:00");
        QCOMPARE(sent.value("todate").toString(), "2023-09-06 23:59");

        server.sent.clear();
        QVERIFY(broker.get_history(creds_, "NSE:SBIN:3045", "1", "2023-01-01", "2023-03-01").success);
        QCOMPARE(server.sent.size(), 2); // 60 days, 30 at a time
        QCOMPARE(server.sent.at(0).json().value("todate").toString(), "2023-01-30 23:59");
        QCOMPARE(server.sent.at(1).json().value("fromdate").toString(), "2023-01-31 00:00");
        QCOMPARE(server.sent.at(1).json().value("todate").toString(), "2023-03-01 23:59");

        QCOMPARE(broker.get_history(creds_, "SBIN", "soon", "2023-01-01", "2023-03-01").error,
                 "Angel One has no \"soon\" bars.");
        server.answer("getCandleData",
                      R"({"status":false,"message":"Something Went Wrong","errorcode":"AB1004","data":null})");
        QVERIFY(!broker.get_history(creds_, "SBIN", "D", "2023-01-01", "2023-03-01").success);
    }

    void bars_angel_does_not_have_are_made_of_its_own() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("getCandleData", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            ["2023-09-06T09:15:00+05:30",100,110,99,105,10],["2023-09-06T10:15:00+05:30",105,120,104,118,20],
            ["2023-09-06T11:15:00+05:30",118,119,90,95,30],["2023-09-06T12:15:00+05:30",95,97,94,96,40],
            ["2023-09-06T13:15:00+05:30",96,98,95,97,50]]})");
        AngelOneBroker broker;
        const auto four_hours = broker.get_history(creds_, "SBIN", "4h", "2023-09-06", "2023-09-06");
        QVERIFY2(four_hours.success, qPrintable(four_hours.error));
        QCOMPARE(server.sent.first().json().value("interval").toString(), "ONE_HOUR");
        QCOMPARE(server.sent.first().json().value("fromdate").toString(), "2023-09-06 00:00"); // a whole bar
        QCOMPARE(four_hours.data->size(), 2);
        const BrokerCandle morning = four_hours.data->first();
        QCOMPARE(morning.timestamp, 1693971900000LL); // 09:15 in India
        QCOMPARE(morning.open, 100.0);
        QCOMPARE(morning.high, 120.0);
        QCOMPARE(morning.low, 90.0);
        QCOMPARE(morning.close, 96.0);
        QCOMPARE(morning.volume, 100.0);
        QCOMPARE(four_hours.data->last().timestamp, 1693971900000LL + 4 * 3'600'000);

        // Weeks start on a Monday, and so does the range asked for: 6 September 2023 was a Wednesday.
        server.sent.clear();
        server.answer("getCandleData", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[
            ["2023-09-04T00:00:00+05:30",100,110,99,105,10],["2023-09-08T00:00:00+05:30",105,120,104,118,20],
            ["2023-09-11T00:00:00+05:30",118,119,90,95,30]]})");
        const auto weeks = broker.get_history(creds_, "SBIN", "W", "2023-09-06", "2023-09-12");
        QCOMPARE(server.sent.first().json().value("interval").toString(), "ONE_DAY");
        QCOMPARE(server.sent.first().json().value("fromdate").toString(), "2023-09-04 00:00");
        QCOMPARE(weeks.data->size(), 2);
        QCOMPARE(weeks.data->first().close, 118.0);
        QCOMPARE(weeks.data->last().open, 118.0);
    }

    void works_out_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("margin/v1/batch", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{
            "totalMarginRequired":29612.35,"marginComponents":{"netPremium":5060,"spanMargin":21000,"marginBenefit":79876.5,
            "deliveryMargin":0,"nonNFOMargin":0,"totOptionsPremium":10100}}})");
        AngelOneBroker broker;
        UnifiedOrder o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 105);
        o.product_type = ProductType::Margin;
        const auto margin = broker.get_order_margins(creds_, o);
        QVERIFY(margin.success);
        QCOMPARE(margin.data->total, 29612.35);
        QCOMPARE(margin.data->var_margin, 21000.0);
        const QJsonObject leg = server.sent.last().json().value("positions").toArray().at(0).toObject();
        QCOMPARE(leg.value("token").toString(), "58662");
        QCOMPARE(leg.value("productType").toString(), "CARRYFORWARD");
        QCOMPARE(leg.value("qty").toInt(), 5);
        const auto basket = broker.get_basket_margins(creds_, {o, o});
        QCOMPARE(basket.data->final_margin, 29612.35);
        QCOMPARE(basket.data->initial_margin, 29612.35 + 79876.5);
    }

    void keeps_orders_until_their_price_comes() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("createRule", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"id":"1"}})");
        server.answer("ruleDetails", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"status":"NEW",
            "createddate":"2020-11-16T14:19:51Z","updateddate":"2020-11-16T14:28:01Z","expirydate":"2021-11-16T14:19:51Z",
            "clientid":"100","tradingsymbol":"SBIN-EQ","symboltoken":"3045","exchange":"NSE","transactiontype":"BUY",
            "producttype":"DELIVERY","price":"195","qty":"1","triggerprice":"196","disclosedqty":"10"}})");
        AngelOneBroker broker;
        GttOrder gtt;
        gtt.symbol = "SBIN";
        gtt.exchange = "NSE";
        gtt.triggers.append({196, 195, 1, OrderSide::Buy, OrderType::Limit, ProductType::Delivery});
        const auto placed = broker.gtt_place(creds_, gtt);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "1");
        const QJsonObject rule = server.sent.last().json();
        QCOMPARE(rule.value("tradingsymbol").toString(), "SBIN-EQ");
        QCOMPARE(rule.value("symboltoken").toString(), "3045");
        QCOMPARE(rule.value("transactiontype").toString(), "BUY");
        QCOMPARE(rule.value("producttype").toString(), "DELIVERY");
        QCOMPARE(rule.value("price").toString(), "195.00");
        QCOMPARE(rule.value("triggerprice").toString(), "196.00");
        QCOMPARE(rule.value("qty").toString(), "1");

        const auto read = broker.gtt_get(creds_, "1");
        QCOMPARE(read.data->gtt_id, "1");
        QCOMPARE(read.data->symbol, "SBIN");
        QCOMPARE(read.data->status, "active");
        QCOMPARE(read.data->triggers.first().trigger_price, 196.0);

        server.answer("modifyRule", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"id":"1"}})");
        gtt.triggers.first().trigger_price = 200;
        QVERIFY(broker.gtt_modify(creds_, "1", gtt).success);
        QCOMPARE(server.sent.last().json().value("id").toString(), "1");
        QCOMPARE(server.sent.last().json().value("triggerprice").toString(), "200.00");
        gtt.triggers.first().side = OrderSide::Sell; // which it would leave as it is
        QVERIFY(!broker.gtt_modify(creds_, "1", gtt).success);

        server.answer("cancelRule", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{"id":"1"}})");
        QVERIFY(broker.gtt_cancel(creds_, "1").success);
        QCOMPARE(server.sent.last().json().value("symboltoken").toString(), "3045");

        server.answer("ruleList", R"({"status":true,"message":"SUCCESS","errorcode":"","data":[{"id":7,
            "status":"SENTTOEXCHANGE","tradingsymbol":"RELIANCE-EQ","symboltoken":"2885","exchange":"NSE",
            "transactiontype":"SELL","producttype":"MARGIN","price":"1300","qty":"2","triggerprice":"1301"}]})");
        const auto list = broker.gtt_list(creds_);
        QCOMPARE(list.data->size(), 1);
        QCOMPARE(list.data->first().gtt_id, "7");
        QCOMPARE(list.data->first().status, "triggered");
        QCOMPARE(list.data->first().triggers.first().product, ProductType::MTF);

        // An order without a number could never be called off again.
        server.answer("createRule", R"({"status":true,"message":"SUCCESS","errorcode":"","data":{}})");
        QVERIFY(broker.gtt_place(creds_, gtt).error.contains("outcome unknown"));

        // A pair would be two rules that do not know of each other: both could sell.
        gtt.triggers.append(gtt.triggers.first());
        gtt.type = GttOrderType::OCO;
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
    }

    void bar_sizes_and_ranges_are_read_alike() {
        QCOMPARE(bar_size("5m"), "5");
        QCOMPARE(bar_size("4h"), "240");
        QCOMPARE(bar_size("1D"), "D");
        QCOMPARE(bar_size("1d"), "D");
        QCOMPARE(bar_size("1M"), "M");
        QCOMPARE(bar_size("1m"), "1");
        QCOMPARE(bar_size("1wk"), "W");
        QCOMPARE(bar_size("soon"), "");
        QCOMPARE(no_such_bars("X", "45m"), "X has no 45-minute bars.");
        QCOMPARE(no_such_bars("X", "soon"), "X has no \"soon\" bars.");

        // Commodities open at 9:00, and what is asked for is the widest bar that fits.
        QCOMPARE(day_opens_at("NSE_INDEX"), 555);
        QCOMPARE(day_opens_at("MCX"), 540);
        const QHash<QString, int> sizes{{"1", 30}, {"5", 30}, {"15", 90}, {"D", 400}};
        QCOMPARE(bars_to_ask_for("5", sizes), "5");
        QCOMPARE(bars_to_ask_for("120", sizes), "15");
        QCOMPARE(bars_to_ask_for("10", sizes), "5");
        QCOMPARE(bars_to_ask_for("3", sizes), "1");
        QCOMPARE(bars_to_ask_for("M", sizes), "D");
        QCOMPARE(bars_to_ask_for("D", {{"1", 30}}), "");
        QCOMPARE(bars_to_ask_for("", sizes), "");

        // A range that ends today ends now: 10:00 in India.
        const QDateTime now = QDateTime::fromString("2026-12-28T04:30:00Z", Qt::ISODate);
        const BarRange today = bar_range("2026-12-28", now.toLocalTime().date().toString(Qt::ISODate), now);
        QCOMPARE(today.from.toString(Qt::ISODate), "2026-12-28T00:00:00+05:30");
        QCOMPARE(today.to, now);
        const BarRange before = bar_range("2026-12-01 09:15", "2026-12-04", now);
        QCOMPARE(before.from.toString(Qt::ISODate), "2026-12-01T09:15:00+05:30");
        QCOMPARE(before.to.toString(Qt::ISODate), "2026-12-04T23:59:59+05:30");
        QVERIFY(!for_each_stretch(bar_range({}, "2026-12-04", now), 30, [](QDateTime, QDateTime) {
                     return QString();
                 }).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstBrokerAngelOne)
#include "tst_broker_angelone.moc"

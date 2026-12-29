// The Tradejini adapter against answers with the fields of https://developer.tradejini.com/docs.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/tradejini/TradejiniBroker.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerTradejini : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{
        .broker_id = "tradejini", .api_key = "KEY", .api_secret = "PASSWORD", .access_token = "SESSION"};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "EQT_RELIANCE_EQ_NSE", "NSE", 2885);
        add_listing("SBIN", "NSE", "EQT_SBIN_EQ_NSE", "NSE", 3045);
        add_listing("NIFTY", "NSE_INDEX", "IDX_-1_NSE", "NSE", 999, InstrumentType::INDEX);
        Instrument& option = add_listing("NIFTY29DEC2625000CE", "NFO", "OPTIDX_NIFTY_NFO_2026-12-29_25000_CE", "NFO",
                                         42348, InstrumentType::CE);
        option.lot_size = 65;
        Instrument& oil = add_listing("CRUDEOIL19JAN27FUT", "MCX", "FUTCOM_CRUDEOIL_MCX_2027-01-19", "MCX", 580377,
                                      InstrumentType::FUT);
        oil.lot_size = 100;
        oil.tick_size = 1;
        add_listing("GOLDPETAL31DEC26FUT", "MCX", "FUTCOM_GOLDPETAL_MCX_2026-12-31", "MCX", 578631,
                    InstrumentType::FUT);
        add_listing("EURINR29DEC26FUT", "CDS", "FUTCUR_EURINR_CDS_2026-12-29", "CDS", 1073, InstrumentType::FUT)
            .tick_size = 0.0025;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, ProductType product,
                              double price = 0, double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.product_type = product;
        o.quantity = 65;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d90817";
        return o;
    }

    static GttTrigger leg(double trigger, double limit, OrderSide side = OrderSide::Sell,
                          ProductType product = ProductType::Delivery) {
        GttTrigger t;
        t.trigger_price = trigger;
        t.limit_price = limit;
        t.quantity = 10;
        t.side = side;
        t.order_type = OrderType::Limit;
        t.product = product;
        return t;
    }

    static qint64 seconds(const char* time) {
        QDateTime at = QDateTime::fromString(time, "yyyy-MM-dd HH:mm");
        at.setTimeZone(ist_zone());
        return at.toSecsSinceEpoch();
    }

    // [time, open, high, low, close, volume, change of the open interest]
    static QString bar(const char* time, double open, double high, double low, double close, int volume) {
        const QString row = "[%1,%2,%3,%4,%5,%6,0]";
        return row.arg(seconds(time)).arg(open).arg(high).arg(low).arg(close).arg(volume);
    }

    static QByteArray bars(const QStringList& rows) {
        const QString answer = R"({"s":"ok","d":{"bars":[%1],"sumUpVolume":0}})";
        return answer.arg(rows.join(',')).toUtf8();
    }

  private slots:
    void signs_in_with_the_password_and_the_code() {
        FakeBrokerServer server;
        server.answer("/api-gw/oauth/individual-token-v2",
                      R"({"access_token":"d0e2659e","token_type":"bearer","expires_in":86400,"scope":"general"})");
        TradejiniBroker broker;
        QVERIFY(QString(broker.ws_adapter_name()).isEmpty()); // there is no live feed for it
        const auto session = broker.exchange_token(" KEY ", "p+ss &w%41rd", " 123456 ");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.first().headers.value("Authorization"), "Bearer KEY");
        QCOMPARE(server.sent.first().body, "password=p%2Bss%20%26w%2541rd&twoFa=123456&twoFaTyp=totp");
        QCOMPARE(session.access_token, "d0e2659e");
        const qint64 day = QDateTime::currentSecsSinceEpoch() + 86400;
        QVERIFY(qAbs(token_expires_at_of(session.additional_data) - day) < 60);

        // With the authenticator's secret it signs in again by itself, with a code alone it cannot.
        BrokerCredentials creds = creds_;
        creds.additional_data = session.additional_data;
        QVERIFY(broker.supports_silent_refresh());
        QVERIFY(broker.refresh_session(creds).error.contains("new code"));
        creds.additional_data = broker.exchange_token("KEY", "PASSWORD", "JBSW Y3DP EHPK 3PXP").additional_data;
        QCOMPARE(server.sent.last().form("twoFa").size(), 6);
        QVERIFY(broker.refresh_session(creds).success);
        QCOMPARE(server.sent.last().form("password"), "PASSWORD");
        const qsizetype before = server.sent.size();
        QVERIFY(broker.exchange_token("KEY", "PASSWORD", "12345").error.contains("six digits"));
        QCOMPARE(server.sent.size(), before);

        server.answer("individual-token-v2", R"({"s":"error","msg":"Unauthorized"})", 401);
        QVERIFY(broker.exchange_token("KEY", "wrong", "123456").error.contains("did not accept"));
    }

    void sends_each_kind_of_order() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/oms/place-order", R"({"s":"ok","d":{"msg":"Order Placed Successfully","orderId":"2101"}})");
        TradejiniBroker broker;
        const auto place = [&](const UnifiedOrder& o) {
            const auto placed = broker.place_order(creds_, o);
            return placed.success ? placed.order_id : placed.error;
        };
        const auto sent = [&](const char* field) { return server.sent.last().form(field); };

        QCOMPARE(place(order("RELIANCE", "NSE", OrderType::Limit, ProductType::Delivery, 1525.5)), "2101");
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().url, "https://api.tradejini.com/v2/api/oms/place-order");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer KEY:SESSION");
        QCOMPARE(sent("symId"), "EQT_RELIANCE_EQ_NSE");
        QCOMPARE(sent("side"), "buy");
        QCOMPARE(sent("type"), "limit");
        QCOMPARE(sent("product"), "delivery");
        QCOMPARE(sent("qty"), "65");
        QCOMPARE(sent("limitPrice"), "1525.50");
        QCOMPARE(sent("validity"), "day");
        QCOMPARE(sent("remarks"), "fin7f3a9c1"); // it keeps 10 characters
        for (const char* absent : {"trigPrice", "mktProt", "amo"})
            QVERIFY(sent(absent).isEmpty());

        UnifiedOrder market = order("NIFTY29DEC2625000CE", "NFO", OrderType::Market, ProductType::Margin);
        market.side = OrderSide::Sell;
        market.validity = "IOC";
        market.amo = true;
        QCOMPARE(place(market), "2101");
        QCOMPARE(sent("symId"), "OPTIDX_NIFTY_NFO_2026-12-29_25000_CE");
        QCOMPARE(sent("side"), "sell");
        QCOMPARE(sent("type"), "market");
        QCOMPARE(sent("product"), "normal");
        QCOMPARE(sent("mktProt"), "2");
        QCOMPARE(sent("validity"), "ioc");
        QCOMPARE(sent("amo"), "true");
        QVERIFY(sent("limitPrice").isEmpty());

        QCOMPARE(place(order("SBIN", "NSE", OrderType::StopLoss, ProductType::Intraday, 0, 812.35)), "2101");
        QCOMPARE(sent("type"), "stopmarket");
        QCOMPARE(sent("product"), "intraday");
        QCOMPARE(sent("trigPrice"), "812.35");
        QCOMPARE(sent("mktProt"), "2");
        QVERIFY(sent("limitPrice").isEmpty());

        QCOMPARE(place(order("EURINR29DEC26FUT", "CDS", OrderType::StopLossLimit, ProductType::Margin, 98.1225, 98.12)),
                 "2101");
        QCOMPARE(sent("type"), "stoplimit");
        QCOMPARE(sent("limitPrice"), "98.1225");
        QCOMPARE(sent("trigPrice"), "98.1200");
        QCOMPARE(place(order("GOLDPETAL31DEC26FUT", "MCX", OrderType::Limit, ProductType::Margin, 14000)), "2101");

        // What it does not take is not sent.
        const qsizetype before = server.sent.size();
        QVERIFY(place(order("NIFTY", "NSE_INDEX", OrderType::Market, ProductType::Intraday)).contains("index"));
        QVERIFY(place(order("NIFTY29DEC2625000CE", "NFO", OrderType::Market, ProductType::Delivery)).contains("NRML"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::Margin)).contains("CNC"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::MTF)).contains("no MTF"));
        QVERIFY(
            place(order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Market, ProductType::Margin)).contains("lots or in"));
        QVERIFY(
            place(order("NOSUCH", "NSE", OrderType::Market, ProductType::Delivery)).contains("no instrument NOSUCH"));
        UnifiedOrder standing = order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 800);
        standing.validity = "GTC";
        QVERIFY(place(standing).contains("not GTC"));
        QCOMPARE(server.sent.size(), before);
    }

    void tells_an_ended_session_from_a_refusal_and_a_lost_answer() {
        FakeBrokerServer server;
        list_instruments();
        TradejiniBroker broker;
        const auto place = [&](const QByteArray& answer, int status) {
            server.answer("/api/oms/place-order", answer, status);
            return broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market, ProductType::Delivery));
        };
        server.answer("/api/oms/orders", R"({"s":"no-data","msg":"no-data"})");
        QCOMPARE(place(R"({"s":"error","msg":"RMS: Margin Exceeds, session limit"})", 200).error,
                 "RMS: Margin Exceeds, session limit");
        QCOMPARE(place(R"({"s":"error","msg":"Input validation failed"})", 400).error, "Input validation failed");
        QVERIFY(place(R"({"s":"error","msg":"Unauthorized"})", 401).error.startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(place(R"({"s":"error","msg":"Forbidden"})", 403).error.startsWith("Tradejini does not allow"));
        QCOMPARE(place(R"({"s":"error","msg":"Gateway timeout"})", 504).error, "HTTP 504: Gateway timeout");
        QVERIFY(place(R"({"s":"ok","d":{"msg":"Order Placed Successfully"}})", 200).error.contains("outcome unknown"));

        // The order got through: it carries our reference.
        server.answer("/api/oms/orders", R"({"s":"ok","d":[{"orderId":"7","remarks":""},
            {"orderId":"8","remarks":"fin7f3a9c1"}]})");
        QCOMPARE(place(R"({"s":"error","msg":"Gateway timeout"})", 504).order_id, "8");
        QCOMPARE(place("<html>Bad gateway</html>", 502).order_id, "8");
        QCOMPARE(place(R"({"s":"error","msg":"Input validation failed"})", 400).order_id, "");
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/oms/orders", R"({"s":"ok","d":[
            {"symId":"EQT_SBIN_EQ_NSE","orderId":"1","exchOrderId":"1100","side":"sell","type":"stoplimit",
             "validity":"day","product":"intraday","qty":100,"fillQty":40,"pendingQty":60,"limitPrice":810.0,
             "trigPrice":812.35,"avgPrice":811.2,"status":"open","amo":false,"orderTime":"28-12-2026 10:15:30",
             "sym":{"id":"EQT_SBIN_EQ_NSE","symbol":"SBIN","tradSymbol":"SBIN-EQ","exchange":"NSE","lot":"1"}},
            {"symId":"OPTIDX_NIFTY_NFO_2026-12-29_25000_CE","orderId":"2","side":"buy","type":"market",
             "validity":"day","product":"normal","qty":65,"fillQty":65,"avgPrice":101.5,"status":"completed"},
            {"symId":"EQT_RELIANCE_EQ_NSE","orderId":"3","side":"buy","type":"limit","validity":"day",
             "product":"delivery","qty":1,"fillQty":0,"limitPrice":1500,"status":"rejected",
             "reason":"RMS: Margin Exceeds"},
            {"symId":"EQT_RELIANCE_EQ_NSE","orderId":"4","side":"buy","type":"limit","validity":"day","amo":true,
             "product":"delivery","qty":1,"fillQty":0,"limitPrice":1500,"status":"open"},
            {"symId":"FUTCOM_CRUDEOIL_MCX_2027-01-19","orderId":"5","side":"buy","type":"limit","validity":"day",
             "product":"normal","qty":2,"fillQty":0,"limitPrice":6000,"status":"cancelled"},
            {"symId":"EQT_OLDCO_EQ_NSE","orderId":"6","side":"sell","type":"market","validity":"day",
             "product":"cover","qty":1,"fillQty":0,"status":"open","legType":"main",
             "sym":{"symbol":"OLDCO","tradSymbol":"OLDCO-EQ","exchange":"NSE","lot":"1"}},
            {"symId":"EQT_SBIN_EQ_NSE","orderId":"7","side":"buy","type":"limit","validity":"day",
             "product":"bracket","qty":1,"fillQty":0,"limitPrice":800,"status":"open","legType":"main"}]})");
        TradejiniBroker broker;
        const auto orders = broker.get_orders(creds_).data.value();
        QCOMPARE(orders.size(), 7);
        const BrokerOrderInfo& stop = orders.at(0);
        QCOMPARE(stop.symbol, "SBIN");
        QCOMPARE(stop.exchange, "NSE");
        QCOMPARE(stop.side, "sell");
        QCOMPARE(stop.order_type, order_type_str(OrderType::StopLossLimit));
        QCOMPARE(stop.product_type, "MIS");
        QCOMPARE(stop.status, "partial");
        QCOMPARE(stop.quantity, 100.0);
        QCOMPARE(stop.filled_qty, 40.0);
        QCOMPARE(stop.price, 810.0);
        QCOMPARE(stop.trigger_price, 812.35);
        QCOMPARE(stop.stop_price, 812.35);
        QCOMPARE(stop.avg_price, 811.2);
        QCOMPARE(stop.timestamp, "2026-12-28T10:15:30+05:30");
        QCOMPARE(orders.at(1).symbol, "NIFTY29DEC2625000CE");
        QCOMPARE(orders.at(1).exchange, "NFO");
        QCOMPARE(orders.at(1).status, "filled");
        QCOMPARE(orders.at(2).status, "rejected");
        QCOMPARE(orders.at(2).message, "RMS: Margin Exceeds");
        QCOMPARE(orders.at(3).status, "pending"); // not at the exchange yet
        QCOMPARE(orders.at(4).status, "cancelled");
        QCOMPARE(orders.at(4).quantity, 200.0); // counted in lots there
        QCOMPARE(orders.at(5).symbol, "OLDCO-EQ");
        QCOMPARE(orders.at(5).product_type, "CO");

        // The stop, triggered by hand: a plain limit order now. The quantity is that of the whole order.
        server.answer("/api/oms/modify-order", R"({"s":"ok","d":{"msg":"Order modified","orderId":"1"}})");
        const auto changed =
            broker.change_order(creds_, {.now = stop, .type = OrderType::Limit, .quantity = 90, .price = 809.9});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "1");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().body,
                 "limitPrice=809.90&orderId=1&qty=90&side=sell&symId=EQT_SBIN_EQ_NSE&type=limit&validity=day");
        const qsizetype before = server.sent.size();
        QVERIFY(broker.change_order(creds_, {.now = orders.at(4), .quantity = 100, .price = 1}).error.contains("lots"));
        QVERIFY(
            broker.change_order(creds_, {.now = orders.at(6), .quantity = 1, .price = 1}).error.contains("bracket"));
        QCOMPARE(server.sent.size(), before + 2); // it looked and sent nothing
        BrokerOrderInfo gone = stop;
        gone.order_id = "99";
        QVERIFY(broker.change_order(creds_, {.now = gone, .quantity = 1, .price = 1}).error.contains("no order 99"));

        server.answer("/api/oms/cancel-order", R"({"s":"ok","d":{"msg":"Order cancelled","orderId":"1"}})");
        QVERIFY(broker.cancel_order(creds_, "1").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().query("orderId"), "1");

        server.answer("/api/oms/orders", R"({"s":"no-data","msg":"no-data"})");
        const auto none = broker.get_orders(creds_);
        QVERIFY(none.success && none.data->isEmpty());
        server.answer("/api/oms/orders", R"({"s":"error","msg":"Internal Error occurred. Kindly try again."})", 500);
        QVERIFY(!broker.get_orders(creds_).success);
        server.answer("/api/oms/orders", "<html>Down for maintenance</html>");
        QVERIFY(!broker.get_orders(creds_).success); // not an empty book
    }

    void reads_fills() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/oms/trades",
                      R"({"s":"ok","d":[{"symId":"OPTIDX_NIFTY_NFO_2026-12-29_25000_CE","side":"sell",
            "type":"market","validity":"day","product":"normal","orderId":"2","fillId":"770","fillQty":65,
            "fillPrice":101.5,"fillValue":6597.5,"time":"28-12-2026 10:16:02"}]})");
        TradejiniBroker broker;
        const auto fills = broker.get_fills(creds_).data.value();
        QCOMPARE(fills.size(), 1);
        QCOMPARE(fills.first().fill_id, "770");
        QCOMPARE(fills.first().order_id, "2");
        QCOMPARE(fills.first().symbol, "NIFTY29DEC2625000CE");
        QCOMPARE(fills.first().side, OrderSide::Sell);
        QCOMPARE(fills.first().quantity, 65.0);
        QCOMPARE(fills.first().price, 101.5);
        QCOMPARE(fills.first().timestamp, "2026-12-28T10:16:02+05:30");
        server.answer("/api/oms/trades", R"({"s":"no-data"})");
        QVERIFY(broker.get_fills(creds_).data.value().isEmpty());
    }

    void values_positions_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("id=OPTIDX_NIFTY", bars({bar("2026-12-28 10:20", 110, 112, 109, 110, 650)}));
        server.answer("id=EQT_SBIN", bars({bar("2026-12-24 15:29", 805, 806, 804, 805, 900),
                                           bar("2026-12-28 10:20", 812, 813, 811, 812, 100)}));
        server.answer("id=FUTCOM_CRUDEOIL", bars({bar("2026-12-28 10:20", 6010, 6010, 6010, 6010, 5)}));
        server.answer("/api/oms/positions", R"({"s":"ok","d":[
            {"symId":"OPTIDX_NIFTY_NFO_2026-12-29_25000_CE","product":"normal","buyQty":0,"sellQty":65,"cfQty":-65,
             "netQty":-130,"netAvgPrice":105,"netOrgAvgPrice":120,"realizedPnl":50,"realizedOrgPnl":80,
             "multiplier":1,"priceFactor":1},
            {"symId":"EQT_SBIN_EQ_NSE","product":"intraday","buyQty":10,"sellQty":10,"netQty":0,"netAvgPrice":0,
             "netOrgAvgPrice":0,"realizedPnl":-25.5,"realizedOrgPnl":-25.5,"multiplier":1,"priceFactor":1},
            {"symId":"FUTCOM_CRUDEOIL_MCX_2027-01-19","product":"normal","netQty":2,"netAvgPrice":6000,
             "netOrgAvgPrice":5990,"realizedPnl":0,"realizedOrgPnl":0,"multiplier":1,"priceFactor":1},
            {"symId":"EQT_RELIANCE_EQ_NSE","product":"delivery","netQty":0,"realizedPnl":0,"realizedOrgPnl":0}]})");
        TradejiniBroker broker;
        const auto positions = broker.get_positions(creds_).data.value();
        QCOMPARE(positions.size(), 3); // nothing is left of the last one, not even a result
        const BrokerPosition& option = positions.at(0);
        QCOMPARE(option.symbol, "NIFTY29DEC2625000CE");
        QCOMPARE(option.exchange, "NFO");
        QCOMPARE(option.product_type, "NRML");
        QCOMPARE(option.quantity, -130.0);
        QCOMPARE(option.side, "SHORT");
        QCOMPARE(option.avg_price, 120.0);
        QCOMPARE(option.ltp, 110.0);
        QCOMPARE(option.pnl, 80 + 1300.0);
        QCOMPARE(option.day_pnl.value(), 50 - 650.0); // since yesterday's settlement
        QVERIFY(option.pnl_pct > 8.3 && option.pnl_pct < 8.4);
        QCOMPARE(positions.at(1).quantity, 0.0);
        QCOMPARE(positions.at(1).pnl, -25.5);
        QCOMPARE(positions.at(1).day_pnl.value(), -25.5);
        QCOMPARE(positions.at(2).quantity, 200.0); // two lots of 100 barrels
        QCOMPARE(positions.at(2).pnl, 4000.0);
        QCOMPARE(positions.at(2).multiplier, 1.0); // for a barrel, which is what the quantity counts here
        QCOMPARE(positions.at(2).day_pnl.value(), 2000.0);
        server.answer("/api/oms/positions", R"({"s":"ok","d":[{"symId":"EQT_RELIANCE_EQ_NSE","product":"intraday",
            "netQty":5,"netAvgPrice":1500,"netOrgAvgPrice":1500,"realizedPnl":0,"realizedOrgPnl":0}]})");
        server.answer("id=EQT_RELIANCE", R"({"s":"no-data"})");
        QVERIFY(!broker.get_positions(creds_).data.value().first().day_pnl); // without a price: not known, not zero
        server.answer("/api/oms/positions", R"({"s":"error","msg":"Internal Error occurred"})", 500);
        QVERIFY(!broker.get_positions(creds_).success); // no positions would be something else

        server.answer("/api/oms/holdings", R"({"s":"ok","d":{"hasNonPoaRecord":false,"holdings":[
            {"symId":"EQT_SBIN_EQ_NSE","qty":10,"avgPrice":600,"saleableQty":10,"realizedPnl":0},
            {"symId":"EQT_SBIN_EQ_NSE","qty":2,"avgPrice":0},
            {"symId":"EQT_RELIANCE_EQ_NSE","qty":0,"tradedQty":5,"avgPrice":1000},
            {"symId":"EQT_SBIN_EQ_NSE","qty":0,"avgPrice":1000}]}})");
        const auto holdings = broker.get_holdings(creds_).data.value();
        QCOMPARE(holdings.size(), 3);
        QCOMPARE(holdings.at(1).current_value, 1624.0);
        QCOMPARE(holdings.at(1).pnl, 0.0);       // shares that were given: what they made is not known
        QCOMPARE(holdings.last().quantity, 5.0); // sold today: they are a negative position as well
        QCOMPARE(holdings.first().symbol, "SBIN");
        QCOMPARE(holdings.first().ltp, 812.0);
        QCOMPARE(holdings.first().prev_close, 805.0);
        QCOMPARE(holdings.first().invested_value, 6000.0);
        QCOMPARE(holdings.first().pnl, 2120.0);

        server.answer("/api/oms/limits", R"({"s":"ok","d":{"totalCredits":100000.5,"availMargin":80000.5,
            "marginUsed":20000,"availCash":70000,"stockCollateral":30000.5,"realizedPnl":0}})");
        const auto funds = broker.get_funds(creds_).data.value();
        QCOMPARE(funds.available_balance, 80000.5);
        QCOMPARE(funds.used_margin, 20000.0);
        QCOMPARE(funds.total_balance, 100000.5);
        QCOMPARE(funds.collateral, 30000.5);
        server.answer("/api/oms/limits", R"({"s":"no-data"})");
        QVERIFY(!broker.get_funds(creds_).success);
    }

    void quotes_the_last_minute_bars() {
        FakeBrokerServer server;
        list_instruments();
        server.answer(
            "id=EQT_SBIN",
            bars({bar("2026-12-24 15:28", 804, 806, 803, 804, 900), bar("2026-12-24 15:29", 804, 806, 804, 805, 100),
                  bar("2026-12-28 09:15", 808, 812, 807, 810, 500), bar("2026-12-28 09:16", 810, 815, 809, 814, 300)}));
        server.answer("id=IDX_-1_NSE", R"({"s":"error","msg":"no chart of it"})");
        TradejiniBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NIFTY", "NOSUCH", "NSE:SBIN"}).data.value();
        QCOMPARE(quotes.size(), 1);
        const BrokerQuote& quote = quotes.first();
        QCOMPARE(quote.symbol, "NSE:SBIN");
        QCOMPARE(quote.ltp, 814.0);
        QCOMPARE(quote.open, 808.0);
        QCOMPARE(quote.high, 815.0);
        QCOMPARE(quote.low, 807.0);
        QCOMPARE(quote.close, 805.0); // the last price of the session before
        QCOMPARE(quote.change, 9.0);
        QCOMPARE(quote.volume, 800.0);
        QCOMPARE(quote.timestamp, seconds("2026-12-28 09:16") * 1000);

        // From then on it asks from the bar that was still running, which counts once.
        server.answer("id=EQT_SBIN", bars({bar("2026-12-28 09:16", 810, 816, 809, 813, 450),
                                           bar("2026-12-28 09:17", 813, 813, 806, 806.5, 20)}));
        const auto later = broker.get_quotes(creds_, {"SBIN"}).data.value().first();
        QCOMPARE(server.sent.last().query("from"), QString::number(seconds("2026-12-28 09:16")));
        QCOMPARE(later.ltp, 806.5);
        QCOMPARE(later.open, 808.0);
        QCOMPARE(later.high, 816.0);
        QCOMPARE(later.low, 806.0);
        QCOMPARE(later.close, 805.0);
        QCOMPARE(later.volume, 970.0);

        // The next day, before its first trade and after
        server.answer("id=EQT_SBIN", R"({"s":"no-data"})");
        QCOMPARE(broker.get_quotes(creds_, {"SBIN"}).data.value().first().ltp, 806.5);
        server.answer("id=EQT_SBIN", bars({bar("2026-12-29 09:15", 807, 807, 805, 806, 11)}));
        const auto next = broker.get_quotes(creds_, {"SBIN"}).data.value().first();
        QCOMPARE(next.open, 807.0);
        QCOMPARE(next.close, 806.5);
        QCOMPARE(next.volume, 11.0);

        QCOMPARE(broker.get_quotes(creds_, {"NIFTY"}).error, "no chart of it");
        // A session that is over ends it for all.
        server.answer("interval-data", R"({"s":"error","msg":"Unauthorized"})", 401);
        server.sent.clear();
        QVERIFY(broker.get_quotes(creds_, {"SBIN", "RELIANCE"}).error.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(server.sent.size(), 1);
    }

    void builds_history_from_its_minutes() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("interval-data", bars({bar("2026-12-24 09:15", 100, 103, 99, 102, 10),
                                             bar("2026-12-24 09:19", 102, 104, 101, 103, 20),
                                             bar("2026-12-24 09:20", 103, 105, 103.5, 104, 30), // opened below its low
                                             bar("2026-12-28 09:15", 110, 111, 109, 110, 40)}));
        TradejiniBroker broker;
        const auto history = [&](const char* size, const char* from = "2026-12-24", const char* to = "2026-12-28") {
            return broker.get_history(creds_, "NIFTY29DEC2625000CE", size, from, to);
        };
        const auto one = history("1m");
        QVERIFY2(one.success, qPrintable(one.error));
        QCOMPARE(one.data->size(), 4);
        QCOMPARE(one.data->first().timestamp, seconds("2026-12-24 09:15") * 1000);
        QCOMPARE(one.data->at(2).low, 103.0);
        QCOMPARE(server.sent.last().query("id"), "OPTIDX_NIFTY_NFO_2026-12-29_25000_CE");
        QCOMPARE(server.sent.last().query("interval"), "1");
        QCOMPARE(server.sent.last().query("from"), QString::number(seconds("2026-12-24 00:00")));

        const auto five = history("5").data.value();
        QCOMPARE(five.size(), 3);
        QCOMPARE(five.first().close, 103.0);
        QCOMPARE(five.first().volume, 30.0);
        const auto days = history("1D").data.value();
        QCOMPARE(days.size(), 2);
        QCOMPARE(days.first().timestamp, seconds("2026-12-24 00:00") * 1000);
        QCOMPARE(days.first().open, 100.0);
        QCOMPARE(days.first().high, 105.0);
        QCOMPARE(days.first().close, 104.0);
        QCOMPARE(days.first().volume, 60.0);
        QCOMPARE(history("W").data.value().size(), 2);

        // Days: the newest first, a year at most, and no further than it has bars.
        server.sent.clear();
        QVERIFY(history("D", "2020-01-01", "2026-12-28").success);
        QCOMPARE(server.sent.size(), 13);
        QCOMPARE(server.sent.last().query("from"), QString::number(seconds("2025-12-28 00:00")));
        server.answer("interval-data", R"({"s":"no-data"})");
        server.sent.clear();
        const auto none = history("D", "2020-01-01", "2026-12-28");
        QVERIFY(none.success && none.data->isEmpty());
        QCOMPARE(server.sent.size(), 1);

        QCOMPARE(history("7x").error, "Tradejini has no \"7x\" bars.");
        server.answer("interval-data", R"({"s":"error","msg":"Invalid symbol"})", 400);
        QCOMPARE(history("5").error, "Invalid symbol");
        QCOMPARE(history("D").error, "Invalid symbol");
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/oms/margin", R"({"s":"ok","d":{"availableMargin":80000,"requiredMargin":6597.5,
            "shortfall":0}})");
        TradejiniBroker broker;
        const auto option = order("NIFTY29DEC2625000CE", "NFO", OrderType::Limit, ProductType::Margin, 101.5);
        const auto margin = broker.get_order_margins(creds_, option);
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 6597.5);
        QCOMPARE(margin.data->leverage, 1.0);
        QCOMPARE(server.sent.last().body, "limitPrice=101.50&product=normal&qty=65&side=buy&"
                                          "symId=OPTIDX_NIFTY_NFO_2026-12-29_25000_CE&type=limit");
        server.answer("/api/oms/margin", R"({"s":"ok","d":{"requiredMargin":0,"remarks":"Insufficient Balance"}})");
        QCOMPARE(broker.get_order_margins(creds_, option).error, "Insufficient Balance");

        server.answer("/api/oms/basket-margin", R"({"s":"ok","d":{"requiredMargin":150000,"finalMargin":45000,
            "availableMargin":80000}})");
        const auto basket = broker.get_basket_margins(creds_, {option, option});
        QCOMPARE(basket.data.value().initial_margin, 150000.0);
        QCOMPARE(basket.data.value().final_margin, 45000.0);
        const QJsonObject first = server.sent.last().json().value("basketOrders").toArray().first().toObject();
        QCOMPARE(first, (QJsonObject{{"symId", "OPTIDX_NIFTY_NFO_2026-12-29_25000_CE"},
                                     {"qty", 65},
                                     {"side", "buy"},
                                     {"type", "limit"},
                                     {"product", "normal"},
                                     {"limitPrice", 101.5}}));
    }

    void keeps_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/oms/place-order/gtt", R"({"s":"ok","d":{"msg":"Order placed","orderId":"501"}})");
        server.answer("/api/oms/place-order/oco", R"({"s":"ok","d":{"msg":"Order placed","orderId":"502"}})");
        TradejiniBroker broker;
        QVERIFY(broker.profile().trigger_orders && broker.profile().trigger_orders_oco);
        QVERIFY(!broker.profile().trigger_orders_intraday);

        GttOrder single;
        single.symbol = "SBIN";
        single.exchange = "NSE";
        single.last_price = 800;
        single.triggers = {leg(760, 758)};
        QCOMPARE(broker.gtt_place(creds_, single).gtt_id, "501");
        QCOMPARE(server.sent.last().body, "limitPrice=758.00&product=delivery&qty=10&side=sell&"
                                          "symId=EQT_SBIN_EQ_NSE&trigPrice=760.00&trigPricePer=-5.00&type=limit");
        single.last_price = 0; // then it looks for the price
        server.answer("id=EQT_SBIN", bars({bar("2026-12-28 10:20", 950, 950, 950, 950, 100)}));
        QVERIFY(broker.gtt_place(creds_, single).success);
        QCOMPARE(server.sent.last().form("trigPricePer"), "-20.00");

        GttOrder pair = single;
        pair.type = GttOrderType::OCO;
        pair.triggers = {leg(900, 899.5), leg(760, 758)}; // the target first: it is told by its price
        QCOMPARE(broker.gtt_place(creds_, pair).gtt_id, "502");
        QCOMPARE(server.sent.last().form("stopTrigPrice"), "760.00");
        QCOMPARE(server.sent.last().form("stopPrice"), "758.00");
        QCOMPARE(server.sent.last().form("targetTrigPrice"), "900.00");
        QCOMPARE(server.sent.last().form("targetPrice"), "899.50");
        QCOMPARE(server.sent.last().form("stopLossType"), "limit");
        QCOMPARE(server.sent.last().form("targetProduct"), "delivery");
        QCOMPARE(server.sent.last().form("targetQty"), "10");
        pair.triggers = {leg(900, 901, OrderSide::Buy), leg(760, 761, OrderSide::Buy)}; // out of a short sale
        QVERIFY(broker.gtt_place(creds_, pair).success);
        QCOMPARE(server.sent.last().form("stopTrigPrice"), "900.00");

        // What it does not have is not sent.
        const qsizetype before = server.sent.size();
        single.last_price = 800;
        single.triggers = {leg(760, 758, OrderSide::Sell, ProductType::Intraday)};
        QVERIFY(broker.gtt_place(creds_, single).error.contains("MIS"));
        single.triggers = {leg(760, 0)};
        QVERIFY(broker.gtt_place(creds_, single).error.contains("limit price"));
        QCOMPARE(server.sent.size(), before);

        server.answer("/api/oms/orders/gtt", R"({"s":"ok","d":[
            {"symId":"EQT_SBIN_EQ_NSE","exchange":"NSE","orderId":"501","side":"sell","triggerType":"Single",
             "single":{"trigPrice":760,"product":"delivery","type":"limit","qty":10,"price":758}},
            {"symId":"OPTIDX_NIFTY_NFO_2026-12-29_25000_CE","exchange":"NFO","orderId":"502","side":"sell",
             "triggerType":"OCO","stopLoss":{"trigPrice":80,"product":"normal","type":"limit","qty":65,"price":79},
             "target":{"trigPrice":150,"product":"normal","type":"limit","qty":65,"price":149.5}}]})");
        const auto list = broker.gtt_list(creds_).data.value();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(0).gtt_id, "501");
        QCOMPARE(list.at(0).symbol, "SBIN");
        QCOMPARE(list.at(0).status, "active");
        QCOMPARE(list.at(0).triggers.size(), 1);
        QCOMPARE(list.at(1).symbol, "NIFTY29DEC2625000CE");
        QCOMPARE(list.at(1).type, GttOrderType::OCO);
        QCOMPARE(list.at(1).triggers.at(0).trigger_price, 80.0);
        QCOMPARE(list.at(1).triggers.at(1).limit_price, 149.5);
        QCOMPARE(list.at(1).triggers.at(1).side, OrderSide::Sell);
        QCOMPARE(list.at(1).triggers.at(1).product, ProductType::Margin);

        server.answer("/api/oms/modify-order/oco", R"({"s":"ok","d":{"msg":"Order modified","orderId":"503"}})");
        GttOrder moved = list.at(1);
        moved.triggers[0].trigger_price = 85;
        const auto changed = broker.gtt_modify(creds_, "502", moved);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "503");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().form("orderId"), "502");
        QCOMPARE(server.sent.last().form("stopTrigPrice"), "85.00");

        server.answer("/api/oms/cancel-order/gtt", R"({"s":"ok","d":{"orderId":"501"}})");
        server.answer("/api/oms/cancel-order/oco", R"({"s":"ok","d":{"orderId":"502"}})");
        QVERIFY(broker.gtt_cancel(creds_, "501").success);
        QVERIFY(server.sent.last().url.endsWith("/api/oms/cancel-order/gtt?orderNo=501"));
        QVERIFY(broker.gtt_cancel(creds_, "502").success);
        QVERIFY(server.sent.last().url.endsWith("/api/oms/cancel-order/oco?orderNo=502"));
        QVERIFY(broker.gtt_cancel(creds_, "777").error.contains("no trigger order 777"));
        server.answer("/api/oms/orders/gtt", R"({"s":"no-data"})");
        QVERIFY(broker.gtt_list(creds_).data.value().isEmpty());
        server.answer("/api/oms/orders/gtt", R"({"s":"error","msg":"Internal Error occurred"})", 500);
        QVERIFY(!broker.gtt_list(creds_).success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerTradejini)
#include "tst_broker_tradejini.moc"

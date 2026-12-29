// The Samco adapter against answers from https://docs-tradeapi.samco.in/ (version 3.2).

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/samco/SamcoBroker.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerSamco : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "samco", .api_key = "KEY", .api_secret = "SECRET", .access_token = "SESSION"};

    static void list_instruments() {
        listing("IDEA", "NSE", "IDEA-EQ", "NSE", 14366);
        listing("RELIANCE", "BSE", "RELIANCE", "BSE", 500325);
        listing("M&M", "NSE", "M&M-EQ", "NSE", 2031);
        listing("NIFTY05JAN2728500CE", "NFO", "NIFTY05JAN2728500CE", "NFO", 41015, InstrumentType::CE).name = "NIFTY";
        listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL19JAN27FUT", "MFO", 600001, InstrumentType::FUT).lot_size = 100;
        listing("GOLD05FEB27FUT", "MCX", "GOLD05FEB27FUT", "MFO", 600002, InstrumentType::FUT).tick_size = 1;
        listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 77, InstrumentType::INDEX);
    }

    static Instrument& listing(const QString& symbol, const QString& exchange, const QString& brsymbol,
                               const QString& brexchange, qint64 token, InstrumentType type = InstrumentType::EQ) {
        Instrument& inst = add_listing(symbol, exchange, brsymbol, brexchange, token, type);
        inst.name = symbol;
        inst.broker_token = QString::number(token) + '_' + brexchange;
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
        return o;
    }

  private slots:
    void signs_in_with_the_key_of_an_app() {
        FakeBrokerServer server;
        server.answer("/session/token", R"({"serverTime":"29/01/26 10:46:06","status":"Success",
            "statusMessage":"Session token generated successfully","sessionToken":"eyJhbGci","accountID":"DV99999",
            "srcIp":"203.0.113.10","primaryIp":"203.0.113.10","secondaryIp":""})");
        SamcoBroker broker;
        QCOMPARE(broker.profile().credential_fields.size(), 2);
        QVERIFY(QString(broker.ws_adapter_name()).isEmpty()); // there is no live feed for it
        const auto session = broker.exchange_token(" KEY", "SECRET ", {});
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.first().json(), (QJsonObject{{"apiKey", "KEY"}, {"apiSecret", "SECRET"}}));
        QCOMPARE(session.access_token, "eyJhbGci");
        QCOMPARE(session.user_id, "DV99999");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(8, 0));
        QVERIFY(broker.refresh_session(creds_).success); // without the user
        QCOMPARE(server.sent.size(), 2);

        server.answer("/session/token",
                      R"({"status":"Failure","statusMessage":"Invalid API key","errorCode":"EOAUTH001"})", 401);
        const QString error = broker.exchange_token("DV99999", "password", {}).error;
        QVERIFY(error.startsWith("Invalid API key (EOAUTH001)") && error.contains("tradeapi.samco.in/app"));
    }

    void keeps_an_older_account_signed_in() {
        FakeBrokerServer server;
        server.answer("/accessToken/token", R"({"status":"Success","accessToken":"DAY"})");
        server.answer("/login", R"({"status":"Success","sessionToken":"OLD-SESSION"})");
        SamcoBroker broker;
        BrokerCredentials older = creds_;
        older.additional_data = R"({"secret_api_key":"PERMANENT"})";
        const auto session = broker.refresh_session(older);
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "OLD-SESSION");
        QCOMPARE(server.sent.at(0).json(), (QJsonObject{{"uid", "KEY"}, {"secretApiKey", "PERMANENT"}}));
        QCOMPARE(server.sent.at(1).json(),
                 (QJsonObject{{"userId", "KEY"}, {"password", "SECRET"}, {"accessToken", "DAY"}}));
        QVERIFY(session.additional_data.contains("PERMANENT")); // for the next time
    }

    void sends_limit_orders_by_samcos_names() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/order/placeOrder", R"({"serverTime":"22/05/24 17:17:15","status":"Success",
            "orderNumber":"240522000162545","statusMessage":"CNC Order request placed successfully",
            "exchangeOrderStatus":"PENDING","rejectionReason":""})");
        SamcoBroker broker;
        const auto placed =
            broker.place_order(creds_, order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 13.4));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "240522000162545");
        QVERIFY(placed.note.isEmpty());
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"symbolName", "IDEA"},
                                                         {"exchange", "NSE"},
                                                         {"transactionType", "BUY"},
                                                         {"orderType", "L"},
                                                         {"quantity", "75"},
                                                         {"price", "13.40"},
                                                         {"productType", "CNC"},
                                                         {"orderValidity", "DAY"},
                                                         {"afterMarketOrderFlag", "NO"}}));
        QCOMPARE(server.sent.last().headers.value("x-session-token"), "SESSION");

        UnifiedOrder o = order("NIFTY05JAN2728500CE", "NFO", OrderType::StopLossLimit, ProductType::Margin, 98, 100.05);
        o.side = OrderSide::Sell;
        o.validity = "IOC";
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        const QJsonObject option = server.sent.last().json();
        QCOMPARE(option.value("symbolName").toString(), "NIFTY05JAN2728500CE");
        QCOMPARE(option.value("orderType").toString(), "SL");
        QCOMPARE(option.value("triggerPrice").toString(), "100.05");
        QCOMPARE(option.value("productType").toString(), "NRML");
        QCOMPARE(option.value("orderValidity").toString(), "IOC");
        QCOMPARE(option.value("afterMarketOrderFlag").toString(), "YES");

        const qsizetype before = server.sent.size();
        const auto refused = [&](const UnifiedOrder& order) { return !broker.place_order(creds_, order).success; };
        QVERIFY(refused(order("NIFTY05JAN2728500CE", "NFO", OrderType::Limit, ProductType::Delivery, 98)));
        QVERIFY(refused(order("IDEA", "NSE", OrderType::Limit, ProductType::MTF, 13)));
        QVERIFY(refused(order("NOSUCH", "NSE", OrderType::Limit, ProductType::Delivery, 13)));
        const UnifiedOrder index = order("NIFTY", "NSE", OrderType::Market, ProductType::Intraday);
        QVERIFY(broker.place_order(creds_, index).error.contains("index"));
        // Lots or barrels? A hundredfold order is not worth the guess; a gold lot is one unit either way.
        QVERIFY(refused(order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, ProductType::Margin, 6000)));
        o = order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 13);
        o.validity = "GTC";
        QVERIFY(refused(o));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, (QStringList{"DAY", "IOC"})); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
        QVERIFY(!refused(order("GOLD05FEB27FUT", "MCX", OrderType::Limit, ProductType::Margin, 150000)));

        server.answer("/order/placeOrder", R"({"status":"Success","orderNumber":"7","exchangeOrderStatus":"REJECTED",
            "rejectionReason":"Your order was rejected: square off block period"})");
        const auto rejected =
            broker.place_order(creds_, order("IDEA", "NSE", OrderType::Limit, ProductType::Intraday, 13));
        QVERIFY(!rejected.success && rejected.error.startsWith("Your order was rejected"));
    }

    void a_market_order_goes_out_with_a_limit() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quote/getQuote", R"({"status":"Success","quoteDetails":{"lastTradedPrice":"1,300.00",
            "lowerCircuitLimit":"1170.00","upperCircuitLimit":"1430.00"}})");
        server.answer("/order/placeOrder", R"({"status":"Success","orderNumber":"1","exchangeOrderStatus":"OPEN"})");
        SamcoBroker broker;
        QVERIFY(broker.profile().market_orders_as_limit);
        const auto market =
            broker.place_order(creds_, order("RELIANCE", "BSE", OrderType::Market, ProductType::Delivery));
        QVERIFY2(market.success, qPrintable(market.error));
        QCOMPARE(server.sent.first().query("exchange"), "BSE");
        QCOMPARE(server.sent.last().json().value("orderType").toString(), "L");
        QCOMPARE(server.sent.last().json().value("price").toString(), "1306.50"); // half a percent above
        QVERIFY(market.note.contains("1306.50"));

        UnifiedOrder stop = order("M&M", "NSE", OrderType::StopLoss, ProductType::Intraday, 0, 3000);
        stop.side = OrderSide::Sell;
        QVERIFY(broker.place_order(creds_, stop).success);
        QCOMPARE(server.sent.last().json().value("symbolName").toString(), "M&M");
        QCOMPARE(server.sent.last().json().value("orderType").toString(), "SL");
        QCOMPARE(server.sent.last().json().value("price").toString(), "2985.00");

        server.answer("/quote/getQuote", R"({"status":"Failure","statusMessage":"No Symbol found"})");
        const qsizetype before = server.sent.size();
        QVERIFY(!broker.place_order(creds_, order("IDEA", "NSE", OrderType::Market, ProductType::Delivery)).success);
        QCOMPARE(server.sent.size(), before + 1); // it asked for the price and sent nothing
    }

    void finds_an_order_nobody_answered() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/order/placeOrder", R"({"status":"Failure","statusMessage":"Endpoint request timed out"})", 504);
        const QString now =
            QLocale::c().toString(QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()), "dd-MMM-yyyy HH:mm:ss");
        const QString row = R"({"orderNumber":"%1","exchange":"NSE","tradingSymbol":"IDEA-EQ","transactionType":"BUY",
            "productCode":"CNC","orderType":"L","orderPrice":"13.40","quantity":"75","orderTime":"%2"})";
        const auto book = [&](const QStringList& rows) {
            const QString all = R"({"status":"Success","orderBookDetails":[%1]})";
            server.answer("/order/orderBook", all.arg(rows.join(',')).toUtf8());
        };
        SamcoBroker broker;
        const auto place = [&] {
            return broker.place_order(creds_, order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 13.4));
        };
        book({row.arg("8", "06-Dec-2019 13:47:04"), row.arg("9", now)});
        QCOMPARE(place().order_id, "9");
        book({row.arg("8", "06-Dec-2019 13:47:04")}); // an older one like it is another one
        QCOMPARE(place().error, "HTTP 504: Endpoint request timed out");
        book({row.arg("8", now), row.arg("9", now)}); // which?
        QVERIFY(!place().success);
    }

    void tells_an_ended_session_from_a_refusal() {
        FakeBrokerServer server;
        list_instruments();
        SamcoBroker broker;
        const auto error = [&](const QByteArray& body, int status) {
            server.answer("/order/placeOrder", body, status);
            return broker.place_order(creds_, order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 13)).error;
        };
        QCOMPARE(error(R"({"status":"Failure","statusMessage":"The IP is not the registered static IP"})", 403),
                 "The IP is not the registered static IP");
        QCOMPARE(error(R"({"status":"Failure","validationErrors":["Invalid price."," Enter a quantity."]})", 400),
                 "Invalid price. Enter a quantity.");
        QVERIFY(error(R"({"status":"Failure","statusMessage":"Unauthorized - Session token is mandatory."})", 401)
                    .startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error(R"({"status":"Failure","statusMessage":"Session expired. Please login again."})", 400)
                    .startsWith("[TOKEN_EXPIRED]"));
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/order/orderBook", R"({"status":"Success","orderBookDetails":[
            {"orderNumber":"191206000000079","exchange":"BSE","tradingSymbol":"RELIANCE","transactionType":"BUY",
             "productCode":"MIS","orderType":"L","orderPrice":"1,560.15","quantity":"13","triggerPrice":"0.00",
             "orderStatus":"Complete","orderTime":"06-Dec-2019 13:47:04","filledQuantity":"13","averagePrice":"--",
             "fillPrice":"1560.15","exchangeOrderId":"1575608622401000995","rejectionReason":"NA","totalQuanity":"13"},
            {"orderNumber":"2","exchange":"NFO","tradingSymbol":"NIFTY2710528500CE","transactionType":"SELL",
             "productCode":"NRML","orderType":"SL","orderPrice":"98.00","quantity":"75","triggerPrice":"100.00",
             "orderStatus":"trigger pending","filledQuantity":"0","orderTime":"22/05/2024 17:17:15"},
            {"orderNumber":"3","exchange":"NSE","tradingSymbol":"IDEA-EQ","transactionType":"BUY","quantity":"10",
             "filledQuantity":"4","orderType":"L","orderPrice":"13","orderStatus":"OPEN"},
            {"orderNumber":"4","exchange":"NSE","tradingSymbol":"IDEA-EQ","transactionType":"BUY","quantity":"10",
             "orderType":"L","orderStatus":"REJECTED","rejectionReason":"Margin exceeds"}]})");
        SamcoBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 4);
        const BrokerOrderInfo done = orders.data->at(0);
        QCOMPARE(done.symbol, "RELIANCE");
        QCOMPARE(done.exchange, "BSE");
        QCOMPARE(done.status, "filled");
        QCOMPARE(done.price, 1560.15);
        QCOMPARE(done.avg_price, 1560.15);
        QCOMPARE(done.timestamp, "2019-12-06T13:47:04+05:30");
        QVERIFY(done.message.isEmpty());
        const BrokerOrderInfo stop = orders.data->at(1);
        QCOMPARE(stop.symbol, "NIFTY05JAN2728500CE"); // the 5th of January 2027 in Samco's other spelling
        QCOMPARE(stop.side, "sell");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.trigger_price, 100.0);
        QCOMPARE(stop.stop_price, 100.0);
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.timestamp, "2024-05-22T17:17:15+05:30");
        QCOMPARE(orders.data->at(2).status, "partial");
        QCOMPARE(orders.data->at(3).status, "rejected");
        QCOMPARE(orders.data->at(3).message, "Margin exceeds");

        // A stop whose target is reached becomes a limit order.
        server.answer("/order/modifyOrder/2",
                      R"({"status":"Success","statusMessage":"Order modified successfully.","ordernumber":"2"})");
        const auto changed = broker.change_order(creds_, {stop, OrderType::Limit, 75, 120, 0});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "2");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"orderType", "L"}, {"price", "120.00"}, {"orderValidity", "DAY"}}));
        QVERIFY(!broker.change_order(creds_, {orders.data->at(2), OrderType::Limit, 20, 13, 0}).success);

        server.answer("/order/cancelOrder", R"({"status":"Success","orderNumber":"2"})");
        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().query("orderNumber"), "2");

        server.answer("/order/orderBook", R"({"status":"Failure","statusMessage":"No data found"})");
        QCOMPARE(broker.get_orders(creds_).data.value().size(), 0);
        server.answer("/order/orderBook", R"({"status":"Failure","statusMessage":"Technical error"})");
        QCOMPARE(broker.get_orders(creds_).error, "Technical error");
    }

    void reads_todays_trades() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/trade/tradeBook", R"({"status":"Success","tradeBookDetails":[{"orderNumber":"191206000000079",
            "exchange":"BSE","tradingSymbol":"RELIANCE","transactionType":"BUY","productCode":"MIS","quantity":"13",
            "filledQuantity":"5","tradeNumber":"195300","tradePrice":"1,560.15","tradeDate":"06DEC2019",
            "tradeTime":"02:14:47 PM"}]})");
        SamcoBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        QCOMPARE(fills.data->first().fill_id, "195300");
        QCOMPARE(fills.data->first().symbol, "RELIANCE");
        QCOMPARE(fills.data->first().quantity, 5.0);
        QCOMPARE(fills.data->first().price, 1560.15);
        QCOMPARE(fills.data->first().timestamp, "2019-12-06T14:14:47+05:30");
    }

    void reads_positions_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("positionType=NET", R"({"status":"Success","positionDetails":[
            {"averagePrice":"1560.15","exchange":"BSE","lastTradedPrice":"1,550.00","previousClose":"1552.55",
             "productCode":"CNC","tradingSymbol":"RELIANCE","averageBuyPrice":"1560.15","averageSellPrice":"0.00",
             "boughtPrice":"28082.70","buyQuantity":"18","carryForwardQuantity":"0","multiplier":"1","netQuantity":"18",
             "soldValue":"0.00","transactionType":"BUY","realizedGainAndLoss":"0.00","unrealizedGainAndLoss":"-182.70"},
            {"averagePrice":"120","exchange":"NFO","lastTradedPrice":"100","previousClose":"110","productCode":"NRML",
             "tradingSymbol":"NIFTY2710528500CE","averageSellPrice":"0","boughtPrice":"0","buyQuantity":"0",
             "carryForwardQuantity":"75","multiplier":"1","netQuantity":"75","soldValue":"0","transactionType":"SELL",
             "realizedGainAndLoss":"0","unrealizedGainAndLoss":"1500"}]})");
        server.answer("positionType=DAY", R"({"status":"Success","positionDetails":[
            {"exchange":"BSE","productCode":"CNC","tradingSymbol":"RELIANCE","netQuantity":"18","transactionType":"BUY"},
            {"averagePrice":"0","exchange":"NSE","lastTradedPrice":"13.5","previousClose":"13","productCode":"MIS",
             "tradingSymbol":"IDEA-EQ","averageSellPrice":"13.5","boughtPrice":"130","buyQuantity":"10",
             "carryForwardQuantity":"0","multiplier":"1","netQuantity":"0","soldValue":"135","transactionType":"BUY",
             "realizedGainAndLoss":"5.00","unrealizedGainAndLoss":"0"}]})");
        SamcoBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        QCOMPARE(positions.data->at(0).quantity, 18.0);
        QCOMPARE(positions.data->at(0).pnl, -182.7);
        QCOMPARE(qRound(positions.data->at(0).day_pnl.value() * 100), -18270);
        const BrokerPosition sold = positions.data->at(1);
        QCOMPARE(sold.symbol, "NIFTY05JAN2728500CE");
        QCOMPARE(sold.quantity, -75.0);
        QCOMPARE(sold.side, "SHORT");
        QCOMPARE(sold.pnl, 1500.0);
        QCOMPARE(sold.day_pnl.value(), 750.0); // since yesterday's 110
        QCOMPARE(sold.multiplier, 1.0);
        const BrokerPosition closed = positions.data->at(2);
        QCOMPARE(closed.symbol, "IDEA");
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, 5.0);
        QCOMPARE(closed.day_pnl.value(), 5.0);
        // Two of a hundred barrels each, as its own result shows.
        server.answer("positionType=NET", R"({"status":"Success","positionDetails":[{"averagePrice":"6000",
            "exchange":"MCX","lastTradedPrice":"6010","productCode":"NRML","tradingSymbol":"CRUDEOIL27JANFUT",
            "netQuantity":"2","transactionType":"BUY","multiplier":"100","unrealizedGainAndLoss":"2000"}]})");
        const BrokerPosition crude = broker.get_positions(creds_).data.value().first();
        QCOMPARE(crude.multiplier, 100.0);
        QCOMPARE(crude.pnl, 2000.0);
        server.answer("positionType=DAY", R"({"status":"Failure","statusMessage":"Technical error"})");
        QVERIFY(!broker.get_positions(creds_).success); // half a book is no book

        server.answer("/holding/getHoldings", R"({"status":"Success","holdingDetails":[{"averagePrice":"1500.00",
            "exchange":"BSE","lastTradedPrice":"1,550.00","tradingSymbol":"RELIANCE","holdingsQuantity":"3",
            "collateralQuantity":"2"},{"averagePrice":"0.00","exchange":"BSE","lastTradedPrice":"1,550.00",
            "tradingSymbol":"RELIANCE","holdingsQuantity":"1"}]})");
        const auto holdings = broker.get_holdings(creds_);
        QCOMPARE(holdings.data.value().size(), 2);
        QCOMPARE(holdings.data->last().current_value, 1550.0);
        QCOMPARE(holdings.data->last().pnl, 0.0); // shares that were given: what they made is not known
        QCOMPARE(holdings.data->first().symbol, "RELIANCE");
        QCOMPARE(holdings.data->first().quantity, 3.0); // the pledged ones are in it
        QCOMPARE(holdings.data->first().pnl, 150.0);

        server.answer("/limit/getLimits", R"({"status":"Success","equityLimit":{"grossAvailableMargin":"1000.00",
            "marginUsed":"250","netAvailableMargin":"750.00"},"commodityLimit":{"netAvailableMargin":"750.00"}})");
        const auto funds = broker.get_funds(creds_);
        QCOMPARE(funds.data->available_balance, 750.0);
        QCOMPARE(funds.data->total_balance, 1000.0);
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quote/multiQuote", R"({"status":"Success","multiQuotes":[
            {"exchange":"NSE","symbolName":"IDEA","tradingSymbol":"IDEA-EQ","totalTradeVolume":"4311783",
             "symbol":"14366_NSE","lastTradePrice":"13.50","open":"13.10","close":"13.50","previousClose":"13.00",
             "low":"13.00","high":"13.60","bidSize":"782","bidPrice":"13.45","askSize":"5","askPrice":"13.50"},
            {"exchange":"MCX","symbol":"600001_MFO","tradingSymbol":"CRUDEOIL27JANFUT","lastTradePrice":"6000",
             "openInterest":"110","previousOpenInterest":"100"}]})");
        server.answer("/quote/indexQuote", R"({"status":"Success","indexDetails":[{"indexName":"NIFTY 50",
            "spotPrice":24000.5,"openValue":23950,"highValue":24100,"lowValue":23900,"closeValue":23900}]})");
        SamcoBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"IDEA", "NIFTY", "MCX:CRUDEOIL19JAN27FUT", "BSE:RELIANCE"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 3);
        QCOMPARE(server.sent.first().json(), (QJsonObject{{"NSE", QJsonArray{"IDEA"}},
                                                          {"MFO", QJsonArray{"CRUDEOIL19JAN27FUT"}},
                                                          {"BSE", QJsonArray{"RELIANCE"}}}));
        const BrokerQuote share = quotes.data->at(0);
        QCOMPARE(share.symbol, "IDEA");
        QCOMPARE(share.close, 13.0);
        QCOMPARE(share.change, 0.5);
        QCOMPARE(share.bid_size, 782.0);
        QCOMPARE(quotes.data->at(1).symbol, "MCX:CRUDEOIL19JAN27FUT");
        QCOMPARE(quotes.data->at(1).oi_change_pct, 10.0);
        QCOMPARE(quotes.data->at(2).symbol, "NIFTY");
        QCOMPARE(quotes.data->at(2).ltp, 24000.5);
        QCOMPARE(server.sent.last().query("indexName"), "NIFTY 50");

        server.answer("/quote/getQuote", R"({"status":"Success","quoteDetails":{"lastTradedPrice":"09.95",
            "totalTradedVolume":"263600","bestBids":[{"number":"1","quantity":"200","price":"9.6"}],
            "bestAsks":[{"number":"1","quantity":"200","price":"10.2"},{"number":"2","quantity":"0","price":"0"}]}})");
        const auto depth = broker.get_market_depth(creds_, "M&M", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(server.sent.last().query("symbolName"), "M&M");
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->asks.size(), 1);
        QCOMPARE(depth.data->ltp, 9.95);
    }

    void daily_history_includes_today() {
        FakeBrokerServer server;
        list_instruments();
        const QDateTime now = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone());
        const QString today = now.date().toString(Qt::ISODate);
        const QString yesterday = now.date().addDays(-1).toString(Qt::ISODate);
        const QString past = R"({"status":"Success","historicalCandleData":[{"date":"%1","open":"689.9",
            "high":"694.0","low":"682.75","close":"688.0","ltp":"688.0","volume":"600344"}]})";
        server.answer("/history/candleData", past.arg(yesterday).toUtf8());
        const QString minutes = R"({"status":"Success","intradayCandleData":[
            {"dateTime":"%1 09:15:00","open":"10","high":"12","low":"9","close":"11","volume":"5"},
            {"dateTime":"%1 09:30:00","open":"11","high":"15","low":"10","close":"14","volume":"6"}]})";
        server.answer("/intraday/candleData", minutes.arg(today).toUtf8());
        SamcoBroker broker;
        const auto days = broker.get_history(creds_, "BSE:RELIANCE", "1D", yesterday, today);
        QVERIFY2(days.success, qPrintable(days.error));
        QCOMPARE(days.data->size(), 2);
        QCOMPARE(server.sent.first().query("exchange"), "BSE");
        const BrokerCandle bar = days.data->last();
        QCOMPARE(bar.timestamp, QDateTime(now.date(), QTime(0, 0), ist_zone()).toMSecsSinceEpoch());
        QCOMPARE(bar.open, 10.0);
        QCOMPARE(bar.high, 15.0);
        QCOMPARE(bar.close, 14.0);
        QCOMPARE(bar.volume, 11.0);

        // The minutes of an index come under another name than documented.
        server.answer("/intraday/indexCandleData", R"({"status":"Success","intradayCandleData":[
            {"dateTime":"2019-11-11 09:15:00","open":"1","high":"2","low":"1","close":"2","volume":"0"},
            {"dateTime":"2019-11-11 09:20:00","open":"2","high":"3","low":"2","close":"3","volume":"0"}]})");
        const auto ten = broker.get_history(creds_, "NIFTY", "10", "2019-11-11", "2019-11-11");
        QVERIFY2(ten.success, qPrintable(ten.error));
        QCOMPARE(server.sent.last().query("indexName"), "NIFTY 50");
        QCOMPARE(server.sent.last().query("interval"), "5");
        QCOMPARE(server.sent.last().query("fromDate"), "2019-11-11 00:00:00");
        QCOMPARE(ten.data->size(), 1);
        QCOMPARE(ten.data->first().timestamp, 1573443900000LL); // 09:15 in India
        QCOMPARE(ten.data->first().close, 3.0);
    }

    void works_out_margins_of_contracts() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/spanMargin", R"({"status":"Success","spanDetails":{"estimatedOrderValue":"423.63",
            "marginRequired":"423.63","exposureMargin":"0.00","totalMargin":"423.63"}})");
        SamcoBroker broker;
        const UnifiedOrder leg = order("NIFTY05JAN2728500CE", "NFO", OrderType::Limit, ProductType::Margin, 6.15);
        const auto one = broker.get_order_margins(creds_, leg);
        QVERIFY2(one.success, qPrintable(one.error));
        QCOMPARE(one.data->total, 423.63);
        QCOMPARE(server.sent.last().json().value("request").toArray().at(0).toObject(),
                 (QJsonObject{{"exchange", "NFO"},
                              {"tradingSymbol", "NIFTY05JAN2728500CE"},
                              {"qty", "75"},
                              {"transactionType", "BUY"},
                              {"price", "6.15"},
                              {"productType", "NRML"},
                              {"orderType", "L"}}));
        server.answer("/spanMargin", R"({"status":"Success","spanDetails":{"totalRequirement":"98,000.00"}})");
        QCOMPARE(broker.get_basket_margins(creds_, {leg, leg}).data->final_margin, 98000.0);
        QVERIFY(!broker.get_order_margins(creds_, order("IDEA", "NSE", OrderType::Limit, ProductType::Delivery, 13))
                     .success);
    }

    void trigger_orders_and_pairs_wait_there() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/gttoco/addGtt",
                      R"({"status":"Success","statusMessage":"GTT CREATED","gttSummaryId":"140954"})");
        server.answer("/gttoco/addOco",
                      R"({"status":"Success","statusMessage":"GTT CREATED","gttSummaryId":"670745"})");
        SamcoBroker broker;
        GttOrder gtt;
        gtt.symbol = "IDEA";
        gtt.exchange = "NSE";
        gtt.triggers = {{10.5, 10.4, 25, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        const auto single = broker.gtt_place(creds_, gtt);
        QVERIFY2(single.success, qPrintable(single.error));
        QCOMPARE(single.gtt_id, "140954");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"exchange", "NSE"},
                                                         {"symbolName", "IDEA"},
                                                         {"transactionType", "SELL"},
                                                         {"quantity", "25"},
                                                         {"productType", "CNC"},
                                                         {"orderType", "L"},
                                                         {"triggerPrice", "10.50"},
                                                         {"limitPrice", "10.40"},
                                                         {"marketProtection", ""}}));
        gtt.type = GttOrderType::OCO;
        gtt.triggers.append({13.5, 13.5, 25, OrderSide::Sell, OrderType::Limit, ProductType::Delivery});
        const auto pair = broker.gtt_place(creds_, gtt);
        QCOMPARE(pair.gtt_id, "oco-670745");
        QCOMPARE(server.sent.last().json().value("targetTriggerPrice").toString(), "13.50");
        QCOMPARE(server.sent.last().json().value("stoplossTriggerPrice").toString(), "10.50");
        QCOMPARE(server.sent.last().json().value("stoplossLimitPrice").toString(), "10.40");

        server.answer("listType=active", R"({"status":"Success","orderDetails":[{"summary":{"symbol":"14366_NSE",
            "symbolName":"IDEA","orderType":"L","productType":"CNC","gttType":"OCO","createdAt":"2024-02-28 17:52:27",
            "deletedAt":"","gttSummaryId":"670745"},"triggers":{"stopLoss":{"quantity":"25","limitPrice":"10.40",
            "triggerPrice":"10.50","transactionType":"SELL","rejectReason":""},"target":{"quantity":"25",
            "limitPrice":"13.50","triggerPrice":"13.50","transactionType":"SELL","rejectReason":""}}}]})");
        server.answer("listType=triggered", R"({"status":"Success","orderDetails":[{"summary":{"symbol":"14366_NSE",
            "symbolName":"IDEA","orderType":"L","productType":"CNC","gttSummaryId":"136027","deletedAt":""},
            "triggers":{"gtt":{"quantity":"1","limitPrice":"13.25","triggerPrice":"13.50","transactionType":"BUY",
            "rejectReason":"","orderNumber":"5"}}}]})");
        server.answer("listType=expired", R"({"status":"Failure","statusMessage":"No data found"})");
        const auto list = broker.gtt_list(creds_);
        QVERIFY2(list.success, qPrintable(list.error));
        QCOMPARE(list.data->size(), 2);
        const GttOrder waiting = list.data->at(0);
        QCOMPARE(waiting.gtt_id, "oco-670745");
        QCOMPARE(waiting.symbol, "IDEA");
        QCOMPARE(waiting.type, GttOrderType::OCO);
        QCOMPARE(waiting.status, "active");
        QCOMPARE(waiting.created_at, "2024-02-28T17:52:27+05:30");
        QCOMPARE(waiting.triggers.at(0).trigger_price, 10.5); // the stop first, as it is asked for
        QCOMPARE(waiting.triggers.at(1).trigger_price, 13.5);
        QCOMPARE(list.data->at(1).gtt_id, "136027");
        QCOMPARE(list.data->at(1).status, "triggered");

        // A changed one has another number from then on.
        server.answer("/gttoco/modifyOco",
                      R"({"status":"Success","statusMessage":"GTT MODIFIED","gttSummaryId":"671170"})");
        GttOrder updated = waiting;
        updated.triggers[1].trigger_price = updated.triggers[1].limit_price = 14;
        const auto changed = broker.gtt_modify(creds_, waiting.gtt_id, updated);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "oco-671170");
        QCOMPARE(server.sent.last().json().value("gttSummaryId").toInteger(), 670745);
        server.answer("/gttoco/deleteOco", R"({"status":"Success","gttSummaryId":"671170"})");
        QVERIFY(broker.gtt_cancel(creds_, "oco-671170").success);
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"gttSummaryId", 671170}}));

        gtt.triggers[0].product = gtt.triggers[1].product = ProductType::Intraday;
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerSamco)
#include "tst_broker_samco.moc"

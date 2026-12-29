// The Alice Blue adapter against answers from https://ant.aliceblueonline.com/productdocumentation/.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/aliceblue/AliceBlueBroker.h"

#include <QCryptographicHash>
#include <QTest>

using namespace fincept::trading;

class TstBrokerAliceBlue : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "aliceblue", .access_token = "SESSION", .user_id = "912444"};

    static void list_instruments() {
        add_listing("ACC", "NSE", "ACC-EQ", "NSE", 22);
        add_listing("IDEA", "NSE", "IDEA-EQ", "NSE", 14366);
        add_listing("IDEA", "BSE", "IDEA", "BSE", 532822);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 26000, InstrumentType::INDEX);
        add_listing("NIFTY25AUG2623600CE", "NFO", "NIFTY25AUG26C23600", "NFO", 61517, InstrumentType::CE);
        add_listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL19JAN27", "MCX", 460125, InstrumentType::FUT).tick_size = 1;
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

    static QJsonObject first(const SentRequest& request) {
        return QJsonDocument::fromJson(request.body).array().at(0).toObject();
    }

    static QByteArray ok(const QByteArray& result) {
        return R"({"status":"Ok","message":"Success","result":)" + result + '}';
    }

  private slots:
    void signs_in_with_the_address_the_sign_in_ends_at() {
        FakeBrokerServer server;
        server.answer("/v1/vendor/getUserDetails", R"({"stat":"Ok","clientId":"912444","userSession":"eyJhbGci"})");
        server.answer("WsSess", ok(R"([{"Status":"OK"}])"));
        AliceBlueBroker broker;
        const auto session =
            broker.exchange_token("typed", "SECRET", "https://127.0.0.1/?authCode=K7%2BQ&userId=912444&appcode=ABC");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "eyJhbGci");
        QCOMPARE(session.user_id, "912444");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 0));
        const QByteArray sum = QCryptographicHash::hash("912444K7+QSECRET", QCryptographicHash::Sha256).toHex();
        QCOMPARE(server.sent.first().json(), (QJsonObject{{"checkSum", QString::fromLatin1(sum)}}));
        // The live feed needs a session of its own.
        QCOMPARE(server.sent.size(), 3);
        QVERIFY(server.sent.last().url.endsWith("/v1/profile/createWsSess"));
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"source", "API"}, {"userId", "912444"}}));
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer eyJhbGci");

        QVERIFY(broker.exchange_token("912444", "SECRET", "K7+Q").success); // the code alone
        QCOMPARE(server.sent.at(3).json(), server.sent.first().json());

        server.answer("/v1/vendor/getUserDetails", R"({"stat":"Not_ok","emsg":"Invalid auth code"})");
        const auto refused = broker.exchange_token("912444", "SECRET", "K7+Q");
        QVERIFY(!refused.success);
        QVERIFY(refused.error.startsWith("Invalid auth code") && refused.error.contains("appcode"));
    }

    void sends_orders_by_their_number() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/placeorder",
                      ok(R"([{"brokerOrderId":"26081900044170","requestTime":"10:25:03 19-08-2026"}])"));
        AliceBlueBroker broker;
        const auto placed =
            broker.place_order(creds_, order("ACC", "NSE", OrderType::Limit, ProductType::Delivery, 1120.15));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "26081900044170");
        QCOMPARE(first(server.sent.last()), (QJsonObject{{"exchange", "NSE"},
                                                         {"instrumentId", "22"},
                                                         {"transactionType", "BUY"},
                                                         {"quantity", 75},
                                                         {"product", "LONGTERM"},
                                                         {"orderComplexity", "REGULAR"},
                                                         {"orderType", "LIMIT"},
                                                         {"validity", "DAY"},
                                                         {"price", 1120.15},
                                                         {"slLegPrice", 0},
                                                         {"targetLegPrice", 0},
                                                         {"slTriggerPrice", 0},
                                                         {"disclosedQuantity", 0},
                                                         {"marketProtectionPercent", ""},
                                                         {"trailingSlAmount", ""},
                                                         {"orderTag", "fin7f3a9c1e4b2d90817"}}));

        UnifiedOrder o = order("IDEA", "BSE", OrderType::StopLoss, ProductType::Intraday, 0, 6.95);
        o.side = OrderSide::Sell;
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(first(server.sent.last()).value("orderType").toString(), "SLM");
        QCOMPARE(first(server.sent.last()).value("slTriggerPrice").toDouble(), 6.95);
        QCOMPARE(first(server.sent.last()).value("price").toDouble(), 0.0);
        QCOMPARE(first(server.sent.last()).value("orderComplexity").toString(), "AMO");
        QCOMPARE(first(server.sent.last()).value("exchange").toString(), "BSE");

        o = order("NIFTY25AUG2623600CE", "NFO", OrderType::StopLossLimit, ProductType::Margin, 98.5, 100);
        o.validity = "IOC";
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(first(server.sent.last()).value("product").toString(), "NRML");
        QCOMPARE(first(server.sent.last()).value("orderType").toString(), "SL");
        QCOMPARE(first(server.sent.last()).value("validity").toString(), "IOC");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refused = [&](const UnifiedOrder& order) { return !broker.place_order(creds_, order).success; };
        QVERIFY(refused(order("NIFTY25AUG2623600CE", "NFO", OrderType::Limit, ProductType::Delivery, 98)));
        QVERIFY(refused(order("ACC", "NSE", OrderType::Limit, ProductType::Margin, 98)));
        QVERIFY(refused(order("ACC", "NSE", OrderType::Limit, ProductType::BracketOrder, 98)));
        QVERIFY(refused(order("NOSUCH", "NSE", OrderType::Limit, ProductType::Delivery, 98)));
        const UnifiedOrder index = order("NIFTY", "NSE", OrderType::Market, ProductType::Intraday);
        QVERIFY(broker.place_order(creds_, index).error.contains("index"));
        o = order("ACC", "NSE", OrderType::Limit, ProductType::Delivery, 98);
        o.validity = "GTC";
        QVERIFY(refused(o));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, (QStringList{"DAY", "IOC"})); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
    }

    void says_what_its_codes_mean() {
        FakeBrokerServer server;
        list_instruments();
        AliceBlueBroker broker;
        const auto error = [&](const QByteArray& body, int status = 200) {
            server.answer("/orders/placeorder", body, status);
            return broker.place_order(creds_, order("ACC", "NSE", OrderType::Limit, ProductType::Delivery, 1120)).error;
        };
        QCOMPARE(error(R"({"status":"Not_ok","message":"EC954","result":[]})"),
                 "The quantity is not a multiple of the lot size. (EC954)");
        QCOMPARE(error(R"({"status":"Not_ok","message":"EC777"})"), "Alice Blue refused it. (EC777)");
        // A refusal inside an answer that is "Ok"
        QCOMPARE(error(ok(R"([{"status":"Not_ok","message":"EC947","brokerOrderId":""}])")),
                 "Alice Blue does not know this instrument. (EC947)");
        QVERIFY(error(ok("[]")).contains("outcome unknown"));
        // Only these say that the session is over.
        QCOMPARE(error(R"({"status":"Not_ok","message":"EC087"})"), "[TOKEN_EXPIRED] Session expired. (EC087)");
        QCOMPARE(error(R"({"stat":"Not_Ok","emsg":"Session Expired"})"), "[TOKEN_EXPIRED] Session Expired");
        QVERIFY(error("{}", 401).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(!error("{}", 403).contains("TOKEN"));
        server.answer("/limits/", "{}", 403);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
    }

    void tries_the_other_name_of_a_carried_contract() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/placeorder", R"({"status":"Not_ok","message":"EC092"})");
        AliceBlueBroker broker;
        const auto future = order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, ProductType::Margin, 6000);
        QVERIFY(!broker.place_order(creds_, future).success);
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(first(server.sent.at(0)).value("product").toString(), "NRML");
        QCOMPARE(first(server.sent.at(1)).value("product").toString(), "LONGTERM");
        // Not after any other refusal, and never without an answer.
        for (const char* text : {"EC912", "Internal server error"}) {
            server.sent.clear();
            server.answer("/orders/placeorder", QByteArray(R"({"status":"Not_ok","message":")") + text + "\"}",
                          text[0] == 'I' ? 500 : 200);
            server.answer("/orders/book", R"({"status":"Not_ok","message":"EC916"})");
            QVERIFY(!broker.place_order(creds_, future).success);
            QCOMPARE(std::count_if(server.sent.begin(), server.sent.end(),
                                   [](const SentRequest& r) { return r.url.endsWith("placeorder"); }),
                     1);
        }
        server.answer("/orders/book", ok(R"([{"brokerOrderId":"7","orderTag":"fin7f3a9c1e4b2d90817"}])"));
        QCOMPARE(broker.place_order(creds_, future).order_id, "7"); // it had got through
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/book", ok(R"([{"clientId":"912444","brokerOrderId":"25071400112229","exchange":"NSE",
            "exchangeOrderId":"","formattedInstrumentName":"ACC-EQ","tradingSymbol":"ACC","instrumentId":"22",
            "transactionType":"BUY","quantity":30,"product":"LONGTERM","orderType":"LIMIT","price":1120.15,
            "averageTradedPrice":0,"slTriggerPrice":0,"orderTime":"","filledQuantity":0,"orderStatus":"REJECTED",
            "rejectionReason":"ORA:Price 1120.15 is not a multiple of tick size 0.10 "},
            {"brokerOrderId":"2","exchange":"NFO","tradingSymbol":"NIFTY25AUG26C23600","instrumentId":"61517",
             "transactionType":"SELL","quantity":75,"product":"LONGTERM","orderType":"SL","price":98.5,"slTriggerPrice":100,
             "filledQuantity":0,"orderStatus":"TRIGGER PENDING","orderTime":"2026-08-19 10:25:03"},
            {"brokerOrderId":"3","exchange":"NSE","tradingSymbol":"IDEA-EQ","instrumentId":"14366","transactionType":"BUY",
             "quantity":10,"filledQuantity":4,"averageTradedPrice":6.9,"orderType":"LIMIT","price":7,"orderStatus":"OPEN"},
            {"brokerOrderId":"4","exchange":"NSE","tradingSymbol":"IDEA-EQ","instrumentId":"14366",
             "orderStatus":"after market order req received"},
            {"brokerOrderId":"5","exchange":"NSE","tradingSymbol":"IDEA-EQ","instrumentId":"14366",
             "orderStatus":"cancelled after market order"}])"));
        AliceBlueBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 5);
        const BrokerOrderInfo rejected = orders.data->at(0);
        QCOMPARE(rejected.symbol, "ACC");
        QCOMPARE(rejected.status, "rejected");
        QCOMPARE(rejected.message, "ORA:Price 1120.15 is not a multiple of tick size 0.10");
        QCOMPARE(rejected.order_type, "limit");
        QVERIFY(rejected.timestamp.isEmpty());
        const BrokerOrderInfo stop = orders.data->at(1);
        QCOMPARE(stop.symbol, "NIFTY25AUG2623600CE");
        QCOMPARE(stop.exchange, "NFO");
        QCOMPARE(stop.side, "sell");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.trigger_price, 100.0);
        QCOMPARE(stop.stop_price, 100.0);
        QCOMPARE(stop.product_type, "NRML");
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.timestamp, "2026-08-19T10:25:03+05:30");
        QCOMPARE(orders.data->at(2).status, "partial");
        QCOMPARE(orders.data->at(3).status, "pending");
        QCOMPARE(orders.data->at(4).status, "cancelled");

        // A stop whose target is reached becomes a limit order.
        server.answer("/orders/modify", ok(R"([{"brokerOrderId":"2","requestTime":"10:25:03 19-08-2026"}])"));
        const auto changed = broker.change_order(creds_, {stop, OrderType::Limit, 75, 120.05, 0});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "2");
        const QJsonObject body = server.sent.last().json();
        QCOMPARE(body.value("brokerOrderId").toString(), "2");
        QCOMPARE(body.value("orderType").toString(), "LIMIT");
        QCOMPARE(body.value("price").toDouble(), 120.05);
        QCOMPARE(body.value("slTriggerPrice").toDouble(), 0.0);
        QCOMPARE(body.value("quantity").toInt(), 75);
        QVERIFY(!broker.change_order(creds_, {orders.data->at(2), OrderType::Limit, 10, 7.1, 0}).success);
        server.answer("/orders/modify", R"({"status":"Not_ok","message":"EC993"})");
        QCOMPARE(broker.change_order(creds_, {stop, OrderType::Limit, 75, 120, 0}).error,
                 "The order can no longer be changed. (EC993)");

        server.answer("/orders/cancel", ok(R"([{"brokerOrderId":"2","requestTime":"10:25:03 19-08-2026"}])"));
        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"brokerOrderId", "2"}}));

        server.answer("/orders/book", R"({"status":"Not_ok","message":"EC916"})");
        QCOMPARE(broker.get_orders(creds_).data.value().size(), 0);
        server.answer("/orders/book", R"({"status":"Not_ok","message":"Failed to retrieve the order book."})");
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_todays_trades() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/trades", ok(R"([{"brokerOrderId":"250526000005634","exchangeOrderId":"1100000067912030",
            "exchangeTradeId":"207745115","formattedInstrumentName":"IDEA","tradingSymbol":"IDEA-EQ","instrumentId":"14366",
            "exchange":"NSE","transactionType":"BUY","product":"LONGTERM","orderType":"MARKET","tradedPrice":6.95,
            "filledQuantity":1,"orderTime":"2025-05-26 14:27:43","fillTimestamp":"2025-05-26 14:27:43","orderTag":"--"},
            {"brokerOrderId":"8","exchange":"NSE","tradingSymbol":"IDEA-EQ","instrumentId":"14366","transactionType":"SELL",
             "tradedPrice":7,"filledQuantity":2,"fillTimestamp":"04-03-2026 15:21:01"}])"));
        AliceBlueBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 2);
        QCOMPARE(fills.data->at(0).fill_id, "207745115");
        QCOMPARE(fills.data->at(0).symbol, "IDEA");
        QCOMPARE(fills.data->at(0).side, OrderSide::Buy);
        QCOMPARE(fills.data->at(0).price, 6.95);
        QCOMPARE(fills.data->at(0).timestamp, "2025-05-26T14:27:43+05:30");
        QCOMPARE(fills.data->at(1).side, OrderSide::Sell);
        QCOMPARE(fills.data->at(1).timestamp, "2026-03-04T15:21:01+05:30");
        server.answer("/orders/trades", R"({"status":"Not_ok","message":"No trades found for this user."})");
        QCOMPARE(broker.get_fills(creds_).data.value().size(), 0);
    }

    void prices_the_positions_it_reads() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v1/positions",
                      ok(R"([{"instrumentId":"61517","tradingSymbol":"NIFTY25AUG26C23600","exchange":"NFO",
            "product":"NRML","netQuantity":-75,"netAveragePrice":120,"overnightQuantity":-75,"dayBuyQuantity":0,
            "daySellQuantity":0,"dayBuyPrice":0,"daySellPrice":0,"multiplier":1,"previousDayClose":null,"realizedPnl":0},
            {"instrumentId":"460125","tradingSymbol":"CRUDEOIL19JAN27","exchange":"MCX","product":"MIS","netQuantity":2,
             "netAveragePrice":6000,"overnightQuantity":0,"dayBuyQuantity":3,"dayBuyPrice":6000,"daySellQuantity":1,
             "daySellPrice":6010,"multiplier":100,"realizedPnl":1000},
            {"instrumentId":"14366","tradingSymbol":"IDEA-EQ","exchange":"NSE","product":"CNC","netQuantity":0,
             "netAveragePrice":0,"overnightQuantity":0,"dayBuyQuantity":10,"dayBuyPrice":7,"daySellQuantity":10,
             "daySellPrice":7.5,"multiplier":1,"realizedPnl":5},
            {"instrumentId":"22","tradingSymbol":"ACC-EQ","exchange":"NSE","product":"CNC","netQuantity":0,"realizedPnl":0}])"));
        server.answer("/chart/get/multi/ohlc", ok(R"([{"e":"NFO","ltp":100,"tk":"61517","close":110},
            {"e":"MCX","ltp":6020,"tk":"460125","close":5990}])"));
        AliceBlueBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        const BrokerPosition sold = positions.data->at(0);
        QCOMPARE(sold.symbol, "NIFTY25AUG2623600CE");
        QCOMPARE(sold.side, "SHORT");
        QCOMPARE(sold.quantity, -75.0);
        QCOMPARE(sold.ltp, 100.0);
        QCOMPARE(sold.pnl, 1500.0);
        QCOMPARE(sold.day_pnl.value(), 750.0); // since yesterday's 110
        QCOMPARE(sold.multiplier, 1.0);
        const BrokerPosition crude = positions.data->at(1);
        QCOMPARE(crude.pnl, 1000 + 2 * 20 * 100.0); // lots of 100 barrels
        QCOMPARE(crude.multiplier, 100.0);
        QCOMPARE(crude.day_pnl.value(), 5000.0);
        const BrokerPosition closed = positions.data->at(2);
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, 5.0);
        QCOMPARE(closed.day_pnl.value(), 5.0);
        QCOMPARE(broker.closing_order(sold).product_type, ProductType::Margin);

        // Without prices: what was booked, and no invented result of the day.
        server.answer("/chart/get/multi/ohlc", R"({"status":"Not_ok","message":"EC003"})");
        const auto unpriced = broker.get_positions(creds_);
        QCOMPARE(unpriced.data->at(1).pnl, 1000.0);
        QVERIFY(!unpriced.data->at(1).day_pnl);

        server.answer("/v1/positions", R"({"status":"Not_ok","message":"EC920"})");
        QCOMPARE(broker.get_positions(creds_).data.value().size(), 0);
        server.answer("/v1/positions", R"({"status":"Not_ok","message":"EC919"})");
        QCOMPARE(broker.get_positions(creds_).error, "Alice Blue could not read the positions. (EC919)");
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/holdings/CNC",
                      ok(R"([{"isin":"INE669E01016","nseInstrumentId":"14366","bseInstrumentId":"532822",
            "nseTradingSymbol":"IDEA-EQ","bseTradingSymbol":"IDEA","previousDayClose":7.17,"product":"DELIVERY",
            "averageTradedPrice":7.17,"dpQuantity":36,"totalQuantity":0,"t1Quantity":4,"ltp":8.17,"sellableQty":2},
            {"nseInstrumentId":"14366","nseTradingSymbol":"IDEA-EQ","averageTradedPrice":0,"totalQuantity":2,
            "ltp":8.17}])"));
        server.answer("/holdings/MTF", R"({"status":"Not_ok","message":"EC922"})");
        AliceBlueBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 2);
        QCOMPARE(holdings.data->last().current_value, 2 * 8.17);
        QCOMPARE(holdings.data->last().pnl, 0.0); // shares that were given: what they made is not known
        QCOMPARE(holdings.data->first().symbol, "IDEA");
        QCOMPARE(holdings.data->first().exchange, "NSE");
        QCOMPARE(holdings.data->first().quantity, 40.0); // T1 included
        QCOMPARE(holdings.data->first().prev_close, 7.17);
        QCOMPARE(holdings.data->first().pnl, 40.0);
        server.answer("/holdings/CNC", R"({"status":"Not_ok","message":"EC921"})");
        QVERIFY(!broker.get_holdings(creds_).success);

        server.answer("/limits/", ok(R"([{"tradingLimit":9000.5,"openingCashLimit":10000,"collateralMargin":2000,
            "utilizedMargin":999.5}])"));
        const auto funds = broker.get_funds(creds_);
        QCOMPARE(funds.data->available_balance, 9000.5);
        QCOMPARE(funds.data->used_margin, 999.5);
        QCOMPARE(funds.data->total_balance, 10000.0);
        server.answer("/limits/",
                      ok(R"([{"tradingLimit":0,"openingCashLimit":50.0000,"intradayPayin":0,"collateralMargin":0,
            "utilizedMargin":0,"blockedForPayout":0}])"));
        QCOMPARE(broker.get_funds(creds_).data->available_balance, 50.0);
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/chart/get/multi/ohlc", ok(R"([{"e":"NSE","ltp":1350.9,"poi":0.0,"ft":"10:57","volume":115383.0,
            "high":1360.2,"avg":"1349.03","low":1332.0,"tk":"22","oi":0.0,"close":1340.9,"open":1350.9},
            {"e":"NFO","ltp":517.8,"poi":200000,"tk":"61517","oi":250000,"close":500,"volume":75}])"));
        AliceBlueBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NSE:ACC", "NFO:NIFTY25AUG2623600CE", "BSE:IDEA"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 2);
        QCOMPARE(quotes.data->at(0).symbol, "NSE:ACC");
        QCOMPARE(quotes.data->at(0).ltp, 1350.9);
        QCOMPARE(quotes.data->at(0).change, 10.0);
        QCOMPARE(quotes.data->at(0).volume, 115383.0);
        QCOMPARE(quotes.data->at(1).oi, 250000);
        QCOMPARE(quotes.data->at(1).oi_change_pct, 25.0);
        QCOMPARE(server.sent.size(), 3); // one call for each exchange
        for (const SentRequest& request : std::as_const(server.sent))
            QCOMPARE(QJsonDocument::fromJson(request.body).array().size(), 1);

        // An index goes by the name its history documents, then by that of the list.
        server.sent.clear();
        QCOMPARE(broker.get_quotes(creds_, {"NIFTY"}).data.value().size(), 0);
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(first(server.sent.at(0)), (QJsonObject{{"exchange", "NSE::index"}, {"token", "26000"}}));
        QCOMPARE(first(server.sent.at(1)), (QJsonObject{{"exchange", "NSE"}, {"token", "26000"}}));
        server.answer("/chart/get/multi/ohlc", ok(R"([{"e":"NSE","ltp":24000,"tk":"26000","close":23900}])"));
        QCOMPARE(broker.get_quotes(creds_, {"NIFTY"}).data->first().ltp, 24000.0);

        server.answer("/chart/get/multi/ohlc", "{}", 401);
        QVERIFY(broker.get_quotes(creds_, {"ACC"}).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void history_starts_with_the_minute() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/api/chart/history", R"({"stat":"Ok","result":[
            {"volume":10.0,"high":23727.45,"low":23675.25,"time":"2026-05-19 09:15:59","close":23715.65,"open":23675.3},
            {"volume":5.0,"high":23727.95,"low":23693.6,"time":"2026-05-19 09:16:59","close":23727.4,"open":23716.9},
            {"volume":1.0,"high":23734.3,"low":23698.3,"time":"2026-05-19 09:20:59","close":23731.5,"open":23723.4}]})");
        AliceBlueBroker broker;
        const auto minutes = broker.get_history(creds_, "NSE:ACC:22", "1m", "2026-05-19", "2026-05-19");
        QVERIFY2(minutes.success, qPrintable(minutes.error));
        QCOMPARE(minutes.data->size(), 3);
        QCOMPARE(minutes.data->first().timestamp, 1779162300000LL); // 09:15 in India
        QCOMPARE(server.sent.last().json().value("exchange").toString(), "NSE");
        QCOMPARE(server.sent.last().json().value("resolution").toString(), "1");
        QCOMPARE(server.sent.last().json().value("from").toString(), "1779129000000");
        const auto five = broker.get_history(creds_, "NIFTY", "5", "2026-05-19", "2026-05-19");
        QCOMPARE(server.sent.last().json().value("exchange").toString(), "NSE::index");
        QCOMPARE(five.data->size(), 2);
        QCOMPARE(five.data->first().volume, 15.0);
        QCOMPARE(five.data->first().close, 23727.4);

        // A day's end is asked for at the next midnight of the server, and no year in one go.
        server.sent.clear();
        server.answer("/api/chart/history", R"({"stat":"Ok","result":[
            {"time":"2025-03-31 00:00:00","open":1,"high":2,"low":1,"close":2,"volume":3},
            {"time":"2025-04-01 00:00:00","open":1,"high":2,"low":1,"close":2,"volume":3}]})");
        const auto days = broker.get_history(creds_, "ACC", "D", "2023-04-01", "2025-03-31");
        QCOMPARE(server.sent.size(), 3);
        QCOMPARE(server.sent.last().json().value("to").toString(), "1743465600000"); // 2025-04-01 05:30 in India
        QCOMPARE(days.data->size(), 1);
        QCOMPARE(days.data->last().timestamp, 1743359400000LL); // 2025-03-31 00:00 in India

        server.answer("/api/chart/history", R"({"stat":"Not_Ok","emsg":"No data available"})");
        QCOMPARE(broker.get_history(creds_, "ACC", "D", "2025-03-29", "2025-03-30").data.value().size(), 0);
        server.answer("/api/chart/history", R"({"stat":"Not_Ok","emsg":"Session Expired"})");
        QVERIFY(broker.get_history(creds_, "ACC", "D", "2025-03-29", "2025-03-30").error.startsWith("[TOKEN_EXPIRED]"));
    }

    void works_out_a_margin() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/checkMargin", ok(R"([{"status":"Success","message":"Success","totalCashAvailable":"0.0",
            "preOrderMargin":"0.0","postOrderMargin":"284.13","currentOrderMargin":"284.13","rmsValidationCheck":"Ok",
            "fundShort":"0.00"}])"));
        AliceBlueBroker broker;
        UnifiedOrder o = order("ACC", "NSE", OrderType::Limit, ProductType::Intraday, 1300);
        o.quantity = 1;
        const auto margin = broker.get_order_margins(creds_, o);
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 284.13);
        QCOMPARE(qRound(margin.data->leverage * 100), 458);
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"exchange", "NSE"},
                                                         {"instrumentId", "22"},
                                                         {"transactionType", "BUY"},
                                                         {"quantity", 1},
                                                         {"product", "INTRADAY"},
                                                         {"orderComplexity", "REGULAR"},
                                                         {"orderType", "LIMIT"},
                                                         {"price", 1300},
                                                         {"validity", "DAY"},
                                                         {"slTriggerPrice", 0}}));
    }

    void trigger_orders_wait_there() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/gtt/execute",
                      ok(R"([{"requestTime":"09:57:23 09-07-2025","orderNo":"25070900000061","status":null,
            "message":null}])"));
        AliceBlueBroker broker;
        GttOrder gtt;
        gtt.symbol = "ACC";
        gtt.exchange = "NSE";
        gtt.last_price = 1350;
        gtt.triggers = {{1300, 1295.5, 30, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        const auto placed = broker.gtt_place(creds_, gtt);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "25070900000061");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"tradingSymbol", "ACC-EQ"},
                                                         {"exchange", "NSE"},
                                                         {"transactionType", "SELL"},
                                                         {"orderType", "LIMIT"},
                                                         {"product", "LONGTERM"},
                                                         {"validity", "GTT"},
                                                         {"quantity", 30},
                                                         {"price", 1295.5},
                                                         {"orderComplexity", "REGULAR"},
                                                         {"instrumentId", "22"},
                                                         {"gttType", "LTP_B_O"},
                                                         {"gttValue", "1300.00"}}));
        // Without a last price it asks for one, and without that there is no saying which way.
        gtt.last_price = 0;
        server.answer("/chart/get/multi/ohlc", ok(R"([{"e":"NSE","ltp":1250,"tk":"22"}])"));
        QVERIFY(broker.gtt_place(creds_, gtt).success);
        QCOMPARE(server.sent.last().json().value("gttType").toString(), "LTP_A_O");
        server.answer("/chart/get/multi/ohlc", ok("[]"));
        QVERIFY(broker.gtt_place(creds_, gtt).error.contains("no last price"));

        server.answer("/gtt/orderbook", ok(R"([{"gttType":"LTP_B_O","orderNo":"25062500000298","tradingSymbol":"ACC-EQ",
            "exchange":"NSE","token":"22","remarks":"","validity":"GTT","orderTime":"16:37:17 25-06-2025","lotSize":"1",
            "tickSize":"0.01","transType":"SELL","priceType":"LIMIT","qty":"30","price":"1295.50","product":"LONGTERM",
            "gttValue":"1300.00","orderType":"REGULAR","formattedInsName":"ACC-EQ"}])"));
        const auto list = broker.gtt_list(creds_);
        QCOMPARE(list.data->size(), 1);
        const GttOrder waiting = list.data->first();
        QCOMPARE(waiting.gtt_id, "25062500000298");
        QCOMPARE(waiting.symbol, "ACC");
        QCOMPARE(waiting.status, "active");
        QCOMPARE(waiting.created_at, "2025-06-25T16:37:17+05:30");
        QCOMPARE(waiting.triggers.first().trigger_price, 1300.0);
        QCOMPARE(waiting.triggers.first().side, OrderSide::Sell);
        QCOMPARE(waiting.triggers.first().product, ProductType::Delivery);

        server.answer("/gtt/modify", ok(R"([{"requestTime":"11:28:48 19-08-2026","orderNo":"25062500000298"}])"));
        GttOrder updated = waiting;
        updated.last_price = 1350;
        updated.triggers.first().trigger_price = 1310;
        QVERIFY(broker.gtt_modify(creds_, waiting.gtt_id, updated).success);
        QCOMPARE(server.sent.last().json().value("brokerOrderId").toString(), "25062500000298");
        QCOMPARE(server.sent.last().json().value("gttValue").toString(), "1310.00");
        updated.triggers.first().side = OrderSide::Buy;
        QVERIFY(!broker.gtt_modify(creds_, waiting.gtt_id, updated).success);
        QVERIFY(!broker.gtt_modify(creds_, "9", waiting).success);
        server.answer("/gtt/cancel", ok(R"([{"requestTime":"26-05-2026 13:11:34","orderNo":"25062500000298"}])"));
        QVERIFY(broker.gtt_cancel(creds_, "25062500000298").success);

        gtt.last_price = 1350;
        gtt.triggers.first().product = ProductType::Intraday; // it would outlive the position
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
        gtt.type = GttOrderType::OCO;
        gtt.triggers.append(gtt.triggers.first());
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerAliceBlue)
#include "tst_broker_aliceblue.moc"

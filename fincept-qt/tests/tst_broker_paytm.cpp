// The Paytm Money adapter against answers from https://developer.paytmmoney.com/docs/.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/paytm/PaytmBroker.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerPaytm : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "paytm", .api_key = "KEY", .api_secret = "SECRET", .access_token = "SESSION"};

    static void list_instruments() {
        listing("BHEL", "NSE", "BHEL", "NSE", 438);
        listing("SBIN", "BSE", "SBIN", "BSE", 500112);
        listing("SAIL", "NSE", "SAIL", "NSE", 2963);
        listing("ABB", "NSE", "ABB", "NSE", 13);
        listing("GOLDBEES", "NSE", "GOLDBEES", "NSE", 14428);
        listing("NIFTY", "NSE_INDEX", "NIFTY", "NSE", 13, InstrumentType::INDEX);
        Instrument& option =
            listing("NIFTY02FEB2317650PE", "NFO", "NIFTY-Feb2023-17650-PE", "NSE", 42348, InstrumentType::PE);
        option.name = "NIFTY";
        option.strike = 17650;
        Instrument& future = listing("SBIN25JAN27FUT", "NFO", "SBIN-Jan2027-FUT", "NSE", 46840, InstrumentType::FUT);
        future.name = "SBIN";
        future.expiry = "25-JAN-27";
    }

    static Instrument& listing(const QString& symbol, const QString& exchange, const QString& brsymbol,
                               const QString& brexchange, qint64 token, InstrumentType type = InstrumentType::EQ) {
        Instrument& inst = add_listing(symbol, exchange, brsymbol, brexchange, token, type);
        inst.broker_token = QString::number(token);
        return inst;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, ProductType product,
                              double price = 0, double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.product_type = product;
        o.quantity = 50;
        o.price = price;
        o.stop_price = stop;
        return o;
    }

  private slots:
    void signs_in_with_the_address_the_sign_in_ends_at() {
        FakeBrokerServer server;
        server.answer("/accounts/v2/gettoken", R"({"merchant_id":"148","channel_id":"API-148","api_key":"KEY",
            "access_token":"eyJhbGci","public_access_token":"FEED","read_access_token":"READ"})");
        PaytmBroker broker;
        QVERIFY(QString(broker.ws_adapter_name()).isEmpty()); // there is no live feed for it
        const auto session = broker.exchange_token(
            " KEY", "SECRET ", "https://127.0.0.1/?success=true&requestToken=7f3K%2Bw7g&state=fincept");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.first().json(),
                 (QJsonObject{{"api_key", "KEY"}, {"api_secret_key", "SECRET"}, {"request_token", "7f3K+w7g"}}));
        QCOMPARE(session.access_token, "eyJhbGci");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(0, 0));
        QVERIFY(session.additional_data.contains("FEED"));
        QVERIFY(broker.exchange_token("KEY", "SECRET", " 7f3Kw7g ").success); // the token alone
        QCOMPARE(server.sent.last().json().value("request_token").toString(), "7f3Kw7g");

        server.answer("/accounts/v2/gettoken",
                      R"({"errors":[{"message":"Invalid Request Token"}],"meta":{"code":"PM_MERCHANT_AUTH_400605"}})",
                      400);
        QCOMPARE(broker.exchange_token("KEY", "SECRET", "OLD").error, "Invalid Request Token");
    }

    void sends_orders_by_paytms_numbers() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/v1/place/regular", R"({"status":"success","error_code":"RS-0023",
            "message":"Order submitted successfully. Your Order Ref No. 212106222471",
            "data":[{"order_no":"212106222471"}]})");
        PaytmBroker broker;
        const auto placed =
            broker.place_order(creds_, order("BHEL", "NSE", OrderType::Limit, ProductType::Delivery, 260.55));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "212106222471");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"txn_type", "B"},
                                                         {"exchange", "NSE"},
                                                         {"segment", "E"},
                                                         {"product", "C"},
                                                         {"security_id", "438"},
                                                         {"quantity", 50},
                                                         {"validity", "DAY"},
                                                         {"order_type", "LMT"},
                                                         {"price", 260.55},
                                                         {"off_mkt_flag", "false"},
                                                         {"source", "N"}}));
        QCOMPARE(server.sent.last().headers.value("x-jwt-token"), "SESSION");

        UnifiedOrder o = order("NIFTY02FEB2317650PE", "NFO", OrderType::StopLossLimit, ProductType::Margin, 98, 100);
        o.side = OrderSide::Sell;
        o.validity = "IOC";
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        const QJsonObject option = server.sent.last().json();
        QCOMPARE(option.value("exchange").toString(), "NSE");
        QCOMPARE(option.value("segment").toString(), "D");
        QCOMPARE(option.value("security_id").toString(), "42348");
        QCOMPARE(option.value("product").toString(), "M");
        QCOMPARE(option.value("txn_type").toString(), "S");
        QCOMPARE(option.value("order_type").toString(), "SL");
        QCOMPARE(option.value("trigger_price").toDouble(), 100.0);
        QCOMPARE(option.value("validity").toString(), "IOC");
        QCOMPARE(option.value("off_mkt_flag").toString(), "true");
        QVERIFY(broker.place_order(creds_, order("SBIN", "BSE", OrderType::StopLoss, ProductType::Intraday, 0, 800))
                    .success);
        QCOMPARE(server.sent.last().json().value("order_type").toString(), "SLM");
        QCOMPARE(server.sent.last().json().value("price").toInt(-1), 0);
        QCOMPARE(server.sent.last().json().value("trigger_price").toDouble(), 800.0);

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refused = [&](const UnifiedOrder& order) { return !broker.place_order(creds_, order).success; };
        QVERIFY(refused(order("NIFTY", "NSE", OrderType::Market, ProductType::Delivery))); // as a share 13 is ABB
        QVERIFY(refused(order("BHEL", "NSE", OrderType::Market, ProductType::Margin)));
        QVERIFY(refused(order("BHEL", "NSE", OrderType::Market, ProductType::MTF)));
        QVERIFY(refused(order("SBIN25JAN27FUT", "NFO", OrderType::Market, ProductType::Delivery)));
        QVERIFY(refused(order("NOSUCH", "NSE", OrderType::Market, ProductType::Delivery)));
        o = order("BHEL", "NSE", OrderType::Limit, ProductType::Delivery, 260);
        o.validity = "GTC";
        QVERIFY(refused(o));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, (QStringList{"DAY", "IOC"})); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
    }

    void tells_an_ended_session_from_a_refusal() {
        FakeBrokerServer server;
        list_instruments();
        PaytmBroker broker;
        const auto error = [&](const QByteArray& body, int status) {
            server.answer("/orders/v1/place/regular", body, status);
            return broker.place_order(creds_, order("BHEL", "NSE", OrderType::Market, ProductType::Delivery)).error;
        };
        QCOMPARE(
            error(R"({"status":"error","message":"Session margin is not enough","error_code":"RS-9005","data":[]})",
                  200),
            "Session margin is not enough");
        QCOMPARE(error(R"({"meta":{"displayMessage":"Forbidden"}})", 403), "Forbidden"); // not about the session
        QVERIFY(error(R"({"errors":[{"message":"Invalid Token"}]})", 401).startsWith("[TOKEN_EXPIRED]"));

        // An order nobody answered is looked for, not sent again.
        const QString now = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).toString("yyyy-MM-dd HH:mm:ss");
        const QString book = R"({"status":"success","data":[{"order_no":"77","exchange":"NSE","segment":"E",
            "security_id":"438","txn_type":"B","product":"C","order_type":"MKT","quantity":50,"price":0.0,
            "status":"Pending","order_date_time":"%1"}]})";
        server.answer("/orders/v1/user/orders", book.arg(now).toUtf8());
        server.answer("/orders/v1/place/regular", R"({"message":"Endpoint request timed out"})", 504);
        QCOMPARE(broker.place_order(creds_, order("BHEL", "NSE", OrderType::Market, ProductType::Delivery)).order_id,
                 "77");
        server.answer("/orders/v1/user/orders", book.arg("2023-01-31 18:17:25").toUtf8()); // an older one like it
        QVERIFY(!broker.place_order(creds_, order("BHEL", "NSE", OrderType::Market, ProductType::Delivery)).success);
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/v1/user/orders", R"({"status":"success","message":"","data":[
            {"client_id":"22820439","txn_type":"B","exchange":"NSE","segment":"D","product":"M","security_id":"42348",
             "quantity":50,"validity":"DAY","order_type":"MKT","price":0.0,"off_mkt_flag":"true","mkt_type":"NL",
             "order_no":"152301319082","serial_no":1,"group_id":1,"leg_no":"1","algo_ord_no":"0","trigger_price":0.0,
             "status":"O-Pending","exch_order_no":"0","exch_order_time":"0001-01-01 00:00:00","traded_qty":0,
             "remaining_quantity":50,"avg_traded_price":0.0,"reason_description":"",
             "display_name":"NIFTY 02 FEB 17650 PUT","order_date_time":"2023-01-31 18:17:25",
             "display_status":"Pending","instrument":"OPTIDX"},
            {"txn_type":"S","exchange":"NSE","segment":"E","product":"I","security_id":"438","quantity":10,
             "validity":"DAY","order_type":"SL","price":255.0,"off_mkt_flag":"false","mkt_type":"NL","order_no":"2",
             "serial_no":3,"group_id":8,"leg_no":"1","trigger_price":256.0,"status":"Pending","traded_qty":0,
             "reason_description":"CONFIRMED","display_status":"Pending","order_date_time":"2023-01-31 10:00:00"},
            {"txn_type":"B","exchange":"BSE","segment":"E","product":"C","security_id":"500112","quantity":10,
             "order_type":"LMT","price":800.0,"order_no":"3","leg_no":"1","status":"Pending","traded_qty":4,
             "avg_traded_price":799.5,"display_status":"Pending"},
            {"txn_type":"B","exchange":"NSE","segment":"E","product":"C","security_id":"438","quantity":10,
             "order_type":"MKT","order_no":"4","leg_no":"1","status":"Traded","traded_qty":10,
             "avg_traded_price":260.1,"exch_order_no":"1100000000117023","display_status":"Successful"},
            {"txn_type":"B","exchange":"NSE","segment":"E","product":"C","security_id":"438","quantity":10,
             "order_type":"MKT","order_no":"5","status":"Rejected","reason_description":"Insufficient funds",
             "display_status":"Rejected"}]})");
        PaytmBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 5);
        const BrokerOrderInfo tomorrow = orders.data->at(0);
        QCOMPARE(tomorrow.symbol, "NIFTY02FEB2317650PE"); // not "NIFTY 02 FEB 17650 PUT"
        QCOMPARE(tomorrow.exchange, "NFO");
        QCOMPARE(tomorrow.side, "buy");
        QCOMPARE(tomorrow.order_type, "market");
        QCOMPARE(tomorrow.product_type, "NRML");
        QCOMPARE(tomorrow.status, "pending");
        QCOMPARE(tomorrow.timestamp, "2023-01-31T18:17:25+05:30");
        QVERIFY(tomorrow.exchange_order_id.isEmpty());
        const BrokerOrderInfo stop = orders.data->at(1);
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.trigger_price, 256.0);
        QCOMPARE(stop.stop_price, 256.0);
        QVERIFY(stop.message.isEmpty());
        QCOMPARE(orders.data->at(2).status, "partial");
        QCOMPARE(orders.data->at(2).exchange, "BSE");
        QCOMPARE(orders.data->at(3).status, "filled");
        QCOMPARE(orders.data->at(4).status, "rejected");
        QCOMPARE(orders.data->at(4).message, "Insufficient funds");

        // Whoever changes an order repeats it, with the numbers it has now.
        server.answer("/orders/v1/modify/regular", R"({"status":"success","error_code":"RS-0023",
            "message":"Order Modification request submitted successfully. Your Order Ref No. 2",
            "data":[{"oms_error_code":"12345","order_no":"2"}]})");
        const auto changed = broker.change_order(creds_, {stop, OrderType::Limit, 10, 270, 0});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "2");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"txn_type", "S"},
                                                         {"exchange", "NSE"},
                                                         {"segment", "E"},
                                                         {"product", "I"},
                                                         {"security_id", "438"},
                                                         {"quantity", 10},
                                                         {"validity", "DAY"},
                                                         {"order_type", "LMT"},
                                                         {"price", 270},
                                                         {"off_mkt_flag", "false"},
                                                         {"mkt_type", "NL"},
                                                         {"order_no", "2"},
                                                         {"serial_no", 3},
                                                         {"group_id", 8},
                                                         {"source", "N"}}));
        QVERIFY(!broker.change_order(creds_, {orders.data->at(2), OrderType::Limit, 10, 801, 0}).success);

        server.answer("/orders/v1/cancel/regular", R"({"status":"success","data":[{"order_no":"2"}]})");
        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().json().value("serial_no").toInt(), 3);
        QCOMPARE(server.sent.last().json().value("trigger_price").toDouble(), 256.0);
        QVERIFY(!broker.cancel_order(creds_, "nosuch").success);

        server.answer("/orders/v1/user/orders", R"({"status":"error","message":"No orders found","data":[]})");
        QCOMPARE(broker.get_orders(creds_).data.value().size(), 0);
        server.answer("/orders/v1/user/orders", R"({"status":"error","message":"OMS is down","data":[]})");
        QCOMPARE(broker.get_orders(creds_).error, "OMS is down");
    }

    void reads_the_trades_of_each_order_once() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/v1/user/orders", R"({"status":"success","data":[{"txn_type":"S","exchange":"NSE",
            "segment":"D","product":"M","security_id":"42348","order_no":"122010213024","leg_no":"1","traded_qty":50,
            "status":"Traded"},{"order_no":"9","txn_type":"B","traded_qty":0,"status":"Pending"}]})");
        server.answer("/orders/v1/trade-details", R"({"status":"success","message":"","data":[{"client_id":"1194654",
            "trade_no":"123800","quantity":50,"traded_price":141.95,"exch_trade_time":"31-07-2019 14:55:00",
            "exch_order_no":"1564550760487001000","exch_order_time":"31-07-2019 14:55:00"}]})");
        PaytmBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.fill_id, "123800");
        QCOMPARE(fill.order_id, "122010213024");
        QCOMPARE(fill.symbol, "NIFTY02FEB2317650PE");
        QVERIFY(fill.side == OrderSide::Sell);
        QCOMPARE(fill.price, 141.95);
        QCOMPARE(fill.timestamp, "2019-07-31T14:55:00+05:30");
        QCOMPARE(server.sent.last().query("segment"), "D");
        const qsizetype before = server.sent.size();
        QCOMPARE(broker.get_fills(creds_).data.value().size(), 1);
        QCOMPARE(server.sent.size(), before + 1); // only the order book
    }

    void reads_positions_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/v1/position", R"({"status":"success","message":"","data":[
            {"client_id":"1194654","exchange":"NSE","segment":"D","product":"I","security_id":"42348","tot_buy_qty":0,
             "buy_avg":0,"tot_sell_qty":25,"tot_sell_val":50000,"sell_avg":2000,"net_qty":-25,"net_val":50000,
             "net_avg":2000,"last_traded_price":3538,"realised_profit":0,"display_pos_type":"S","tot_buy_qty_cf":0,
             "tot_sell_qty_cf":0,"cost_price":0.00000},
            {"exchange":"BSE","segment":"E","product":"I","security_id":"500112","buy_avg":800,"sell_avg":805,
             "net_qty":0,"last_traded_price":806,"realised_profit":50,"tot_buy_qty_cf":0,"tot_sell_qty_cf":0},
            {"exchange":"NSE","segment":"D","product":"M","security_id":"46840","buy_avg":810,"net_qty":750,
             "last_traded_price":812,"realised_profit":0,"tot_buy_qty_cf":750,"tot_sell_qty_cf":0},
            {"exchange":"NSE","segment":"E","product":"C","security_id":"438","net_qty":0,"realised_profit":0}]})");
        PaytmBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        const BrokerPosition sold = positions.data->at(0);
        QCOMPARE(sold.symbol, "NIFTY02FEB2317650PE");
        QCOMPARE(sold.exchange, "NFO");
        QCOMPARE(sold.product_type, "MIS");
        QCOMPARE(sold.quantity, -25.0);
        QCOMPARE(sold.avg_price, 2000.0);
        QCOMPARE(sold.pnl, -38450.0);
        QCOMPARE(sold.day_pnl.value(), -38450.0);
        QCOMPARE(sold.multiplier, 1.0);
        QCOMPARE(positions.data->at(1).quantity, 0.0);
        QCOMPARE(positions.data->at(1).pnl, 50.0);
        QCOMPARE(positions.data->at(2).pnl, 1500.0);
        QVERIFY(!positions.data->at(2).day_pnl); // carried over: what it made today, Paytm does not say
        server.answer("/orders/v1/position", R"({"status":"success","data":[{"exchange":"NSE","segment":"E",
            "product":"I","security_id":"438","buy_avg":250,"net_qty":5,"last_traded_price":0,"realised_profit":0,
            "tot_buy_qty_cf":0,"tot_sell_qty_cf":0}]})");
        QVERIFY(!broker.get_positions(creds_).data.value().first().day_pnl); // without a price: not known, not zero

        // This answer has no "status".
        server.answer("/holdings/v1/get-user-holdings-data", R"({"data":{"results":[{"nse_symbol":"SAIL",
            "nse_security_id":"2963","bse_symbol":"SAIL","bse_security_id":"500113","exchange":"ALL",
            "isin_code":"INE114A01011","quantity":"2004","utilized_quantity":"4","remaining_quantity":"2000",
            "last_traded_price":"137.65","cost_price":"123.0276","display_name":"Steel Authority Of India",
            "segment":"E","pc":141.0},{"nse_security_id":"","bse_symbol":"SBIN","bse_security_id":"500112",
            "quantity":"1","cost_price":"700","last_traded_price":"806"},{"nse_symbol":"SAIL",
            "nse_security_id":"2963","quantity":"2","cost_price":"0","last_traded_price":"137.65"}]},"meta":{"displayMessage":null}})");
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 3);
        QCOMPARE(holdings.data->at(0).symbol, "SAIL");
        QCOMPARE(holdings.data->at(0).exchange, "NSE");
        QCOMPARE(holdings.data->at(0).quantity, 2004.0); // with the four sold today
        QCOMPARE(holdings.data->at(0).prev_close, 141.0);
        QCOMPARE(qRound(holdings.data->at(0).pnl), 29303);
        QCOMPARE(holdings.data->at(1).exchange, "BSE");
        QCOMPARE(holdings.data->at(2).current_value, 2 * 137.65);
        QCOMPARE(holdings.data->at(2).pnl, 0.0); // shares that were given: what they made is not known

        server.answer("/accounts/v1/funds/summary", R"({"meta":{},"data":{"funds_summary":{"trade_balance":13941.56,
            "utilised_amount":1000.0,"withdrawal_balance":3341.56,"opening_balance":-658.44,"funds_added":14600.0,
            "collaterals":500.0}}})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 13941.56);
        QCOMPARE(funds.data->total_balance, 14941.56);
        QCOMPARE(funds.data->collateral, 500.0);
        server.answer("/accounts/v1/funds/summary", R"({"meta":{"displayMessage":"Authentication required"}})", 401);
        QVERIFY(broker.get_funds(creds_).error.startsWith("[TOKEN_EXPIRED]"));
        server.answer("/accounts/v1/funds/summary", "<html>Down for maintenance</html>");
        QVERIFY(!broker.get_funds(creds_).success); // not an account without money
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("EQUITY", R"({"data":[{"tradable":true,"mode":"FULL","security_id":13,"last_price":423.85,
            "volume_traded":8780591,"ohlc":{"open":418.2,"high":425.0,"low":416.9,"close":416.25},
            "last_trade_time":1352018011,"oi":110,"change_oi":10,"depth":{"buy":[{"quantity":1628,"price":423.85,
            "orders":13},{"quantity":0,"price":0,"orders":0}],"sell":[{"quantity":33,"price":424.0,"orders":1}]},
            "found":true},{"security_id":14428,"found":false}]})");
        server.answer("INDEX", R"({"data":[{"tradable":false,"mode":"FULL","security_id":13,"last_price":18053.6,
            "ohlc":{"open":18053.4,"high":18108.0,"low":18017.15,"close":18052.7},"found":true}]})");
        server.answer("ETF", R"({"data":[{"security_id":14428,"last_price":60.5,"ohlc":{"close":60},"found":true}]})");
        PaytmBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"ABB", "NIFTY", "NSE:ABB", "GOLDBEES", "NOSUCH"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 4);
        QCOMPARE(server.sent.at(0).query("pref"), "NSE:13:EQUITY,NSE:14428:EQUITY");
        QCOMPARE(server.sent.at(0).query("mode"), "FULL");
        QCOMPARE(server.sent.at(1).query("pref"), "NSE:14428:ETF"); // no share, so perhaps a fund
        QCOMPARE(server.sent.at(2).query("pref"), "NSE:13:INDEX");  // the same number: a call of its own
        const BrokerQuote share = quotes.data->at(0);
        QCOMPARE(share.symbol, "ABB");
        QCOMPARE(share.ltp, 423.85);
        QCOMPARE(share.close, 416.25);
        QCOMPARE(qRound(share.change * 100), 760);
        QCOMPARE(share.bid, 423.85);
        QCOMPARE(share.ask_size, 33.0);
        QCOMPARE(share.oi_change_pct, 10.0);
        QCOMPARE(share.timestamp, 1667550811000LL); // the 4th of November 2022, 14:03:31 in India
        QCOMPARE(quotes.data->at(1).symbol, "NSE:ABB");
        QCOMPARE(quotes.data->at(2).symbol, "GOLDBEES");
        QCOMPARE(quotes.data->at(3).symbol, "NIFTY");
        QCOMPARE(quotes.data->at(3).ltp, 18053.6);
        (void)broker.get_quotes(creds_, {"GOLDBEES"});
        QCOMPARE(server.sent.last().query("pref"), "NSE:14428:ETF"); // it has learnt that

        const auto depth = broker.get_market_depth(creds_, "ABB", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->bids.first().orders, 13);
        QCOMPARE(depth.data->asks.first().price, 424.0);
        QCOMPARE(depth.data->volume, 8780591.0);

        server.answer("EQUITY", R"({"meta":{"displayMessage":"Authentication required"}})", 401);
        QVERIFY(broker.get_quotes(creds_, {"ABB"}).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void bars_are_made_of_its_minutes() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/data/v1/price-charts/sym", R"({"data":[["1644464700","10","12","9","11","5"],
            ["1644464760","11","15","10","14","6"],["1644465000","14","16","13","15","7"]]})");
        PaytmBroker broker;
        const auto five = broker.get_history(creds_, "BHEL", "5m", "2022-02-10", "2022-02-10");
        QVERIFY2(five.success, qPrintable(five.error));
        QCOMPARE(server.sent.last().query("instType"), "EQUITY");
        QCOMPARE(server.sent.last().query("interval"), "MINUTE");
        QCOMPARE(server.sent.last().query("symbol"), "BHEL");
        QCOMPARE(server.sent.last().query("fromDate"), "2022-02-10");
        QCOMPARE(five.data->size(), 2);
        QCOMPARE(five.data->first().timestamp, 1644464700000LL); // 09:15 in India
        QCOMPARE(five.data->first().high, 15.0);
        QCOMPARE(five.data->first().close, 14.0);
        QCOMPARE(five.data->first().volume, 11.0);

        server.answer("/data/v1/price-charts/sym", R"({"data":[["2022-02-10T09:15:00","10","12","9","11","5"]]})");
        const auto day = broker.get_history(creds_, "SBIN25JAN27FUT", "D", "2022-02-10", "2022-02-10");
        QVERIFY2(day.success, qPrintable(day.error));
        QCOMPARE(server.sent.last().query("instType"), "FUTSTK");
        QCOMPARE(server.sent.last().query("symbol"), "SBIN");
        QCOMPARE(server.sent.last().query("expiry"), "2027-01-25");
        QCOMPARE(day.data->first().timestamp, 1644431400000LL); // midnight in India

        server.answer("/data/v1/price-charts/sym", R"({"data":[{"unknown":1}]})");
        QVERIFY(!broker.get_history(creds_, "BHEL", "D", "2022-02-10", "2022-02-10").success);
        QVERIFY(!broker.get_history(creds_, "NIFTY02FEB2317650PE", "D", "2022-02-10", "2022-02-10").success);
    }

    void works_out_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/margin/v1/order/calculator", R"({"data":{"t_total_margin":1013437.66,"t_span_margin":0.0,
            "t_exposure_margin":0.0,"available_bal":1.0E9,"t_var_margin":1010407.04,"insufficient_bal":0.0,
            "brokerage":3030.62},"meta":{"displayMessage":"Order Margin response success"}})");
        PaytmBroker broker;
        const auto one =
            broker.get_order_margins(creds_, order("BHEL", "NSE", OrderType::Limit, ProductType::Intraday, 260));
        QVERIFY2(one.success, qPrintable(one.error));
        QCOMPARE(one.data->total, 1013437.66);
        QCOMPARE(one.data->var_margin, 1010407.04);
        QCOMPARE(server.sent.last().query("security_id"), "438");
        QCOMPARE(server.sent.last().query("product"), "I");

        server.answer("/margin/v1/scrips/calculator",
                      R"({"data":{"marginTotal":{"t_total_margin":98000.0,"t_spread_benefit":12000.0}}})");
        const auto basket = broker.get_basket_margins(
            creds_, {order("NIFTY02FEB2317650PE", "NFO", OrderType::Limit, ProductType::Margin, 98),
                     order("SBIN25JAN27FUT", "NFO", OrderType::Limit, ProductType::Margin, 810)});
        QVERIFY2(basket.success, qPrintable(basket.error));
        QCOMPARE(basket.data->final_margin, 98000.0);
        QCOMPARE(basket.data->initial_margin, 110000.0);
        const QJsonArray legs = server.sent.last().json().value("margin_list").toArray();
        QCOMPARE(legs.at(0).toObject(), (QJsonObject{{"exchange", "NSE"},
                                                     {"segment", "D"},
                                                     {"security_id", "42348"},
                                                     {"txn_type", "B"},
                                                     {"quantity", "50"},
                                                     {"strike_price", "17650"},
                                                     {"trigger_price", "0.00"},
                                                     {"instrument", "OPTIDX"}}));
        QCOMPARE(legs.at(1).toObject().value("instrument").toString(), "FUTSTK");
    }

    void trigger_orders_and_pairs_wait_there() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/gtt/v2/gtt", R"({"data":{"id":2529,"instruction_id":"7f3K7w7g5i6Z6Y"},"meta":{"status":"OK",
            "displayMessage":"SUCCESS"}})");
        PaytmBroker broker;
        GttOrder gtt;
        gtt.symbol = "SBIN";
        gtt.exchange = "BSE";
        gtt.last_price = 702.65;
        gtt.triggers = {{695.6, 694, 1, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        const auto single = broker.gtt_place(creds_, gtt);
        QVERIFY2(single.success, qPrintable(single.error));
        QCOMPARE(single.gtt_id, "2529");
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"segment", "E"},
                              {"exchange", "BSE"},
                              {"security_id", "500112"},
                              {"product_type", "C"},
                              {"set_price", "702.65"},
                              {"transaction_type", "S"},
                              {"trigger_type", "SINGLE"},
                              {"transaction_details", QJsonArray{QJsonObject{{"trigger_price", "695.60"},
                                                                             {"order_type", "LMT"},
                                                                             {"limit_price", "694.00"},
                                                                             {"quantity", 1}}}}}));
        gtt.type = GttOrderType::OCO;
        gtt.triggers.append({709.7, 709.7, 1, OrderSide::Sell, OrderType::Limit, ProductType::Delivery});
        QVERIFY(broker.gtt_place(creds_, gtt).success);
        const QJsonArray legs = server.sent.last().json().value("transaction_details").toArray();
        QCOMPARE(legs.at(0).toObject().value("sub_type").toString(), "STOPLOSS");
        QCOMPARE(legs.at(1).toObject().value("sub_type").toString(), "TARGET");
        QCOMPARE(legs.at(1).toObject().value("trigger_price").toString(), "709.70");

        // One leg has its state, the order as a whole had it before there were pairs.
        const QByteArray pair = R"({"id":217,"segment":"E","exchange":"BSE","security_id":"500112","name":"State Bank",
            "transaction_type":"S","trigger_type":"OCO","product_type":"C","created_at":"2022-05-23 13:50:24",
            "transaction_details":[
            {"id":219,"sub_type":"TARGET","quantity":1,"trigger_price":709.7,"limit_price":709.7,"set_price":"702.65",
             "order_type":"LMT","status":"ACTIVE"},
            {"id":218,"sub_type":"STOPLOSS","quantity":1,"trigger_price":695.6,"limit_price":694.0,
             "set_price":"702.65","order_type":"LMT","status":"ACTIVE"}]})";
        const QByteArray fired = R"({"id":2516,"segment":"E","exchange":"NSE","security_id":"438","status":"TRIGGERED",
            "transaction_type":"B","trigger_type":"SINGLE","product_type":"C","set_price":12.8,
            "transaction_details":[{"sub_type":null,"quantity":3,"trigger_price":12.7,"limit_price":0.0}]})";
        server.answer("/gtt/v2/gtt", R"({"data":{"gtts":[)" + pair + ',' + fired + R"(]},"meta":{"status":"OK"}})");
        server.answer("status=CREATED", R"({"data":null,"meta":{"displayMessage":"No GTT found"}})", 404);
        const auto list = broker.gtt_list(creds_);
        QVERIFY2(list.success, qPrintable(list.error));
        QCOMPARE(list.data->size(), 2);
        const GttOrder waiting = list.data->at(0);
        QCOMPARE(waiting.gtt_id, "217");
        QCOMPARE(waiting.symbol, "SBIN");
        QCOMPARE(waiting.exchange, "BSE");
        QCOMPARE(waiting.type, GttOrderType::OCO);
        QCOMPARE(waiting.status, "active");
        QCOMPARE(waiting.triggers.at(0).trigger_price, 695.6); // the stop first, as it is asked for
        QCOMPARE(waiting.triggers.at(1).trigger_price, 709.7);
        QCOMPARE(list.data->at(1).status, "triggered");
        QCOMPARE(list.data->at(1).triggers.first().order_type, OrderType::Market);

        server.answer("/gtt/v2/gtt/217", R"({"data":)" + pair + R"(,"meta":{"status":"OK"}})");
        GttOrder updated = waiting;
        updated.last_price = 702.65;
        updated.triggers[0].trigger_price = 698;
        const auto changed = broker.gtt_modify(creds_, "217", updated);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "217");
        QCOMPARE(server.sent.last().method, "PUT");
        const QJsonArray sent = server.sent.last().json().value("transaction_details").toArray();
        QCOMPARE(sent.at(0).toObject().value("id").toInt(), 218);
        QCOMPARE(sent.at(0).toObject().value("trigger_price").toString(), "698.00");
        QCOMPARE(sent.at(1).toObject().value("id").toInt(), 219);
        updated.triggers[0].side = updated.triggers[1].side = OrderSide::Buy; // its pairs only sell
        QVERIFY(!broker.gtt_modify(creds_, "217", updated).success);
        QVERIFY(!broker.gtt_place(creds_, updated).success);

        server.answer("/gtt/v1/gtt/217", R"({"data":null,"meta":{"status":"OK","displayMessage":"SUCCESS"}})");
        QVERIFY(broker.gtt_cancel(creds_, "217").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        gtt.triggers[0].product = gtt.triggers[1].product = ProductType::Intraday;
        QVERIFY(!broker.gtt_place(creds_, gtt).success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerPaytm)
#include "tst_broker_paytm.moc"

// The Groww adapter against answers from https://groww.in/trade-api/docs/curl.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/groww/GrowwBroker.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QCryptographicHash>
#include <QTest>

using namespace fincept::trading;

class TstBrokerGroww : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "groww", .api_key = "KEY", .api_secret = "se&cret", .access_token = "TOKEN"};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "RELIANCE", "NSE", 2885);
        add_listing("M&M", "NSE", "M&M", "NSE", 2031);
        add_listing("WIPRO", "NSE", "WIPRO", "NSE", 3787);
        add_listing("SFL", "BSE", "SFL", "BSE", 540203);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY", "NSE", 1, InstrumentType::INDEX);
        add_listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL19JAN27FUT", "MCX", 580377, InstrumentType::FUT);
        contract("NIFTY29DEC26FUT", "NIFTY26DECFUT", 36692, InstrumentType::FUT, 0);
        for (int strike = 25900; strike <= 26100; strike += 100)
            for (const InstrumentType type : {InstrumentType::CE, InstrumentType::PE}) {
                const QString end = QString::number(strike) + (type == InstrumentType::CE ? "CE" : "PE");
                contract("NIFTY29DEC26" + end, "NIFTY26DEC" + end, strike * 10 + int(type), type, strike);
            }
    }

    static void contract(const QString& symbol, const QString& brsymbol, qint64 token, InstrumentType type,
                         double strike) {
        Instrument& inst = add_listing(symbol, "NFO", brsymbol, "NSE", token, type);
        inst.name = "NIFTY";
        inst.expiry = "29-DEC-26";
        inst.strike = strike;
        inst.lot_size = 65;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double price = 0,
                              double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.quantity = 65;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = "fin7f3a9c1e4b2d90817";
        return o;
    }

    static GttTrigger leg(double trigger, double limit, OrderSide side, ProductType product) {
        return {trigger, limit, 65, side, OrderType::Limit, product};
    }

  private slots:
    void signs_in_with_a_key_or_a_totp_token() {
        FakeBrokerServer server;
        server.answer("token/api/access", R"({"token":"eyJhbGciOiJIUzI1NiJ9","tokenRefId":"ref-123",
            "sessionName":"my-session","expiry":"2026-12-29T06:00:00","isActive":true})");
        GrowwBroker broker;
        const auto session = broker.exchange_token("KEY", "se&cret", {});
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "eyJhbGciOiJIUzI1NiJ9");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 0));
        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.headers.value("Authorization"), "Bearer KEY");
        const QString stamp = sent.json().value("timestamp").toString();
        QCOMPARE(sent.json().value("key_type").toString(), "approval");
        QCOMPARE(sent.json().value("checksum").toString(),
                 QString::fromLatin1(
                     QCryptographicHash::hash(("se&cret" + stamp).toUtf8(), QCryptographicHash::Sha256).toHex()));

        QVERIFY(broker.exchange_token("TOTPTOKEN", "JBSW Y3DP EHPK 3PXP", {}).success);
        QCOMPARE(server.sent.last().json().value("key_type").toString(), "totp");
        QCOMPARE(server.sent.last().json().value("totp").toString().size(), 6);

        server.answer("token/api/access", R"({"status":"FAILURE","error":{"code":"GA005",
            "message":"User not authorised to perform this operation","metadata":null}})",
                      403);
        const auto refused = broker.refresh_session(creds_);
        QVERIFY(!refused.success);
        QVERIFY(refused.error.startsWith("User not authorised to perform this operation (GA005)"));
        QVERIFY(refused.error.contains("approved for today"));
        QVERIFY(!refused.error.contains("[TOKEN_EXPIRED]"));
    }

    void sends_every_kind_of_order_as_groww_names_it() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("order/create", R"({"status":"SUCCESS","payload":{"groww_order_id":"GMK39038RDT490CCVRO",
            "order_status":"OPEN","order_reference_id":"Ab-654321234-1628190","remark":"Order placed successfully"}})");
        GrowwBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().json() : QJsonObject{{"error", answer.error}};
        };

        QCOMPARE(broker.place_order(creds_, order("WIPRO", "NSE", OrderType::Market)).order_id, "GMK39038RDT490CCVRO");
        const QJsonObject market = server.sent.last().json();
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer TOKEN");
        QCOMPARE(server.sent.last().headers.value("X-API-VERSION"), "1.0");
        QCOMPARE(market.value("trading_symbol").toString(), "WIPRO");
        QCOMPARE(market.value("quantity").toInt(), 65);
        QCOMPARE(market.value("exchange").toString(), "NSE");
        QCOMPARE(market.value("segment").toString(), "CASH");
        QCOMPARE(market.value("product").toString(), "MIS");
        QCOMPARE(market.value("order_type").toString(), "MARKET");
        QCOMPARE(market.value("transaction_type").toString(), "BUY");
        QCOMPARE(market.value("validity").toString(), "DAY");
        QCOMPARE(market.value("order_reference_id").toString(), "fin7f3a9c1e4b2d90817");
        QVERIFY(!market.contains("price") && !market.contains("trigger_price"));

        UnifiedOrder o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 101.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("trading_symbol").toString(), "NIFTY26DEC26000CE");
        QCOMPARE(stop_limit.value("exchange").toString(), "NSE");
        QCOMPARE(stop_limit.value("segment").toString(), "FNO");
        QCOMPARE(stop_limit.value("order_type").toString(), "SL");
        QCOMPARE(stop_limit.value("product").toString(), "NRML");
        QCOMPARE(stop_limit.value("transaction_type").toString(), "SELL");
        QCOMPARE(stop_limit.value("price").toDouble(), 101.5);
        QCOMPARE(stop_limit.value("trigger_price").toDouble(), 100.25);

        o = order("RELIANCE", "NSE", OrderType::StopLoss, 0, 1190);
        o.product_type = ProductType::Delivery;
        const QJsonObject stop_market = sent(o);
        QCOMPARE(stop_market.value("order_type").toString(), "SL_M");
        QCOMPARE(stop_market.value("product").toString(), "CNC");
        QCOMPARE(stop_market.value("trigger_price").toDouble(), 1190.0);
        QVERIFY(!stop_market.contains("price"));

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        QVERIFY(sent(order("NOSUCH", "NSE", OrderType::Market)).value("error").toString().contains("NOSUCH on NSE"));
        QVERIFY(sent(order("NIFTY", "NSE", OrderType::Market)).value("error").toString().contains("index"));
        QVERIFY(sent(order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Market)).contains("error"));
        o = order("WIPRO", "NSE", OrderType::Limit, 250);
        o.product_type = ProductType::MTF;
        QVERIFY(sent(o).contains("error"));
        o.product_type = ProductType::Delivery;
        o.validity = "IOC";
        QVERIFY(sent(o).value("error").toString().contains("not IOC"));
        QCOMPARE(server.sent.size(), before);
        QCOMPARE(broker.profile().validities, QStringList{"DAY"}); // what the ticket offers
        QVERIFY(broker.profile().after_market_orders);
        o.validity = "DAY";
        o.amo = true; // in the session it would trade at once
        QCOMPARE(sent(o).contains("error"), broker_prices_move("NSE", QDateTime::currentDateTimeUtc()));

        // Taken, and turned down at once.
        server.answer("order/create", R"({"status":"SUCCESS","payload":{"groww_order_id":"GMK1","order_status":"FAILED",
            "remark":"Trigger price is out of range"}})");
        const auto failed = broker.place_order(creds_, order("WIPRO", "NSE", OrderType::Market));
        QVERIFY(!failed.success);
        QCOMPARE(failed.error, "Trigger price is out of range");
    }

    void looks_for_an_order_it_already_has() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("status/reference", R"({"status":"SUCCESS","payload":{"groww_order_id":"GMK39038RDT490CCVRO",
            "order_status":"OPEN","remark":"Order placed successfully","filled_quantity":0,
            "order_reference_id":"fin7f3a9c1e4b2d90817"}})");
        GrowwBroker broker;
        for (const int status : {502, 200}) { // an answer without a number
            server.answer("order/create", "{}", status);
            QCOMPARE(broker.place_order(creds_, order("WIPRO", "NSE", OrderType::Market)).order_id,
                     "GMK39038RDT490CCVRO");
        }
        server.answer("order/create", R"({"status":"FAILURE","error":{"code":"GA007",
            "message":"Duplicate order reference id","metadata":null}})",
                      400);
        const auto found = broker.place_order(creds_, order("WIPRO", "NSE", OrderType::Market));
        QVERIFY(found.success);
        QCOMPARE(found.order_id, "GMK39038RDT490CCVRO");
        QVERIFY(server.sent.last().url.contains("/status/reference/fin7f3a9c1e4b2d90817?segment=CASH"));
    }

    void tells_a_refusal_from_an_ended_session() {
        FakeBrokerServer server;
        list_instruments();
        GrowwBroker broker;
        const QByteArray not_allowed = R"({"status":"FAILURE","error":{"code":"GA005",
            "message":"User not authorised to perform this operation","metadata":null}})";
        server.answer("order/create", not_allowed, 403);
        server.answer("user/detail", R"({"status":"SUCCESS","payload":{"ucc":"924189","active_segments":["CASH"]}})");
        const auto place = [&] { return broker.place_order(creds_, order("WIPRO", "NSE", OrderType::Market)).error; };
        QCOMPARE(place(), "User not authorised to perform this operation (GA005)");
        server.answer("user/detail", not_allowed, 403); // not even its own details
        QCOMPARE(place(), "[TOKEN_EXPIRED] User not authorised to perform this operation (GA005)");
        server.answer("order/create", R"({"status":"FAILURE","error":{"code":"GA001","message":"Bad request"}})", 400);
        QCOMPARE(place(), "Bad request (GA001)");
        server.answer("margins/detail/user", {}, 401);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("order/list?segment=CASH", R"({"status":"SUCCESS","payload":{"order_list":[
            {"groww_order_id":"GMK1","trading_symbol":"WIPRO","order_status":"OPEN","remark":"Order placed successfully",
             "quantity":100,"price":250,"trigger_price":0,"filled_quantity":40,"remaining_quantity":60,
             "average_fill_price":249.9,"amo_status":"NA","validity":"DAY","exchange":"NSE","order_type":"LIMIT",
             "transaction_type":"BUY","segment":"CASH","product":"CNC","created_at":"2026-12-28T10:15:30"},
            {"groww_order_id":"GMK2","trading_symbol":"RELIANCE","order_status":"FAILED","remark":"No margin","quantity":1,
             "price":0,"filled_quantity":0,"exchange":"NSE","order_type":"MARKET","transaction_type":"SELL","product":"MIS"},
            {"groww_order_id":"GMK3","trading_symbol":"RELIANCE","order_status":"ACKED","amo_status":"PARKED","quantity":1,
             "exchange":"NSE","order_type":"MARKET","transaction_type":"SELL","product":"MIS"},
            {"groww_order_id":"GMK4","trading_symbol":"RELIANCE","order_status":"DELIVERY_AWAITED","quantity":1,
             "filled_quantity":1,"exchange":"BSE","order_type":"MARKET","transaction_type":"BUY","product":"CNC"},
            {"groww_order_id":"GMK5","trading_symbol":"RELIANCE","order_status":"CANCELLATION_REQUESTED","quantity":1,
             "filled_quantity":0,"exchange":"NSE","order_type":"LIMIT","transaction_type":"BUY","product":"CNC"}]}})");
        server.answer("order/list?segment=FNO", R"({"status":"SUCCESS","payload":{"order_list":[
            {"groww_order_id":"GMK6","trading_symbol":"NIFTY26DEC26000CE","order_status":"TRIGGER_PENDING","quantity":65,
             "price":101.5,"trigger_price":100.25,"filled_quantity":0,"exchange":"NSE","order_type":"SL",
             "transaction_type":"SELL","segment":"FNO","product":"NRML","created_at":"2026-12-28T10:16:00"}]}})");
        GrowwBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 6);
        const BrokerOrderInfo limit = orders.data->at(0);
        QCOMPARE(limit.symbol, "WIPRO");
        QCOMPARE(limit.exchange, "NSE");
        QCOMPARE(limit.status, "partial");
        QCOMPARE(limit.side, "buy");
        QCOMPARE(limit.order_type, "limit");
        QCOMPARE(limit.filled_qty, 40.0);
        QCOMPARE(limit.avg_price, 249.9);
        QCOMPARE(limit.timestamp, "2026-12-28T10:15:30+05:30");
        QCOMPARE(orders.data->at(1).status, "rejected");
        QCOMPARE(orders.data->at(1).message, "No margin");
        QCOMPARE(orders.data->at(2).status, "pending");
        QCOMPARE(orders.data->at(3).status, "filled");
        QCOMPARE(orders.data->at(4).status, "open"); // until it is cancelled
        const BrokerOrderInfo stop = orders.data->at(5);
        QCOMPARE(stop.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(stop.exchange, "NFO");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.trigger_price, 100.25);
        QCOMPARE(stop.stop_price, 100.25);

        // A stop whose target is reached becomes a limit order there.
        server.answer("order/modify",
                      R"({"status":"SUCCESS","payload":{"groww_order_id":"GMK6","order_status":"OPEN"}})");
        const auto changed = broker.change_order(creds_, {stop, OrderType::Limit, 65, 140, 0});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "GMK6");
        QCOMPARE(
            server.sent.last().json(),
            (QJsonObject{{"groww_order_id", "GMK6"}, {"segment", "FNO"}, {"order_type", "LIMIT"}, {"price", 140}}));
        QVERIFY(broker.change_order(creds_, {stop, OrderType::StopLossLimit, 130, 99, 98.5}).success);
        QCOMPARE(server.sent.last().json().value("quantity").toInt(), 130);
        QCOMPARE(server.sent.last().json().value("trigger_price").toDouble(), 98.5);
        QVERIFY(broker.change_order(creds_, {limit, OrderType::Limit, 100, 251, 0}).success);
        QVERIFY(!broker.change_order(creds_, {limit, OrderType::Limit, 200, 251, 0}).success); // partly filled

        server.answer("order/cancel",
                      R"({"status":"SUCCESS","payload":{"groww_order_id":"GMK6","order_status":"CANCELLED"}})");
        const qsizetype before = server.sent.size();
        QVERIFY(broker.cancel_order(creds_, "GMK6").success);
        QCOMPARE(server.sent.last().json().value("segment").toString(), "FNO");
        QCOMPARE(server.sent.size(), before + 1);
        QVERIFY(!broker.cancel_order(creds_, "GMK7").success);
        QVERIFY(!server.sent.last().url.contains("cancel"));
    }

    void a_segment_the_account_does_not_trade_is_empty() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray none = R"({"status":"SUCCESS","payload":{"order_list":[],"positions":[]}})";
        const QByteArray refused =
            R"({"status":"FAILURE","error":{"code":"GA006","message":"Cannot process this request"}})";
        server.answer("segment=CASH", none);
        server.answer("segment=FNO", refused, 400);
        server.answer("user/detail", R"({"status":"SUCCESS","payload":{"active_segments":["CASH"]}})");
        GrowwBroker broker;
        QCOMPARE(broker.get_orders(creds_).data.value().size(), 0);
        QCOMPARE(broker.get_positions(creds_).data.value().size(), 0);
        // With F&O it is an error: a position may be there that nobody can see.
        server.answer("user/detail", R"({"status":"SUCCESS","payload":{"active_segments":["CASH","FNO"]}})");
        QCOMPARE(broker.get_positions(creds_).error, "Cannot process this request (GA006)");
        QVERIFY(!broker.get_orders(creds_).success);
        server.answer("segment=CASH", refused, 400);
        server.answer("user/detail", R"({"status":"SUCCESS","payload":{"active_segments":["CASH"]}})");
        QVERIFY(!broker.get_positions(creds_).success);
    }

    void reads_todays_trades_order_by_order() {
        FakeBrokerServer server;
        list_instruments();
        const auto book = [&server](const QByteArray& filled) {
            server.answer("order/list?segment=CASH", R"({"status":"SUCCESS","payload":{"order_list":[
                {"groww_order_id":"GMK1","trading_symbol":"WIPRO","order_status":"OPEN","quantity":100,"exchange":"NSE",
                 "transaction_type":"BUY","filled_quantity":)" +
                                                         filled + R"(},
                {"groww_order_id":"GMK2","trading_symbol":"WIPRO","order_status":"OPEN","quantity":1,"filled_quantity":0,
                 "exchange":"NSE","transaction_type":"BUY"}]}})");
        };
        book("20");
        server.answer("order/list?segment=FNO", R"({"status":"SUCCESS","payload":{"order_list":[]}})");
        const QByteArray trade = R"({"price":249.95,"isin":"INE075A01022","quantity":20,"groww_order_id":"GMK1",
            "groww_trade_id":"TRADE123456","exchange_trade_id":"EXCH123456","trade_status":"COMPLETED",
            "trading_symbol":"WIPRO","exchange":"NSE","segment":"CASH","product":"CNC","transaction_type":"BUY",
            "created_at":"2026-12-28T10:15:31","trade_date_time":"2026-12-28T10:15:31"})";
        server.answer("order/trades/GMK1", R"({"status":"SUCCESS","payload":{"trade_list":[)" + trade + "]}}");
        GrowwBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.fill_id, "TRADE123456");
        QCOMPARE(fill.order_id, "GMK1");
        QCOMPARE(fill.symbol, "WIPRO");
        QCOMPARE(fill.quantity, 20.0);
        QCOMPARE(fill.price, 249.95);
        QCOMPARE(fill.timestamp, "2026-12-28T10:15:31+05:30");

        // An order that has not filled further is not read again.
        server.sent.clear();
        QCOMPARE(broker.get_fills(creds_).data->size(), 1);
        QCOMPARE(server.sent.size(), 2);
        book("40");
        server.answer("order/trades/GMK1",
                      R"({"status":"SUCCESS","payload":{"trade_list":[)" + trade + ',' + trade + "]}}");
        QCOMPARE(broker.get_fills(creds_).data->size(), 2);
        book("60");
        server.answer("order/trades/GMK1",
                      R"({"status":"FAILURE","error":{"code":"GA000","message":"Internal error"}})", 500);
        QVERIFY(!broker.get_fills(creds_).success); // not a list with a trade missing
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("positions/user?segment=CASH", R"({"status":"SUCCESS","payload":{"positions":[
            {"trading_symbol":"RELIANCE","credit_quantity":10,"credit_price":1250,"debit_quantity":0,"debit_price":0,
             "carry_forward_credit_quantity":0,"carry_forward_debit_quantity":0,"exchange":"NSE","quantity":10,
             "product":"CNC","net_carry_forward_quantity":0,"net_price":1250,"realised_pnl":0},
            {"trading_symbol":"WIPRO","credit_quantity":5,"debit_quantity":5,"exchange":"NSE","quantity":0,"product":"MIS",
             "net_price":0,"realised_pnl":-35.5},
            {"trading_symbol":"M&M","quantity":0,"exchange":"NSE","product":"MIS","realised_pnl":0}]}})");
        server.answer("positions/user?segment=FNO", R"({"status":"SUCCESS","payload":{"positions":[
            {"trading_symbol":"NIFTY26DEC26000CE","credit_quantity":0,"debit_quantity":0,"carry_forward_credit_quantity":0,
             "carry_forward_debit_quantity":65,"exchange":"NSE","quantity":65,"product":"NRML",
             "net_carry_forward_quantity":-65,"net_price":120,"realised_pnl":100}]}})");
        server.answer("ltp?segment=CASH", R"({"status":"SUCCESS","payload":{"NSE_RELIANCE":1260.5}})");
        server.answer("ltp?segment=FNO", R"({"status":"SUCCESS","payload":{"NSE_NIFTY26DEC26000CE":105}})");
        GrowwBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        const BrokerPosition bought = positions.data->at(0);
        QCOMPARE(bought.symbol, "RELIANCE");
        QCOMPARE(bought.side, "LONG");
        QCOMPARE(bought.ltp, 1260.5);
        QCOMPARE(bought.pnl, 105.0);
        QCOMPARE(bought.day_pnl.value(), 105.0);
        const BrokerPosition closed = positions.data->at(1);
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, -35.5);
        QCOMPARE(closed.day_pnl.value(), -35.5);
        const BrokerPosition carried = positions.data->at(2);
        QCOMPARE(carried.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(carried.exchange, "NFO");
        QCOMPARE(carried.quantity, -65.0); // sold: the trades say so
        QCOMPARE(carried.side, "SHORT");
        QCOMPARE(carried.pnl, 100 + 65 * 15.0);
        QCOMPARE(carried.pnl_pct, 12.5);
        QCOMPARE(carried.multiplier, 1.0);
        QVERIFY(!carried.day_pnl); // yesterday's part is not known
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("holdings/user", R"({"status":"SUCCESS","payload":{"holdings":[
            {"isin":"INE545U01014","trading_symbol":"RELIANCE","quantity":10,"average_price":1200,"pledge_quantity":2,
             "t1_quantity":3,"demat_free_quantity":5},
            {"isin":"INE075A01022","trading_symbol":"WIPRO","quantity":2,"average_price":0},
            {"isin":"INE00X01010","trading_symbol":"SFL","quantity":4,"average_price":700}]}})");
        server.answer("live-data/ltp", R"({"status":"SUCCESS","payload":{"NSE_RELIANCE":1260.5,"NSE_WIPRO":250.0}})");
        GrowwBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY(holdings.success);
        QCOMPARE(server.sent.last().query("exchange_symbols"), "NSE_RELIANCE,NSE_WIPRO,BSE_SFL");
        const BrokerHolding h = holdings.data->first();
        QCOMPARE(h.exchange, "NSE");
        QCOMPARE(h.quantity, 10.0); // T1 and pledged ones are in it
        QCOMPARE(h.pnl, 605.0);
        QCOMPARE(h.current_value, 12605.0);
        QCOMPARE(holdings.data->at(1).current_value, 500.0);
        QCOMPARE(holdings.data->at(1).pnl, 0.0);         // shares that were given: what they made is not known
        QCOMPARE(holdings.data->last().exchange, "BSE"); // where it is listed
        QCOMPARE(holdings.data->last().pnl, 0.0);        // without a price

        server.answer("margins/detail/user",
                      R"({"status":"SUCCESS","payload":{"clear_cash":5000,"net_margin_used":35000,
            "brokerage_and_charges":200,"collateral_used":3000,"collateral_available":7000,"adhoc_margin":1500}})");
        const auto funds = broker.get_funds(creds_);
        QCOMPARE(funds.data->available_balance, 12000.0);
        QCOMPARE(funds.data->used_margin, 35000.0);
        QCOMPARE(funds.data->collateral, 7000.0);
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("live-data/quote", R"({"status":"SUCCESS","payload":{"average_price":150.25,"bid_quantity":1000,
            "bid_price":149.45,"day_change":-0.5,"day_change_perc":-0.33,
            "ohlc":"{open: 149.60,high: 150.50,low: 148.50,close: 149.50}","depth":{"buy":[{"price":149.45,"quantity":1000},
            {"price":0,"quantity":0}],"sell":[{"price":149.5,"quantity":2000}]},"last_trade_time":1766898000000,
            "last_price":149.5,"offer_price":149.5,"offer_quantity":2000,"open_interest":2000,"volume":10000}})");
        GrowwBroker broker;
        const auto one = broker.get_quotes(creds_, {"NSE:M&M"});
        QVERIFY2(one.success, qPrintable(one.error));
        QCOMPARE(server.sent.first().query("trading_symbol"), "M&M");
        const BrokerQuote q = one.data->first();
        QCOMPARE(q.symbol, "NSE:M&M");
        QCOMPARE(q.open, 149.6); // of a text
        QCOMPARE(q.low, 148.5);
        QCOMPARE(q.close, 150.0);
        QCOMPARE(q.change, -0.5);
        QCOMPARE(q.bid, 149.45);
        QCOMPARE(q.ask_size, 2000.0);
        QCOMPARE(q.timestamp, 1766898000000LL);
        const auto depth = broker.get_market_depth(creds_, "M&M", "NSE");
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->asks.first().quantity, 2000);

        server.answer("live-data/ltp", R"({"status":"SUCCESS","payload":{"NSE_RELIANCE":2334.2,"NSE_NIFTY":26010.5}})");
        server.answer("live-data/ohlc", R"({"status":"SUCCESS","payload":{
            "NSE_RELIANCE":"{open: 2300,high: 2350.50,low: 2290,close: 2300.2}",
            "NSE_NIFTY":{"open":25900,"high":26050,"low":25880,"close":25910.5}}})");
        const auto two = broker.get_quotes(creds_, {"RELIANCE", "NIFTY", "NOSUCH"});
        QCOMPARE(two.data->size(), 2);
        QCOMPARE(two.data->at(0).change, 34.0);
        QCOMPARE(two.data->at(1).high, 26050.0);
        QCOMPARE(two.data->at(1).change, 100.0);
    }

    void an_expiry_is_quoted_from_its_option_chain() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("option-chain", R"({"status":"SUCCESS","payload":{"underlying_ltp":26010.5,"strikes":{
            "25900":{"CE":{"trading_symbol":"NIFTY26DEC25900CE","ltp":220,"open_interest":7,"volume":5},
                     "PE":{"trading_symbol":"NIFTY26DEC25900PE","ltp":2.05,"open_interest":7453,"volume":9339}},
            "26000":{"CE":{"trading_symbol":"NIFTY26DEC26000CE","ltp":105,"open_interest":166100,"volume":65000},
                     "PE":{"trading_symbol":"NIFTY26DEC26000PE","ltp":0,"open_interest":0,"volume":0}}}}})");
        server.answer("live-data/ltp", R"({"status":"SUCCESS","payload":{"NSE_NIFTY26DEC26100CE":41.5}})");
        server.answer("live-data/ohlc", R"({"status":"SUCCESS","payload":{
            "NSE_NIFTY26DEC26000CE":{"open":100,"high":110,"low":95,"close":100}}})");
        GrowwBroker broker;
        QVector<QString> names;
        for (int strike = 25900; strike <= 26100; strike += 100)
            names << QString("NSE:NIFTY26DEC%1CE").arg(strike) << QString("NSE:NIFTY26DEC%1PE").arg(strike);
        const auto quotes = broker.get_quotes(creds_, names);
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QVERIFY(
            server.sent.first().url.endsWith("/v1/option-chain/exchange/NSE/underlying/NIFTY?expiry_date=2026-12-29"));
        QCOMPARE(server.sent.at(1).query("exchange_symbols"), // what the chain had no price for
                 "NSE_NIFTY26DEC26000PE,NSE_NIFTY26DEC26100CE,NSE_NIFTY26DEC26100PE");
        QCOMPARE(quotes.data->size(), 4);
        const BrokerQuote at_the_money = quotes.data->at(2);
        QCOMPARE(at_the_money.symbol, "NSE:NIFTY26DEC26000CE");
        QCOMPARE(at_the_money.ltp, 105.0);
        QCOMPARE(at_the_money.oi, 166100);
        QCOMPARE(at_the_money.volume, 65000.0);
        QCOMPARE(at_the_money.change, 5.0);
        QCOMPARE(quotes.data->at(3).ltp, 41.5);
    }

    void history_starts_with_the_market() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("historical/candles", R"({"status":"SUCCESS","payload":{"candles":[
            ["2025-09-24T09:00:00",null,246,245,245.5,100,null],["2025-09-24T09:05:00",244,246,245,245.5,100,null],
            ["2025-09-24T09:15:00",245.95,246.15,245.05,245.6,735060,null],
            ["2025-09-24T09:20:00",245.64,245.66,244.8,244.94,682373,null],
            ["2025-09-24T09:25:00",244.95,245.28,244.6,245.13,353800,null]],"closing_price":244.6}})");
        GrowwBroker broker;
        const auto five = broker.get_history(creds_, "NSE:WIPRO", "5m", "2025-09-24", "2025-09-24");
        QVERIFY2(five.success, qPrintable(five.error));
        QCOMPARE(five.data->size(), 3);                          // without the auction
        QCOMPARE(five.data->first().timestamp, 1758685500000LL); // 09:15 in India
        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.query("groww_symbol"), "NSE-WIPRO");
        QCOMPARE(sent.query("candle_interval"), "5minute");
        QCOMPARE(sent.query("segment"), "CASH");
        QCOMPARE(sent.query("start_time"), "2025-09-24 00:00:00");

        const auto ten = broker.get_history(creds_, "WIPRO", "10", "2025-09-24", "2025-09-24");
        QCOMPARE(ten.data->size(), 2);
        QCOMPARE(ten.data->first().timestamp, 1758685500000LL);
        QCOMPARE(ten.data->first().high, 246.15);
        QCOMPARE(ten.data->first().close, 244.94);
        QCOMPARE(ten.data->first().volume, 735060.0 + 682373);
        QCOMPARE(server.sent.last().query("candle_interval"), "5minute");

        QVERIFY(broker.get_history(creds_, "NFO:NIFTY29DEC2626000CE", "60", "2026-12-24", "2026-12-24").success);
        QCOMPARE(server.sent.last().query("groww_symbol"), "NSE-NIFTY-29Dec26-26000-CE");
        QCOMPARE(server.sent.last().query("candle_interval"), "15minute");
        QCOMPARE(server.sent.last().query("segment"), "FNO");
        QVERIFY(broker.get_history(creds_, "NIFTY29DEC26FUT", "1", "2026-12-24", "2026-12-24").success);
        QCOMPARE(server.sent.last().query("groww_symbol"), "NSE-NIFTY-29Dec26-FUT");
    }

    void days_come_from_the_address_that_has_their_opening_price() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("candle/range", R"({"status":"SUCCESS","payload":{"candles":[
            [1633060800,150.1,155.0,145.0,152.4,10000],[1633320000,152,153,150,151,9000]],"interval_in_minutes":1440}})");
        GrowwBroker broker;
        const auto days = broker.get_history(creds_, "NIFTY", "D", "2021-10-01", "2021-10-04");
        QVERIFY2(days.success, qPrintable(days.error));
        QCOMPARE(server.sent.first().query("trading_symbol"), "NIFTY");
        QCOMPARE(server.sent.first().query("interval_in_minutes"), "1440");
        QCOMPARE(days.data->first().timestamp, 1633026600000LL); // midnight in India on 1 October 2021
        QCOMPARE(broker.get_history(creds_, "NIFTY", "1mo", "2021-10-04", "2021-10-04").data->size(), 1);
        QCOMPARE(server.sent.last().query("start_time"), "2021-10-01 00:00:00");

        // Once that one is closed: the other, if its bars are whole.
        server.answer("candle/range", R"({"status":"FAILURE","error":{"code":"GA004","message":"Gone"}})", 404);
        server.answer(
            "historical/candles",
            R"({"status":"SUCCESS","payload":{"candles":[["2021-10-01T00:00:00",150.1,155,145,152.4,10000,null]]}})");
        QCOMPARE(broker.get_history(creds_, "NIFTY", "D", "2021-10-01", "2021-10-01").data->first().open, 150.1);
        QCOMPARE(server.sent.last().query("candle_interval"), "1day");
        server.answer(
            "historical/candles",
            R"({"status":"SUCCESS","payload":{"candles":[["2021-10-01T00:00:00",null,155,145,152.4,10000,null]]}})");
        QCOMPARE(broker.get_history(creds_, "NIFTY", "D", "2021-10-01", "2021-10-01").error,
                 "Groww gave daily bars without their opening prices.");
    }

    void works_out_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("margins/detail/orders",
                      R"({"status":"SUCCESS","payload":{"exposure_required":1000,"span_required":1000,
            "option_buy_premium":140,"brokerage_and_charges":15,"total_requirement":2115,"cash_cnc_margin_required":310}})");
        GrowwBroker broker;
        UnifiedOrder derivative = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 105);
        derivative.product_type = ProductType::Margin;
        const UnifiedOrder share = order("WIPRO", "NSE", OrderType::Market);
        QCOMPARE(broker.get_order_margins(creds_, derivative).data->total, 2115.0);
        QCOMPARE(server.sent.last().query("segment"), "FNO");
        QCOMPARE(QJsonDocument::fromJson(server.sent.last().body)
                     .array()
                     .at(0)
                     .toObject()
                     .value("trading_symbol")
                     .toString(),
                 "NIFTY26DEC26000CE");
        server.sent.clear();
        QCOMPARE(broker.get_basket_margins(creds_, {derivative, share, share, derivative}).data->final_margin,
                 3 * 2115.0);
        QCOMPARE(server.sent.size(), 3); // shares one by one, derivatives together
        QCOMPARE(QJsonDocument::fromJson(server.sent.last().body).array().size(), 2);
    }

    void one_trigger_waits_at_groww() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray smart =
            R"({"status":"SUCCESS","payload":{"smart_order_id":"gtt_91a7f4","smart_order_type":"GTT",
            "status":"ACTIVE","trading_symbol":"WIPRO","exchange":"NSE","quantity":65,"product_type":"CNC","duration":"DAY",
            "order":{"order_type":"LIMIT","price":"239.50","transaction_type":"SELL"},"trigger_direction":"DOWN",
            "trigger_price":"240.00","created_at":"2026-12-28T10:00:00","expire_at":"2027-12-28T10:00:00"}})";
        server.answer("order-advance/create", smart, 201);
        GrowwBroker broker;
        GttOrder gtt;
        gtt.symbol = "WIPRO";
        gtt.exchange = "NSE";
        gtt.last_price = 250;
        gtt.triggers = {leg(240, 239.5, OrderSide::Sell, ProductType::Delivery)};
        const auto placed = broker.gtt_place(creds_, gtt);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "gtt_91a7f4");
        const QJsonObject body = server.sent.last().json();
        const qsizetype reference = body.value("reference_id").toString().size();
        QVERIFY(reference >= 8 && reference <= 20);
        QCOMPARE(body.value("smart_order_type").toString(), "GTT");
        QCOMPARE(body.value("trigger_price").toString(), "240.00");
        QCOMPARE(body.value("trigger_direction").toString(), "DOWN");
        QCOMPARE(body.value("order").toObject(),
                 (QJsonObject{{"order_type", "LIMIT"}, {"price", "239.50"}, {"transaction_type", "SELL"}}));

        // Above the last price, which it asks for when it is not given.
        server.answer("live-data/ltp", R"({"status":"SUCCESS","payload":{"NSE_WIPRO":230}})");
        gtt.last_price = 0;
        QVERIFY(broker.gtt_place(creds_, gtt).success);
        QCOMPARE(server.sent.last().json().value("trigger_direction").toString(), "UP");

        server.answer("status/CASH/GTT/internal/gtt_91a7f4", smart);
        const auto read = broker.gtt_get(creds_, "gtt_91a7f4");
        QVERIFY2(read.success, qPrintable(read.error));
        QCOMPARE(read.data->status, "active");
        QCOMPARE(read.data->triggers.first().side, OrderSide::Sell);
        QCOMPARE(read.data->triggers.first().limit_price, 239.5);

        server.answer("order-advance/modify/gtt_91a7f4", smart, 202);
        gtt.last_price = 250;
        gtt.triggers.first().trigger_price = 235;
        QVERIFY(broker.gtt_modify(creds_, "gtt_91a7f4", gtt).success);
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json().keys(), (QStringList{"order", "quantity", "segment", "smart_order_type",
                                                                "trigger_direction", "trigger_price"}));
        gtt.triggers.first().product = ProductType::Intraday;
        QVERIFY(!broker.gtt_modify(creds_, "gtt_91a7f4", gtt).success);

        server.answer("order-advance/cancel", R"({"status":"SUCCESS","payload":{"smart_order_id":"gtt_91a7f4",
            "smart_order_type":"GTT","status":"CANCELLED"}})",
                      202);
        QVERIFY(broker.gtt_cancel(creds_, "gtt_91a7f4").success);
        QVERIFY(server.sent.last().url.endsWith("/order-advance/cancel/CASH/GTT/gtt_91a7f4"));
    }

    void a_stop_and_a_target_cancel_each_other() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray smart =
            R"({"status":"SUCCESS","payload":{"smart_order_id":"oco_a12bc3","smart_order_type":"OCO",
            "status":"ACTIVE","trading_symbol":"NIFTY26DEC26000CE","exchange":"NSE","quantity":65,"product_type":"NRML",
            "duration":"DAY","target":{"trigger_price":"120.50","order_type":"LIMIT","price":"120.50"},
            "stop_loss":{"trigger_price":"95.00","order_type":"SL","price":"93.10"},"created_at":"2026-12-28T10:00:00"}})";
        server.answer("order-advance/create", smart, 201);
        server.answer("positions/user?segment=CASH", R"({"status":"SUCCESS","payload":{"positions":[]}})");
        server.answer("positions/user?segment=FNO", R"({"status":"SUCCESS","payload":{"positions":[
            {"trading_symbol":"NIFTY26DEC26000CE","quantity":130,"exchange":"NSE","product":"NRML","net_price":100}]}})");
        GrowwBroker broker;
        GttOrder gtt;
        gtt.symbol = "NIFTY29DEC2626000CE";
        gtt.exchange = "NFO";
        gtt.last_price = 105;
        gtt.type = GttOrderType::OCO;
        gtt.triggers = {leg(95, 93.1, OrderSide::Sell, ProductType::Margin),
                        leg(120.5, 120.5, OrderSide::Sell, ProductType::Margin)};
        const auto placed = broker.gtt_place(creds_, gtt);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "oco_a12bc3");
        const QJsonObject body = server.sent.last().json();
        QCOMPARE(body.value("net_position_quantity").toInt(), 130);
        QCOMPARE(body.value("quantity").toInt(), 65);
        QCOMPARE(body.value("transaction_type").toString(), "SELL");
        QCOMPARE(body.value("target").toObject(),
                 (QJsonObject{{"trigger_price", "120.50"}, {"order_type", "LIMIT"}, {"price", "120.50"}}));
        QCOMPARE(body.value("stop_loss").toObject(),
                 (QJsonObject{{"trigger_price", "95.00"}, {"order_type", "SL"}, {"price", "93.10"}}));

        // For a position that was sold, the stop is the higher one.
        for (GttTrigger& t : gtt.triggers)
            t.side = OrderSide::Buy;
        QVERIFY(!broker.gtt_place(creds_, gtt).success); // it is long
        server.answer("positions/user?segment=FNO", R"({"status":"SUCCESS","payload":{"positions":[
            {"trading_symbol":"NIFTY26DEC26000CE","quantity":-65,"exchange":"NSE","product":"NRML","net_price":100}]}})");
        QVERIFY(broker.gtt_place(creds_, gtt).success);
        QCOMPARE(server.sent.last().json().value("stop_loss").toObject().value("trigger_price").toString(), "120.50");
        QCOMPARE(server.sent.last().json().value("net_position_quantity").toInt(), -65);

        // Not for shares bought to keep.
        GttOrder shares = gtt;
        shares.symbol = "WIPRO";
        shares.exchange = "NSE";
        shares.triggers = {leg(240, 239, OrderSide::Sell, ProductType::Delivery),
                           leg(260, 260, OrderSide::Sell, ProductType::Delivery)};
        QVERIFY(broker.gtt_place(creds_, shares).error.contains("intraday shares"));

        server.answer("order-advance/list", R"({"status":"SUCCESS","payload":{"orders":[]}})");
        server.answer("segment=FNO&smart_order_type=OCO", R"({"status":"SUCCESS","payload":{"orders":[
            {"smart_order_id":"oco_a12bc3","smart_order_type":"OCO","status":"ACTIVE","trading_symbol":"NIFTY26DEC26000CE",
             "exchange":"NSE","quantity":65,"product_type":"NRML","target":{"trigger_price":"120.50","price":"120.50"},
             "stop_loss":{"trigger_price":"95.00","price":"93.10"}}]}})");
        server.sent.clear();
        const auto list = broker.gtt_list(creds_);
        QVERIFY2(list.success, qPrintable(list.error));
        QCOMPARE(server.sent.size(), 4 * 14); // four kinds, a year back
        QCOMPARE(server.sent.first().query("status"), "ACTIVE");
        const GttOrder listed = list.data->first();
        QCOMPARE(listed.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(listed.exchange, "NFO");
        QCOMPARE(listed.type, GttOrderType::OCO);
        QCOMPARE(listed.triggers.first().trigger_price, 95.0);
        QCOMPARE(listed.triggers.first().side, OrderSide::Sell);
        QCOMPARE(listed.triggers.last().limit_price, 120.5);
        server.sent.clear();
        QVERIFY(broker.gtt_list(creds_).success);
        QCOMPARE(server.sent.size(), 3 + 14); // no further back than there was something

        server.answer("status/FNO/OCO/internal/oco_a12bc3", smart);
        server.answer("order-advance/modify/oco_a12bc3", smart, 202);
        for (GttTrigger& t : gtt.triggers)
            t.side = OrderSide::Sell;
        gtt.triggers.first().trigger_price = 97.5;
        QVERIFY(broker.gtt_modify(creds_, "oco_a12bc3", gtt).success);
        QCOMPARE(server.sent.last().json().value("stop_loss").toObject(), (QJsonObject{{"trigger_price", "97.50"}}));
        gtt.triggers.first().limit_price = 90;
        QVERIFY(broker.gtt_modify(creds_, "oco_a12bc3", gtt).error.contains("not their limit prices"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerGroww)
#include "tst_broker_groww.moc"

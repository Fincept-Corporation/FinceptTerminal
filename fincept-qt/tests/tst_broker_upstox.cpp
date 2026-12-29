// The Upstox adapter against answers from https://upstox.com/developer/api-documentation.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/upstox/UpstoxBroker.h"
#include "trading/instruments/InstrumentNormalize.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QTest>

using namespace fincept::trading;

class TstBrokerUpstox : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "upstox", .api_key = "app-key", .access_token = "SESSION"};

    static Instrument& listing(const QString& symbol, const QString& exchange, const QString& key,
                               InstrumentType type = InstrumentType::EQ) {
        Instrument& inst = add_listing(symbol, exchange, symbol, key.section('|', 0, 0), norm::stable_token(key), type);
        inst.broker_token = key;
        return inst;
    }

    static void list_instruments() {
        listing("SBIN", "NSE", "NSE_EQ|INE062A01020");
        listing("NHPC", "NSE", "NSE_EQ|INE848E01016").tick_size = 0.01;
        listing("SBIN", "BSE", "BSE_EQ|INE062A01020");
        listing("NIFTY", "NSE_INDEX", "NSE_INDEX|Nifty 50", InstrumentType::INDEX);
        listing("BANKNIFTY26OCT2338000PE", "NFO", "NSE_FO|52618", InstrumentType::PE);
        listing("NIFTY13FEB2521100CE", "NFO", "NSE_FO|51059", InstrumentType::CE);
        listing("NIFTY13FEB2521100PE", "NFO", "NSE_FO|51060", InstrumentType::PE);
        listing("USDINR27OCT2385.5CE", "CDS", "NCD_FO|13177", InstrumentType::CE).tick_size = 0.0025;
        Instrument& crude = listing("CRUDEOIL17MAR27FUT", "MCX", "MCX_FO|584773", InstrumentType::FUT);
        crude.lot_size = 100;
        crude.tick_size = 1;
        listing("GOLDTEN30APR27FUT", "MCX", "MCX_FO|590001", InstrumentType::FUT).lot_size = 10;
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

    static QByteArray refusal(const QString& code, const QString& message) {
        const QString text = R"({"status":"error","errors":[{"error_code":"%1","message":"%2","property_path":null}]})";
        return text.arg(code, message).toUtf8();
    }

    static qint64 seconds(const QString& time) {
        return QDateTime::fromString(ist_iso_time(time, "yyyy-MM-dd HH:mm"), Qt::ISODate).toSecsSinceEpoch();
    }

    static QByteArray candles(const QStringList& times, double close) {
        QJsonArray list;
        for (const QString& time : times)
            list.prepend(
                QJsonArray{ist_iso_time(time, "yyyy-MM-dd HH:mm"), 100, 110, 90, close, 10, 500}); // newest first
        return QJsonDocument(QJsonObject{{"status", "success"}, {"data", QJsonObject{{"candles", list}}}}).toJson();
    }

  private slots:
    void signs_in_with_a_pin_or_a_login_code() {
        FakeBrokerServer server;
        const QByteArray profile = R"({"email":"a","broker":"UPSTOX","user_id":"AB1234","access_token":"NEW",
            "extended_token":"READ"})";
        server.answer("/v2/totp-login/authorization/token", profile);
        server.answer("/v2/login/authorization/token", profile);
        UpstoxBroker broker;
        auto session = broker.exchange_token(" app-key ", "471100:::JBSWY3DPEHPK3PXP", {});
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "NEW");
        QCOMPARE(session.user_id, "AB1234");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(3, 30));
        QCOMPARE(server.sent.last().headers.value("x-api-key"), "app-key");
        QCOMPARE(server.sent.last().json().value("pin").toString(), "471100");
        QCOMPARE(server.sent.last().json().value("totp").toString().size(), 6);

        // The secret opens the next session by itself; a code of that moment, or the login page, does not.
        BrokerCredentials creds = creds_;
        creds.api_secret = "471100:::JBSWY3DPEHPK3PXP";
        QVERIFY(broker.supports_silent_refresh());
        QCOMPARE(broker.refresh_session(creds).access_token, "NEW");
        creds.api_secret = "471100:::123456";
        QVERIFY(broker.refresh_session(creds).error.contains("Sign in again"));
        creds.api_secret = "app+secret";
        QVERIFY(broker.refresh_session(creds).error.contains("Sign in again"));

        session = broker.exchange_token("app-key", "app+secret", "https://127.0.0.1:8080/back?code=mk404x&state=XX");
        QCOMPARE(session.access_token, "NEW");
        QCOMPARE(server.sent.last().form("code"), "mk404x");
        QCOMPARE(server.sent.last().form("client_id"), "app-key");
        QCOMPARE(server.sent.last().form("client_secret"), "app+secret");
        QVERIFY(server.sent.last().body.contains("app%2Bsecret")); // a server reads "+" as a space
        QCOMPARE(server.sent.last().form("redirect_uri"), "https://127.0.0.1:8080/back"); // as the app has it
        QCOMPARE(server.sent.last().form("grant_type"), "authorization_code");
        QVERIFY(broker.exchange_token("app-key", "app+secret", "http://127.0.0.1/?code=mk404x").success);
        QCOMPARE(server.sent.last().form("redirect_uri"), "http://127.0.0.1");
        QVERIFY(broker.exchange_token("app-key", "app+secret", "mk404x").success);
        QCOMPARE(server.sent.last().form("code"), "mk404x");
        QCOMPARE(server.sent.last().form("redirect_uri"), "http://127.0.0.1");

        const qsizetype before = server.sent.size();
        QVERIFY(broker.exchange_token("app-key", "app+secret", {}).error.contains("authorization/dialog"));
        QVERIFY(broker.exchange_token("app-key", "471100:::12", {}).error.contains("six digits"));
        QVERIFY(!broker.exchange_token({}, "471100:::123456", {}).success);
        QCOMPARE(server.sent.size(), before);
        server.answer("/v2/totp-login", refusal("UDAPI100098", "TOTP is not enabled for this user"), 400);
        QCOMPARE(broker.exchange_token("app-key", "471100:::123456", {}).error,
                 "TOTP is not enabled for this user (UDAPI100098)");
    }

    void tells_an_ended_session_from_a_refusal() {
        FakeBrokerServer server;
        list_instruments();
        UpstoxBroker broker;
        server.answer("/v2/user/profile", R"({"status":"success","data":{"user_id":"AB1234"}})");
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Valid);
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer SESSION");
        server.answer("/v2/user/profile", refusal("UDAPI100050", "Invalid token used to access API"), 401);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
        server.answer("/v2/user/profile", "{}", 503);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Inconclusive);

        const auto place = [&](const QByteArray& answer, int status) {
            server.answer("/v3/order/place", answer, status);
            server.answer("/v2/order/history", refusal("UDAPI100010", "Order not found"), 400);
            return broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market, ProductType::Delivery, 1)).error;
        };
        QVERIFY(place(refusal("UDAPI100050", "Invalid token used to access API"), 401).startsWith("[TOKEN_EXPIRED]"));
        // The adapter used to end the session on these two.
        QCOMPARE(place(refusal("UDAPI100011", "Invalid Instrument key"), 400), "Invalid Instrument key (UDAPI100011)");
        QCOMPARE(place(refusal("UDAPI100010", "Order not found"), 403), "Order not found (UDAPI100010)");
        QVERIFY(
            place(refusal("UDAPI1154", "Access to this API is blocked"), 403).startsWith("Upstox takes orders only"));
        QCOMPARE(place(R"({"message":"Endpoint request timed out"})", 504), "HTTP 504");
        QVERIFY(place(R"({"status":"success","data":{"order_ids":[]}})", 200).contains("outcome unknown"));
        QVERIFY(place("<html>Busy</html>", 200).contains("outcome unknown"));

        // The order got through all the same: it is found by our reference.
        server.answer("/v3/order/place", "{}", 504);
        server.answer("/v2/order/history?tag=fin7f3a9c1e4b2d90817", R"({"status":"success","data":[
            {"order_id":"231019025564798","status":"put order req received"},
            {"order_id":"231019025564798","status":"open"}]})");
        QCOMPARE(broker.place_order(creds_, order("SBIN", "NSE", OrderType::Market, ProductType::Delivery, 1)).order_id,
                 "231019025564798");
    }

    void sends_each_kind_of_order() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v3/order/place", R"({"status":"success","data":{"order_ids":["1644490272000"]},
            "metadata":{"latency":30}})");
        UpstoxBroker broker;
        const auto place = [&](const UnifiedOrder& o) { return broker.place_order(creds_, o); };
        const auto body = [&] { return server.sent.last().json(); };
        const bool open = broker_prices_move("NSE", QDateTime::currentDateTimeUtc());

        const auto placed = place(order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 4, 800.55));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "1644490272000");
        QCOMPARE(placed.note.contains("next session"), !open);
        QCOMPARE(server.sent.last().url, "https://api-hft.upstox.com/v3/order/place");
        QCOMPARE(body(), (QJsonObject{{"instrument_token", "NSE_EQ|INE062A01020"},
                                      {"transaction_type", "BUY"},
                                      {"quantity", 4},
                                      {"product", "D"},
                                      {"order_type", "LIMIT"},
                                      {"validity", "DAY"},
                                      {"price", 800.55},
                                      {"trigger_price", 0},
                                      {"disclosed_quantity", 0},
                                      {"is_amo", false},
                                      {"slice", false},
                                      {"tag", "fin7f3a9c1e4b2d90817"}}));

        UnifiedOrder market = order("BANKNIFTY26OCT2338000PE", "NFO", OrderType::Market, ProductType::Margin, 15);
        market.side = OrderSide::Sell;
        market.validity = "IOC";
        QVERIFY(place(market).success);
        QCOMPARE(body().value("order_type").toString(), "MARKET");
        QCOMPARE(body().value("market_protection").toInt(), -1); // without it, the exchanges refuse it
        QCOMPARE(body().value("product").toString(), "D");
        QCOMPARE(body().value("validity").toString(), "IOC");
        QCOMPARE(body().value("transaction_type").toString(), "SELL");
        QVERIFY(place(order("SBIN", "BSE", OrderType::StopLoss, ProductType::Intraday, 1, 0, 790)).success);
        QCOMPARE(body().value("instrument_token").toString(), "BSE_EQ|INE062A01020");
        QCOMPARE(body().value("order_type").toString(), "SL-M");
        QCOMPARE(body().value("price").toDouble(), 0.0);
        QCOMPARE(body().value("trigger_price").toDouble(), 790.0);
        QCOMPARE(body().value("market_protection").toInt(), -1);
        QCOMPARE(body().value("product").toString(), "I");
        QVERIFY(
            place(order("USDINR27OCT2385.5CE", "CDS", OrderType::StopLossLimit, ProductType::Margin, 2, 0.0075, 0.005))
                .success);
        QCOMPARE(body().value("order_type").toString(), "SL");
        QCOMPARE(body().value("price").toDouble(), 0.0075);
        QCOMPARE(body().value("trigger_price").toDouble(), 0.005);
        QCOMPARE(body().value("quantity").toInt(), 2);
        QVERIFY(!body().contains("market_protection"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::MTF, 1)).success);
        QCOMPARE(body().value("product").toString(), "MTF");

        // Two lots of a hundred barrels: Upstox counts the lots.
        QVERIFY(place(order("CRUDEOIL17MAR27FUT", "MCX", OrderType::Limit, ProductType::Margin, 200, 6000)).success);
        QCOMPARE(body().value("quantity").toInt(), 2);

        // Whether an order is for the next session, Upstox decides by the clock.
        UnifiedOrder later = order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 1, 800);
        later.amo = true;
        const auto parked = place(later);
        QCOMPARE(parked.success, !open);
        QVERIFY(open ? parked.error.contains("market is open") : body().value("is_amo").toBool());

        const qsizetype before = server.sent.size();
        QVERIFY(
            place(order("NIFTY", "NSE_INDEX", OrderType::Market, ProductType::Intraday, 1)).error.contains("index"));
        QVERIFY(place(order("BANKNIFTY26OCT2338000PE", "NFO", OrderType::Market, ProductType::Delivery, 15))
                    .error.contains("NRML"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::Margin, 1)).error.contains("CNC"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::Market, ProductType::CoverOrder, 1)).error.contains("cover"));
        QVERIFY(place(order("SBIN", "NSE", OrderType::StopLoss, ProductType::Intraday, 1)).error.contains("trigger"));
        QVERIFY(place(order("CRUDEOIL17MAR27FUT", "MCX", OrderType::Market, ProductType::Margin, 1))
                    .error.contains("lots of 100"));
        QVERIFY(place(order("NOSUCH", "NSE", OrderType::Market, ProductType::Delivery, 1)).error.contains("NOSUCH"));
        UnifiedOrder standing = order("SBIN", "NSE", OrderType::Limit, ProductType::Delivery, 1, 800);
        standing.validity = "GTC";
        QVERIFY(place(standing).error.contains("not GTC"));
        QCOMPARE(server.sent.size(), before);
    }

    void reads_changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/order/retrieve-all", R"({"status":"success","data":[
            {"exchange":"BSE","product":"D","price":0.8,"quantity":1,"status":"complete","tag":null,
             "instrument_token":"BSE_EQ|INE062A01020","trading_symbol":"SBIN","tradingsymbol":"SBIN",
             "order_type":"LIMIT","validity":"DAY","trigger_price":0,"transaction_type":"BUY","average_price":0.8,
             "filled_quantity":1,"status_message":null,"exchange_order_id":"1697686200000169148",
             "order_id":"231019025057849","order_timestamp":"2023-10-19 09:23:23","is_amo":false},
            {"exchange":"NFO","product":"I","price":0,"quantity":1500,"status":"rejected",
             "instrument_token":"NSE_FO|52618","trading_symbol":"BANKNIFTY23OCT38000PE","order_type":"SL-M",
             "validity":"DAY","trigger_price":570,"transaction_type":"SELL","average_price":0,"filled_quantity":0,
             "status_message":"You need to add Rs. 138385.27 in your account to place this trade.",
             "exchange_order_id":"","order_id":"2","order_timestamp":"2023-10-19 09:15:00"},
            {"exchange":"NSE","product":"I","price":790,"quantity":10,"status":"trigger pending",
             "instrument_token":"NSE_EQ|INE062A01020","trading_symbol":"SBIN-EQ","order_type":"SL","validity":"DAY",
             "trigger_price":791,"transaction_type":"SELL","filled_quantity":0,"order_id":"3"},
            {"exchange":"NSE","product":"D","price":800,"quantity":10,"status":"open",
             "instrument_token":"NSE_EQ|INE062A01020","order_type":"LIMIT","transaction_type":"BUY",
             "filled_quantity":4,"order_id":"4"},
            {"exchange":"NSE","product":"D","price":800,"quantity":1,"status":"after market order req received",
             "instrument_token":"NSE_EQ|INE062A01020","order_type":"LIMIT","transaction_type":"BUY",
             "filled_quantity":0,"order_id":"5","is_amo":true},
            {"exchange":"MCX","product":"D","price":6000,"quantity":2,"status":"cancelled after market order",
             "instrument_token":"MCX_FO|584773","order_type":"LIMIT","transaction_type":"BUY","filled_quantity":0,
             "order_id":"6"},
            {"exchange":"NFO","product":"D","quantity":15,"status":"cancel pending","instrument_token":"NSE_FO|99999",
             "tradingsymbol":"OLDCO23OCTFUT","order_type":"MARKET","transaction_type":"BUY","order_id":"7"}]})");
        UpstoxBroker broker;
        const auto orders = broker.get_orders(creds_).data.value();
        QCOMPARE(orders.size(), 7);
        QCOMPARE(orders.at(0).symbol, "SBIN");
        QCOMPARE(orders.at(0).exchange, "BSE");
        QCOMPARE(orders.at(0).side, "buy");
        QCOMPARE(orders.at(0).status, "filled");
        QCOMPARE(orders.at(0).product_type, "CNC");
        QCOMPARE(orders.at(0).timestamp, "2023-10-19T09:23:23+05:30");
        QCOMPARE(orders.at(1).symbol, "BANKNIFTY26OCT2338000PE");
        QCOMPARE(orders.at(1).exchange, "NFO");
        QCOMPARE(orders.at(1).status, "rejected");
        QCOMPARE(orders.at(1).order_type, order_type_str(OrderType::StopLoss));
        QVERIFY(orders.at(1).message.startsWith("You need to add"));
        const BrokerOrderInfo& stop = orders.at(2);
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.order_type, order_type_str(OrderType::StopLossLimit));
        QCOMPARE(stop.trigger_price, 791.0);
        QCOMPARE(stop.stop_price, 791.0);
        QCOMPARE(stop.product_type, "MIS");
        QCOMPARE(orders.at(3).status, "partial");
        QCOMPARE(orders.at(3).filled_qty, 4.0);
        QCOMPARE(orders.at(4).status, "pending"); // for the next session
        QCOMPARE(orders.at(5).status, "cancelled");
        QCOMPARE(orders.at(5).quantity, 200.0); // two lots
        QCOMPARE(orders.at(5).product_type, "NRML");
        QCOMPARE(orders.at(6).status, "open");
        QCOMPARE(orders.at(6).symbol, "OLDCO23OCTFUT"); // no longer in the list
        QCOMPARE(orders.at(6).exchange, "NFO");

        // The stop, triggered by hand: a plain limit order now.
        server.answer("/v2/order/details?order_id=3", R"({"status":"success","data":{"order_id":"3","product":"I",
            "validity":"DAY","quantity":10,"disclosed_quantity":0}})");
        server.answer("/v3/order/modify", R"({"status":"success","data":{"order_id":"3"}})");
        const auto changed =
            broker.change_order(creds_, {.now = stop, .type = OrderType::Limit, .quantity = 8, .price = 789.5});
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "3");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().url, "https://api-hft.upstox.com/v3/order/modify");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"order_id", "3"},
                                                         {"quantity", 8},
                                                         {"validity", "DAY"},
                                                         {"price", 789.5},
                                                         {"order_type", "LIMIT"},
                                                         {"trigger_price", 0}}));
        // Only the price of an order for commodities: the quantity stays as Upstox has it.
        server.answer("/v2/order/details?order_id=6", R"({"status":"success","data":{"order_id":"6","product":"D",
            "validity":"IOC","quantity":2,"disclosed_quantity":1}})");
        QVERIFY(broker.change_order(creds_, {.now = orders.at(5), .quantity = 200, .price = 6010}).success);
        QCOMPARE(server.sent.last().json().value("quantity").toInt(), 2);
        QCOMPARE(server.sent.last().json().value("validity").toString(), "IOC");
        QCOMPARE(server.sent.last().json().value("disclosed_quantity").toInt(), 1);
        QVERIFY(broker.change_order(creds_, {.now = orders.at(5), .quantity = 300, .price = 6010}).success);
        QCOMPARE(server.sent.last().json().value("quantity").toInt(), 3);
        QVERIFY(broker.change_order(creds_, {.now = orders.at(5), .quantity = 150, .price = 1}).error.contains("lots"));
        server.answer("/v3/order/modify", refusal("UDAPI100041", "Already complete"), 400);
        QCOMPARE(broker.change_order(creds_, {.now = stop, .quantity = 1, .price = 1}).error,
                 "Already complete (UDAPI100041)");

        server.answer("/v3/order/cancel", R"({"status":"success","data":{"order_id":"3"}})");
        QVERIFY(broker.cancel_order(creds_, "3").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().query("order_id"), "3");

        for (const char* none : {R"({"status":"success","data":[]})", R"({"status":"success","data":null})"}) {
            server.answer("/v2/order/retrieve-all", none);
            const auto book = broker.get_orders(creds_);
            QVERIFY(book.success && book.data->isEmpty());
        }
        server.answer("/v2/order/retrieve-all", refusal("UDAPI100500", "Something went wrong"), 500);
        QVERIFY(!broker.get_orders(creds_).success);
        server.answer("/v2/order/retrieve-all", "<html>Down for maintenance</html>");
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_fills() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/order/trades/get-trades-for-day", R"({"status":"success","data":[{"exchange":"NSE",
            "product":"D","trading_symbol":"NHPC-EQ","tradingsymbol":"NHPC-EQ","instrument_token":"NSE_EQ|INE848E01016",
            "order_type":"MARKET","transaction_type":"BUY","quantity":1,"exchange_order_id":"221013001021540",
            "order_id":"221013001021539","exchange_timestamp":"03-Aug-2017 15:03:42","average_price":299.4,
            "trade_id":"50091502","order_ref_id":"udapi-aqwsed14356","order_timestamp":"23-Apr-2021 14:22:06"},
            {"exchange":"MCX","product":"I","instrument_token":"MCX_FO|584773","transaction_type":"SELL","quantity":3,
            "order_id":"8","exchange_timestamp":"2027-01-04 10:00:00","average_price":6000,"trade_id":"9"}]})");
        UpstoxBroker broker;
        const auto fills = broker.get_fills(creds_).data.value();
        QCOMPARE(fills.size(), 2);
        QCOMPARE(fills.first().fill_id, "50091502");
        QCOMPARE(fills.first().order_id, "221013001021539");
        QCOMPARE(fills.first().symbol, "NHPC");
        QCOMPARE(fills.first().price, 299.4);
        QCOMPARE(fills.first().timestamp, "2017-08-03T15:03:42+05:30");
        QCOMPARE(fills.last().quantity, 300.0);
        QCOMPARE(fills.last().side, OrderSide::Sell);
        QCOMPARE(fills.last().timestamp, "2027-01-04T10:00:00+05:30");
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        // The first and the third as in its documentation, where "pnl" is all the option is worth.
        server.answer("/v2/portfolio/short-term-positions", R"({"status":"success","data":[
            {"exchange":"NFO","multiplier":1.0,"value":39.75,"pnl":26.25,"product":"D","instrument_token":"NSE_FO|52618",
             "average_price":2.65,"buy_value":0.0,"overnight_quantity":15,"day_buy_value":0.0,"day_buy_price":"",
             "overnight_buy_amount":39.75,"overnight_buy_quantity":15,"day_buy_quantity":0,"day_sell_price":0.0,
             "overnight_sell_quantity":0,"day_sell_quantity":0,"quantity":15,"last_price":1.75,"unrealised":-658304.25,
             "trading_symbol":"BANKNIFTY23OCT38000PE","close_price":1.95,"buy_price":2.65,"sell_price":0.0},
            {"exchange":"NSE","multiplier":1.0,"pnl":0.45,"product":"D","instrument_token":"NSE_EQ|INE062A01020",
             "average_price":null,"overnight_quantity":0,"day_buy_price":570.95,"overnight_buy_quantity":0,
             "day_buy_quantity":1,"day_sell_price":571.4,"overnight_sell_quantity":0,"day_sell_quantity":1,"quantity":0,
             "last_price":571.2,"close_price":572.65,"buy_price":570.95,"sell_price":571.4},
            {"exchange":"CDS","multiplier":1000.0,"pnl":2.5,"product":"D","instrument_token":"NCD_FO|13177",
             "average_price":0.005,"overnight_buy_quantity":1,"day_buy_quantity":0,"overnight_sell_quantity":0,
             "day_sell_quantity":0,"quantity":1,"last_price":0.0025,"close_price":0.0025,"buy_price":0.005,
             "sell_price":0.0},
            {"exchange":"MCX","multiplier":100,"pnl":0,"product":"I","instrument_token":"MCX_FO|584773",
             "average_price":null,"overnight_buy_quantity":0,"day_buy_quantity":0,"overnight_sell_quantity":0,
             "day_sell_quantity":2,"day_sell_price":6010,"quantity":-2,"last_price":6000,"close_price":5990,
             "buy_price":0,"sell_price":6010},
            {"exchange":"MCX","multiplier":1,"product":"D","instrument_token":"MCX_FO|590001","average_price":120000,
             "overnight_buy_quantity":10,"day_buy_quantity":0,"overnight_sell_quantity":0,"day_sell_quantity":0,
             "quantity":10,"last_price":0,"pnl":7,"buy_price":120000},
            {"exchange":"BSE","product":"D","instrument_token":"BSE_EQ|INE062A01020","quantity":0,"last_price":570,
             "day_buy_quantity":0,"day_sell_quantity":0}]})");
        server.answer("/v3/portfolio/mtf-positions", R"({"status":"success","data":[{"exchange":"NSE","multiplier":1.0,
            "pnl":350.0,"product":"MTF","instrument_token":"NSE_EQ|INE848E01016","average_price":2915.0,
            "overnight_buy_quantity":20,"day_buy_quantity":0,"overnight_sell_quantity":0,"day_sell_quantity":0,
            "quantity":20,"last_price":2932.5,"close_price":2920.75,"buy_price":2915.0,"sell_price":0.0}]})");
        UpstoxBroker broker;
        const auto positions = broker.get_positions(creds_).data.value();
        QCOMPARE(positions.size(), 6); // the flat one that nobody traded today is left out
        const auto cents = [](double value) { return qRound64(value * 100); };
        const BrokerPosition& put = positions.at(0);
        QCOMPARE(put.symbol, "BANKNIFTY26OCT2338000PE");
        QCOMPARE(put.product_type, "NRML");
        QCOMPARE(put.side, "LONG");
        QCOMPARE(put.avg_price, 2.65);
        QCOMPARE(put.multiplier, 1.0);
        QCOMPARE(cents(put.pnl), -1350);
        QCOMPARE(cents(put.day_pnl.value()), -300); // since yesterday's 1.95
        QCOMPARE(cents(positions.at(1).pnl), 45);
        QCOMPARE(positions.at(1).quantity, 0.0);
        QCOMPARE(cents(positions.at(1).day_pnl.value()), 45);
        QCOMPARE(positions.at(2).multiplier, 1000.0);
        QCOMPARE(cents(positions.at(2).pnl), -250);
        QCOMPARE(cents(positions.at(2).day_pnl.value()), 0);
        const BrokerPosition& crude = positions.at(3);
        QCOMPARE(crude.quantity, -200.0); // two lots of a hundred barrels
        QCOMPARE(crude.multiplier, 1.0);
        QCOMPARE(crude.side, "SHORT");
        QCOMPARE(crude.avg_price, 6010.0);
        QCOMPARE(cents(crude.pnl), 200000);
        QCOMPARE(cents(crude.day_pnl.value()), 200000);
        // Ten of ten grams, or ten grams? The smaller reading; and without a price, its own result.
        QCOMPARE(positions.at(4).quantity, 10.0);
        QCOMPARE(positions.at(4).pnl, 7.0);
        QVERIFY(!positions.at(4).day_pnl);
        QCOMPARE(positions.at(5).product_type, "MTF");
        QCOMPARE(cents(positions.at(5).pnl), 35000);
        QCOMPARE(cents(positions.at(5).day_pnl.value()), 23500);

        server.answer("/v3/portfolio/mtf-positions", refusal("UDAPI100036", "MTF is not enabled"), 400);
        QCOMPARE(broker.get_positions(creds_).data.value().size(), 5);
        server.answer("/v3/portfolio/mtf-positions", "{}", 503);
        QVERIFY(!broker.get_positions(creds_).success); // half a book is no book
        server.answer("/v2/portfolio/short-term-positions", refusal("UDAPI100050", "Invalid token"), 401);
        QVERIFY(broker.get_positions(creds_).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/portfolio/long-term-holdings", R"({"status":"success","data":[
            {"isin":"INE848E01016","product":"D","quantity":36,"trading_symbol":"NHPC","last_price":17.05,
             "close_price":17.5,"pnl":-61.2,"instrument_token":"NSE_EQ|INE848E01016","average_price":18.75,
             "t1_quantity":0,"cnc_used_quantity":16,"exchange":"NSE"},
            {"product":"D","quantity":2,"trading_symbol":"SBIN","last_price":800,"close_price":790,"pnl":0,
             "instrument_token":"BSE_EQ|INE062A01020","average_price":null,"exchange":"BSE"},
            {"product":"MTF","quantity":2,"instrument_token":"NSE_EQ|INE062A01020","average_price":1},
            {"product":"D","quantity":0,"instrument_token":"NSE_EQ|INE062A01020","average_price":1}]})");
        UpstoxBroker broker;
        const auto holdings = broker.get_holdings(creds_).data.value();
        QCOMPARE(holdings.size(), 2);
        QCOMPARE(holdings.at(0).symbol, "NHPC");
        QCOMPARE(holdings.at(0).quantity, 36.0); // with the sixteen sold today
        QCOMPARE(qRound(holdings.at(0).pnl * 100), -6120);
        QCOMPARE(holdings.at(0).prev_close, 17.5);
        QCOMPARE(holdings.at(1).exchange, "BSE");
        QCOMPARE(holdings.at(1).current_value, 1600.0);
        QCOMPARE(holdings.at(1).pnl, 0.0); // received, not bought

        server.answer("/v3/user/get-funds-and-margin", R"({"status":"success","data":{"available_to_trade":{
            "total":5379.03,"cash_available_to_trade":{"total":5117.34,"cash":{"opening_balance":5137.34},
            "margin_used":{"total":100.0,"mtf":0.0}},"pledge_available_to_trade":{"total":261.69,
            "margin_from_pledge":{"total":263.49,"equity":263.49},"margin_used":{"total":1.8}}},
            "unavailable_to_trade":{}}})");
        const auto funds = broker.get_funds(creds_).data.value();
        QCOMPARE(funds.available_balance, 5379.03);
        QCOMPARE(funds.used_margin, 101.8);
        QCOMPARE(funds.collateral, 263.49);
        server.answer("/v3/user/get-funds-and-margin",
                      refusal("UDAPI100072", "The Funds service is accessible from 5:30 AM to 12:00 AM"), 423);
        QCOMPARE(broker.get_funds(creds_).error,
                 "The Funds service is accessible from 5:30 AM to 12:00 AM (UDAPI100072)");
    }

    void quotes_prices_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v3/market-quote/quotes", R"({"status":"success","data":{"NSE_EQ:NHPC":{"ohlc":{"open":76.1,
            "high":77.25,"low":75.95,"close":76.59,"volume":24123697,"ts":1757000100000},"depth":{"buy":[
            {"quantity":6917,"price":76.55,"orders":20},{"quantity":0,"price":0,"orders":0}],"sell":[
            {"quantity":12,"price":76.6,"orders":3}]},"timestamp":"2026-09-04T15:22:31.099+05:30",
            "instrument_token":"NSE_EQ|INE848E01016","symbol":"NHPC","last_price":76.58999633789062,"volume":24123697,
            "oi":0,"net_change":0.79,"last_trade_time":"1757000551130","prev_close_price":78.0},
            "NSE_INDEX:Nifty 50":{"instrument_token":"NSE_INDEX|Nifty 50","last_price":25000,"prev_close_price":24900},
            "NSE_FO:X":{"instrument_token":"NSE_FO|52618","last_price":2,"prev_close_price":1,"oi":150,
            "previous_oi":100}}})");
        UpstoxBroker broker;
        const auto quotes =
            broker.get_quotes(creds_, {"NSE:NHPC", "NIFTY", "NOSUCH", "NHPC", "BANKNIFTY26OCT2338000PE"}).data.value();
        QCOMPARE(server.sent.size(), 1);
        QVERIFY(server.sent.first().url.endsWith(
            "?instrument_key=NSE_EQ%7CINE848E01016,NSE_INDEX%7CNifty%2050,NSE_FO%7C52618"));
        QCOMPARE(quotes.size(), 4);
        const BrokerQuote& nhpc = quotes.at(0);
        QCOMPARE(nhpc.symbol, "NSE:NHPC");
        QCOMPARE(nhpc.ltp, 76.59);
        QCOMPARE(nhpc.close, 78.0);
        QCOMPARE(qRound(nhpc.change * 100), -141); // a fall is a fall
        QVERIFY(nhpc.change_pct < -1.8 && nhpc.change_pct > -1.81);
        QCOMPARE(nhpc.high, 77.25);
        QCOMPARE(nhpc.bid, 76.55);
        QCOMPARE(nhpc.ask_size, 12.0);
        QCOMPARE(nhpc.timestamp, 1757000551130);
        QCOMPARE(quotes.at(1).ltp, 25000.0);
        QCOMPARE(quotes.at(2).symbol, "NHPC");
        QCOMPARE(quotes.at(3).oi_change_pct, 50.0);

        const auto depth = broker.get_market_depth(creds_, "NHPC", "NSE").data.value();
        QCOMPARE(depth.bids.size(), 1);
        QCOMPARE(depth.bids.first().orders, 20);
        QCOMPARE(depth.asks.first().price, 76.6);
        QVERIFY(broker.get_market_depth(creds_, "SBIN", "BSE").error.contains("no prices of SBIN"));
        server.answer("/v3/market-quote/quotes", refusal("UDAPI100050", "Invalid token"), 401);
        QVERIFY(broker.get_quotes(creds_, {"NHPC"}).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void reads_the_option_chain() {
        FakeBrokerServer server;
        list_instruments();
        const QString strike = R"({"expiry":"2025-02-13","strike_price":%1,"underlying_key":"NSE_INDEX|Nifty 50",
            "underlying_spot_price":21110.2,"call_options":{"instrument_key":"NSE_FO|51059","market_data":{"ltp":140.5,
            "volume":100,"oi":750,"close_price":150,"bid_price":140,"bid_qty":1125,"ask_price":141,"ask_qty":75,
            "prev_oi":1500}},"put_options":{"instrument_key":"NSE_FO|51060","market_data":{"ltp":0.3}}})";
        QStringList strikes;
        for (const char* at : {"20900", "21000", "21100", "21200", "21300"})
            strikes << strike.arg(at);
        const QString chain = R"({"status":"success","data":[%1]})";
        server.answer("/v2/option/chain", chain.arg(strikes.join(',')).toUtf8());
        UpstoxBroker broker;
        const auto three = broker.get_option_chain(creds_, "NIFTY", "NFO", "13-FEB-25", 3);
        QVERIFY2(three.success, qPrintable(three.error));
        QVERIFY(server.sent.last().url.endsWith("?instrument_key=NSE_INDEX%7CNifty%2050&expiry_date=2025-02-13"));
        QCOMPARE(three.data->size(), 3); // around the index
        QCOMPARE(three.data->first().strike_price, 21000.0);
        const OptionChainEntry& middle = three.data->at(1);
        QCOMPARE(middle.ce_symbol, "NIFTY13FEB2521100CE"); // by its number: one can trade it
        QCOMPARE(middle.pe_symbol, "NIFTY13FEB2521100PE");
        QCOMPARE(middle.ce_quote.ltp, 140.5);
        QCOMPARE(middle.ce_quote.close, 150.0);
        QCOMPARE(middle.ce_quote.oi_change_pct, -50.0);
        QCOMPARE(middle.ce_quote.bid_size, 1125.0);

        // Without a date the next one, and that of the month where there is none every week.
        QVERIFY(broker.get_option_chain(creds_, "NIFTY", {}, {}).success);
        QCOMPARE(server.sent.last().query("expiry_date"), "current_week");
        server.answer("current_week", R"({"status":"success","data":[]})");
        QCOMPARE(broker.get_option_chain(creds_, "SBIN", "NSE", {}).data.value().size(), 5);
        QCOMPARE(server.sent.last().query("instrument_key"), "NSE_EQ|INE062A01020");
        QCOMPARE(server.sent.last().query("expiry_date"), "current_month");

        const qsizetype before = server.sent.size();
        QVERIFY(broker.get_option_chain(creds_, "NOSUCH", "NFO", {}).error.contains("NOSUCH"));
        QVERIFY(broker.get_option_chain(creds_, "NIFTY13FEB2521100CE", "NFO", {}).error.contains("contract"));
        QVERIFY(broker.get_option_chain(creds_, "CRUDEOIL", "MCX", {}).error.contains("indices and shares only"));
        QCOMPARE(server.sent.size(), before);
        server.answer("/v2/option/chain", R"({"status":"success","data":[]})");
        QVERIFY(broker.get_option_chain(creds_, "NIFTY", "NFO", "2025-02-14").error.contains("2025-02-14"));
    }

    void reads_price_history() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v3/historical-candle/", candles({"2026-12-23 09:15", "2026-12-24 09:15"}, 101));
        UpstoxBroker broker;
        const auto history = [&](const char* symbol, const char* size, const char* from = "2026-12-23",
                                 const char* to = "2026-12-24") {
            return broker.get_history(creds_, symbol, size, from, to);
        };
        const auto five = history("NSE:NIFTY", "5m");
        QVERIFY2(five.success, qPrintable(five.error));
        QCOMPARE(five.data->size(), 2);
        QCOMPARE(five.data->first().timestamp, seconds("2026-12-23 09:15") * 1000); // oldest first
        QCOMPARE(five.data->first().close, 101.0);
        QCOMPARE(five.data->first().oi, 500.0);
        QVERIFY(server.sent.last().url.endsWith(
            "/v3/historical-candle/NSE_INDEX%7CNifty%2050/minutes/5/2026-12-24/2026-12-23"));
        QVERIFY(history("SBIN", "1h").success);
        QVERIFY(server.sent.last().url.contains("/NSE_EQ%7CINE062A01020/hours/1/"));
        QVERIFY(history("SBIN", "240").success);
        QVERIFY(server.sent.last().url.contains("/hours/4/"));
        QVERIFY(history("NFO:BANKNIFTY26OCT2338000PE", "D").success);
        QVERIFY(server.sent.last().url.contains("/NSE_FO%7C52618/days/1/"));
        QCOMPARE(history("SBIN", "W").data.value().size(), 1); // one week, made of its days
        QCOMPARE(history("SBIN", "7x").error, "Upstox has no \"7x\" bars.");

        // A month of minutes at a time, and none from before 2022.
        server.sent.clear();
        QVERIFY(history("SBIN", "1", "2021-12-20", "2022-02-20").success);
        QCOMPARE(server.sent.size(), 3);
        QVERIFY(server.sent.at(0).url.endsWith("/minutes/1/2022-01-16/2022-01-01"));
        QVERIFY(server.sent.at(1).url.endsWith("/minutes/1/2022-02-13/2022-01-17"));
        server.answer("/v3/historical-candle/", refusal("UDAPI100011", "Invalid Instrument key"), 400);
        QCOMPARE(history("SBIN", "5").error, "Invalid Instrument key (UDAPI100011)");
    }

    void adds_the_day_that_is_still_running() {
        FakeBrokerServer server;
        list_instruments();
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const QString yesterday = today.addDays(-1).toString(Qt::ISODate), now = today.toString(Qt::ISODate);
        server.answer("/v3/historical-candle/", candles({yesterday + " 00:00"}, 101));
        server.answer("/v3/historical-candle/intraday/", candles({now + " 00:00"}, 104));
        UpstoxBroker broker;
        const auto days = broker.get_history(creds_, "SBIN", "D", yesterday, now).data.value();
        QCOMPARE(days.size(), 2);
        QCOMPARE(days.last().close, 104.0);
        QVERIFY(server.sent.last().url.endsWith("/intraday/NSE_EQ%7CINE062A01020/days/1"));
        // On a day without trading, the running day's address still has the last one.
        server.answer("/v3/historical-candle/intraday/", candles({yesterday + " 09:15"}, 103));
        QVERIFY(broker.get_history(creds_, "SBIN", "5", now, now).data.value().isEmpty());
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v2/charges/margin", R"({"status":"success","data":{"margins":[{"span_margin":57501.5,
            "exposure_margin":12320.55,"equity_margin":0,"net_buy_premium":0,"additional_margin":0,
            "total_margin":69822.05,"tender_margin":0},{"equity_margin":33.6,"total_margin":33.6}],
            "required_margin":69855.65,"final_margin":60000}})");
        UpstoxBroker broker;
        const auto put = order("BANKNIFTY26OCT2338000PE", "NFO", OrderType::Limit, ProductType::Margin, 15, 2.65);
        const auto shares = order("SBIN", "NSE", OrderType::Market, ProductType::Intraday, 1);
        const auto basket = broker.get_basket_margins(creds_, {put, shares}).data.value();
        QCOMPARE(basket.initial_margin, 69855.65);
        QCOMPARE(basket.final_margin, 60000.0);
        QCOMPARE(basket.orders.size(), 2);
        QCOMPARE(basket.orders.first().elm, 12320.55);
        const QJsonArray legs = server.sent.last().json().value("instruments").toArray();
        QCOMPARE(legs.at(0).toObject(), (QJsonObject{{"instrument_key", "NSE_FO|52618"},
                                                     {"quantity", 15},
                                                     {"transaction_type", "BUY"},
                                                     {"product", "D"},
                                                     {"price", 2.65}}));
        QVERIFY(!legs.at(1).toObject().contains("price"));
        QCOMPARE(broker.get_order_margins(creds_, put).data.value().total, 60000.0);
        QVERIFY(!broker.get_order_margins(creds_, order("NOSUCH", "NSE", OrderType::Limit, ProductType::Delivery, 1, 1))
                     .success);
    }

    void keeps_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/v3/order/gtt/place", R"({"status":"success","data":{"gtt_order_ids":["GTT-CU25280200021013"]},
            "metadata":{"latency":88}})");
        UpstoxBroker broker;
        QVERIFY(broker.profile().trigger_orders && broker.profile().trigger_orders_intraday);
        QVERIFY(!broker.profile().trigger_orders_oco);

        // A stop below shares at 800 with the limit that the terminal gives it, half a percent beyond.
        GttOrder stop;
        stop.symbol = "SBIN";
        stop.exchange = "NSE";
        stop.last_price = 800;
        stop.triggers = {{.trigger_price = 780, .limit_price = 776.1, .quantity = 4, .side = OrderSide::Sell}};
        const auto placed = broker.gtt_place(creds_, stop);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "GTT-CU25280200021013");
        QCOMPARE(server.sent.last().json(),
                 (QJsonObject{{"type", "SINGLE"},
                              {"quantity", 4},
                              {"product", "D"},
                              {"instrument_token", "NSE_EQ|INE062A01020"},
                              {"transaction_type", "SELL"},
                              {"rules", QJsonArray{QJsonObject{{"strategy", "ENTRY"},
                                                               {"trigger_type", "BELOW"},
                                                               {"trigger_price", 780},
                                                               {"market_protection", -1}}}}}));
        const auto rule = [&] { return server.sent.last().json().value("rules").toArray().at(0).toObject(); };
        stop.triggers = {{.trigger_price = 820,
                          .limit_price = 841,
                          .quantity = 4,
                          .side = OrderSide::Buy,
                          .product = ProductType::Intraday}};
        QVERIFY(broker.gtt_place(creds_, stop).success);
        QCOMPARE(rule().value("trigger_type").toString(), "ABOVE");
        QCOMPARE(rule().value("market_protection").toInt(), 2); // never beyond the limit
        QCOMPARE(server.sent.last().json().value("product").toString(), "I");
        // Without a last price it asks for one first.
        server.answer("/v3/market-quote/quotes", R"({"status":"success","data":{"NSE_EQ:SBIN":{
            "instrument_token":"NSE_EQ|INE062A01020","last_price":830}}})");
        stop.last_price = 0;
        QVERIFY(broker.gtt_place(creds_, stop).success);
        QCOMPARE(rule().value("trigger_type").toString(), "BELOW");

        // A limit it cannot keep, or a pair, is not sent.
        const qsizetype before = server.sent.size();
        GttOrder target = stop;
        target.last_price = 800;
        target.triggers = {{.trigger_price = 850, .limit_price = 850, .quantity = 4, .side = OrderSide::Sell}};
        QVERIFY(broker.gtt_place(creds_, target).error.contains("no limit price"));
        GttOrder pair = target;
        pair.type = GttOrderType::OCO;
        pair.triggers.append(pair.triggers.first());
        QVERIFY(broker.gtt_place(creds_, pair).error.contains("open the position first"));
        QCOMPARE(server.sent.size(), before);

        const QByteArray mine = R"({"type":"SINGLE","exchange":"NSE_EQ","quantity":4,"product":"D","rules":[
            {"strategy":"ENTRY","status":"SCHEDULED","message":null,"trigger_type":"BELOW","trigger_price":780,
             "transaction_type":"SELL","order_id":null}],"trading_symbol":"SBIN",
             "instrument_token":"NSE_EQ|INE062A01020","gtt_order_id":"GTT-1","expires_at":1781029799000000,
             "created_at":1749466010000000})";
        server.answer("/v3/order/gtt", R"({"status":"success","data":[)" + mine + R"(,
            {"type":"MULTIPLE","exchange":"NSE_FO","quantity":15,"product":"D","rules":[
             {"strategy":"ENTRY","status":"COMPLETED","trigger_price":2,"transaction_type":"BUY"},
             {"strategy":"TARGET","status":"SCHEDULED","trigger_price":3,"transaction_type":"SELL"},
             {"strategy":"STOPLOSS","status":"SCHEDULED","trigger_price":1,"transaction_type":"SELL"}],
             "instrument_token":"NSE_FO|52618","gtt_order_id":"GTT-2"},
            {"type":"MULTIPLE","exchange":"NSE_EQ","quantity":1,"product":"I","rules":[
             {"strategy":"ENTRY","status":"FAILED","trigger_price":7.7,"transaction_type":"BUY"},
             {"strategy":"STOPLOSS","status":"CANCELLED","trigger_price":7.6,"transaction_type":"SELL"}],
             "instrument_token":"NSE_EQ|INE848E01016","gtt_order_id":"GTT-3"}]})");
        const auto list = broker.gtt_list(creds_).data.value();
        QCOMPARE(list.size(), 3);
        QCOMPARE(list.at(0).gtt_id, "GTT-1");
        QCOMPARE(list.at(0).symbol, "SBIN");
        QCOMPARE(list.at(0).status, "active");
        QCOMPARE(list.at(0).type, GttOrderType::Single);
        QCOMPARE(list.at(0).created_at, "2025-06-09T16:16:50+05:30");
        QCOMPARE(list.at(0).triggers.first().side, OrderSide::Sell);
        QCOMPARE(list.at(0).triggers.first().trigger_price, 780.0);
        QCOMPARE(list.at(1).type, GttOrderType::OCO);
        QCOMPARE(list.at(1).triggers.first().trigger_price, 1.0); // the stop first
        QCOMPARE(list.at(1).triggers.first().product, ProductType::Margin);
        QCOMPARE(list.at(2).status, "rejected");
        QCOMPARE(list.at(2).triggers.size(), 1);

        server.answer("gtt_order_id=GTT-1", R"({"status":"success","data":[)" + mine + "]}");
        server.answer("/v3/order/gtt/modify", R"({"status":"success","data":{"gtt_order_ids":["GTT-1"]}})");
        stop.last_price = 800;
        stop.triggers = {{.trigger_price = 790, .limit_price = 786.05, .quantity = 3, .side = OrderSide::Sell}};
        const auto moved = broker.gtt_modify(creds_, "GTT-1", stop);
        QVERIFY2(moved.success, qPrintable(moved.error));
        QCOMPARE(moved.data->gtt_id, "GTT-1");
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"type", "SINGLE"},
                                                         {"gtt_order_id", "GTT-1"},
                                                         {"quantity", 3},
                                                         {"rules", QJsonArray{QJsonObject{{"strategy", "ENTRY"},
                                                                                          {"trigger_type", "BELOW"},
                                                                                          {"trigger_price", 790}}}}}));
        stop.triggers[0].limit_price = 760; // further than it was placed with
        QVERIFY(broker.gtt_modify(creds_, "GTT-1", stop).error.contains("place a new one"));
        stop.triggers[0].limit_price = 0;
        stop.triggers[0].side = OrderSide::Buy;
        QVERIFY(broker.gtt_modify(creds_, "GTT-1", stop).error.contains("nothing else"));
        server.answer("gtt_order_id=GTT-9", R"({"status":"success","data":[]})");
        QVERIFY(broker.gtt_modify(creds_, "GTT-9", stop).error.contains("GTT-9"));
        QVERIFY(broker.gtt_get(creds_, "GTT-9").error.contains("any more"));

        server.answer("/v3/order/gtt/cancel", R"({"status":"success","data":{"gtt_order_ids":["GTT-1"]}})");
        QVERIFY(broker.gtt_cancel(creds_, "GTT-1").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().json().value("gtt_order_id").toString(), "GTT-1");
    }
};

QTEST_GUILESS_MAIN(TstBrokerUpstox)
#include "tst_broker_upstox.moc"

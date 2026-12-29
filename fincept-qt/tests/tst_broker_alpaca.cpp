// The Alpaca adapter against answers from Alpaca's API reference (docs.alpaca.markets/us/reference).

#include "BrokerScript.h"
#include "trading/brokers/alpaca/AlpacaBroker.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

using namespace fincept::trading;

namespace {

const char* const kFreePlan = R"({"message":"subscription does not permit querying recent SIP data"})";
const char* const kPlaced = R"({"id":"new-order","status":"accepted"})";

// A key of its own for every test: the adapter remembers some things by key.
BrokerCredentials keys(const QString& name, const QString& extra = R"({"environment":"paper"})") {
    BrokerCredentials creds;
    creds.broker_id = "alpaca";
    creds.api_key = "PK" + name;
    creds.api_secret = "SECRET";
    creds.access_token = "SECRET";
    creds.additional_data = extra;
    return creds;
}

UnifiedOrder ticket(const QString& symbol, OrderType type, double quantity, double price = 0, double stop = 0) {
    UnifiedOrder order;
    order.symbol = symbol;
    order.order_type = type;
    order.quantity = quantity;
    order.price = price;
    order.stop_price = stop;
    order.client_order_id = "finabc";
    return order;
}

BrokerPosition held(const QString& symbol, double quantity) {
    BrokerPosition position;
    position.symbol = symbol;
    position.quantity = quantity;
    return position;
}

QString utc(const QDateTime& time) {
    return time.toUTC().toString(Qt::ISODateWithMs);
}

qint64 ms(const char* time) {
    return QDateTime::fromString(QString::fromLatin1(time), Qt::ISODate).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerAlpaca : public QObject {
    Q_OBJECT

    AlpacaBroker broker_;

    // The order as Alpaca gets it.
    QJsonObject sent_form(const UnifiedOrder& order) {
        BrokerScript alpaca;
        alpaca.on("POST /v2/orders", kPlaced);
        const auto placed = broker_.place_order(keys("FORM"), order);
        if (!placed.success || placed.order_id != "new-order" || alpaca.sent.size() != 1)
            return {{"refused", placed.error}};
        return alpaca.sent.first().json();
    }

    QString refusal(const UnifiedOrder& order) {
        BrokerScript alpaca;
        const auto placed = broker_.place_order(keys("FORM"), order);
        return placed.success || !alpaca.sent.isEmpty() ? QString() : placed.error;
    }

  private slots:
    // ── Session ──

    void sign_in_asks_the_host_the_key_belongs_to() {
        BrokerScript alpaca;
        alpaca.on("GET https://paper-api.alpaca.markets/v2/account", R"({"account_number":"PA1","equity":"1"})");
        alpaca.on("GET https://api.alpaca.markets/v2/account", R"({"account_number":"L1","equity":"1"})");
        auto session = broker_.exchange_token(" PKONE ", "SECRET", "live");
        QVERIFY(session.success);
        QCOMPARE(session.user_id, "PA1");
        QCOMPARE(session.access_token, "SECRET");
        QCOMPARE(QJsonDocument::fromJson(session.additional_data.toUtf8()).object().value("environment").toString(),
                 "paper");
        QCOMPARE(alpaca.sent.size(), 1);
        QCOMPARE(alpaca.sent.first().headers.value("APCA-API-KEY-ID"), "PKONE");

        session = broker_.exchange_token("AKTWO", "SECRET", "paper");
        QCOMPARE(session.user_id, "L1");
        QCOMPARE(QJsonDocument::fromJson(session.additional_data.toUtf8()).object().value("environment").toString(),
                 "live");
        session = broker_.exchange_token("OTHER", "SECRET", "live");
        QCOMPARE(session.user_id, "L1");
    }

    void a_refused_sign_in_says_why() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/account", R"({"code":40110000,"message":"request is not authorized"})", 401);
        auto session = broker_.exchange_token("PKBAD", "SECRET", "paper");
        QVERIFY(!session.success);
        QVERIFY(session.error.contains("request is not authorized"));
        QVERIFY(!session.error.contains("TOKEN_EXPIRED"));
        QCOMPARE(alpaca.sent.size(), 1); // a paper key is never tried on the live host

        BrokerScript offline;
        offline.on("GET /v2/account", "", 0);
        session = broker_.exchange_token("UNKNOWN", "SECRET", "paper");
        QVERIFY(session.error.startsWith("Alpaca could not be reached"));
        QCOMPARE(offline.sent.size(), 1);
    }

    void orders_go_to_the_host_of_the_keys() {
        const auto host = [this](const QString& key, const QString& extra) {
            BrokerScript alpaca;
            alpaca.on("GET /v2/account", R"({"equity":"1"})");
            BrokerCredentials creds = keys("", extra);
            creds.api_key = key;
            broker_.get_funds(creds);
            return QUrl(alpaca.sent.first().url).host();
        };
        const QString live = "api.alpaca.markets";
        const QString paper = "paper-api.alpaca.markets";
        QCOMPARE(host("AK1", R"({"environment":"live"})"), live);
        QCOMPARE(host("AK1", "live"), live); // stored by older versions
        QCOMPARE(host("AK1", "{}"), live);   // … which also lost it
        QCOMPARE(host("PK1", "{}"), paper);
        QCOMPARE(host("PK1", "live"), paper);
        QCOMPARE(host("X1", ""), paper);

        const auto is_paper = [this](const QString& key, const QString& extra) {
            BrokerCredentials creds = keys("", extra);
            creds.api_key = key;
            return broker_.is_paper_environment(creds);
        };
        QVERIFY(is_paper("PK1", R"({"environment":"paper"})"));
        QVERIFY(is_paper("PK1", ""));
        QVERIFY(is_paper("X1", "paper"));
        QVERIFY(!is_paper("X1", ""));
        QVERIFY(!is_paper("PK1", R"({"environment":"live"})"));
        QVERIFY(!is_paper("AK1", R"({"environment":"paper"})"));
        QVERIFY(!is_paper("", "paper"));
    }

    void only_refused_keys_end_the_session() {
        const auto error = [this](const char* body, int status) {
            BrokerScript alpaca;
            alpaca.on("GET /v2/account", body, status);
            return broker_.get_funds(keys("ERR")).error;
        };
        QVERIFY(error(R"({"code":40110000,"message":"request is not authorized"})", 403).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error(R"({"message":"forbidden."})", 403).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error("<html>401 Authorization Required</html>", 401).startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(error(R"({"code":40310000,"message":"account is not authorized to trade"})", 403),
                 "account is not authorized to trade");
        QCOMPARE(error(kFreePlan, 403), "subscription does not permit querying recent SIP data");
        QVERIFY(!error(R"([])", 200).isEmpty()); // no account in the answer
    }

    // ── Orders ──

    void market_and_limit_orders() {
        QJsonObject form = sent_form(ticket("NASDAQ:aapl", OrderType::Market, 1000000, 190.5));
        QCOMPARE(form.value("symbol").toString(), "AAPL");
        QCOMPARE(form.value("qty").toString(), "1000000");
        QCOMPARE(form.value("side").toString(), "buy");
        QCOMPARE(form.value("type").toString(), "market");
        QCOMPARE(form.value("time_in_force").toString(), "day");
        QCOMPARE(form.value("client_order_id").toString(), "finabc");
        QVERIFY(!form.contains("limit_price")); // a market order's price is only what was seen
        QVERIFY(!form.contains("extended_hours"));
        QVERIFY(!form.contains("order_class"));

        UnifiedOrder sell = ticket("BRK-B", OrderType::Limit, 3, 412.345);
        sell.side = OrderSide::Sell;
        form = sent_form(sell);
        QCOMPARE(form.value("symbol").toString(), "BRK.B");
        QCOMPARE(form.value("side").toString(), "sell");
        QCOMPARE(form.value("limit_price").toString(), "412.35");
        QCOMPARE(form.value("time_in_force").toString(), "day");
        QCOMPARE(sent_form(ticket("SNDL", OrderType::Limit, 1, 0.12345)).value("limit_price").toString(), "0.1235");
    }

    void the_validity_decides_how_long_an_order_works() {
        const auto tif = [this](const QString& validity, ProductType product, OrderType type = OrderType::Limit) {
            UnifiedOrder order = ticket("AAPL", type, 1, 100, type == OrderType::StopLoss ? 90 : 0);
            order.validity = validity;
            order.product_type = product;
            return sent_form(order).value("time_in_force").toString();
        };
        const QStringList offered = broker_.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "GTC", "IOC", "OPG", "CLS"}));
        for (const QString& validity : offered) {
            for (const ProductType product : {ProductType::Intraday, ProductType::Delivery, ProductType::Margin})
                QCOMPARE(tif(validity, product), validity.toLower()); // the product has no say in it
            QCOMPARE(tif(validity, ProductType::Margin, OrderType::Market), validity.toLower());
        }
        QCOMPARE(tif("", ProductType::Margin), "day");
        QCOMPARE(tif("FOK", ProductType::Margin), "fok");
        QCOMPARE(tif("GTC", ProductType::Margin, OrderType::StopLoss), "gtc");

        UnifiedOrder order = ticket("AAPL", OrderType::StopLoss, 1, 0, 90);
        order.validity = "IOC";
        QVERIFY(refusal(order).contains("DAY or GTC"));
        order.validity = "GTD";
        QVERIFY(refusal(order).contains("GTD"));
    }

    void stop_orders_carry_their_trigger() {
        UnifiedOrder stop = ticket("AAPL", OrderType::StopLoss, 5, 0, 180.129);
        stop.side = OrderSide::Sell;
        QJsonObject form = sent_form(stop);
        QCOMPARE(form.value("type").toString(), "stop");
        QCOMPARE(form.value("stop_price").toString(), "180.13");
        QVERIFY(!form.contains("limit_price"));

        form = sent_form(ticket("AAPL", OrderType::StopLossLimit, 5, 201.5, 200));
        QCOMPARE(form.value("type").toString(), "stop_limit");
        QCOMPARE(form.value("stop_price").toString(), "200");
        QCOMPARE(form.value("limit_price").toString(), "201.5");

        QVERIFY(refusal(ticket("AAPL", OrderType::StopLoss, 5)).contains("trigger price"));
        QVERIFY(refusal(ticket("AAPL", OrderType::Limit, 5)).contains("limit price"));
        QVERIFY(refusal(ticket("AAPL", OrderType::Market, 0)).contains("quantity"));
    }

    void fractions_only_for_the_day() {
        UnifiedOrder order = ticket("AAPL", OrderType::Market, 0.5);
        order.validity = "GTC";
        QJsonObject form = sent_form(order);
        QCOMPARE(form.value("qty").toString(), "0.5");
        QCOMPARE(form.value("time_in_force").toString(), "day");
        order = ticket("AAPL", OrderType::Limit, 0.123456789, 100);
        QCOMPARE(sent_form(order).value("qty").toString(), "0.123456789");
        order.validity = "GTC";
        QVERIFY(refusal(order).contains("fraction of a share"));
    }

    void coins() {
        QJsonObject form = sent_form(ticket("BTC/USD", OrderType::Market, 0.0001));
        QCOMPARE(form.value("symbol").toString(), "BTC/USD");
        QCOMPARE(form.value("time_in_force").toString(), "gtc");
        QCOMPARE(form.value("qty").toString(), "0.0001");
        UnifiedOrder order = ticket("eth-usd", OrderType::Limit, 0.02, 2100.1234);
        QVERIFY(refusal(order).contains("GTC"));
        order.validity = "GTC";
        form = sent_form(order);
        QCOMPARE(form.value("symbol").toString(), "ETH/USD");
        QCOMPARE(form.value("limit_price").toString(), "2100.1234");
        order.validity = "IOC";
        QCOMPARE(sent_form(order).value("time_in_force").toString(), "ioc");
        order = ticket("BTC/USD", OrderType::StopLoss, 1, 0, 40000);
        order.validity = "GTC";
        QVERIFY(refusal(order).contains("stop-limit"));
    }

    void options() {
        UnifiedOrder order = ticket("AAPL  250620C00100000", OrderType::Limit, 2, 0.755);
        QJsonObject form = sent_form(order);
        QCOMPARE(form.value("symbol").toString(), "AAPL250620C00100000");
        QCOMPARE(form.value("limit_price").toString(), "0.76"); // cents, also below a dollar
        order.validity = "IOC";
        QVERIFY(refusal(order).contains("DAY or GTC"));
        order.validity = "DAY";
        order.quantity = 1.5;
        QVERIFY(refusal(order).contains("whole"));
    }

    void extended_hours_take_limit_orders() {
        QVERIFY(broker_.profile().after_market_orders);
        UnifiedOrder order = ticket("AAPL", OrderType::Limit, 1, 190);
        order.amo = true;
        QJsonObject form = sent_form(order);
        QCOMPARE(form.value("extended_hours").toBool(), true);
        QCOMPARE(form.value("time_in_force").toString(), "day");
        order.validity = "GTC";
        QCOMPARE(sent_form(order).value("time_in_force").toString(), "gtc");
        order.validity = "OPG";
        QVERIFY(refusal(order).contains("DAY or GTC"));
        order.validity = "DAY";
        order.stop_loss = 180;
        QVERIFY(refusal(order).contains("extended hours"));
        for (const OrderType type : {OrderType::Market, OrderType::StopLoss, OrderType::StopLossLimit}) {
            order = ticket("AAPL", type, 1, 190, 185);
            order.amo = true;
            QVERIFY(refusal(order).contains("limit orders"));
        }

        UnifiedOrder option = ticket("AAPL261113C00250000", OrderType::Limit, 1, 1.25);
        option.amo = true;
        QCOMPARE(sent_form(option).value("extended_hours").toBool(), true);
        option.validity = "GTC";
        QVERIFY(refusal(option).contains("only with the validity DAY"));

        UnifiedOrder coin = ticket("BTC/USD", OrderType::Market, 0.1); // never closes
        coin.amo = true;
        form = sent_form(coin);
        QCOMPARE(form.value("type").toString(), "market");
        QVERIFY(!form.contains("extended_hours"));
    }

    void stop_loss_and_target_go_with_the_entry() {
        UnifiedOrder order = ticket("AAPL", OrderType::Limit, 10, 150);
        order.stop_loss = 140;
        order.take_profit = 170;
        BrokerScript alpaca;
        alpaca.on("POST /v2/orders", kPlaced);
        auto placed = broker_.place_order(keys("EXITS"), order);
        QVERIFY(placed.success);
        QVERIFY(placed.note.contains("GTC")); // the exits of a day order end with the day
        QJsonObject form = alpaca.sent.last().json();
        QCOMPARE(form.value("order_class").toString(), "bracket");
        QCOMPARE(form.value("take_profit").toObject().value("limit_price").toString(), "170");
        QCOMPARE(form.value("stop_loss").toObject().value("stop_price").toString(), "140");
        QVERIFY(!form.value("stop_loss").toObject().contains("limit_price"));

        order.order_type = OrderType::Market; // fills at once, so only the exits are left to last
        placed = broker_.place_order(keys("EXITS"), order);
        QVERIFY(placed.note.isEmpty());
        QCOMPARE(alpaca.sent.last().json().value("time_in_force").toString(), "gtc");

        order.order_type = OrderType::Limit;
        order.validity = "GTC";
        order.take_profit = 0;
        placed = broker_.place_order(keys("EXITS"), order);
        QVERIFY(placed.note.isEmpty());
        form = alpaca.sent.last().json();
        QCOMPARE(form.value("order_class").toString(), "oto");
        QVERIFY(!form.contains("take_profit"));

        const auto why_not = [this](OrderSide side, double limit, double stop, double target) {
            UnifiedOrder o = ticket("AAPL", limit > 0 ? OrderType::Limit : OrderType::Market, 10, limit);
            o.side = side;
            o.stop_loss = stop;
            o.take_profit = target;
            return refusal(o);
        };
        QVERIFY(why_not(OrderSide::Buy, 0, 170, 140).contains("above"));
        QVERIFY(why_not(OrderSide::Sell, 0, 140, 170).contains("below"));
        QVERIFY(why_not(OrderSide::Buy, 150, 150, 0).contains("cent below"));
        QVERIFY(why_not(OrderSide::Sell, 150, 150.005, 0).contains("cent above"));
        QVERIFY(why_not(OrderSide::Buy, 150, 0, 150).contains("above its limit"));
        QVERIFY(why_not(OrderSide::Sell, 150, 160, 151).contains("below its limit"));

        for (const auto& [symbol, quantity] :
             {std::pair<const char*, double>{"BTC/USD", 1}, {"AAPL250620C00100000", 1}, {"AAPL", 0.5}}) {
            UnifiedOrder o = ticket(symbol, OrderType::Market, quantity);
            o.stop_loss = 1;
            QVERIFY2(refusal(o).contains("stop-loss"), symbol);
        }
        UnifiedOrder at_once = ticket("AAPL", OrderType::Limit, 1, 150);
        at_once.stop_loss = 140;
        at_once.validity = "IOC";
        QVERIFY(refusal(at_once).contains("DAY or GTC"));
        UnifiedOrder bare = ticket("AAPL", OrderType::Market, 1);
        bare.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(bare).contains("bracket"));
    }

    void an_unanswered_order_is_looked_up() {
        const UnifiedOrder order = ticket("AAPL", OrderType::Market, 1);
        {
            BrokerScript alpaca;
            alpaca.on("POST /v2/orders", "", 0);
            alpaca.on("GET /v2/orders:by_client_order_id", R"({"id":"it-stands"})");
            const auto placed = broker_.place_order(keys("LOST"), order);
            QVERIFY(placed.success);
            QCOMPARE(placed.order_id, "it-stands");
            QCOMPARE(alpaca.sent.last().query("client_order_id"), "finabc");
        }
        {
            BrokerScript alpaca;
            alpaca.on("POST /v2/orders", "", 0);
            alpaca.on("GET /v2/orders:by_client_order_id", R"({"code":40410000,"message":"order not found"})", 404);
            const auto placed = broker_.place_order(keys("LOST"), order);
            QVERIFY(!placed.success);
            QVERIFY(placed.error.contains("outcome unknown")); // it may still arrive
        }
        {
            BrokerScript alpaca; // the second try of the same order
            alpaca.on("POST /v2/orders", R"({"code":40010001,"message":"client_order_id must be unique"})", 422);
            alpaca.on("GET /v2/orders:by_client_order_id", R"({"id":"first-try"})");
            QCOMPARE(broker_.place_order(keys("LOST"), order).order_id, "first-try");
        }
        {
            BrokerScript alpaca;
            alpaca.on("POST /v2/orders", R"({"code":40310000,"message":"insufficient buying power"})", 403);
            const auto placed = broker_.place_order(keys("LOST"), order);
            QCOMPARE(placed.error, "insufficient buying power");
            QCOMPARE(alpaca.sent.size(), 1);
        }
        {
            BrokerScript alpaca;
            alpaca.on("POST /v2/orders", "{}");
            QVERIFY(broker_.place_order(keys("LOST"), order).error.contains("outcome unknown"));
        }
    }

    void a_change_is_a_new_order() {
        OrderChange change;
        change.now.order_id = "old";
        change.now.symbol = "AAPL";
        change.now.order_type = "limit";
        change.now.quantity = 10;
        change.now.price = 150;
        change.type = OrderType::Limit;
        change.quantity = 10;
        change.price = 155.5;
        {
            BrokerScript alpaca;
            alpaca.on("PATCH /v2/orders/old", R"({"id":"new","status":"new"})");
            const auto changed = broker_.change_order(keys("CHANGE"), change);
            QVERIFY(changed.success);
            QCOMPARE(changed.order_id, "new");
            QCOMPARE(alpaca.sent.first().json(), (QJsonObject{{"limit_price", "155.5"}}));
            change.quantity = 12;
            broker_.change_order(keys("CHANGE"), change);
            QCOMPARE(alpaca.sent.last().json().value("qty").toString(), "12");
        }
        BrokerScript alpaca; // none of these may reach it
        change.type = OrderType::Market;
        QVERIFY(broker_.change_order(keys("CHANGE"), change).error.contains("type"));
        change.type = OrderType::Limit;
        change.quantity = 10.5;
        QVERIFY(broker_.change_order(keys("CHANGE"), change).error.contains("fraction"));
        change.quantity = 10;
        change.price = 0;
        QVERIFY(!broker_.change_order(keys("CHANGE"), change).success);
        change.price = 150;
        const auto same = broker_.change_order(keys("CHANGE"), change);
        QVERIFY(same.success && !same.note.isEmpty());
        QCOMPARE(same.order_id, "old");
        change.now.order_type = "trailing_stop";
        QVERIFY(!broker_.change_order(keys("CHANGE"), change).success);
        QVERIFY(alpaca.sent.isEmpty());
    }

    void the_order_book() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/orders", R"([
            {"id":"1","symbol":"AAPL","asset_class":"us_equity","qty":"2","filled_qty":"0","filled_avg_price":null,
             "type":"limit","side":"buy","time_in_force":"gtc","limit_price":"150","stop_price":null,
             "status":"accepted","extended_hours":false,"submitted_at":"2023-12-12T22:31:24.577215743Z"},
            {"id":"2","symbol":"AAPL","qty":"10","filled_qty":"4","filled_avg_price":"149.9","type":"market",
             "side":"sell","time_in_force":"day","status":"partially_filled","submitted_at":"2023-12-12T22:31:24Z"},
            {"id":"3","symbol":"AAPL","qty":"10","filled_qty":"0","type":"stop","side":"sell","time_in_force":"gtc",
             "stop_price":"140","status":"held","order_class":"bracket","submitted_at":"2026-09-28T14:30:12.4Z"},
            {"id":"4","symbol":"AAPL","qty":"10","filled_qty":"0","type":"stop_limit","side":"sell",
             "time_in_force":"day","stop_price":"140","limit_price":"139.5","status":"new"},
            {"id":"5","symbol":"AAPL","qty":"1","filled_qty":"0","type":"trailing_stop","side":"sell",
             "time_in_force":"day","stop_price":"141","status":"new"},
            {"id":"6","symbol":"AAPL","qty":"1","filled_qty":"0","type":"limit","side":"buy","status":"replaced",
             "replaced_by":"7","limit_price":"1","time_in_force":"day"},
            {"id":"7","symbol":"AAPL","qty":"1","filled_qty":"0","type":"limit","side":"buy","status":"done_for_day",
             "limit_price":"1","time_in_force":"gtc"},
            {"id":"8","symbol":"ETH/USD","asset_class":"crypto","qty":"0.02","filled_qty":"0.02",
             "filled_avg_price":"2100","type":"limit","side":"buy","status":"filled","limit_price":"2100",
             "time_in_force":"gtc"},
            {"id":"9","symbol":"AAPL","qty":null,"notional":"500","filled_qty":"1.5","type":"market","side":"buy",
             "status":"canceled","time_in_force":"day"},
            {"id":"10","symbol":"AAPL","qty":"1","filled_qty":"0","type":"limit","side":"buy","status":"brand_new_word",
             "limit_price":"1","time_in_force":"day","extended_hours":true}])");
        const auto book = broker_.get_orders(keys("BOOK"));
        QVERIFY2(book.success, qPrintable(book.error));
        QCOMPARE(alpaca.sent.size(), 1);
        QCOMPARE(alpaca.sent.first().query("status"), "all");
        const auto& o = *book.data;
        QCOMPARE(o.size(), 10);
        QCOMPARE(o[0].status, "pending");
        QCOMPARE(o[0].order_type, "limit");
        QCOMPARE(o[0].product_type, "GTC");
        QCOMPARE(o[0].price, 150.0);
        QCOMPARE(o[0].timestamp, "2023-12-12T22:31:24.577Z");
        QCOMPARE(o[1].status, "partial");
        QCOMPARE(o[1].side, "sell");
        QCOMPARE(o[1].filled_qty, 4.0);
        QCOMPARE(o[1].avg_price, 149.9);
        QCOMPARE(o[2].status, "trigger_pending");
        QCOMPARE(o[2].order_type, "stop_loss");
        QCOMPARE(o[2].trigger_price, 140.0);
        QCOMPARE(o[2].stop_price, 140.0);
        QVERIFY(!o[2].timestamp.isEmpty());
        QCOMPARE(o[3].status, "trigger_pending");
        QCOMPARE(o[3].order_type, "stop_loss_limit");
        QCOMPARE(o[3].price, 139.5);
        QCOMPARE(o[4].order_type, "trailing_stop");
        QCOMPARE(o[5].status, "cancelled");
        QVERIFY(o[5].message.contains("7"));
        QCOMPARE(o[6].status, "open");
        QVERIFY(!order_is_done(o[6].status));
        QCOMPARE(o[7].status, "filled");
        QCOMPARE(o[7].exchange, "CRYPTO");
        QCOMPARE(o[8].quantity, 1.5);
        QVERIFY(o[8].message.contains("500"));
        QCOMPARE(o[9].status, "open"); // a word nobody has heard of
        QCOMPARE(o[9].product_type, "DAY EXT");
    }

    void there_is_one_product() {
        const auto offered = broker_.profile().product_types;
        QCOMPARE(offered.size(), 1);
        // Else the plan behind a position would not be found by it.
        for (const char* word : {"", "DAY", "GTC", "GTC EXT", "NRML"})
            QCOMPARE(broker_.product_from_wire(word), offered.first().value);
        QCOMPARE(broker_.closing_order(held("AAPL", 5)).product_type, offered.first().value);
        QVERIFY(!product_is_intraday(product_to_broker_str(offered.first().value))); // nobody squares it off
    }

    void old_open_orders_are_fetched_when_there_are_many() {
        QJsonArray newest;
        for (int i = 0; i < 200; ++i)
            newest.append(QJsonObject{{"id", "n" + QString::number(i)}, {"status", "filled"}});
        BrokerScript alpaca;
        alpaca.on("GET status=all", QJsonDocument(newest).toJson());
        alpaca.on("GET status=open", R"([{"id":"n0","status":"new"},{"id":"old","status":"new","symbol":"KO"}])");
        const auto book = broker_.get_orders(keys("MANY"));
        QCOMPARE(book.data->size(), 201);
        QCOMPARE(book.data->last().symbol, "KO");

        BrokerScript broken;
        broken.on("GET /v2/orders", R"({"message":"internal server error occurred"})", 500);
        QCOMPARE(broker_.get_orders(keys("MANY")).error, "internal server error occurred");
        BrokerScript odd;
        odd.on("GET /v2/orders", "{}");
        QVERIFY(!broker_.get_orders(keys("MANY")).success); // never an empty book
        BrokerScript none;
        none.on("GET /v2/orders", "[]");
        QVERIFY(broker_.get_orders(keys("MANY")).data->isEmpty());
    }

    void every_cancelled_order_has_its_own_answer() {
        BrokerScript alpaca;
        alpaca.on("DELETE /v2/orders", R"([{"id":"1","status":200},{"id":"2","status":500}])", 207);
        const auto all = broker_.cancel_all_orders(keys("CANCEL"));
        QVERIFY(all.success);
        QCOMPARE(all.data->total_attempted, 2);
        QCOMPARE(all.data->canceled_order_ids, QStringList{"1"});
        QCOMPARE(all.data->failed.size(), 1);
        QCOMPARE(all.data->failed.first().first, "2");

        BrokerScript refused;
        refused.on("DELETE /v2/orders", R"({"message":"too many requests."})", 429);
        QVERIFY(!broker_.cancel_all_orders(keys("CANCEL")).success);
        BrokerScript one;
        one.on("DELETE /v2/orders/7", "", 204);
        QVERIFY(broker_.cancel_order(keys("CANCEL"), "7").success);
        one.on("DELETE /v2/orders/8", R"({"code":42210000,"message":"the order is already filled"})", 422);
        QVERIFY(broker_.cancel_order(keys("CANCEL"), "8").error.contains("filled"));
    }

    // ── Positions, executions, money ──

    void positions_and_what_was_made_today() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QString before = utc(now.addDays(-2));
        const QString today = utc(now);
        BrokerScript alpaca;
        // AAPL: 10 from yesterday, 5 sold today. TSLA: bought and sold today. KO: sold what was
        // there before. NVDA: the day before yesterday.
        alpaca.on("GET /v2/account/activities/FILL", QString(R"([
            {"id":"1","order_id":"o1","symbol":"NVDA","side":"buy","qty":"1","price":"9","transaction_time":"%1"},
            {"id":"2","order_id":"o2","symbol":"AAPL","side":"sell","qty":"5","price":"125","transaction_time":"%2"},
            {"id":"3","order_id":"o3","symbol":"TSLA","side":"sell_short","qty":"2","price":"300","transaction_time":"%2"},
            {"id":"4","order_id":"o4","symbol":"TSLA","side":"buy","qty":"2","price":"290","transaction_time":"%2"},
            {"id":"5","order_id":"o5","symbol":"KO","side":"sell","qty":"100","price":"61","transaction_time":"%2"}])")
                                                         .arg(before, today)
                                                         .toUtf8());
        alpaca.on("GET /v2/positions", R"([
            {"asset_class":"us_equity","symbol":"AAPL","exchange":"NASDAQ","qty":"5","side":"long",
             "avg_entry_price":"100.0","current_price":"120.0","lastday_price":"119.0","unrealized_pl":"100.0",
             "unrealized_plpc":"0.20","unrealized_intraday_pl":"5.0"},
            {"asset_class":"us_equity","symbol":"SPY","exchange":"NYSEARCA","qty":"-3","side":"short",
             "avg_entry_price":"400","current_price":"390","lastday_price":"391","unrealized_pl":"30",
             "unrealized_plpc":"0.025","unrealized_intraday_pl":"3"},
            {"asset_class":"crypto","symbol":"BTCUSD","exchange":"CRYPTO","qty":"0.5","side":"long",
             "avg_entry_price":"40000","current_price":"48000","lastday_price":"47000","unrealized_pl":"4000",
             "unrealized_plpc":"0.2","unrealized_intraday_pl":"500"}])");
        alpaca.on("GET /v2/stocks/trades/latest", "{}"); // the paid data plan
        alpaca.on("GET /v2/stocks/snapshots", QString(R"({"KO":{"latestTrade":{"p":61,"t":"%1"},
            "dailyBar":{"c":61,"t":"%1"},"prevDailyBar":{"c":60,"t":"%2"}}})")
                                                  .arg(today, before)
                                                  .toUtf8());
        const auto held = broker_.get_positions(keys("POSITIONS"));
        QVERIFY2(held.success, qPrintable(held.error));
        const auto& p = *held.data;
        QCOMPARE(p.size(), 5);
        QCOMPARE(p[0].symbol, "AAPL");
        QCOMPARE(p[0].exchange, "NASDAQ");
        QCOMPARE(p[0].multiplier, 1.0);
        QCOMPARE(p[0].quantity, 5.0);
        QCOMPARE(p[0].avg_price, 100.0);
        QCOMPARE(p[0].ltp, 120.0);
        QCOMPARE(p[0].pnl, 100.0);
        QCOMPARE(p[0].pnl_pct, 20.0);
        QCOMPARE(p[0].day_pnl.value(), 5 * 125 + 5 * 120 - 10 * 119.0); // sold ones included
        QCOMPARE(p[1].quantity, -3.0);
        QCOMPARE(p[1].exchange, "ARCA");
        QCOMPARE(p[1].day_pnl.value(), 3.0); // nothing traded: Alpaca's figure
        QCOMPARE(p[2].symbol, "BTC/USD");
        QCOMPARE(p[2].exchange, "CRYPTO");
        QCOMPARE(p[3].symbol, "KO"); // no position any more, but today's result
        QCOMPARE(p[3].quantity, 0.0);
        QCOMPARE(p[3].day_pnl.value(), 100.0);
        QCOMPARE(p[4].symbol, "TSLA");
        QCOMPARE(p[4].pnl, 20.0);

        QVERIFY(broker_.get_holdings(keys("POSITIONS")).data->isEmpty()); // or it would count twice
    }

    void a_failed_book_is_no_empty_book() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/account/activities/FILL", "[]");
        alpaca.on("GET /v2/positions", R"({"message":"internal server error occurred"})", 500);
        const auto held = broker_.get_positions(keys("BROKEN"));
        QVERIFY(!held.success && !held.data);
        BrokerScript half; // the day's result is then not known, the position is
        half.on("GET /v2/account/activities/FILL", "", 500);
        half.on("GET /v2/positions", R"([{"symbol":"AAPL","qty":"1","side":"long","unrealized_intraday_pl":"5"}])");
        const auto known = broker_.get_positions(keys("BROKEN2"));
        QCOMPARE(known.data->size(), 1);
        QVERIFY(!known.data->first().day_pnl.has_value());
        BrokerScript flat;
        flat.on("GET /v2/account/activities/FILL", "[]");
        flat.on("GET /v2/positions", "[]");
        QVERIFY(broker_.get_positions(keys("BROKEN3")).data->isEmpty());
    }

    void an_option_contract_is_a_hundred_shares() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/account/activities/FILL",
                  QString(R"([{"id":"1","symbol":"AAPL250620C00100000","side":"buy","qty":"2","price":"1.5",
                      "transaction_time":"%1"}])")
                      .arg(utc(QDateTime::currentDateTimeUtc()))
                      .toUtf8());
        alpaca.on("GET /v2/positions", R"([{"asset_class":"us_option","symbol":"AAPL250620C00100000","exchange":"",
            "qty":"2","side":"long","avg_entry_price":"1.5","current_price":"2","lastday_price":"1",
            "unrealized_pl":"100","unrealized_intraday_pl":"100"}])");
        const BrokerPosition held = broker_.get_positions(keys("OPTION")).data->first();
        QCOMPARE(held.day_pnl.value(), 100.0);
        QCOMPARE(held.pnl, 100.0);
        QCOMPARE(held.avg_price, 1.5); // per share, as the price is
        QCOMPARE(held.ltp, 2.0);
        QCOMPARE(held.multiplier, 100.0);
        QCOMPARE(gain_per_point(held) * (held.ltp - held.avg_price), held.pnl);
        QCOMPARE(held.exchange, "US");

        const QString trade =
            R"({"id":"%1","symbol":"AAPL250620C00100000","side":"%2","qty":"2","price":"%3","transaction_time":"%4"})";
        const QString now = utc(QDateTime::currentDateTimeUtc());
        BrokerScript closed;
        closed.on("GET /v2/account/activities/FILL",
                  ('[' + trade.arg("1", "buy", "1.5", now) + ',' + trade.arg("2", "sell", "1.2", now) + ']').toUtf8());
        closed.on("GET /v2/positions", "[]");
        const BrokerPosition gone = broker_.get_positions(keys("OPTION2")).data->first();
        QCOMPARE(gone.quantity, 0.0);
        QVERIFY(std::abs(gone.pnl + 60) < 1e-9);
        QVERIFY(std::abs(*gone.day_pnl + 60) < 1e-9);
    }

    void executions_are_fetched_once() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QJsonArray page;
        for (int i = 0; i < 100; ++i)
            page.append(QJsonObject{{"id", "f" + QString::number(i)},
                                    {"order_id", "o"},
                                    {"symbol", "AAPL"},
                                    {"side", "buy"},
                                    {"qty", "1"},
                                    {"price", "2"},
                                    {"transaction_time", utc(now)}});
        BrokerScript alpaca;
        alpaca.on("GET /v2/account/activities/FILL", QJsonDocument(page).toJson());
        alpaca.on("GET /v2/account/activities/FILL",
                  QString(R"([{"id":"last","order_id":"o9","symbol":"BTCUSD","side":"sell","qty":"0.1",
                      "price":"48000","transaction_time":"%1"}])")
                      .arg(utc(now))
                      .toUtf8());
        alpaca.on("GET /v2/account/activities/FILL", "[]");
        const auto creds = keys("FILLS");
        const auto fills = broker_.get_fills(creds);
        QCOMPARE(fills.data->size(), 101);
        QCOMPARE(alpaca.sent.size(), 2);
        QCOMPARE(alpaca.sent[0].query("page_token"), "");
        QCOMPARE(alpaca.sent[0].query("direction"), "asc");
        QCOMPARE(alpaca.sent[1].query("page_token"), "f99");
        const BrokerFill coin = fills.data->last();
        QCOMPARE(coin.symbol, "BTC/USD");
        QCOMPARE(coin.side, OrderSide::Sell);
        QCOMPARE(coin.fill_id, "last");
        QCOMPARE(coin.order_id, "o9");
        QCOMPARE(coin.price, 48000.0);
        QCOMPARE(coin.timestamp, utc(now));

        QCOMPARE(broker_.get_fills(creds).data->size(), 101); // again: only what is new
        QCOMPARE(alpaca.sent.size(), 3);
        QCOMPARE(alpaca.sent.last().query("page_token"), "last");
    }

    void money() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/account", R"({"account_number":"PALPACA_123","buying_power":"262113.632","cash":"-23140.2",
            "currency":"USD","equity":"103820.56","initial_margin":"63480.38","long_market_value":"126960.76"})");
        const auto funds = broker_.get_funds(keys("MONEY"));
        QCOMPARE(funds.data->total_balance, 103820.56);
        QCOMPARE(funds.data->available_balance, 262113.632);
        QCOMPARE(funds.data->used_margin, 63480.38);
        QCOMPARE(broker_.validate_session(keys("MONEY")).status, SessionCheck::Status::Valid);
    }

    void closing_a_position() {
        BrokerScript alpaca;
        alpaca.on("DELETE /v2/positions/BTCUSD", R"({"id":"c1","status":"pending_new"})");
        auto closed = broker_.close(keys("CLOSE"), held("BTC/USD", 0.5));
        QVERIFY(closed.success);
        QCOMPARE(closed.order_id, "c1");
        QCOMPARE(alpaca.sent.size(), 1);
        QCOMPARE(alpaca.sent.first().query("qty"), "0.5"); // no more than this position, whatever has come since

        alpaca.on("DELETE /v2/positions/XYZ", R"({"code":40410000,"message":"position does not exist"})", 404);
        QCOMPARE(broker_.close(keys("CLOSE"), held("XYZ", 1)).error, "position does not exist");
    }

    void exit_orders_go_with_the_position() {
        const char* const kHeld = R"j({"available":"0","code":40310000,"existing_qty":"10","held_for_orders":"10",
            "message":"insufficient qty available for order (requested: 10, available: 0)","symbol":"NVDA"})j";
        const char* const kOpen = R"([{"id":"stop","symbol":"NVDA","side":"sell","type":"stop","status":"new"},
            {"id":"more","symbol":"NVDA","side":"buy","type":"limit","status":"new"}])";
        for (const bool is_short : {false, true}) {
            BrokerScript alpaca;
            alpaca.on("DELETE /v2/positions/NVDA", kHeld, 403);
            alpaca.on("DELETE /v2/positions/NVDA", kHeld, 403); // the cancellation takes a moment
            alpaca.on("DELETE /v2/positions/NVDA", R"({"id":"closing"})");
            alpaca.on("GET /v2/orders", kOpen);
            alpaca.on("DELETE /v2/orders/", "", 204);
            const auto closed = broker_.close(keys("HELD"), held("NVDA", is_short ? -10 : 10));
            QVERIFY2(closed.success, qPrintable(closed.error));
            QCOMPARE(closed.order_id, "closing");
            const auto cancelled = alpaca.made("DELETE /v2/orders/");
            QCOMPARE(cancelled.size(), 1); // the order that adds to the position is left alone
            QVERIFY(cancelled.first().url.endsWith(is_short ? "/more" : "/stop"));
        }
        BrokerScript alpaca;
        alpaca.on("DELETE /v2/positions/NVDA", kHeld, 403);
        alpaca.on("DELETE /v2/positions/NVDA", R"({"code":40310000,"message":"asset is halted"})", 403);
        alpaca.on("GET /v2/orders", kOpen);
        alpaca.on("DELETE /v2/orders/", "", 204);
        const auto closed = broker_.close(keys("HELD"), held("NVDA", 10));
        QVERIFY(!closed.success);
        QVERIFY(closed.error.startsWith("asset is halted"));
        QVERIFY(closed.error.contains("without a stop")); // the user must know
    }

    // ── Trigger orders ──

    void a_stop_and_a_target_cancel_each_other() {
        GttOrder order;
        order.symbol = "SPY";
        order.type = GttOrderType::OCO;
        order.last_price = 300;
        order.triggers = {{301, 301, 100, OrderSide::Sell, OrderType::Limit, ProductType::Delivery},
                          {299, 298.5, 100, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        BrokerScript alpaca;
        alpaca.on("POST /v2/orders", kPlaced);
        auto placed = broker_.gtt_place(keys("OCO"), order);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "new-order");
        QJsonObject form = alpaca.sent.last().json();
        QCOMPARE(form.value("order_class").toString(), "oco");
        QCOMPARE(form.value("type").toString(), "limit");
        QCOMPARE(form.value("side").toString(), "sell");
        QCOMPARE(form.value("qty").toString(), "100");
        QCOMPARE(form.value("time_in_force").toString(), "gtc");
        QCOMPARE(form.value("take_profit").toObject(), (QJsonObject{{"limit_price", "301"}}));
        QCOMPARE(form.value("stop_loss").toObject(), (QJsonObject{{"stop_price", "299"}, {"limit_price", "298.5"}}));

        // Out of a short position: the stop is the higher price; without a limit it is a market order.
        order.triggers = {{305, 0, 7, OrderSide::Buy, OrderType::Market, ProductType::Delivery},
                          {290, 291, 7, OrderSide::Buy, OrderType::Limit, ProductType::Delivery}};
        broker_.gtt_place(keys("OCO"), order);
        form = alpaca.sent.last().json();
        QCOMPARE(form.value("side").toString(), "buy");
        QCOMPARE(form.value("take_profit").toObject().value("limit_price").toString(),
                 "290"); // not before it is reached
        QCOMPARE(form.value("stop_loss").toObject(), (QJsonObject{{"stop_price", "305"}}));

        const auto count = alpaca.sent.size();
        order.triggers[0].quantity = 0.5;
        order.triggers[1].quantity = 0.5;
        QVERIFY(broker_.gtt_place(keys("OCO"), order).error.contains("whole shares"));
        order.triggers[1].quantity = 1;
        order.triggers[0].quantity = 2;
        QVERIFY(broker_.gtt_place(keys("OCO"), order).error.contains("same quantity"));
        QCOMPARE(alpaca.sent.size(), count);
    }

    void a_single_trigger() {
        GttOrder order;
        order.symbol = "SPY";
        order.last_price = 300;
        order.triggers = {{290, 289, 5, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        BrokerScript alpaca;
        alpaca.on("POST /v2/orders", kPlaced);
        QVERIFY(broker_.gtt_place(keys("ONE"), order).success);
        QJsonObject form = alpaca.sent.last().json();
        QCOMPARE(form.value("type").toString(), "stop_limit");
        QCOMPARE(form.value("stop_price").toString(), "290");
        QCOMPARE(form.value("limit_price").toString(), "289");
        QCOMPARE(form.value("time_in_force").toString(), "gtc");
        QVERIFY(form.value("client_order_id").toString().startsWith("fingtt"));

        order.triggers[0].trigger_price = 310; // above the price: a target
        order.triggers[0].limit_price = 309;
        QVERIFY(broker_.gtt_place(keys("ONE"), order).success);
        form = alpaca.sent.last().json();
        QCOMPARE(form.value("type").toString(), "limit");
        QCOMPARE(form.value("limit_price").toString(), "310");

        order.triggers.clear();
        QVERIFY(!broker_.gtt_place(keys("ONE"), order).success);
    }

    void the_list_of_trigger_orders() {
        const char* const kPair =
            R"({"id":"pair","client_order_id":"x","symbol":"SPY","order_class":"oco","side":"sell",
            "type":"limit","limit_price":"301","stop_price":null,"qty":"100","filled_qty":"0","status":"new",
            "submitted_at":"2026-12-28T15:00:00Z","legs":[{"id":"leg","symbol":"SPY","side":"sell","type":"stop",
            "stop_price":"299","limit_price":null,"qty":"100","filled_qty":"0","status":"held"}]})";
        BrokerScript alpaca;
        alpaca.on("GET /v2/orders?", QByteArray("[") + kPair + R"(,
            {"id":"mine","client_order_id":"fingttfin1","symbol":"KO","side":"sell","type":"stop","stop_price":"50",
             "qty":"5","filled_qty":"0","status":"new","order_class":""},
            {"id":"other","client_order_id":"fin1","symbol":"KO","side":"sell","type":"limit","status":"new"}])");
        const auto list = broker_.gtt_list(keys("LIST"));
        QCOMPARE(list.data->size(), 2);
        const GttOrder pair = list.data->last();
        QCOMPARE(pair.gtt_id, "pair");
        QCOMPARE(pair.type, GttOrderType::OCO);
        QCOMPARE(pair.status, "active");
        QCOMPARE(pair.triggers[0].trigger_price, 301.0);
        QCOMPARE(pair.triggers[1].trigger_price, 299.0);
        QCOMPARE(pair.triggers[1].order_type, OrderType::Market);
        QCOMPARE(list.data->first().type, GttOrderType::Single);
        QCOMPARE(alpaca.sent.first().query("nested"), "true");

        // A new stop: only that order of the pair is changed.
        alpaca.on("GET /v2/orders/pair", kPair);
        alpaca.on("PATCH /v2/orders/leg", R"({"id":"leg2"})");
        GttOrder updated = pair;
        updated.triggers = {pair.triggers[1], pair.triggers[0]};
        updated.triggers[0].trigger_price = 298;
        const auto changed = broker_.gtt_modify(keys("LIST"), "pair", updated);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(alpaca.made("PATCH ").size(), 1);
        QCOMPARE(alpaca.made("PATCH ").first().json(), (QJsonObject{{"stop_price", "298"}}));
        QCOMPARE(changed.data->gtt_id, "pair"); // it still goes by the number of its target

        // A new target: from then on the pair has another number.
        alpaca.on("PATCH /v2/orders/pair", R"({"id":"pair2"})");
        updated.triggers[1].trigger_price = updated.triggers[1].limit_price = 305;
        const auto moved = broker_.gtt_modify(keys("LIST"), "pair", updated);
        QCOMPARE(moved.data->gtt_id, "pair2");
        QCOMPARE(moved.data->status, "active");
        QVERIFY(alpaca.sent.last().url.endsWith("/v2/orders/pair")); // the stop was changed first

        alpaca.on("DELETE /v2/orders/pair", "", 204);
        QVERIFY(broker_.gtt_cancel(keys("LIST"), "pair").success);

        BrokerScript done;
        done.on("GET /v2/orders/pair", R"({"id":"pair","symbol":"SPY","side":"sell","type":"limit","limit_price":"301",
            "status":"canceled","legs":[{"id":"leg","side":"sell","type":"stop","stop_price":"299","qty":"1",
            "filled_qty":"1","status":"filled"}]})");
        QCOMPARE(broker_.gtt_get(keys("LIST"), "pair").data->status, "triggered");
    }

    void trigger_orders_that_ended_are_listed_too() {
        const char* const kClosed = R"([
            {"id":"sold","client_order_id":"a","order_class":"oco","side":"sell","type":"limit","limit_price":"301",
             "status":"canceled","legs":[{"id":"stop1","side":"sell","type":"stop","stop_price":"299","status":"filled"}]},
            {"id":"stopping","client_order_id":"b","order_class":"oco","side":"sell","type":"limit","limit_price":"301",
             "status":"canceled","legs":[
              {"id":"old","side":"sell","type":"stop","stop_price":"290","status":"replaced"},
              {"id":"stop2","side":"sell","type":"stop","stop_price":"299","status":"new"}]},
            {"id":"gone","client_order_id":"fingtt1","side":"sell","type":"stop","stop_price":"50","status":"canceled"},
            {"id":"aged","client_order_id":"fingtt2","side":"sell","type":"stop","stop_price":"50","status":"expired"},
            {"id":"before","client_order_id":"fingtt3","side":"sell","type":"stop","stop_price":"50","status":"replaced",
             "replaced_by":"after"},
            {"id":"entry","client_order_id":"fin1","side":"buy","type":"market","status":"filled"}])";
        BrokerScript alpaca;
        alpaca.on("GET status=open", R"([
            {"id":"stop2","client_order_id":"c","order_class":"oco","side":"sell","type":"stop","stop_price":"299","status":"new"},
            {"id":"after","client_order_id":"fingtt4","side":"sell","type":"stop","stop_price":"51","status":"new"}])");
        alpaca.on("GET status=closed", kClosed);
        const auto list = broker_.gtt_list(keys("ENDED"));
        QVERIFY2(list.success, qPrintable(list.error));
        QMap<QString, QString> states;
        for (const GttOrder& order : *list.data)
            states.insert(order.gtt_id, order.status);
        // "stop2" is part of "stopping", and "before" goes on as "after".
        QCOMPARE(states, (QMap<QString, QString>{{"sold", "triggered"},
                                                 {"stopping", "active"},
                                                 {"gone", "cancelled"},
                                                 {"aged", "expired"},
                                                 {"after", "active"}}));

        BrokerScript half; // half a list would say that the rest is gone
        half.on("GET status=open", "[]");
        half.on("GET status=closed", "", 503);
        QVERIFY(!broker_.gtt_list(keys("ENDED")).success);
    }

    // ── Prices ──

    BrokerQuote quote(const QString& key, const QByteArray& live, const QByteArray& late = {}) {
        BrokerScript alpaca;
        alpaca.on("GET /v2/stocks/trades/latest", late.isEmpty() ? "{}" : kFreePlan, late.isEmpty() ? 200 : 403);
        if (late.isEmpty()) {
            alpaca.on("GET /v2/stocks/snapshots", "{\"AAPL\":" + live + '}');
        } else {
            alpaca.on("GET feed=iex", "{\"AAPL\":" + live + '}');
            alpaca.on("GET feed=delayed_sip", "{\"AAPL\":" + late + '}');
        }
        const auto quotes = broker_.get_quotes(keys(key), {"NASDAQ:AAPL"});
        return quotes.data.value_or(QVector<BrokerQuote>()).value(0);
    }

    void the_previous_close() {
        // Monday 28 Dec 2026, in the session: the bars are today's and Friday's.
        BrokerQuote q = quote("SIP", R"({"latestTrade":{"p":101,"t":"2026-12-28T15:30:00.123456789Z"},
            "latestQuote":{"bp":100.9,"ap":101.1,"bs":2,"as":3,"t":"2026-12-28T15:30:00Z"},
            "dailyBar":{"o":99,"h":102,"l":98,"c":101,"v":1000,"t":"2026-12-28T05:00:00Z"},
            "prevDailyBar":{"o":1,"h":1,"l":1,"c":100,"v":9,"t":"2026-12-24T05:00:00Z"}})");
        QCOMPARE(q.symbol, "NASDAQ:AAPL");
        QCOMPARE(q.ltp, 101.0);
        QCOMPARE(q.close, 100.0);
        QCOMPARE(q.change, 1.0);
        QCOMPARE(q.change_pct, 1.0);
        QCOMPARE(q.open, 99.0);
        QCOMPARE(q.volume, 1000.0);
        QCOMPARE(q.ask_size, 3.0);
        QCOMPARE(q.timestamp, ms("2026-12-28T15:30:00Z") + 123);

        // Before the opening bell the "daily" bar is still the last session's.
        q = quote("SIP", R"({"latestTrade":{"p":103,"t":"2026-12-28T13:00:00Z"},
            "dailyBar":{"o":99,"h":102,"l":98,"c":100,"v":1000,"t":"2026-12-24T05:00:00Z"},
            "prevDailyBar":{"c":90,"t":"2026-12-23T05:00:00Z"}})");
        QCOMPARE(q.close, 100.0);
        QCOMPARE(q.change, 3.0);
        QCOMPARE(q.open, 0.0);
        QCOMPARE(q.volume, 0.0);

        // On a Sunday the last trade is Friday's, after hours (01:00 UTC on Saturday).
        q = quote("SIP", R"({"latestTrade":{"p":104,"t":"2026-12-19T00:59:00Z"},
            "dailyBar":{"o":99,"h":102,"l":98,"c":103,"v":1000,"t":"2026-12-18T05:00:00Z"},
            "prevDailyBar":{"c":100,"t":"2026-12-17T05:00:00Z"}})");
        QCOMPARE(q.close, 100.0);
        QCOMPARE(q.high, 102.0);

        // The first day of a new share, and one that has never traded.
        q = quote("SIP", R"({"latestTrade":{"p":20,"t":"2026-12-28T15:30:00Z"},
            "dailyBar":{"o":18,"h":21,"l":17,"c":20,"v":5,"t":"2026-12-28T05:00:00Z"}})");
        QCOMPARE(q.close, 0.0);
        QCOMPARE(q.change, 0.0);
        q = quote("SIP", R"({"latestQuote":{"bp":10,"ap":12,"t":"2026-12-28T15:30:00Z"},
            "prevDailyBar":{"c":10,"t":"2026-12-24T05:00:00Z"}})");
        QCOMPARE(q.ltp, 11.0);
        QCOMPARE(q.close, 10.0);
    }

    void the_free_plan_gets_the_whole_market_late() {
        // IEX has seen little: the figures of the day come from all exchanges.
        BrokerQuote q = quote("IEX", R"({"latestTrade":{"p":101,"t":"2026-12-28T15:30:00Z"},
            "latestQuote":{"bp":100.9,"ap":101.1,"t":"2026-12-28T15:30:00Z"},
            "dailyBar":{"o":99.5,"h":101.5,"l":99.4,"c":101,"v":20,"t":"2026-12-28T05:00:00Z"},
            "prevDailyBar":{"c":100.4,"t":"2026-12-24T05:00:00Z"}})",
                              R"({"latestTrade":{"p":100.7,"t":"2026-12-28T15:15:00Z"},
            "latestQuote":{"bp":1,"ap":2},
            "dailyBar":{"o":99,"h":101.2,"l":98,"c":100.7,"v":1000,"t":"2026-12-28T05:00:00Z"},
            "prevDailyBar":{"c":100,"t":"2026-12-24T05:00:00Z"}})");
        QCOMPARE(q.ltp, 101.0);
        QCOMPARE(q.bid, 100.9);
        QCOMPARE(q.close, 100.0);
        QCOMPARE(q.open, 99.0);
        QCOMPARE(q.high, 101.5);
        QCOMPARE(q.low, 98.0);
        QCOMPARE(q.volume, 1000.0);

        // The first 15 minutes: the late snapshot is still the last session's.
        q = quote("IEX", R"({"latestTrade":{"p":101,"t":"2026-12-28T14:35:00Z"},
            "dailyBar":{"o":99.5,"h":101.5,"l":99.4,"c":101,"v":20,"t":"2026-12-28T05:00:00Z"},
            "prevDailyBar":{"c":100.4,"t":"2026-12-24T05:00:00Z"}})",
                  R"({"latestTrade":{"p":100.1,"t":"2026-12-28T14:19:00Z"},
            "dailyBar":{"o":1,"h":1,"l":1,"c":100,"v":1000,"t":"2026-12-24T05:00:00Z"},
            "prevDailyBar":{"c":90,"t":"2026-12-23T05:00:00Z"}})");
        QCOMPARE(q.close, 100.0);
        QCOMPARE(q.open, 99.5);
        QCOMPARE(q.volume, 20.0);

        // A share IEX has not traded since last week.
        q = quote("IEX", R"({"latestTrade":{"p":50,"t":"2026-12-21T15:00:00Z"}})",
                  R"({"latestTrade":{"p":55,"t":"2026-12-28T15:15:00Z"},
            "prevDailyBar":{"c":54,"t":"2026-12-24T05:00:00Z"}})");
        QCOMPARE(q.ltp, 55.0);
        QCOMPARE(q.close, 54.0);
        QCOMPARE(q.timestamp, ms("2026-12-28T15:15:00Z"));
    }

    void coins_have_utc_days() {
        BrokerScript alpaca;
        alpaca.on("GET /v1beta3/crypto/us/snapshots", R"({"snapshots":{"BTC/USD":{
            "dailyBar":{"c":48259.815,"h":49403.88,"l":47662.955,"o":49247.3165,"t":"2026-12-28T00:00:00Z","v":0.72},
            "latestQuote":{"ap":48267.21,"as":0.001,"bp":48261.5,"bs":0.001,"t":"2026-12-28T10:09:43Z"},
            "latestTrade":{"p":48288.039,"s":0.0007088,"t":"2026-12-28T10:09:05.465954369Z","tks":"B"},
            "prevDailyBar":{"c":49247.43,"h":50313.3975,"l":48904.44,"o":49310.2035,"t":"2026-12-27T00:00:00Z"}}}})");
        const auto quotes = broker_.get_quotes(keys("COIN"), {"CRYPTO:BTC/USD", "BTC-USD"});
        QCOMPARE(alpaca.sent.size(), 1);
        QCOMPARE(quotes.data->size(), 2);
        const BrokerQuote q = quotes.data->first();
        QCOMPARE(q.symbol, "CRYPTO:BTC/USD");
        QCOMPARE(q.exchange, "CRYPTO");
        QCOMPARE(q.close, 49247.43);
        QCOMPARE(q.open, 49247.3165);
        QCOMPARE(quotes.data->last().symbol, "BTC-USD");
    }

    void one_unknown_name_does_not_spoil_the_rest() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/stocks/trades/latest", "{}");
        alpaca.on("GET /v2/stocks/snapshots", R"({"message":"invalid symbol: GME1"})", 400);
        alpaca.on("GET /v2/stocks/snapshots", R"({"message":"invalid symbol: ^GSPC"})", 400);
        alpaca.on("GET /v2/stocks/snapshots", R"({"AAPL":{"latestTrade":{"p":101,"t":"2026-12-28T15:30:00Z"}}})");
        alpaca.on("GET /v1beta3/crypto/us/snapshots",
                  R"({"message":"invalid symbol: BTC/1 does not match ^[A-Z]+x?/[A-Z]+$"})", 400);
        alpaca.on("GET /v1beta1/options/snapshots",
                  R"({"snapshots":{"AAPL250620C00100000":{"latestTrade":{"p":3,"t":"2026-12-28T15:30:00Z"}}}})");
        const QVector<QString> watched{"GME1", "AAPL", "^GSPC", "BTC/1", "AAPL250620C00100000"};
        auto quotes = broker_.get_quotes(keys("SIP2"), watched);
        QVERIFY(quotes.success);
        QCOMPARE(quotes.data->size(), 2);
        QCOMPARE(quotes.data->first().symbol, "AAPL");
        QCOMPARE(quotes.data->last().symbol, "AAPL250620C00100000");
        const auto before = alpaca.made("GET /v2/stocks/snapshots").size();
        quotes = broker_.get_quotes(keys("SIP2"), watched); // now they are known to be unknown
        QCOMPARE(alpaca.made("GET /v2/stocks/snapshots").size(), before + 1);
        QCOMPARE(alpaca.made("GET /v2/stocks/snapshots").last().query("symbols"), "AAPL");
        QCOMPARE(quotes.data->size(), 2);

        const auto alone = broker_.get_quotes(keys("SIP2"), {"GME1"});
        QVERIFY(!alone.success);
        QCOMPARE(alone.error, "invalid symbol: GME1");
        BrokerScript expired;
        expired.on("GET ", R"({"message":"forbidden."})", 403);
        QVERIFY(broker_.get_quotes(keys("GONE"), {"AAPL", "BTC/USD"}).error.startsWith("[TOKEN_EXPIRED]"));
    }

    // ── History ──

    void resolutions() {
        const auto asked = [this](const QString& resolution) {
            BrokerScript alpaca;
            alpaca.on("GET /bars", R"({"bars":{},"next_page_token":null})");
            const auto bars = broker_.get_history(keys("TF"), "BTC/USD", resolution, "2026-12-01", "2026-12-02");
            return bars.success ? alpaca.sent.first().query("timeframe") : QString();
        };
        const QVector<QPair<QString, QString>> kKnown{
            {"1", "1Min"},   {"1m", "1Min"},   {"3", "3Min"},       {"5m", "5Min"},   {"10", "10Min"},  {"15", "15Min"},
            {"30", "30Min"}, {"60", "1Hour"},  {"1h", "1Hour"},     {"120", "2Hour"}, {"240", "4Hour"}, {"4h", "4Hour"},
            {"D", "1Day"},   {"1d", "1Day"},   {"1D", "1Day"},      {"day", "1Day"},  {"W", "1Week"},   {"1w", "1Week"},
            {"M", "1Month"}, {"1M", "1Month"}, {"month", "1Month"}, {"1440", "1Day"}};
        for (const auto& [ours, theirs] : kKnown)
            QCOMPARE(asked(ours), theirs);
        for (const char* unknown : {"", "90", "2D", "5M", "tick", "0", "30s"})
            QVERIFY2(asked(unknown).isEmpty(), unknown);
    }

    void history_is_paged_and_ends_with_the_last_day() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/stocks/bars", R"({"bars":{"AAPL":[{"o":1,"h":2,"l":0.5,"c":1.5,"v":10,
            "t":"2026-12-01T14:30:00Z"}]},"next_page_token":"QUFQTHxN+w=="})");
        alpaca.on("GET /v2/stocks/bars", R"({"bars":{"AAPL":[{"o":1.5,"h":3,"l":1,"c":2,"v":20,
            "t":"2026-12-01T14:35:00Z"}]},"next_page_token":null})");
        const auto bars = broker_.get_history(keys("PAGES"), "AAPL", "5", "2026-12-01", "2026-12-02");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->first().timestamp, ms("2026-12-01T14:30:00Z"));
        QCOMPARE(bars.data->last().close, 2.0);
        const SentRequest first = alpaca.sent.first();
        QCOMPARE(first.query("feed"), "sip");
        QCOMPARE(first.query("adjustment"), "split");
        QCOMPARE(first.query("start"), "2026-12-01T05:00:00Z"); // midnight in New York
        QCOMPARE(first.query("end"), "2026-12-03T04:59:59Z");
        QCOMPARE(alpaca.sent.last().query("page_token"), "QUFQTHxN+w==");
        QVERIFY(alpaca.sent.last().url.contains("%2B")); // a bare "+" would be a blank

        BrokerScript broken;
        broken.on("GET /bars", R"({"message":"invalid symbol: NOPE"})", 400);
        QCOMPARE(broker_.get_history(keys("PAGES"), "NOPE", "D", "2026-12-01", "2026-12-02").error,
                 "invalid symbol: NOPE");
    }

    void the_free_plan_continues_with_iex() {
        // Five-minute bars of all exchanges until a quarter of an hour ago, then IEX minute by minute.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 last = (now - 16 * 60000) / 300000 * 300000;
        const auto at = [](qint64 time) { return utc(QDateTime::fromMSecsSinceEpoch(time)); };
        BrokerScript alpaca;
        alpaca.on("GET /v2/stocks/trades/latest", kFreePlan, 403);
        alpaca.on("GET feed=sip", kFreePlan, 403);
        const QString from = QDateTime::currentDateTimeUtc().addDays(-3).toString("yyyy-MM-dd");
        alpaca.on("GET timeframe=5Min", QString(R"({"bars":{"AAPL":[
            {"o":10,"h":12,"l":9,"c":11,"v":1000,"t":"%1"},{"o":11,"h":11.5,"l":10.5,"c":11.2,"v":400,"t":"%2"}]}})")
                                            .arg(at(last - 300000), at(last))
                                            .toUtf8());
        alpaca.on("GET timeframe=1Min", QString(R"({"bars":{"AAPL":[
            {"o":11.2,"h":13,"l":11,"c":12.5,"v":5,"t":"%1"},{"o":12.5,"h":12.6,"l":12.4,"c":12.6,"v":7,"t":"%2"},
            {"o":12.6,"h":14,"l":12.6,"c":13.5,"v":8,"t":"%3"}]}})")
                                            .arg(at(last + 240000), at(last + 300000), at(last + 360000))
                                            .toUtf8());
        const auto bars = broker_.get_history(keys("FREE"), "AAPL", "5m", from, "");
        QVERIFY2(bars.success, qPrintable(bars.error));
        const auto& b = *bars.data;
        QCOMPARE(b.size(), 3);
        QCOMPARE(b[0].close, 11.0);
        QCOMPARE(b[1].timestamp, last);
        QCOMPARE(b[1].open, 11.0);
        QCOMPARE(b[1].high, 13.0);
        QCOMPARE(b[1].low, 10.5);
        QCOMPARE(b[1].close, 12.5);
        QCOMPARE(b[1].volume, 405.0);
        QCOMPARE(b[2].timestamp, last + 300000);
        QCOMPARE(b[2].open, 12.5);
        QCOMPARE(b[2].high, 14.0);
        QCOMPARE(b[2].close, 13.5);
        QCOMPARE(b[2].volume, 15.0);
        QVERIFY(!alpaca.sent[1].query("end").isEmpty());
        QCOMPARE(alpaca.sent.last().query("feed"), "iex");

        // Days need no minutes: the bar of today is there already.
        alpaca.on("GET timeframe=1Day",
                  R"({"bars":{"AAPL":[{"o":1,"h":1,"l":1,"c":1,"v":1,"t":"2026-12-01T05:00:00Z"}]}})");
        const auto before = alpaca.sent.size();
        QCOMPARE(broker_.get_history(keys("FREE"), "AAPL", "D", from, "").data->size(), 1);
        QCOMPARE(alpaca.sent.size(), before + 1);
    }

    void history_of_options_and_coins() {
        BrokerScript alpaca;
        alpaca.on("GET /v1beta1/options/bars", R"({"bars":{"AAPL250620C00100000":[
            {"o":1,"h":1,"l":1,"c":1,"v":1,"t":"2025-06-02T04:00:00Z"}]}})");
        auto bars = broker_.get_history(keys("OTHER"), "AAPL250620C00100000", "D", "2025-06-01", "2025-06-03");
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(alpaca.sent.last().query("feed"), "");
        QCOMPARE(alpaca.sent.last().query("adjustment"), "");
        alpaca.on("GET /v1beta3/crypto/us/bars", R"({"bars":{"BTC/USD":[
            {"o":1,"h":1,"l":1,"c":1,"v":1,"t":"2026-12-01T00:00:00Z"}]}})");
        bars = broker_.get_history(keys("OTHER"), "BTC/USD", "D", "2026-12-01", "2026-12-01");
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(alpaca.sent.last().query("start"), "2026-12-01T00:00:00Z");
        QCOMPARE(alpaca.sent.last().query("end"), "2026-12-01T23:59:59Z");
    }

    void trades_auctions_and_the_calendar() {
        BrokerScript alpaca;
        alpaca.on("GET /v2/stocks/trades/latest", kFreePlan, 403);
        alpaca.on("GET /v2/stocks/trades?", R"({"trades":{"AAPL":[
            {"c":["@","I"],"i":2,"p":181.5,"s":1,"t":"2022-01-03T17:00:01.029591476Z","x":"V","z":"C"},
            {"c":["@"],"i":1,"p":181.47,"s":5,"t":"2022-01-03T17:00:00.5Z","x":"V","z":"C"}]}})");
        const auto trades = broker_.get_historical_trades_single(keys("TAPE"), "AAPL", "2099-01-01T00:00:00Z", {}, 500);
        QCOMPARE(trades.data->size(), 2);
        QCOMPARE(trades.data->first().price, 181.47); // oldest first
        QCOMPARE(trades.data->first().timestamp, "2022-01-03T17:00:00.500Z");
        QCOMPARE(trades.data->last().conditions, (QStringList{"@", "I"}));
        const SentRequest request = alpaca.sent.last();
        QCOMPARE(request.query("sort"), "desc"); // the newest ones
        QCOMPARE(request.query("feed"), "iex");
        QVERIFY(QDateTime::fromString(request.query("start"), Qt::ISODate) <= QDateTime::currentDateTimeUtc());

        alpaca.on("GET /v2/stocks/auctions", R"({"auctions":{"AAPL":[{"d":"2022-10-12",
            "c":[{"c":"M","p":138.36,"t":"2022-10-12T20:00:00.125925888Z","x":"P"}],
            "o":[{"c":"Q","p":139.12,"s":70,"t":"2022-10-12T13:30:00.188390144Z","x":"P"}]}]}})");
        const auto auctions = broker_.get_historical_auctions_single(keys("TAPE"), "AAPL", "2022-10-12", {});
        QCOMPARE(auctions.data->size(), 1);
        QCOMPARE(auctions.data->first().date, "2022-10-12");
        QCOMPARE(auctions.data->first().entries.size(), 2);
        QCOMPARE(auctions.data->first().entries[0].auction_type, "O");
        QCOMPARE(auctions.data->first().entries[0].size, 70.0);
        QCOMPARE(auctions.data->first().entries[1].price, 138.36);
        QCOMPARE(auctions.data->first().entries[1].conditions, QStringList{"M"});
        QCOMPARE(alpaca.sent.last().query("feed"), ""); // auctions come from all exchanges

        alpaca.on("GET /v2/calendar", R"([{"date":"2026-12-24","open":"09:30","close":"13:00","session_open":"0400",
            "session_close":"1700","settlement_date":"2026-12-28"}])");
        const auto days = broker_.get_calendar(keys("TAPE"), "2026-12-24", "2026-12-24");
        QCOMPARE(days.data->first().close, "13:00");
        QCOMPARE(days.data->first().session_open, "04:00");
        QCOMPARE(days.data->first().session_close, "17:00");
        alpaca.on("GET /v2/clock", R"({"timestamp":"2025-06-24T14:15:22-04:00","is_open":true,
            "next_open":"2025-06-25T09:30:00-04:00","next_close":"2025-06-24T16:00:00-04:00"})");
        QVERIFY(broker_.get_clock(keys("TAPE")).data->is_open);
        alpaca.on("GET /v2/stocks/meta/conditions/trade", R"({"@":"Regular Sale","I":"Odd Lot Trade"})");
        QCOMPARE(broker_.get_condition_codes(keys("TAPE"), "trade", "C").data->size(), 2);
        QCOMPARE(alpaca.sent.last().query("tape"), "C");
    }

    void there_is_no_order_book_of_shares() {
        BrokerScript alpaca;
        const auto depth = broker_.get_market_depth(keys("DEPTH"), "AAPL", "NASDAQ");
        QVERIFY(!depth.success && !depth.data);
        QVERIFY(depth.error.contains("not supported"));
        QVERIFY(alpaca.sent.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstBrokerAlpaca)
#include "tst_broker_alpaca.moc"

// The IBKR adapter against answers from IBKR's documentation of its Web API
// (www.interactivebrokers.com/docs/web-api).

#include "BrokerScript.h"
#include "trading/brokers/ibkr/IBKRBroker.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

using namespace fincept::trading;

namespace {

const char* const kPlaced = R"([{"order_id":"1370093239","order_status":"PreSubmitted","encrypt_message":"1"}])";
constexpr qint64 kApple = 265598;
constexpr qint64 kOption = 584891614;
constexpr qint64 kVodafone = 2000001;

// Every test has a gateway of its own: the adapter remembers what it has asked one.
BrokerCredentials account() {
    static int port = 5000;
    BrokerCredentials creds;
    creds.broker_id = "ibkr";
    creds.api_key = creds.user_id = "U1234567";
    creds.access_token = creds.api_secret = QStringLiteral("https://localhost:%1").arg(++port);
    creds.additional_data = R"({"environment":"live"})";
    return creds;
}

UnifiedOrder ticket(OrderSide side, OrderType type, double quantity, double price = 0, double stop = 0) {
    UnifiedOrder order;
    order.symbol = "AAPL";
    order.exchange = "NASDAQ";
    order.side = side;
    order.order_type = type;
    order.quantity = quantity;
    order.price = price;
    order.stop_price = stop;
    order.product_type = ProductType::Margin;
    order.client_order_id = "fin7f3a9c1e4b2d9081";
    return order;
}

QJsonObject with(QJsonObject row, const QJsonObject& more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        row[it.key()] = it.value();
    return row;
}

QByteArray json(const QJsonArray& rows) {
    return QJsonDocument(rows).toJson();
}

QByteArray json(const QJsonObject& row) {
    return QJsonDocument(row).toJson();
}

// A row of /iserver/account/orders.
QJsonObject order_row(int id, const char* side, const char* type, const char* status, double quantity,
                      double filled = 0, double price = 0, const QJsonObject& more = {}) {
    return with({{"acct", "U1234567"},
                 {"conid", kApple},
                 {"orderId", id},
                 {"side", side},
                 {"orderType", type},
                 {"status", status},
                 {"totalSize", quantity},
                 {"filledQuantity", filled},
                 {"remainingQuantity", quantity - filled},
                 {"price", QString::number(price)},
                 {"ticker", "AAPL"},
                 {"secType", "STK"},
                 {"listingExchange", "NASDAQ.NMS"},
                 {"timeInForce", "GTC"},
                 {"orderDesc", QStringLiteral("order %1").arg(id)},
                 {"lastExecutionTime_r", 1702317649000LL}},
                more);
}

QByteArray order_list(const QJsonArray& rows) {
    return json(QJsonObject{{"orders", rows}, {"snapshot", true}});
}

// A row of /portfolio2/{account}/positions.
QJsonObject position_row(qint64 conid, double quantity, double average, double price, const QJsonObject& more = {}) {
    return with({{"conid", QString::number(conid)},
                 {"position", quantity},
                 {"avgPrice", average},
                 {"avgCost", average},
                 {"marketPrice", price},
                 {"marketValue", quantity * price},
                 {"currency", "USD"},
                 {"unrealizedPnl", quantity * (price - average)},
                 {"realizedPnl", 0.0},
                 {"assetClass", "STK"}},
                more);
}

QByteArray state(const char* word, const QJsonObject& more = {}) {
    return json(with({{"order_status", word},
                      {"conid", kApple},
                      {"side", "S"},
                      {"tif", "GTC"},
                      {"total_size", "100"},
                      {"order_type", "LIMIT"},
                      {"cannot_cancel_order", false}},
                     more));
}

QByteArray question(const char* number, const char* text) {
    return json(QJsonArray{QJsonObject{{"id", QStringLiteral("q-%1").arg(QLatin1String(number))},
                                       {"message", QJsonArray{text}},
                                       {"messageIds", QJsonArray{number}},
                                       {"isSuppressed", false}}});
}

QByteArray error(const char* text) {
    return json(QJsonObject{{"error", text}});
}

void script_session(BrokerScript& ibkr) {
    ibkr.on("GET /iserver/accounts", R"({"accounts":["U1234567"],"selectedAccount":"U1234567","isPaper":false})");
    ibkr.on("GET /portfolio/accounts", R"([{"id":"U1234567","currency":"USD"}])");
    ibkr.on("GET /trsrv/stocks", R"({
        "AAPL":[{"name":"APPLE INC","assetClass":"STK","contracts":[
                    {"conid":265598,"exchange":"NASDAQ","isUS":true},{"conid":38708077,"exchange":"MEXI","isUS":false},
                    {"conid":273982664,"exchange":"EBS","isUS":false}]},
                {"name":"LS 1X AAPL","assetClass":"STK","contracts":[{"conid":493546048,"exchange":"LSEETF","isUS":false}]}],
        "BRK B":[{"name":"BERKSHIRE","assetClass":"STK","contracts":[{"conid":72063691,"exchange":"NYSE","isUS":true}]}],
        "VOD":[{"name":"VODAFONE","assetClass":"STK","contracts":[
                    {"conid":2000002,"exchange":"NASDAQ","isUS":true},{"conid":2000001,"exchange":"LSE","isUS":false}]}],
        "FUND":[{"name":"A FUND","assetClass":"STK","contracts":[
                    {"conid":2000011,"exchange":"LSEETF","isUS":false},{"conid":2000012,"exchange":"LSEETF","isUS":false}]}],
        "700":[{"name":"TENCENT","assetClass":"STK","contracts":[{"conid":2000021,"exchange":"SEHK","isUS":false}]}]})");
    ibkr.on("GET /trsrv/secdef", R"({"secdef":[
        {"conid":265598,"currency":"USD","listingExchange":"NASDAQ","assetClass":"STK","ticker":"AAPL","multiplier":0.0},
        {"conid":2000001,"currency":"GBP","listingExchange":"LSE","assetClass":"STK","ticker":"VOD","multiplier":0.0},
        {"conid":2000011,"currency":"GBP","listingExchange":"LSEETF","assetClass":"STK","ticker":"FUND","multiplier":0.0},
        {"conid":2000012,"currency":"USD","listingExchange":"LSEETF","assetClass":"STK","ticker":"FUND","multiplier":0.0},
        {"conid":2000021,"currency":"HKD","listingExchange":"SEHK","assetClass":"STK","ticker":"700","multiplier":0.0},
        {"conid":584891614,"currency":"USD","listingExchange":"AMEX","assetClass":"OPT","ticker":"SPY","multiplier":100.0,
         "expiry":"20250117","putOrCall":"C","strike":"440"},
        {"conid":495512552,"currency":"USD","listingExchange":"GLOBEX","assetClass":"FUT","ticker":"ES","multiplier":50.0}]})");
    ibkr.on("GET /iserver/contract/495512552/info", R"({"local_symbol":"ESZ6"})");
    ibkr.on("GET /iserver/contract/584891614/info", R"({"local_symbol":"SPY   250117C00440000"})");
    ibkr.on("GET /iserver/secdef/search", "[]");
    ibkr.on("GET /iserver/account/orders", order_list({}));
    ibkr.on("GET /iserver/account/trades", "[]");
    ibkr.on("GET /portfolio2/", "[]");
    ibkr.on("GET /iserver/marketdata/snapshot", "[]");
}

} // namespace

class TstBrokerIbkr : public QObject {
    Q_OBJECT

    IBKRBroker broker_;

    // The orders that `order` leads to while `held` is held.
    QJsonArray sent_for(const UnifiedOrder& order, const QJsonArray& held = {}) {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /portfolio2/", json(held));
        ibkr.on("POST /orders", kPlaced);
        const auto placed = broker_.place_order(account(), order);
        const auto posted = ibkr.made("POST /iserver/account/U1234567/orders");
        if (!placed.success || placed.order_id != "1370093239" || posted.size() != 1)
            return {placed.error};
        return posted.first().json().value("orders").toArray();
    }

    QString refusal(const UnifiedOrder& order, const QJsonArray& held = {}) {
        return sent_for(order, held).first().toString();
    }

  private slots:
    void initTestCase() { IBKRBroker::pace = {0, -1, 0, 0}; } // -1: no list is remembered

    // ── Signing in ──

    void signing_in_finds_the_account() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /iserver/auth/status", R"({"authenticated":true,"competing":false,"connected":true})");
        const auto got = broker_.exchange_token(" u1234567 ", "localhost:6001/v1/api/", {});
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.user_id, "U1234567");
        QCOMPARE(got.access_token, "https://localhost:6001");
        QCOMPARE(ibkr.sent.first().url, "https://localhost:6001/v1/api/iserver/auth/status");
        QCOMPARE(ibkr.sent.first().body, "{}");
        QVERIFY(!ibkr.sent.first().headers.value("User-Agent").isEmpty());
        BrokerCredentials creds;
        creds.additional_data = got.additional_data;
        QVERIFY(!broker_.is_paper_environment(creds));

        ibkr.change("GET /iserver/accounts",
                    R"({"accounts":["DU1234567"],"selectedAccount":"DU1234567","isPaper":true})");
        creds.additional_data = broker_.exchange_token("DU1234567", "localhost:6002", {}).additional_data;
        QVERIFY(broker_.is_paper_environment(creds));
        QVERIFY(!broker_.is_paper_environment({})); // never by the number alone

        const auto other = broker_.exchange_token("U7654321", "localhost:6002", {});
        QVERIFY(!other.success && other.error.contains("another account"));
        QVERIFY(!broker_.exchange_token(" ", "localhost:6002", {}).success);
    }

    void a_session_is_opened_but_none_is_taken_away() {
        {
            BrokerScript ibkr;
            script_session(ibkr);
            ibkr.on("POST /iserver/auth/status", R"({"authenticated":false,"competing":false,"connected":true})");
            ibkr.on("POST /iserver/auth/ssodh/init", R"({"authenticated":true,"competing":false,"connected":true})");
            QVERIFY(broker_.exchange_token("U1234567", "localhost:6003", {}).success);
            const QJsonObject asked = ibkr.made("POST /iserver/auth/ssodh/init").first().json();
            QCOMPARE(asked, (QJsonObject{{"publish", true}, {"compete", false}}));
        }
        {
            BrokerScript ibkr;
            ibkr.on("POST /iserver/auth/status", R"({"authenticated":false,"competing":true,"connected":true})");
            const auto got = broker_.exchange_token("U1234567", "localhost:6004", {});
            QVERIFY(!got.success && got.error.contains("one at a time"));
            QCOMPARE(ibkr.sent.size(), 1);
        }
        {
            BrokerScript ibkr;
            ibkr.on("POST /iserver/auth/status", R"({"error":"Unauthorized","statusCode":401})", 401);
            const auto got = broker_.exchange_token("U1234567", "localhost:6005", {});
            QVERIFY(!got.success);
            QVERIFY2(got.error.startsWith("You are not signed in") && got.error.contains("https://localhost:6005"),
                     qPrintable(got.error));
        }
        {
            BrokerScript ibkr;
            ibkr.on("POST /iserver/auth/status", {}, 0);
            const auto got = broker_.exchange_token("U1234567", {}, {});
            QVERIFY(!got.success &&
                    got.error.contains("Client Portal Gateway does not answer at https://localhost:5000"));
        }
    }

    void the_session_is_looked_after() {
        BrokerScript ibkr;
        script_session(ibkr);
        const auto creds = account();
        ibkr.on("POST /iserver/auth/status", R"({"authenticated":true})");
        QCOMPARE(broker_.validate_session(creds).status, SessionCheck::Status::Valid);
        ibkr.change("POST /iserver/auth/status", R"({"authenticated":false,"connected":true})");
        QCOMPARE(broker_.validate_session(creds).status, SessionCheck::Status::Expired);
        ibkr.on("POST /iserver/auth/ssodh/init", R"({"authenticated":true})");
        const auto again = broker_.refresh_session(creds);
        QVERIFY(broker_.supports_silent_refresh() && again.success);
        QCOMPARE(again.access_token, creds.access_token);
        ibkr.change("POST /iserver/auth/status", R"({"error":"Unauthorized"})", 401);
        QCOMPARE(broker_.validate_session(creds).status, SessionCheck::Status::Expired);
        for (const int status : {0, 503}) {
            ibkr.change("POST /iserver/auth/status", {}, status);
            QCOMPARE(broker_.validate_session(creds).status, SessionCheck::Status::Inconclusive);
        }
        ibkr.change("GET /portfolio/U1234567/summary", R"({"error":"not authenticated"})", 500);
        QVERIFY(broker_.get_funds(creds).error.startsWith("[TOKEN_EXPIRED]"));
        ibkr.change("GET /portfolio/U1234567/summary", {}, 503);
        QVERIFY(!broker_.get_funds(creds).error.contains("TOKEN_EXPIRED"));
    }

    void one_of_several_accounts() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/accounts", R"({"accounts":["U1111111","U1234567"],"selectedAccount":"U1111111"})");
        ibkr.on("POST /iserver/account", R"({"set":true,"acctId":"U1234567"})");
        ibkr.change("GET /iserver/account/orders",
                    order_list({order_row(1, "BUY", "Limit", "Submitted", 5, 0, 100),
                                order_row(2, "BUY", "Limit", "Submitted", 5, 0, 100, {{"acct", "U1111111"}})}));
        const auto creds = account();
        const auto orders = broker_.get_orders(creds);
        QCOMPARE(orders.data->size(), 1);
        QCOMPARE(ibkr.sent.at(1).json().value("acctId").toString(), "U1234567"); // chosen before the question
        broker_.get_orders(creds);
        QCOMPARE(ibkr.made("POST /iserver/account").size(), 1); // and only once
    }

    // ── Instruments ──

    void a_name_finds_its_number_data() {
        QTest::addColumn<QString>("symbol");
        QTest::addColumn<qint64>("conid");
        QTest::newRow("a US share") << "AAPL" << kApple;
        QTest::newRow("whatever US exchange") << "NYSE:AAPL" << kApple;
        QTest::newRow("in Zurich") << "SIX:AAPL" << qint64(273982664);
        QTest::newRow("a class of shares") << "BRK.B" << qint64(72063691);
        QTest::newRow("London, by its suffix") << "VOD.L" << kVodafone;
        QTest::newRow("a US line of it") << "VOD" << qint64(2000002);
        QTest::newRow("a fund in pounds") << "LSE:FUND" << qint64(2000011);
        QTest::newRow("a fund in dollars") << "LSE_USD:FUND" << qint64(2000012);
        QTest::newRow("Hong Kong") << "0700.HK" << qint64(2000021);
        QTest::newRow("its number typed in") << "NASDAQ:XYZ:4711" << qint64(4711);
    }

    void a_name_finds_its_number() {
        QFETCH(QString, symbol);
        QFETCH(qint64, conid);
        BrokerScript ibkr;
        script_session(ibkr);
        if (symbol.startsWith("SIX"))
            ibkr.change("GET /trsrv/secdef", R"({"secdef":[{"conid":273982664,"currency":"CHF","listingExchange":"EBS",
                "assetClass":"STK","ticker":"AAPL","multiplier":0.0}]})");
        ibkr.on("GET /iserver/marketdata/snapshot?conids=" + QString::number(conid) + '&',
                json(QJsonArray{QJsonObject{{"conid", conid}, {"31", "10.5"}, {"7741", "10.0"}}}));
        const auto creds = account();
        for (int i = 0; i < 2; ++i) {
            const auto quotes = broker_.get_quotes(creds, {symbol});
            QVERIFY2(quotes.success, qPrintable(quotes.error));
            QCOMPARE(quotes.data->size(), 1);
            QCOMPARE(quotes.data->first().symbol, symbol); // as it was asked for
            QCOMPARE(quotes.data->first().ltp, 10.5);
        }
        QVERIFY(ibkr.made("GET /trsrv/stocks").size() <= 1); // looked up once
    }

    void what_ibkr_does_not_have() {
        BrokerScript ibkr;
        script_session(ibkr);
        const auto creds = account();
        const auto none = broker_.get_quotes(creds, {"NOPE"});
        QVERIFY(!none.success && none.error.contains("does not have a share NOPE"));
        const auto elsewhere = broker_.get_quotes(creds, {"PARIS:AAPL"});
        QVERIFY2(!elsewhere.success && elsewhere.error.contains("not on PARIS"), qPrintable(elsewhere.error));
        const auto asked = ibkr.made("GET /trsrv/stocks").size();
        broker_.get_quotes(creds, {"NOPE"});
        QCOMPARE(ibkr.made("GET /trsrv/stocks").size(), asked); // not again at every poll
        // That it could not be asked says nothing about the share.
        ibkr.change("GET /trsrv/stocks", {}, 503);
        QVERIFY(!broker_.get_quotes(creds, {"MAYBE"}).success);
        ibkr.change("GET /trsrv/stocks", R"({"MAYBE":[{"contracts":[{"conid":31,"exchange":"NYSE","isUS":true}]}]})");
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":31,"31":"5"}])");
        QVERIFY(broker_.get_quotes(creds, {"MAYBE"}).success);
    }

    void an_option_is_found_in_three_steps() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/secdef/search", R"([{"conid":"416904","symbol":"SPX","restricted":"IND","sections":[
            {"secType":"IND"},{"secType":"OPT","months":"NOV26;DEC26;JAN27","exchange":"SMART;CBOE"}]}])");
        ibkr.on("GET /iserver/secdef/strikes", R"({"call":[6000.0],"put":[6000.0]})");
        ibkr.on("GET /iserver/secdef/info", R"([
            {"conid":1,"maturityDate":"20261217","tradingClass":"SPX","multiplier":"100","currency":"USD","desc2":"DEC 17 26 6000 Call (AM) "},
            {"conid":2,"maturityDate":"20261211","tradingClass":"SPXW","multiplier":"100","currency":"USD"},
            {"conid":3,"maturityDate":"20261218","tradingClass":"SPXW","multiplier":"100","currency":"USD"}])");
        ibkr.on("POST /orders", kPlaced);
        const auto creds = account();
        UnifiedOrder order = ticket(OrderSide::Buy, OrderType::Limit, 2, 12.5);
        order.symbol = "SPXW  261218C06000000";
        order.exchange = "US";
        const auto placed = broker_.place_order(creds, order);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(ibkr.made("POST /orders").first().json().value("orders")[0]["conid"].toInt(), 3);
        QCOMPARE(ibkr.made("GET /iserver/secdef/search").first().query("symbol"), "SPX");
        const SentRequest info = ibkr.made("GET /iserver/secdef/info").first();
        QCOMPARE(info.query("conid"), "416904");
        QCOMPARE(info.query("month"), "DEC26");
        QCOMPARE(info.query("strike"), "6000");
        QCOMPARE(info.query("right"), "C");
        order.symbol = "SPX261218C06000000"; // settled in the morning: IBKR names the day before
        QVERIFY(broker_.place_order(creds, order).success);
        QCOMPARE(ibkr.made("POST /orders").last().json().value("orders")[0]["conid"].toInt(), 1);
        order.symbol = "SPXW261219C06000000"; // no such day
        QVERIFY(broker_.place_order(creds, order).error.contains("does not have the option"));
        QCOMPARE(ibkr.made("POST /orders").size(), 2);
    }

    // ── Orders ──

    void order_types_data() {
        QTest::addColumn<OrderType>("type");
        QTest::addColumn<QString>("validity");
        QTest::addColumn<bool>("amo");
        QTest::addColumn<QJsonObject>("expected");
        const auto terms = [](const char* type, const char* tif, const QJsonObject& more = {}) {
            return with({{"orderType", type}, {"tif", tif}}, more);
        };
        QTest::newRow("market") << OrderType::Market << "DAY" << false << terms("MKT", "DAY");
        QTest::newRow("limit") << OrderType::Limit << "GTC" << false << terms("LMT", "GTC", {{"price", 185.5}});
        QTest::newRow("stop: its trigger is the price")
            << OrderType::StopLoss << "GTC" << false << terms("STP", "GTC", {{"price", 180.0}});
        QTest::newRow("stop with a limit") << OrderType::StopLossLimit << "" << false
                                           << terms("STOP_LIMIT", "DAY", {{"price", 185.5}, {"auxPrice", 180.0}});
        QTest::newRow("at once") << OrderType::Limit << "IOC" << false << terms("LMT", "IOC", {{"price", 185.5}});
        QTest::newRow("at the open") << OrderType::Market << "OPG" << false << terms("MKT", "OPG");
        QTest::newRow("at the close") << OrderType::Market << "CLS" << false << terms("MOC", "DAY");
        QTest::newRow("at the close, limited")
            << OrderType::Limit << "CLS" << false << terms("LOC", "DAY", {{"price", 185.5}});
        QTest::newRow("outside regular hours")
            << OrderType::Limit << "DAY" << true << terms("LMT", "DAY", {{"price", 185.5}, {"outsideRTH", true}});
    }

    void order_types() {
        QFETCH(OrderType, type);
        QFETCH(QString, validity);
        QFETCH(bool, amo);
        QFETCH(QJsonObject, expected);
        UnifiedOrder order = ticket(OrderSide::Buy, type, 100, 185.5, 180);
        order.validity = validity;
        order.amo = amo;
        const QJsonArray sent = sent_for(order);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.first().toObject(), with(expected, {{"acctId", "U1234567"},
                                                          {"conid", kApple},
                                                          {"side", "BUY"},
                                                          {"quantity", 100},
                                                          {"cOID", "fin7f3a9c1e4b2d9081"}}));
    }

    void a_stop_and_a_target_go_with_the_order() {
        UnifiedOrder order = ticket(OrderSide::Sell, OrderType::Limit, 10, 190);
        order.stop_loss = 200;
        order.take_profit = 170;
        const QJsonArray sent = sent_for(order);
        QCOMPARE(sent.size(), 3);
        const QJsonObject same{{"acctId", "U1234567"}, {"conid", kApple}, {"side", "BUY"},
                               {"quantity", 10},       {"tif", "GTC"},    {"parentId", "fin7f3a9c1e4b2d9081"}};
        QCOMPARE(sent.at(1).toObject(), with(same, {{"orderType", "STP"}, {"price", 200}}));
        QCOMPARE(sent.at(2).toObject(), with(same, {{"orderType", "LMT"}, {"price", 170}}));
        QVERIFY(refusal(order, {position_row(kApple, 10, 150, 190)}).contains("closes a position"));
        for (const char* validity : {"IOC", "OPG", "CLS"}) {
            order.validity = validity;
            QVERIFY(refusal(order).contains("stop-loss and a target only"));
        }
    }

    void what_cannot_be_ordered() {
        UnifiedOrder order = ticket(OrderSide::Buy, OrderType::Limit, 1.5, 100);
        QVERIFY(refusal(order).contains("whole shares"));
        order = ticket(OrderSide::Buy, OrderType::StopLoss, 1, 0, 100);
        order.validity = "OPG";
        QVERIFY(refusal(order).contains("OPG"));
        order = ticket(OrderSide::Buy, OrderType::Limit, 1, 100);
        order.validity = "GTD";
        QVERIFY(refusal(order).contains("DAY, GTC, IOC, OPG or CLS"));
        for (const OrderType type : {OrderType::Market, OrderType::StopLoss}) {
            order = ticket(OrderSide::Buy, type, 1, 0, 100);
            order.amo = true;
            QVERIFY(refusal(order).contains("Outside regular hours"));
        }
        order = ticket(OrderSide::Buy, OrderType::Market, 1);
        order.instrument_token = "495512552"; // a future: IBKR wants the name of the person with it
        order.symbol = "ESZ6";
        QVERIFY(refusal(order).contains("Only shares and options"));
        order = ticket(OrderSide::Buy, OrderType::Market, 1);
        order.symbol = "NASDAQ:MSFT:265598"; // Apple's number
        QVERIFY(refusal(order).contains("is that of AAPL"));
        QVERIFY(refusal(ticket(OrderSide::Buy, OrderType::Limit, 1, 0)).contains("needs a price"));
    }

    void an_order_that_closes_never_opens() {
        for (const char* source : {"exit_plan:7", "algo_exit:1", "kill_switch"}) {
            UnifiedOrder order = ticket(OrderSide::Sell, OrderType::StopLoss, 10, 0, 90);
            order.source = source;
            QVERIFY(refusal(order).contains("no position"));
            QVERIFY(refusal(order, {position_row(kApple, 5, 100, 95)}).contains("no position"));
            QCOMPARE(sent_for(order, {position_row(kApple, 10, 100, 95)}).size(), 1);
        }
        UnifiedOrder order = ticket(OrderSide::Sell, OrderType::Limit, 10, 90);
        order.source = "ticket";
        QCOMPARE(sent_for(order).size(), 1); // a short sale is the user's to make
    }

    void harmless_questions_are_answered() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders", question("o163", "The following order \"BUY 5 AAPL NASDAQ.NMS @ 150.0\" price exceeds "
                                                 "\nthe Percentage constraint of 3%.\nAre you sure you want to submit "
                                                 "this order?"));
        ibkr.on("POST /iserver/reply/q-o163",
                question("o10153", "<h4>Confirm Mandatory Cap Price</h4>IB may set a cap."));
        ibkr.on("POST /iserver/reply/q-o10153", kPlaced);
        const auto placed = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 150));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "1370093239");
        QVERIFY2(placed.note.contains("Percentage constraint of 3%. Are you sure") &&
                     placed.note.contains("Confirm Mandatory Cap Price IB may set a cap."),
                 qPrintable(placed.note));
        // Anything in between would have cancelled the order.
        QStringList last;
        for (const SentRequest& request : ibkr.sent.last(3))
            last.append(request.url.section("/v1/api", 1) + ' ' + QString::fromUtf8(request.body).left(18));
        QCOMPARE(last.at(0).section(' ', 0, 0), "/iserver/account/U1234567/orders");
        QCOMPARE(last.at(1), "/iserver/reply/q-o163 {\"confirmed\":true}");
        QCOMPARE(last.at(2), "/iserver/reply/q-o10153 {\"confirmed\":true}");
    }

    void other_questions_are_the_users() {
        for (const auto& [number, text] :
             {std::pair("o403", "This order will most likely trigger and fill immediately."),
              std::pair("o10336", "This security has limited liquidity."), std::pair("o0", "Something quite new.")}) {
            BrokerScript ibkr;
            script_session(ibkr);
            ibkr.on("POST /orders", question(number, text));
            ibkr.on("POST /iserver/reply/", R"({"error":"Order not confirmed "})");
            const auto placed = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::StopLoss, 5, 0, 150));
            QVERIFY(!placed.success);
            QVERIFY2(placed.error.contains(text) && placed.error.contains("was not sent"), qPrintable(placed.error));
            QCOMPARE(ibkr.made("POST /iserver/reply/").first().json().value("confirmed"), QJsonValue(false));
        }
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders", R"({"orderId":123456789,"reqId":"22170","text":"Use the Price Management Algo?",
            "options":["Use on this order","Always use","Do not use"],"type":"M","messageId":"p12","prompt":true})");
        QCOMPARE(broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 350)).error,
                 "Use the Price Management Algo?");
        ibkr.change("POST /orders", R"({"error":"We cannot accept an order at the limit price you selected."})");
        const auto refused = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 350));
        QVERIFY(!refused.success && refused.error.startsWith("We cannot accept"));
        // A warning about stops had no number of its own once.
        ibkr.change("POST /orders", question("o0", "You are about to submit a stop order. Please be aware"));
        ibkr.on("POST /iserver/reply/", kPlaced);
        QVERIFY(broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::StopLoss, 5, 0, 350)).success);
    }

    void an_order_is_never_sent_twice() {
        for (const bool there : {true, false}) {
            for (const bool question_lost : {true, false}) {
                BrokerScript ibkr;
                script_session(ibkr);
                ibkr.on("POST /orders", question_lost ? question("o163", "Far away") : QByteArray(),
                        question_lost ? 200 : 0);
                ibkr.on("POST /iserver/reply/", {}, 503);
                if (there)
                    ibkr.change("GET /iserver/account/orders",
                                order_list({order_row(77, "BUY", "Limit", "Submitted", 5, 0, 150,
                                                      {{"order_ref", "fin7f3a9c1e4b2d9081"}})}));
                const auto placed = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 150));
                QCOMPARE(ibkr.made("POST /iserver/account/U1234567/orders").size(), 1);
                QCOMPARE(placed.success, there);
                QCOMPARE(placed.order_id, there ? "77" : "");
                QCOMPARE(placed.error.contains("outcome unknown"), !there);
            }
        }
        // What was never asked cannot have been done.
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/accounts", {}, 0);
        const auto refused = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 150));
        QVERIFY(!refused.success);
        QVERIFY(ibkr.made("POST /orders").isEmpty());
        QVERIFY(!refused.error.contains("It may have been done"));
    }

    void a_stop_with_a_limit_has_two_names() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders", R"({"error":"Unknown order type"})", 400);
        ibkr.on("POST /orders", kPlaced);
        QVERIFY(broker_.place_order(account(), ticket(OrderSide::Sell, OrderType::StopLossLimit, 5, 94, 95)).success);
        QCOMPARE(ibkr.made("POST /orders").last().json().value("orders")[0]["orderType"].toString(), "STP LMT");
        ibkr.change("POST /orders", R"({"error":"Unknown order type"})", 400);
        QVERIFY(!broker_.place_order(account(), ticket(OrderSide::Sell, OrderType::Limit, 5, 94)).success);
        QCOMPARE(ibkr.made("POST /orders").size(), 3); // no other name for that one
    }

    void an_inactive_order_is_not_a_placed_one() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders", R"([{"order_id":"5","order_status":"Inactive"}])");
        ibkr.on("GET /iserver/account/order/status/5",
                state("Inactive", {{"cannot_cancel_order", true}, {"order_status_description", "No funds"}}));
        const auto refused = broker_.place_order(account(), ticket(OrderSide::Buy, OrderType::Limit, 5, 150));
        QVERIFY(!refused.success && refused.error.contains("No funds"));
        ibkr.change("GET /iserver/account/order/status/5",
                    state("Inactive", {{"order_status_description", "Looking for shares to sell"}}));
        const auto waits = broker_.place_order(account(), ticket(OrderSide::Sell, OrderType::Limit, 5, 150));
        QVERIFY(waits.success && waits.note.contains("not working yet") && waits.note.contains("Looking for shares"));
    }

    void half_a_bracket_is_told() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders", kPlaced);
        UnifiedOrder order = ticket(OrderSide::Buy, OrderType::Market, 5);
        order.stop_loss = 90;
        const auto placed = broker_.place_order(account(), order);
        QVERIFY(placed.success && placed.note.contains("not its stop-loss"));
    }

    void changing_an_order_sends_all_of_it() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("GET /iserver/account/order/status/9", state("Submitted", {{"outside_rth", true}}));
        ibkr.on("POST /iserver/account/U1234567/order/9", R"([{"order_id":"9","order_status":"Submitted"}])");
        const auto creds = account();
        OrderChange change;
        change.now.order_id = "9";
        change.now.order_type = "STOP_LOSS";
        change.type = OrderType::Limit; // a stop that has become the target
        change.quantity = 80;
        change.price = 210;
        const auto changed = broker_.change_order(creds, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "9");
        const QJsonObject wanted{{"acctId", "U1234567"}, {"conid", kApple},    {"side", "SELL"}, {"quantity", 80},
                                 {"tif", "GTC"},         {"orderType", "LMT"}, {"price", 210},   {"outsideRTH", true}};
        QCOMPARE(ibkr.made("POST /iserver/account/U1234567/order/9").first().json(), wanted);

        ibkr.change("POST /iserver/account/U1234567/order/9", error("OrderID 9 doesn't exist"));
        QVERIFY(broker_.change_order(creds, change).error.contains("doesn't exist"));
        ibkr.change("POST /iserver/account/U1234567/order/9", {}, 0);
        QVERIFY(broker_.change_order(creds, change).error.contains("outcome unknown"));
        ibkr.change("GET /iserver/account/order/status/9", state("Submitted", {{"order_not_editable", true}}));
        QVERIFY(!broker_.change_order(creds, change).success);
        change.now.order_type = "TRAILING STOP";
        QVERIFY(broker_.change_order(creds, change).error.contains("IBKR's own programs"));
        QCOMPARE(ibkr.made("POST /iserver/account/U1234567/order/9").size(), 3);
    }

    void cancelling() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("DELETE /order/9",
                R"({"msg":"Request was submitted","order_id":9,"conid":265598,"account":"U1234567"})");
        ibkr.on("DELETE /order/8", error("OrderID 8 doesn't exist"));
        const auto creds = account();
        QVERIFY(broker_.cancel_order(creds, "9").success);
        QCOMPARE(ibkr.made("DELETE ").first().url.section("/v1/api", 1), "/iserver/account/U1234567/order/9");
        const auto gone = broker_.cancel_order(creds, "8"); // comes with HTTP 200
        QVERIFY(!gone.success && gone.error.contains("doesn't exist"));

        // All at once, and then one by one what is still there.
        ibkr.change(
            "GET /iserver/account/orders",
            order_list({order_row(1, "BUY", "Limit", "Submitted", 5), order_row(2, "BUY", "Limit", "Submitted", 5),
                        order_row(3, "BUY", "Limit", "Cancelled", 5), order_row(4, "BUY", "Limit", "Submitted", 5)}));
        broker_.get_orders(creds);
        ibkr.on("DELETE /order/-1", R"({"msg":"Request was submitted","order_id":-1})");
        ibkr.on("DELETE /order/2", R"({"msg":"Request was submitted","order_id":2})");
        ibkr.on("DELETE /order/4", R"({"error":"Order cannot be cancelled"})");
        ibkr.on("GET /iserver/account/order/status/4", state("Submitted"));
        ibkr.change(
            "GET /iserver/account/orders",
            order_list({order_row(1, "BUY", "Limit", "Cancelled", 5), order_row(2, "BUY", "Limit", "Submitted", 5),
                        order_row(3, "BUY", "Limit", "Cancelled", 5), order_row(4, "BUY", "Limit", "Submitted", 5)}));
        const auto all = broker_.cancel_all_orders(creds);
        QVERIFY(all.success);
        QCOMPARE(all.data->canceled_order_ids, (QStringList{"1", "2"})); // 3 was cancelled before
        QCOMPARE(all.data->failed.size(), 1);
        QCOMPARE(all.data->total_attempted, 3);
    }

    void the_order_book() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/account/orders", R"({"orders":[],"snapshot":false})"); // only being fetched
        ibkr.on("GET /iserver/account/orders",
                order_list({order_row(1, "SELL", "Market", "Filled", 5, 5, 0, {{"avgPrice", "192.26"}}),
                            order_row(2, "BUY", "Limit", "Submitted", 100, 40, 185.5),
                            order_row(3, "SELL", "Stop", "PreSubmitted", 10, 0, 180),
                            order_row(4, "SELL", "Stop Limit", "Submitted", 10, 0, 179),
                            order_row(5, "BUY", "Limit", "Cancelled", 10, 0, 1,
                                      {{"order_cancellation_by_system_reason", "No permission"}}),
                            order_row(6, "BUY", "Limit", "Inactive", 10, 0, 1),
                            order_row(7, "BUY", "Limit", "PreSubmitted", 10, 0, 1),
                            order_row(8, "BUY", "Limit", "PendingCancel", 10, 0, 1),
                            order_row(9, "BUY", "Trailing Stop", "PreSubmitted", 1, 0, 1, {{"conid", kOption}})}));
        ibkr.on("GET /iserver/account/order/status/4",
                state("Submitted", {{"limit_price", "179.00"}, {"stop_price", "180.00"}}));
        ibkr.on("GET /iserver/account/order/status/6", state("Inactive", {{"cannot_cancel_order", true}}));
        const auto creds = account();
        const auto orders = broker_.get_orders(creds);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(ibkr.made("GET /iserver/account/orders").size(), 2);
        QCOMPARE(orders.data->size(), 9);
        QStringList states;
        for (const BrokerOrderInfo& order : *orders.data)
            states.append(order.status);
        QCOMPARE(states, (QStringList{"filled", "partial", "trigger_pending", "trigger_pending", "cancelled",
                                      "rejected", "pending", "open", "pending"}));
        const BrokerOrderInfo& done = orders.data->first();
        QCOMPARE(done.order_id, "1");
        QCOMPARE(done.symbol, "AAPL");
        QCOMPARE(done.exchange, "NASDAQ");
        QCOMPARE(done.side, "sell");
        QCOMPARE(done.order_type, order_type_str(OrderType::Market));
        QCOMPARE(done.avg_price, 192.26);
        QCOMPARE(done.timestamp, "2023-12-11T18:00:49.000Z");
        QCOMPARE(orders.data->at(1).price, 185.5);
        QCOMPARE(orders.data->at(1).filled_qty, 40.0);
        QCOMPARE(orders.data->at(2).stop_price, 180.0);
        QCOMPARE(orders.data->at(2).trigger_price, 180.0);
        QCOMPARE(orders.data->at(2).price, 0.0);
        QCOMPARE(orders.data->at(3).stop_price, 180.0);
        QCOMPARE(orders.data->at(3).price, 179.0);
        QCOMPARE(orders.data->at(4).message, "No permission");
        QVERIFY(orders.data->at(7).message.contains("can still fill"));
        QCOMPARE(orders.data->at(8).order_type, "TRAILING STOP");
        QCOMPARE(orders.data->at(8).symbol, "SPY250117C00440000");
        QCOMPARE(orders.data->at(8).exchange, "US");
        broker_.get_orders(creds);
        QCOMPARE(ibkr.made("GET /iserver/account/order/status/").size(), 2); // not at every look

        ibkr.change("GET /iserver/account/orders", "{}");
        const auto broken = broker_.get_orders(account());
        QVERIFY(!broken.success); // never an empty list
    }

    void executions() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/account/trades", R"([
            {"execution_id":"0000e0d5.6576fd38.01.01","symbol":"AAPL","side":"S","trade_time_r":1702317649000,"size":5.0,
             "price":"192.26","order_ref":"Order123","account":"U1234567","sec_type":"STK","listing_exchange":"NASDAQ.NMS",
             "conid":265598,"order_id":1743789},
            {"execution_id":"x","side":"B","size":1,"price":"58.01","account":"U1234567","conid":584891614,"trade_time_r":1702317650000},
            {"execution_id":"y","side":"A","size":1,"price":"0","account":"U1234567","conid":584891614},
            {"execution_id":"z","side":"B","size":1,"price":"5","account":"U7654321","conid":265598}])");
        const auto fills = broker_.get_fills(account());
        QCOMPARE(fills.data->size(), 2);
        const BrokerFill& first = fills.data->first();
        QCOMPARE(first.fill_id, "0000e0d5.6576fd38.01.01");
        QCOMPARE(first.order_id, "1743789");
        QCOMPARE(first.symbol, "AAPL");
        QCOMPARE(first.exchange, "NASDAQ");
        QCOMPARE(first.side, OrderSide::Sell);
        QCOMPARE(first.quantity, 5.0);
        QCOMPARE(first.price, 192.26);
        QCOMPARE(first.timestamp, "2023-12-11T18:00:49.000Z");
        QCOMPARE(fills.data->last().symbol, "SPY250117C00440000");
    }

    void margin_before_the_order() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders/whatif", R"({"amount":{"amount":"1,977.60 USD (10 Shares) ","commission":"1 USD",
            "total":"1,978.60 USD"},"initial":{"current":"116,965","change":"1,652","after":"118,617"},"warn":null,"error":null})");
        const auto creds = account();
        const auto margin = broker_.get_order_margins(creds, ticket(OrderSide::Buy, OrderType::Limit, 10, 197.76));
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 1652.0);
        QVERIFY(ibkr.made("POST /iserver/account/U1234567/orders").size() == 1); // the preview alone
        ibkr.change("POST /orders/whatif", R"({"initial":null,"error":"You have no permission to trade this."})");
        QVERIFY(broker_.get_order_margins(creds, ticket(OrderSide::Buy, OrderType::Limit, 10, 197.76))
                    .error.contains("no permission"));
    }

    // ── Positions and money ──

    void what_is_held() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change(
            "GET /portfolio2/",
            json(QJsonArray{position_row(kApple, 10, 150, 160),
                            position_row(kOption, -2, 58.010401, 95.70706175,
                                         {{"marketValue", -19141.41},
                                          {"unrealizedPnl", -7539.34},
                                          {"avgCost", 5801.0401},
                                          {"assetClass", "OPT"},
                                          {"description", "SPY    JAN2025 440 C [SPY   250117C00440000 100]"}}),
                            position_row(kVodafone, 1000, 0.70, 0.75, {{"currency", "GBP"}}),
                            position_row(72063691, 0, 0, 480, {{"realizedPnl", 125.5}, {"description", "BRK B"}}),
                            position_row(4712, 0, 0, 480)}));
        ibkr.on("GET /iserver/marketdata/snapshot", R"([
            {"conid":265598,"31":"160.10","7741":"158.0","7920":"20.5"},{"conid":584891614,"31":"95.7","7920":"-300"},
            {"conid":2000001,"31":"75.00","7920":"8"},{"conid":72063691,"31":"C480","7920":"99"}])");
        const auto creds = account();
        const auto positions = broker_.get_positions(creds);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 4);

        const BrokerPosition& share = positions.data->at(0);
        QCOMPARE(share.symbol, "AAPL");
        QCOMPARE(share.exchange, "NASDAQ");
        QCOMPARE(share.quantity, 10.0);
        QCOMPARE(share.side, "LONG");
        QCOMPARE(share.avg_price, 150.0);
        QCOMPARE(share.ltp, 160.0);
        QCOMPARE(share.pnl, 100.0);
        QCOMPARE(share.multiplier, 1.0);
        QCOMPARE(share.instrument_token, "265598");
        QCOMPARE(share.day_pnl.value_or(0), 20.5);

        // An option: the prices are for one share, the money is for the 100 of a contract.
        const BrokerPosition& option = positions.data->at(1);
        QCOMPARE(option.symbol, "SPY250117C00440000");
        QCOMPARE(option.quantity, -2.0);
        QCOMPARE(option.side, "SHORT");
        QCOMPARE(option.avg_price, 58.010401);
        QCOMPARE(option.multiplier, 100.0);
        QCOMPARE(option.pnl, -7539.34);
        QVERIFY(std::abs(gain_per_point(option) * (option.ltp - option.avg_price) - option.pnl) < 0.01);
        QVERIFY(option.pnl_pct < -64 && option.pnl_pct > -66);
        QCOMPARE(option.day_pnl.value_or(0), -300.0);

        // London: quoted in pence, kept in pounds.
        const BrokerPosition& london = positions.data->at(2);
        QCOMPARE(london.exchange, "LSE");
        QCOMPARE(london.ltp, 75.0);
        QCOMPARE(london.avg_price, 70.0);
        QCOMPARE(london.multiplier, 0.01);
        QVERIFY(std::abs(london.pnl - 50.0) < 1e-9 && std::abs(gain_per_point(london) * 5 - 50.0) < 1e-9);
        QVERIFY(!london.day_pnl); // in pounds or in dollars? IBKR does not say

        const BrokerPosition& closed = positions.data->at(3);
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, 125.5);
        QCOMPARE(closed.day_pnl.value_or(0), 99.0);

        QCOMPARE(broker_.get_holdings(creds).data->size(), 0); // counted once
        ibkr.change("GET /portfolio2/", R"({"error":"account not found"})", 500);
        QVERIFY(!broker_.get_positions(creds).success);
    }

    void money() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("GET /portfolio/U1234567/summary", R"({"netliquidation":{"amount":206415.5,"currency":"EUR"},
            "availablefunds":{"amount":205266.9,"currency":"EUR"},"initmarginreq":{"amount":268.4,"currency":"EUR"},
            "grosspositionvalue":{"amount":659.6,"currency":"EUR"}})");
        const auto creds = account();
        const auto funds = broker_.get_funds(creds);
        QCOMPARE(funds.data->total_balance, 206415.5);
        QCOMPARE(funds.data->available_balance, 205266.9);
        QCOMPARE(funds.data->used_margin, 268.4);
        QCOMPARE(funds.data->raw_data.value("currency").toString(), "EUR");
        ibkr.change("GET /portfolio/U1234567/summary", "{}");
        QVERIFY(!broker_.get_funds(creds).success);
    }

    BrokerPosition apple(double quantity) {
        BrokerPosition position;
        position.symbol = "AAPL";
        position.exchange = "NASDAQ";
        position.quantity = quantity;
        position.instrument_token = QString::number(kApple);
        return position;
    }

    void closing_a_position() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, -30, 150, 160)}));
        ibkr.on("POST /orders", kPlaced);
        const auto creds = account();
        const auto closed = broker_.close(creds, apple(-30));
        QVERIFY2(closed.success, qPrintable(closed.error));
        const QJsonObject sent = ibkr.made("POST /orders").first().json().value("orders")[0].toObject();
        QCOMPARE(sent.value("side").toString(), "BUY");
        QCOMPARE(sent.value("quantity").toInt(), 30);
        QCOMPARE(sent.value("orderType").toString(), "MKT");
        QCOMPARE(sent.value("tif").toString(), "DAY");
        // It is gone, or is another one: nothing may be opened.
        for (const double now : {0.0, 30.0, -10.0}) {
            ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, now, 150, 160)}));
            QVERIFY(!broker_.close(creds, apple(-30)).success);
        }
        QCOMPARE(ibkr.made("POST /orders").size(), 1);
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, 2.5, 150, 160)}));
        QVERIFY(broker_.close(creds, apple(2.5)).note.contains("0.5 of a share is left"));
        QCOMPARE(ibkr.made("POST /orders").last().json().value("orders")[0]["quantity"].toInt(), 2);
    }

    void its_exits_go_with_the_position() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, 100, 150, 160)}));
        ibkr.change("GET /iserver/account/orders",
                    order_list({order_row(1, "SELL", "Stop", "PreSubmitted", 100, 0, 140),
                                order_row(2, "SELL", "Limit", "Submitted", 100, 0, 180),
                                order_row(3, "BUY", "Limit", "Submitted", 100, 0, 120),
                                order_row(4, "SELL", "Limit", "Submitted", 5, 0, 700, {{"conid", kOption}})}));
        ibkr.on("DELETE /order/1", R"({"msg":"Request was submitted","order_id":1})");
        ibkr.on("DELETE /order/2", error("OrderID 2 doesn't exist")); // went with the first
        ibkr.on("GET /iserver/account/order/status/1", state("PendingCancel"));
        ibkr.on("GET /iserver/account/order/status/1", state("Cancelled"));
        ibkr.on("GET /iserver/account/order/status/2", state("Cancelled"));
        ibkr.on("POST /orders", kPlaced);
        const auto creds = account();
        const auto part = broker_.close(creds, apple(40));
        QVERIFY(!part.success && part.error.contains("Orders for 100 of AAPL"));
        QVERIFY(ibkr.made("DELETE ").isEmpty());
        const auto all = broker_.close(creds, apple(100));
        QVERIFY2(all.success && all.note.isEmpty(), qPrintable(all.error + all.note));
        QCOMPARE(ibkr.made("DELETE ").size(), 2);
        QCOMPARE(ibkr.sent.last().method, "POST"); // sold only after they were gone
        // The stop has filled at the last moment.
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, 100, 150, 160)}));
        ibkr.on("GET /portfolio2/", "[]");
        const auto late = broker_.close(creds, apple(100));
        QVERIFY(late.success && late.note.contains("has just closed the position"));
        QCOMPARE(ibkr.made("POST /orders").size(), 1);
    }

    // ── Trigger orders ──

    static GttOrder exits(double stop, double target, double stop_limit = 0) {
        GttOrder order;
        order.symbol = "AAPL";
        order.exchange = "NASDAQ";
        order.last_price = 160;
        for (const auto& [trigger, limit] : {std::pair(stop, stop_limit), std::pair(target, target)}) {
            if (trigger > 0)
                order.triggers.append({trigger, limit, 100, OrderSide::Sell,
                                       limit > 0 ? OrderType::Limit : OrderType::Market, ProductType::Margin});
        }
        order.type = order.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
        return order;
    }

    void a_pair_waits_at_ibkr() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.on("POST /orders",
                R"([{"order_id":"11","order_status":"PreSubmitted"},{"order_id":"12","order_status":"Submitted"}])");
        const auto creds = account();
        QVERIFY(broker_.gtt_place(creds, exits(140, 180)).error.contains("no position"));
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, 100, 150, 160)}));
        const auto placed = broker_.gtt_place(creds, exits(140, 180));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QVERIFY(placed.gtt_id.startsWith("exit-"));
        const QJsonArray sent = ibkr.made("POST /orders").first().json().value("orders").toArray();
        QCOMPARE(sent.size(), 2);
        const QJsonObject same{{"acctId", "U1234567"}, {"conid", kApple}, {"side", "SELL"},
                               {"quantity", 100},      {"tif", "GTC"},    {"isSingleGroup", true}};
        QCOMPARE(sent.at(0).toObject(),
                 with(same, {{"orderType", "STP"}, {"price", 140}, {"cOID", QString(placed.gtt_id + "-1")}}));
        QCOMPARE(sent.at(1).toObject(),
                 with(same, {{"orderType", "LMT"}, {"price", 180}, {"cOID", QString(placed.gtt_id + "-2")}}));

        const auto listed = [&](const char* first, const char* second, double filled = 0) {
            ibkr.change("GET /iserver/account/orders",
                        order_list({order_row(11, "SELL", "Stop", first, 100, filled, 140,
                                              {{"order_ref", QString(placed.gtt_id + "-1")}}),
                                    order_row(12, "SELL", "Limit", second, 100, 0, 180,
                                              {{"order_ref", QString(placed.gtt_id + "-2")}}),
                                    order_row(13, "SELL", "Limit", "Submitted", 100, 0, 999)}));
            return broker_.gtt_list(creds);
        };
        const auto list = listed("PreSubmitted", "Submitted");
        QCOMPARE(list.data->size(), 1); // an ordinary order is none
        const GttOrder& order = list.data->first();
        QCOMPARE(order.gtt_id, placed.gtt_id);
        QCOMPARE(order.status, "active");
        QCOMPARE(order.symbol, "AAPL");
        QCOMPARE(order.type, GttOrderType::OCO);
        QCOMPARE(order.triggers.first().trigger_price, 140.0);
        QCOMPARE(order.triggers.last().trigger_price, 180.0);
        QCOMPARE(order.triggers.last().quantity, 100.0);
        QCOMPARE(broker_.gtt_get(creds, placed.gtt_id).data->gtt_id, placed.gtt_id);

        ibkr.on("GET /iserver/account/order/status/", state("Submitted"));
        ibkr.on("POST /iserver/account/U1234567/order/", R"([{"order_id":"11","order_status":"Submitted"}])");
        const auto moved = broker_.gtt_modify(creds, placed.gtt_id, exits(145, 185));
        QVERIFY2(moved.success, qPrintable(moved.error));
        QCOMPARE(moved.data->gtt_id, placed.gtt_id); // its name stays
        const auto changes = ibkr.made("POST /iserver/account/U1234567/order/");
        QCOMPARE(changes.size(), 2);
        QVERIFY(changes.first().url.endsWith("/order/11")); // the stop first
        QCOMPARE(changes.first().json().value("orderType").toString(), "STP");
        QCOMPARE(changes.first().json().value("price").toDouble(), 145.0);
        QCOMPARE(changes.last().json().value("price").toDouble(), 185.0);
        QVERIFY(!broker_.gtt_modify(creds, placed.gtt_id, exits(145, 0)).success);

        // One has filled. Should the other still be there, it is taken away.
        ibkr.on("DELETE /order/", R"({"msg":"Request was submitted","order_id":12})");
        QCOMPARE(listed("Filled", "Cancelled", 100).data->first().status, "triggered");
        QVERIFY(ibkr.made("DELETE ").isEmpty());
        QCOMPARE(listed("Filled", "Submitted", 100).data->first().status, "triggered");
        QVERIFY(ibkr.made("DELETE ").first().url.endsWith("/order/12"));
        QCOMPARE(listed("Cancelled", "Cancelled").data->first().status, "cancelled");
        QVERIFY(broker_.gtt_cancel(creds, "exit-other").error.contains("does not list"));
        listed("PreSubmitted", "Submitted");
        QVERIFY(broker_.gtt_cancel(creds, placed.gtt_id).success);
        QCOMPARE(ibkr.made("DELETE ").size(), 3);
    }

    void a_trigger_order_alone() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /portfolio2/", json(QJsonArray{position_row(kApple, 100, 150, 160)}));
        ibkr.on("POST /orders", kPlaced);
        const auto creds = account();
        QVERIFY(broker_.gtt_place(creds, exits(140, 0, 139)).success);
        QJsonObject sent = ibkr.made("POST /orders").first().json().value("orders")[0].toObject();
        QCOMPARE(sent.value("orderType").toString(), "STOP_LIMIT");
        QCOMPARE(sent.value("price").toDouble(), 139.0);
        QCOMPARE(sent.value("auxPrice").toDouble(), 140.0);
        QVERIFY(!sent.contains("isSingleGroup"));
        QVERIFY(broker_.gtt_place(creds, exits(0, 180)).success);
        sent = ibkr.made("POST /orders").last().json().value("orders")[0].toObject();
        QCOMPARE(sent.value("orderType").toString(), "LMT");
        // Half of a pair would be an exit nobody watches.
        ibkr.on("DELETE /order/1370093239", R"({"msg":"Request was submitted","order_id":1370093239})");
        const auto half = broker_.gtt_place(creds, exits(140, 180));
        QVERIFY(!half.success && half.error.contains("only one of the two"));
        QCOMPARE(ibkr.made("DELETE ").size(), 1);
    }

    // ── Market data ──

    void the_first_answer_has_no_prices() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":265598,"conidEx":"265598"}])");
        ibkr.on("GET /iserver/marketdata/snapshot",
                R"([{"conid":265598,"31":"195.25","70":"196.1","71":"193.2","7295":"194",
            "7741":"190.00","7762":"51234567","87":"51.2M","84":"195.20","88":"1,300","86":"195.30","85":"600",
            "6509":"RpB","_updated":1712596911593,"7638":"5M"}])");
        const auto creds = account();
        const auto quotes = broker_.get_quotes(creds, {"NASDAQ:AAPL", "NOPE"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 1);
        const BrokerQuote& quote = quotes.data->first();
        QCOMPARE(quote.symbol, "NASDAQ:AAPL");
        QCOMPARE(quote.exchange, "NASDAQ");
        QCOMPARE(quote.ltp, 195.25);
        QCOMPARE(quote.open, 194.0);
        QCOMPARE(quote.high, 196.1);
        QCOMPARE(quote.low, 193.2);
        QCOMPARE(quote.close, 190.0); // of the day before
        QCOMPARE(quote.change, 5.25);
        QCOMPARE(quote.volume, 51234567.0);
        QCOMPARE(quote.bid, 195.2);
        QCOMPARE(quote.bid_size, 1300.0);
        QCOMPARE(quote.ask_size, 600.0);
        QCOMPARE(quote.oi, qint64(0)); // of its options, not of the share
        QCOMPARE(quote.timestamp, int64_t(1712596911593));
        QCOMPARE(ibkr.made("GET /iserver/marketdata/snapshot").size(), 2);
        // Before the first trade of the day the last price is the close of the day before.
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":265598,"31":"C190.00","7741":"190.00"}])");
        QCOMPARE(broker_.get_quotes(creds, {"AAPL"}).data->first().ltp, 190.0);
        QCOMPARE(broker_.get_quotes(creds, {"AAPL"}).data->first().change, 0.0);
        // Its line is open now: what has no price is not waited for again.
        const auto asked = ibkr.made("GET /iserver/marketdata/snapshot").size();
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":265598,"6509":"N"}])");
        QVERIFY(broker_.get_quotes(creds, {"AAPL"}).error.contains("no market data subscription for AAPL"));
        QCOMPARE(ibkr.made("GET /iserver/marketdata/snapshot").size(), asked + 1);
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":265598,"6509":"O"}])");
        QVERIFY(broker_.get_quotes(creds, {"AAPL"}).error.contains("Market Data API agreement"));
        QVERIFY(broker_.get_quotes(creds, {}).data->isEmpty());
    }

    void best_bid_and_ask() {
        BrokerScript ibkr;
        script_session(ibkr);
        ibkr.change(
            "GET /iserver/marketdata/snapshot",
            R"([{"conid":265598,"31":"C195.25","84":"195.20","88":"1,200","86":"195.30","85":"2.5K","87":"1.2M"}])");
        const auto creds = account();
        const auto depth = broker_.get_market_depth(creds, "NASDAQ:AAPL:265598", "NASDAQ");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QVERIFY(depth.data->top_of_book_only);
        QCOMPARE(depth.data->ltp, 195.25);
        QCOMPARE(depth.data->volume, 1200000.0);
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->bids.first().price, 195.20);
        QCOMPARE(depth.data->bids.first().quantity, 1200);
        QCOMPARE(depth.data->bids.first().orders, 0);
        QCOMPARE(depth.data->asks.first().price, 195.30);
        QCOMPARE(depth.data->asks.first().quantity, 2500);
        ibkr.change("GET /iserver/marketdata/snapshot", R"([{"conid":265598}])");
        QVERIFY(!broker_.get_market_depth(creds, "AAPL", "NASDAQ").success); // not an empty book
    }

    void bars() {
        BrokerScript ibkr;
        script_session(ibkr);
        const auto page = [](const QString& first, int count, int seconds) {
            QJsonArray rows;
            const qint64 start = QDateTime::fromString(first, Qt::ISODate).toMSecsSinceEpoch();
            for (int i = 0; i < count; ++i)
                rows.append(QJsonObject{{"t", start + qint64(i) * seconds * 1000},
                                        {"o", 1.0 + i},
                                        {"h", 3.0 + i},
                                        {"l", 0.5},
                                        {"c", 2.0},
                                        {"v", 26.61}});
            return json(QJsonObject{{"barLength", seconds}, {"volumeFactor", 100}, {"data", rows}});
        };
        ibkr.on("GET /iserver/marketdata/history", page("2026-03-10T13:30:00Z", 3, 300));
        ibkr.on("GET /iserver/marketdata/history", page("2026-03-04T14:30:00Z", 3, 300));
        const auto creds = account();
        const auto got = broker_.get_history(creds, "AAPL", "5", "2026-03-04", "2026-03-10");
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.data->size(), 6);
        QCOMPARE(got.data->first().timestamp,
                 QDateTime::fromString("2026-03-04T14:30:00Z", Qt::ISODate).toMSecsSinceEpoch());
        QCOMPARE(got.data->first().high, 3.0);
        QCOMPARE(got.data->first().volume, 2661.0);
        const auto asked = ibkr.made("GET /iserver/marketdata/history");
        QCOMPARE(asked.size(), 3); // the last one to see that there is nothing older
        QCOMPARE(asked.first().query("conid"), "265598");
        QCOMPARE(asked.first().query("bar"), "5min");
        QCOMPARE(asked.first().query("period"), "6d");
        QCOMPARE(asked.first().query("direction"), "-1");
        QCOMPARE(asked.first().query("startTime"), "20260311-04:00:00"); // the end of the day in New York
        QCOMPARE(asked.at(1).query("startTime"), "20260310-13:29:59");

        // Older than the share: IBKR calls that an error, and the answer is complete.
        ibkr.change("GET /iserver/marketdata/history", page("2026-03-10T13:30:00Z", 3, 300));
        ibkr.on("GET /iserver/marketdata/history", R"({"error":"Chart data unavailable"})", 500);
        QCOMPARE(broker_.get_history(creds, "AAPL", "5m", "2026-02-04", "2026-03-10").data->size(), 3);
        // Any other error is one, also for a later piece.
        ibkr.change("GET /iserver/marketdata/history", page("2026-03-10T13:30:00Z", 3, 300));
        ibkr.on("GET /iserver/marketdata/history", R"({"error":"Too many requests"})", 429);
        QVERIFY(!broker_.get_history(creds, "AAPL", "5m", "2026-02-04", "2026-03-10").success);
        ibkr.change("GET /iserver/marketdata/history", page("2026-03-10T13:30:00Z", 3, 1800));
        QVERIFY(broker_.get_history(creds, "AAPL", "5m", "2026-03-10", "2026-03-10").error.contains("another size"));
        ibkr.change("GET /iserver/marketdata/history", page("2026-03-10T13:30:00Z", 1, 86400));
        for (const char* size : {"D", "1d"})
            QCOMPARE(broker_.get_history(creds, "AAPL", size, "2026-03-10", "2026-03-10").data->size(), 1);
        const auto before = ibkr.sent.size();
        QVERIFY(broker_.get_history(creds, "AAPL", "45", "2026-03-10", "2026-03-10")
                    .error.contains("no bars of this size"));
        QVERIFY(broker_.get_history(creds, "AAPL", "1", "2024-03-10", "2026-03-10").error.contains("shorter time"));
        QCOMPARE(ibkr.sent.size(), before);
    }

    void what_the_ticket_may_offer() {
        const BrokerProfile profile = broker_.profile();
        QCOMPARE(profile.validities, (QStringList{"DAY", "GTC", "IOC", "OPG", "CLS"})); // see order_types
        QVERIFY(profile.after_market_orders);
        QVERIFY(profile.supports_bracket_sl_tp);
        QVERIFY(profile.trigger_orders && profile.trigger_orders_oco);
        QCOMPARE(profile.product_types.size(), 1);
        for (const char* wire : {"", "GTC", "anything"})
            QCOMPARE(broker_.product_from_wire(wire), profile.product_types.first().value);
    }
};

QTEST_GUILESS_MAIN(TstBrokerIbkr)
#include "tst_broker_ibkr.moc"

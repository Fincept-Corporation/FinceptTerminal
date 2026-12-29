// The Kotak Neo adapter against the sample answers of Kotak's documentation
// (https://github.com/Kotak-Neo/Kotak-Neo) and of its own client (https://github.com/Kotak-Neo/kotak-neo-python).

#include "BrokerTestKit.h"
#include "ScriptedBrokerServer.h"
#include "core/crypto/Totp.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/kotak/KotakBroker.h"
#include "trading/brokers/kotak/KotakListing.h"

#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

constexpr const char* kKotakReference = "fin7f3a9c1e4b2d90817";
constexpr const char* kKotakSecret = "JBSWY3DPEHPK3PXP";

QByteArray kotak_ok(QJsonObject fields) {
    fields.insert("stat", "Ok");
    fields.insert("stCode", 200);
    return QJsonDocument(fields).toJson();
}

QByteArray kotak_list(const QJsonArray& rows) {
    return kotak_ok({{"data", rows}});
}

QJsonObject kotak_with(QJsonObject row, const QJsonObject& more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        row.insert(it.key(), it.value());
    return row;
}

QJsonObject kotak_order(const QJsonObject& more) {
    return kotak_with(
        {
            {"avgPrc", "0.00"},
            {"dscQty", 0},
            {"exCfmTm", "22-Jan-2025 14:28:01"},
            {"exOrdId", "1100000059569867"},
            {"exSeg", "nse_cm"},
            {"fldQty", 0},
            {"nOrdNo", "250122000612876"},
            {"ordDtTm", "22-Jan-2025 14:28:01"},
            {"ordGenTp", "NA"},
            {"prod", "NRML"},
            {"prc", "9.39"},
            {"prcTp", "L"},
            {"qty", 10},
            {"rejRsn", "--"},
            {"ordSt", "open"},
            {"sym", "IDEA"},
            {"tok", "14366"},
            {"trnsTp", "B"},
            {"trgPrc", "0.00"},
            {"trdSym", "IDEA-EQ"},
            {"unFldSz", 10},
            {"vldt", "DAY"},
            {"GuiOrdId", ""},
        },
        more);
}

QJsonObject kotak_position(const QJsonObject& more) {
    return kotak_with(
        {
            {"cfBuyAmt", "0.00"}, {"cfSellAmt", "0.00"}, {"cfBuyQty", "0"},   {"cfSellQty", "0"}, {"buyAmt", "0.00"},
            {"sellAmt", "0.00"},  {"flBuyQty", "0"},     {"flSellQty", "0"},  {"prod", "NRML"},   {"lotSz", "1"},
            {"multiplier", "1"},  {"precision", "2"},    {"prcNum", "1"},     {"prcDen", "1"},    {"genNum", "1"},
            {"genDen", "1"},      {"upldPrc", "0.00"},   {"exSeg", "nse_cm"}, {"tok", "14366"},   {"trdSym", "IDEA-EQ"},
        },
        more);
}

QJsonObject kotak_price(const char* exchange, const char* token, const char* ltp) {
    const QJsonObject day{{"open", "9.10"}, {"high", "9.60"}, {"low", "9.05"}, {"close", "9.20"}};
    return {{"exchange", exchange}, {"exchange_token", token}, {"ltp", ltp}, {"ohlc", day}};
}

QByteArray kotak_prices(const QJsonArray& rows) {
    return QJsonDocument(rows).toJson(); // the bare list
}

qint64 kotak_test_ms(const QString& time) {
    return QDateTime::fromString(time + "+05:30", Qt::ISODate).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerKotak : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "kotak",
                             .api_key = "portal|||+919876543210|||AB123",
                             .api_secret = "654321",
                             .access_token = "TOKEN:::SID:::https://cis.kotaksecurities.com:::portal:::E22",
                             .user_id = "AB123"};

    // Kotak answers one question about history a second: a test that asks more than once does so as somebody else.
    BrokerCredentials another_user() {
        static int count = 0;
        BrokerCredentials creds = creds_;
        creds.user_id = QString("USER%1").arg(++count);
        return creds;
    }

    static void list_instruments() {
        add_listing("IDEA", "NSE", "IDEA-EQ", "NSE", 14366).tick_size = 0.01;
        add_listing("ITBEES", "NSE", "ITBEES-EQ", "NSE", 19084);
        add_listing("M&M", "NSE", "M&M-EQ", "NSE", 2031).tick_size = 0.1;
        add_listing("NIFTY", "NSE_INDEX", "NIFTY-IN", "NSE", 26000, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY26DEC26000CE", "nse_fo", 71505, InstrumentType::CE);
        add_listing("GOLD30JUN27123000PE", "MCX", "GOLD30JUN27123000PE", "mcx_fo", 592356, InstrumentType::PE)
            .tick_size = 0.5;
        add_listing("USDINR29DEC26FUT", "CDS", "USDINR26DECFUT", "cde_fo", 10353, InstrumentType::FUT);
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double price = 0,
                              double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.quantity = 10;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = kKotakReference;
        return o;
    }

  private slots:
    void signs_in() {
        FakeBrokerServer server;
        server.answer("/login/1.0/tradeApiLogin",
                      R"({"data":{"token":"VIEW","sid":"VIEWSID","kType":"View","status":"success"}})");
        const QJsonObject trade{{"token", "TRADE"},
                                {"sid", "SID"},
                                {"kType", "Trade"},
                                {"dataCenter", "E22"},
                                {"baseUrl", "https://cis.kotaksecurities.com/"},
                                {"feedUrl", "https://sfeed.kotaksecurities.com/apifeed"},
                                {"status", "success"}};
        server.answer("/login/1.0/tradeApiValidate", QJsonDocument(QJsonObject{{"data", trade}}).toJson());
        KotakBroker broker;
        auto session = broker.exchange_token("portal|||98765 43210|||ab123", " 654321 ", kKotakSecret);
        QVERIFY2(session.success, qPrintable(session.error));
        // The instrument list and the live feed read this, too.
        QCOMPARE(session.access_token, "TRADE:::SID:::https://cis.kotaksecurities.com:::portal:::E22");
        QCOMPARE(session.user_id, "AB123");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 0));
        QVERIFY(session.additional_data.contains("sfeed.kotaksecurities.com/apifeed"));
        QCOMPARE(server.sent.size(), 2);
        const SentRequest first = server.sent.at(0);
        QCOMPARE(first.url, "https://mis.kotaksecurities.com/login/1.0/tradeApiLogin");
        QCOMPARE(first.headers.value("Authorization"), "portal");
        QCOMPARE(first.headers.value("neo-fin-key"), "neotradeapi");
        QCOMPARE(first.json().value("mobileNumber").toString(), "+919876543210");
        QCOMPARE(first.json().value("ucc").toString(), "AB123");
        QCOMPARE(first.json().value("totp").toString().size(), 6);
        const SentRequest second = server.sent.at(1);
        QCOMPARE(second.headers.value("sid"), "VIEWSID");
        QCOMPARE(second.headers.value("Auth"), "VIEW");
        QCOMPARE(second.json().value("mpin").toString(), "654321");

        // With the key it can sign in again by itself, with a code it cannot.
        BrokerCredentials creds = creds_;
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).success);
        session = broker.exchange_token(creds_.api_key, "654321", "123 456");
        QVERIFY(session.success);
        QCOMPARE(server.sent.at(4).json().value("totp").toString(), "123456");
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).error.contains("setup key"));
    }

    void says_why_it_cannot_sign_in() {
        FakeBrokerServer server;
        KotakBroker broker;
        QVERIFY(broker.exchange_token("|||+919876543210|||AB123", "654321", "123456").error.contains("access token"));
        QVERIFY(broker.exchange_token("portal|||12345|||AB123", "654321", "123456").error.contains("mobile number"));
        QVERIFY(broker.exchange_token("portal|||+919876543210|||", "654321", "123456").error.contains("client code"));
        QVERIFY(broker.exchange_token(creds_.api_key, "", "123456").error.contains("MPIN"));
        QVERIFY(broker.exchange_token(creds_.api_key, "654321", "12!").error.contains("setup key"));
        QVERIFY(server.sent.isEmpty());

        server.answer("/tradeApiLogin",
                      R"({"status":"error","message":"Invalid credentials or TOTP.","errorCode":"401"})", 401);
        auto refused = broker.exchange_token(creds_.api_key, "654321", "123456");
        QVERIFY(refused.error.contains("Invalid credentials or TOTP."));
        QVERIFY(!refused.error.contains("TOKEN_EXPIRED"));
        server.answer("/tradeApiLogin", R"({"data":{"token":"VIEW","sid":"VIEWSID","status":"success"}})");
        server.answer("/tradeApiValidate", R"({"error":[{"code":"400","message":"Missing required field 'Mpin'"}]})",
                      400);
        refused = broker.exchange_token(creds_.api_key, "654321", "123456");
        QCOMPARE(refused.error, "Kotak refused the MPIN: Missing required field 'Mpin'");
        server.answer("/tradeApiValidate", R"({"data":{"token":"TRADE","sid":"SID","status":"success"}})");
        QVERIFY(broker.exchange_token(creds_.api_key, "654321", "123456").error.contains("no server"));
    }

    void sends_orders_as_kotak_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quick/order/rule/ms/place", R"({"nOrdNo":"250720000007242","stat":"Ok","stCode":200})");
        KotakBroker broker;
        UnifiedOrder o = order("M&M", "NSE", OrderType::Limit, 3650.5);
        o.product_type = ProductType::Delivery;
        auto placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "250720000007242");
        QVERIFY(placed.note.isEmpty());
        QCOMPARE(server.sent.last().url, "https://cis.kotaksecurities.com/quick/order/rule/ms/place");
        QCOMPARE(server.sent.last().headers.value("Auth"), "TOKEN");
        QCOMPARE(server.sent.last().headers.value("Sid"), "SID");
        QCOMPARE(server.sent.last().headers.value("neo-fin-key"), "neotradeapi");
        QVERIFY(server.sent.last().body.startsWith("jData="));
        const QJsonObject wanted{{"am", "NO"},      {"dq", "0"},           {"es", "nse_cm"}, {"ig", kKotakReference},
                                 {"mp", "0"},       {"os", "NEOTRADEAPI"}, {"pc", "CNC"},    {"pf", "N"},
                                 {"pr", "3650.50"}, {"pt", "L"},           {"qt", "10"},     {"rt", "DAY"},
                                 {"tp", "0"},       {"ts", "M&M-EQ"},      {"tt", "B"}};
        QCOMPARE(server.sent.last().jdata(), wanted);

        // At the market: Kotak sets the limit itself.
        placed = broker.place_order(creds_, order("IDEA", "NSE", OrderType::Market));
        QVERIFY(placed.success);
        QVERIFY(placed.note.contains("may stay open"));
        QCOMPARE(server.sent.last().jdata().value("pt").toString(), "MKT");
        QCOMPARE(server.sent.last().jdata().value("pr").toString(), "0");
        // It takes no stop orders at the market, so they get one beyond the trigger.
        QVERIFY(broker.profile().market_orders_as_limit);
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLoss, 0, 200);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QVERIFY(placed.note.contains("196.00"));
        const QJsonObject stop = server.sent.last().jdata();
        QCOMPARE(stop.value("es").toString(), "nse_fo");
        QCOMPARE(stop.value("ts").toString(), "NIFTY26DEC26000CE");
        QCOMPARE(stop.value("pt").toString(), "SL");
        QCOMPARE(stop.value("tp").toString(), "200.00");
        QCOMPARE(stop.value("pr").toString(), "196.00");
        QCOMPARE(stop.value("tt").toString(), "S");
        QCOMPARE(stop.value("pc").toString(), "NRML");
        QVERIFY(broker.place_order(creds_, order("GOLD30JUN27123000PE", "MCX", OrderType::StopLossLimit, 101, 100))
                    .success);
        QCOMPARE(server.sent.last().jdata().value("es").toString(), "mcx_fo");
        QCOMPARE(server.sent.last().jdata().value("pr").toString(), "101.00");
        o = order("IDEA", "NSE", OrderType::Limit, 9.39);
        o.product_type = ProductType::MTF;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().jdata().value("pc").toString(), "MTF");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refusal = [&](const UnifiedOrder& refused) { return broker.place_order(creds_, refused).error; };
        QVERIFY(refusal(order("NOSUCH", "NSE", OrderType::Limit, 1)).contains("NOSUCH on NSE"));
        QVERIFY(refusal(order("NIFTY", "NSE_INDEX", OrderType::Limit, 1)).contains("index"));
        QVERIFY(refusal(order("USDINR29DEC26FUT", "CDS", OrderType::Limit, 91)).contains("currencies"));
        QVERIFY(refusal(order("IDEA", "NSE", OrderType::StopLoss)).contains("trigger"));
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 99.5);
        o.product_type = ProductType::Delivery;
        QVERIFY(refusal(o).contains("NRML"));
        o.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(o).contains("bracket"));
        BrokerCredentials signed_out;
        QVERIFY(broker.place_order(signed_out, order("IDEA", "NSE", OrderType::Limit, 9.39))
                    .error.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(server.sent.size(), before);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/ms/place", kotak_ok({{"nOrdNo", "1"}}));
        KotakBroker broker;
        UnifiedOrder o = order("IDEA", "NSE", OrderType::Limit, 9.39);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            QCOMPARE(server.sent.last().jdata().value("rt").toString(), validity);
        }
        QVERIFY(broker.profile().after_market_orders);
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().jdata().value("am").toString(), "YES");
        const qsizetype before = server.sent.size();
        o.validity = "GTC";
        QVERIFY(broker.place_order(creds_, o).error.contains("GTC"));
        o = order("GOLD30JUN27123000PE", "MCX", OrderType::Limit, 100);
        o.validity = "IOC";
        QVERIFY(broker.place_order(creds_, o).error.contains("DAY orders only"));
        QCOMPARE(server.sent.size(), before);
    }

    void tells_a_refusal_from_an_ended_session() {
        FakeBrokerServer server;
        list_instruments();
        KotakBroker broker;
        const auto error_of = [&](const QByteArray& body, int status) {
            server.answer("/ms/place", body, status);
            return broker.place_order(creds_, order("IDEA", "NSE", OrderType::Limit, 9.39)).error;
        };
        QCOMPARE(error_of(R"({"stat":"Not_Ok","emsg":"Insufficient balance.","stCode":1004})", 200),
                 "Insufficient balance.");
        QCOMPARE(error_of(R"({"stat":"Not_Ok","emsg":"Invalid Quantity","stCode":1009})", 400), "Invalid Quantity");
        QVERIFY(
            error_of(R"({"stat":"Not_Ok","emsg":"Invalid session","stCode":1003})", 200).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error_of("", 401).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error_of("", 403).startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(error_of(R"({"message":"Not enough privileges"})", 403), "Not enough privileges");
        // An address Kotak does not know is not a session that has ended, whatever the status.
        for (const int status : {200, 401, 403}) {
            const QString why = error_of(R"({"stCode":100008,"errMsg":"unauthorized","stat":"Not_Ok"})", status);
            QVERIFY(why.contains("internet address you have registered"));
            QVERIFY(!why.contains("TOKEN_EXPIRED"));
        }
        QVERIFY(error_of(R"({"stCode":1037,"errMsg":"session ip doesnt match with reqest ip","stat":"Not_Ok"})", 200)
                    .contains("yours has changed"));
        server.answer("/quick/user/limits", R"({"stat":"Not_Ok","emsg":"Invalid session","stCode":1003})");
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
    }

    void finds_an_order_whose_answer_got_lost() {
        QJsonArray listed;
        ScriptedAnswer reply("", 504);
        ScriptedBrokerServer server(
            [&](const SentRequest& r) { return r.method == "GET" ? ScriptedAnswer(kotak_list(listed)) : reply; });
        list_instruments();
        KotakBroker broker;
        const UnifiedOrder o = order("IDEA", "NSE", OrderType::Limit, 9.39);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504");
        listed = {kotak_order({}), kotak_order({{"nOrdNo", "7"}, {"GuiOrdId", kKotakReference}})};
        QCOMPARE(broker.place_order(creds_, o).order_id, "7");
        // Sent again under the same reference, it is refused because it is there.
        reply = ScriptedAnswer(R"({"stat":"Not_Ok","emsg":"Client OrderID already exists","stCode":1005})");
        QCOMPARE(broker.place_order(creds_, o).order_id, "7");
        listed = {};
        QVERIFY(!broker.place_order(creds_, o).success);
        QCOMPARE(server.count("/ms/place"), 4); // once each
    }

    void changes_and_cancels_orders() {
        QJsonArray listed{
            kotak_order({}),
            kotak_order({{"nOrdNo", "2"},
                         {"ordSt", "trigger pending"},
                         {"prcTp", "SL"},
                         {"trnsTp", "S"},
                         {"prc", "8.90"},
                         {"trgPrc", "9.00"},
                         {"prod", "CNC"}}),
            kotak_order({{"nOrdNo", "3"}, {"ordGenTp", "AMO"}, {"ordSt", "after market order req received"}}),
            kotak_order({{"nOrdNo", "4"}, {"fldQty", 4}}),
        };
        bool takes_amo = true;
        ScriptedBrokerServer server([&](const SentRequest& r) {
            if (r.method == "GET")
                return ScriptedAnswer(kotak_list(listed));
            const QJsonObject sent = r.jdata();
            if (sent.value("am").toString() == "YES" && !takes_amo)
                return ScriptedAnswer(R"({"stat":"Not_Ok","emsg":"No such AMO order","stCode":1006})");
            return ScriptedAnswer(kotak_ok({{"nOrdNo", sent.value(sent.contains("no") ? "no" : "on")}}));
        });
        list_instruments();
        KotakBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));

        OrderChange change;
        change.now = orders.data->at(0);
        change.type = OrderType::Limit;
        change.quantity = 12;
        change.price = 9.41;
        auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "250122000612876");
        QVERIFY(server.sent.last().url.endsWith("/quick/order/vr/modify"));
        const QJsonObject wanted{{"am", "NO"},          {"dd", "NA"},      {"dq", "0"},
                                 {"es", "nse_cm"},      {"mp", "0"},       {"no", "250122000612876"},
                                 {"os", "NEOTRADEAPI"}, {"pc", "NRML"},    {"pr", "9.41"},
                                 {"pt", "L"},           {"qt", "12"},      {"tk", "14366"},
                                 {"tp", "0"},           {"ts", "IDEA-EQ"}, {"tt", "B"},
                                 {"vd", "DAY"}};
        QCOMPARE(server.sent.last().jdata(), wanted);

        // The stop of a position becomes its target.
        change.now = orders.data->at(1);
        change.quantity = 10;
        change.price = 9.8;
        QVERIFY(broker.change_order(creds_, change).success);
        const QJsonObject target = server.sent.last().jdata();
        QCOMPARE(target.value("pt").toString(), "L");
        QCOMPARE(target.value("tp").toString(), "0");
        QCOMPARE(target.value("tt").toString(), "S");
        QCOMPARE(target.value("pc").toString(), "CNC");
        change.now = orders.data->at(3);
        const qsizetype before = server.count("/vr/modify");
        QVERIFY(broker.change_order(creds_, change).error.contains("filled already"));
        QCOMPARE(server.count("/vr/modify"), before);

        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().jdata(), (QJsonObject{{"am", "NO"}, {"on", "2"}, {"ts", "IDEA-EQ"}}));
        QVERIFY(broker.cancel_order(creds_, "3").success);
        QCOMPARE(server.sent.last().jdata().value("am").toString(), "YES");
        takes_amo = false; // the market has opened: it is an order like any other
        QVERIFY(broker.cancel_order(creds_, "3").success);
        QCOMPARE(server.sent.last().jdata().value("am").toString(), "NO");
        for (const char* unknown : {"9", ""}) { // orders from elsewhere have no reference
            QVERIFY(!broker.cancel_order(creds_, unknown).success);
            QCOMPARE(server.sent.last().method, "GET");
        }
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        const auto in_state = [](const char* state, const QJsonObject& more = {}) {
            return kotak_with(kotak_order({{"ordSt", state}}), more);
        };
        server.answer(
            "/quick/user/orders",
            kotak_list({in_state("open"), in_state("complete", {{"fldQty", 10}, {"avgPrc", "9.38"}}),
                        in_state("open", {{"fldQty", 4}, {"avgPrc", "9.39"}}),
                        in_state("trigger pending", {{"exSeg", "nse_fo"},
                                                     {"tok", "71505"},
                                                     {"trnsTp", "S"},
                                                     {"trdSym", "NIFTY26DEC26000CE"},
                                                     {"prcTp", "SL"},
                                                     {"prc", "196.00"},
                                                     {"trgPrc", "200.00"}}),
                        in_state("rejected", {{"rejRsn", "ADAPTER is down"}, {"prcTp", "MKT"}, {"exOrdId", "NA"}}),
                        in_state("cancelled"), in_state("cancelled after market order"),
                        in_state("after market order req received"), in_state("put order req received"),
                        in_state("modify pending")}));
        KotakBroker broker;
        const auto answer = broker.get_orders(creds_);
        QVERIFY2(answer.success, qPrintable(answer.error));
        const QVector<BrokerOrderInfo> orders = *answer.data;
        QCOMPARE(orders.size(), 10);
        QCOMPARE(orders[0].order_id, "250122000612876");
        QCOMPARE(orders[0].exchange_order_id, "1100000059569867");
        QCOMPARE(orders[0].symbol, "IDEA");
        QCOMPARE(orders[0].exchange, "NSE");
        QCOMPARE(orders[0].side, "buy");
        QCOMPARE(orders[0].order_type, "limit");
        QCOMPARE(orders[0].product_type, "NRML");
        QCOMPARE(orders[0].quantity, 10.0);
        QCOMPARE(orders[0].price, 9.39);
        QCOMPARE(orders[0].status, "open");
        QCOMPARE(orders[0].timestamp, "2025-01-22T14:28:01+05:30");
        QVERIFY(orders[0].message.isEmpty());
        QCOMPARE(orders[1].status, "filled");
        QCOMPARE(orders[1].avg_price, 9.38);
        QCOMPARE(orders[2].status, "partial");
        QCOMPARE(orders[2].filled_qty, 4.0);
        QCOMPARE(orders[3].status, "trigger_pending");
        QCOMPARE(orders[3].symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(orders[3].exchange, "NFO");
        QCOMPARE(orders[3].side, "sell");
        QCOMPARE(orders[3].order_type, "stop_loss_limit");
        QCOMPARE(orders[3].trigger_price, 200.0);
        QCOMPARE(orders[3].stop_price, 200.0);
        QCOMPARE(orders[4].status, "rejected");
        QCOMPARE(orders[4].message, "ADAPTER is down");
        QCOMPARE(orders[4].order_type, "market");
        QVERIFY(orders[4].exchange_order_id.isEmpty());
        QCOMPARE(orders[5].status, "cancelled");
        QCOMPARE(orders[6].status, "cancelled");
        QCOMPARE(orders[7].status, "pending");
        QCOMPARE(orders[8].status, "pending");
        QCOMPARE(orders[9].status, "open");
        // Nothing to list is an error to it, but not to us.
        server.answer("/quick/user/orders",
                      R"({"stCode":5203,"errMsg":"No Data","desc":"data not found","stat":"Not_Ok"})");
        const auto empty = broker.get_orders(creds_);
        QVERIFY2(empty.success, qPrintable(empty.error));
        QVERIFY(empty.data->isEmpty());
        server.answer("/quick/user/orders", "", 502);
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_the_trade_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quick/user/trades",
                      R"({"stat":"ok","stCode":200,"data":[{"avgPrc":"9.39","exOrdId":"1100000059569867",
            "exSeg":"nse_cm","exTm":"22-Jan-2025 14:28:01","fldQty":1,"flDt":"22-Jan-2025","flId":"207983744",
            "flTm":"14:28:16","nOrdNo":"250122000612876","prcTp":"L","prod":"NRML","rptTp":"fill","sym":"IDEA",
            "trdSym":"IDEA-EQ","trnsTp":"S","tok":"","prc":"","qty":0}]})");
        KotakBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.fill_id, "207983744");
        QCOMPARE(fill.order_id, "250122000612876");
        QCOMPARE(fill.symbol, "IDEA"); // by its name: there is no number in a trade
        QCOMPARE(fill.exchange, "NSE");
        QCOMPARE(fill.side, OrderSide::Sell);
        QCOMPARE(fill.quantity, 1.0);
        QCOMPARE(fill.price, 9.39);
        QCOMPARE(fill.timestamp, "2025-01-22T14:28:01+05:30");
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject short_option = kotak_position({{"exSeg", "nse_fo"},
                                                         {"tok", "71505"},
                                                         {"trdSym", "NIFTY26DEC26000CE"},
                                                         {"cfSellQty", "65"},
                                                         {"cfSellAmt", "13000.00"},
                                                         {"flBuyQty", "0"}});
        const QJsonObject bought_before = kotak_position(
            {{"prod", "MTF"}, {"cfBuyQty", "100"}, {"cfBuyAmt", "920.00"}, {"flSellQty", "40"}, {"sellAmt", "380.00"}});
        // The same for delivery: what is from yesterday is among the holdings, the sale is not.
        const QJsonObject sold_today = kotak_position(
            {{"prod", "CNC"}, {"cfBuyQty", "100"}, {"cfBuyAmt", "920.00"}, {"flSellQty", "40"}, {"sellAmt", "384.00"}});
        const QJsonObject not_there_yet = kotak_position(
            {{"tok", "2031"}, {"trdSym", "M&M-EQ"}, {"prod", "CNC"}, {"cfBuyQty", "10"}, {"cfBuyAmt", "31000.00"}});
        const QJsonObject closed = kotak_position({{"tok", "2031"},
                                                   {"trdSym", "M&M-EQ"},
                                                   {"prod", "MIS"},
                                                   {"flBuyQty", "20"},
                                                   {"flSellQty", "20"},
                                                   {"buyAmt", "1641.00"},
                                                   {"sellAmt", "1810.00"}});
        const QJsonObject gold = kotak_position({{"exSeg", "mcx_fo"},
                                                 {"tok", "592356"},
                                                 {"trdSym", "GOLD30JUN27123000PE"},
                                                 {"flBuyQty", "1"},
                                                 {"buyAmt", "10000.00"},
                                                 {"multiplier", "100"}});
        server.answer("/quick/user/positions", kotak_list({short_option, bought_before, closed, gold,
                                                           kotak_position({}), sold_today, not_there_yet}));
        server.answer("/portfolio/v1/holdings", R"({"data":[{"exchangeSegment":"nse_cm","exchangeIdentifier":"14366",
            "averagePrice":8.5,"quantity":60,"instrumentToken":8658}]})");
        server.answer("/quotes/neosymbol/", kotak_prices({kotak_price("nse_fo", "71505", "180.0000"),
                                                          kotak_price("nse_cm", "14366", "9.5000"),
                                                          kotak_price("mcx_fo", "592356", "110.0000")}));
        KotakBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 6);
        const auto same = [](double a, double b) { return qAbs(a - b) < 1e-6; };
        // From yesterday: what it was sold for is nowhere, so all is measured from the last settlement price.
        const BrokerPosition option = positions.data->at(0);
        QCOMPARE(option.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(option.exchange, "NFO");
        QCOMPARE(option.quantity, -65.0);
        QCOMPARE(option.side, "SHORT");
        QCOMPARE(option.avg_price, 200.0);
        QCOMPARE(option.ltp, 180.0);
        QVERIFY(same(option.pnl, 1300));
        QVERIFY(same(option.day_pnl.value(), 1300));
        QCOMPARE(option.multiplier, 1.0);
        QVERIFY(option.pnl_pct > 0);
        // Shares from yesterday: the holdings know that they cost 8.50, the settlement price was 9.20.
        const BrokerPosition shares = positions.data->at(1);
        QCOMPARE(shares.product_type, "MTF");
        QCOMPARE(shares.quantity, 60.0);
        QCOMPARE(shares.avg_price, 8.5);
        QVERIFY(same(shares.pnl, 380 - 850 + 60 * 9.5));
        QVERIFY(same(shares.day_pnl.value(), 380 - 920 + 60 * 9.5));
        const BrokerPosition done = positions.data->at(2);
        QCOMPARE(done.symbol, "M&M");
        QCOMPARE(done.quantity, 0.0);
        QCOMPARE(done.pnl, 169.0);
        QCOMPARE(done.day_pnl.value(), 169.0);
        const BrokerPosition metal = positions.data->at(3);
        QCOMPARE(metal.avg_price, 100.0);
        QCOMPARE(metal.pnl, 1000.0); // 10 points of 100 rupees
        QCOMPARE(metal.multiplier, 100.0);
        const BrokerPosition sale = positions.data->at(4);
        QCOMPARE(sale.product_type, "CNC");
        QCOMPARE(sale.quantity, -40.0);
        QCOMPARE(sale.avg_price, 9.6);
        QVERIFY(same(sale.pnl, 384 - 40 * 9.5));
        QVERIFY(same(sale.day_pnl.value(), 384 - 40 * 9.5));
        QCOMPARE(positions.data->at(5).quantity, 10.0);

        // Without a price there is no result, and no invented loss of all that was paid.
        server.answer("/quotes/neosymbol/", "", 503);
        const auto unpriced = broker.get_positions(creds_);
        QCOMPARE(unpriced.data->size(), 6);
        QCOMPARE(unpriced.data->at(3).pnl, 0.0);
        QVERIFY(!unpriced.data->at(3).day_pnl);
        QCOMPARE(unpriced.data->at(2).pnl, 169.0);
        server.answer("/quick/user/positions", R"({"stat":"Not_Ok","emsg":"Internal Error","stCode":1005})");
        QVERIFY(!broker.get_positions(creds_).success);
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/portfolio/v1/holdings",
                      R"({"data":[{"instrumentType":"Equity","instrumentToken":18974,"quantity":45,
            "averagePrice":38.7162,"holdingCost":1742.2293,"closingPrice":39.36,"mktValue":1771.2,"symbol":"ITBEES",
            "displaySymbol":"ITBEES","exchangeSegment":"nse_cm","series":"EQ","exchangeIdentifier":"19084",
            "sellableQuantity":45},{"instrumentToken":8658,"quantity":35,"averagePrice":9.5699,"closingPrice":9.36,
            "symbol":"IDEA","exchangeSegment":"nse_cm","exchangeIdentifier":"14366"}]})");
        // Sold for delivery today: 5 of one share, and all 3 there were of another
        const QJsonObject some = kotak_position({{"prod", "CNC"}, {"flSellQty", "5"}, {"sellAmt", "47.50"}});
        const QJsonObject all = kotak_position(
            {{"tok", "2031"}, {"trdSym", "M&M-EQ"}, {"prod", "CNC"}, {"flSellQty", "3"}, {"sellAmt", "9300.00"}});
        const QJsonObject intraday = kotak_position({{"prod", "MIS"}, {"flSellQty", "7"}, {"sellAmt", "66.50"}});
        server.answer("/quick/user/positions", kotak_list({some, all, intraday}));
        server.answer("/quotes/neosymbol/", kotak_prices({kotak_price("nse_cm", "14366", "9.5000")}));
        KotakBroker broker;
        auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 3);
        const BrokerHolding first = holdings.data->at(0); // no price of now: that of the last close
        QCOMPARE(first.symbol, "ITBEES");
        QCOMPARE(first.exchange, "NSE");
        QCOMPARE(first.quantity, 45.0);
        QCOMPARE(first.ltp, 39.36);
        QCOMPARE(first.prev_close, 0.0);
        QVERIFY(qAbs(first.pnl - 28.971) < 1e-3);
        const BrokerHolding second = holdings.data->at(1);
        QCOMPARE(second.quantity, 40.0);
        QCOMPARE(second.ltp, 9.5);
        QCOMPARE(second.prev_close, 9.2);
        const BrokerHolding third = holdings.data->at(2);
        QCOMPARE(third.symbol, "M&M");
        QCOMPARE(third.quantity, 3.0);
        QCOMPARE(third.pnl, 0.0); // what was paid for it is gone with it
        server.answer("/quick/user/positions", "", 503);
        QVERIFY(!broker.get_holdings(creds_).success); // half of the answer is none

        // Pledged shares: 179542.8 of cash and 222565.5 for them, 0.2 in use
        server.answer("/quick/user/limits",
                      R"({"Category":"CLIENT_MTF","CollateralValue":"179542.8","Collateral":"222565.5",
            "MarginUsed":"0.2","RmsPayInAmt":"0","RmsPayOutAmt":"0","Net":"402108.1","stCode":200,"stat":"Ok"})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 402108.1);
        QCOMPARE(funds.data->used_margin, 0.2);
        QCOMPARE(funds.data->collateral, 222565.5);
        QCOMPARE(server.sent.last().jdata(), (QJsonObject{{"seg", "ALL"}, {"exch", "ALL"}, {"prod", "ALL"}}));
    }

    // What is held is the holdings and the day's delivery positions together.
    void counts_every_share_once() {
        FakeBrokerServer server;
        list_instruments();
        add_listing("IDEA", "BSE", "IDEA", "BSE", 532822);
        server.answer("/quotes/neosymbol/", kotak_prices({kotak_price("nse_cm", "14366", "9.5000")}));
        struct Case {
            const char* what;
            int listed; // in Kotak's holdings now, 0 = not at all
            QJsonObject position;
            int morning;
            int left;
        };
        const Case cases[] = {
            {"nothing done", 10, {}, 10, 10},
            {"some sold", 6, {{"flSellQty", "4"}}, 10, 6},
            {"all sold", 0, {{"flSellQty", "10"}}, 10, 0},
            {"some sold on the other exchange", 6, {{"flSellQty", "4"}, {"exSeg", "bse_cm"}, {"tok", "532822"}}, 10, 6},
            {"bought today", 10, {{"flBuyQty", "5"}}, 10, 15},
            {"bought yesterday", 10, {{"cfBuyQty", "10"}}, 10, 10},
            {"bought yesterday, some sold", 6, {{"cfBuyQty", "10"}, {"flSellQty", "4"}}, 10, 6},
            {"bought yesterday, all sold", 0, {{"cfBuyQty", "10"}, {"flSellQty", "10"}}, 0, 0},
        };
        KotakBroker broker;
        for (const Case& c : cases) {
            QJsonArray listed;
            if (c.listed > 0)
                listed.append(QJsonObject{{"exchangeSegment", "nse_cm"},
                                          {"exchangeIdentifier", "14366"},
                                          {"symbol", "IDEA"},
                                          {"averagePrice", 9},
                                          {"quantity", c.listed}});
            server.answer("/portfolio/v1/holdings", QJsonDocument(QJsonObject{{"data", listed}}).toJson());
            server.answer("/quick/user/positions",
                          kotak_list({kotak_with(kotak_position({{"prod", "CNC"}}), c.position)}));
            const auto holdings = broker.get_holdings(creds_);
            const auto positions = broker.get_positions(creds_);
            QVERIFY2(holdings.success && positions.success, c.what);
            double morning = 0;
            double left = 0;
            for (const BrokerHolding& h : *holdings.data)
                morning += h.quantity;
            for (const BrokerPosition& p : *positions.data)
                left += p.quantity;
            QVERIFY2(morning == c.morning, c.what);
            QVERIFY2(morning + left == c.left, c.what);
        }
    }

    void reads_quotes_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quotes/neosymbol/",
                      R"([{"exchange_token":"14366","display_symbol":"IDEA-EQ","exchange":"nse_cm",
            "lstup_time":"1782374657","ltp":"9.4800","last_traded_quantity":"550","total_buy":"907335","total_sell":"2883870",
            "last_volume":"30043533","open_int":"0","change":"0.0900","per_change":"1.0600",
            "ohlc":{"open":"9.4000","high":"9.5500","low":"9.3000","close":"9.3900"},
            "depth":{"buy":[{"price":"9.4700","quantity":"1733","orders":"4"},{"price":"0","quantity":"0","orders":"0"}],
                     "sell":[{"price":"9.4800","quantity":"550","orders":"1"}]}},
            {"exchange_token":"NIFTY 50","display_symbol":"NIFTY-IN","exchange":"nse_cm","ltp":"26010.5000",
             "lstup_time":"Mon Jan 01 1900 05:21:10 GMT+0521",
             "ohlc":{
            "open" : "25900", "high" : "26050", "low" : "25880", "close" : "25950"}
    }])");
        KotakBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"IDEA", "NSE_INDEX:NIFTY", "NFO:NIFTY29DEC2626000CE", "NOSUCH"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(server.sent.last().url, "https://cis.kotaksecurities.com/script-details/1.0/quotes/neosymbol/"
                                         "nse_cm|14366,nse_cm|Nifty%2050,nse_fo|71505/all");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "portal");
        QVERIFY(!server.sent.last().headers.contains("Auth"));
        QCOMPARE(quotes.data->size(), 2);
        const BrokerQuote share = quotes.data->at(0);
        QCOMPARE(share.symbol, "IDEA");
        QCOMPARE(share.exchange, "NSE");
        QCOMPARE(share.ltp, 9.48);
        QCOMPARE(share.close, 9.39);
        QVERIFY(qAbs(share.change - 0.09) < 1e-9);
        QCOMPARE(share.volume, 30043533.0);
        QCOMPARE(share.bid, 9.47);
        QCOMPARE(share.ask_size, 550.0);
        QCOMPARE(share.timestamp, 1782374657000);
        QCOMPARE(quotes.data->at(1).symbol, "NSE_INDEX:NIFTY");
        QCOMPARE(quotes.data->at(1).ltp, 26010.5);
        QCOMPARE(quotes.data->at(1).timestamp, 0);

        const auto depth = broker.get_market_depth(creds_, "IDEA", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->symbol, "IDEA");
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->bids.first().price, 9.47);
        QCOMPARE(depth.data->bids.first().quantity, 1733);
        QCOMPARE(depth.data->bids.first().orders, 4);
        QCOMPARE(depth.data->asks.size(), 1);
        QCOMPARE(depth.data->ltp, 9.48);
        QVERIFY(!depth.data->top_of_book_only);
        QVERIFY(broker.get_market_depth(creds_, "NIFTY", "NSE_INDEX").error.contains("index"));
        QVERIFY(broker.get_market_depth(creds_, "ITBEES", "NSE").error.contains("no quote"));
        server.answer("/quotes/neosymbol/", R"({"stat":"Not_Ok","emsg":"Invalid instrument/code","stCode":1009})");
        QCOMPARE(broker.get_quotes(creds_, {"IDEA"}).error, "Invalid instrument/code");
    }

    void knows_indices_by_the_names_kotak_has_published() {
        const auto key = [](const QString& symbol, const QString& exchange, qint64 number) {
            return kotak_key(
                add_listing(symbol, exchange + "_INDEX", symbol + "-IN", exchange, number, InstrumentType::INDEX));
        };
        QCOMPARE(key("BANKNIFTY", "NSE", 26009), "nse_cm|Nifty Bank");
        QCOMPARE(key("FINNIFTY", "NSE", 26037), "nse_cm|Nifty Fin Service");
        QCOMPARE(key("MIDCPNIFTY", "NSE", 26074), "nse_cm|NIFTY MID SELECT");
        QCOMPARE(key("NIFTYNXT50", "NSE", 26013), "nse_cm|Nifty Next 50");
        QCOMPARE(key("INDIAVIX", "NSE", 26017), "nse_cm|INDIA VIX");
        QCOMPARE(key("SENSEX", "BSE", 1), "bse_cm|SENSEX");
        QCOMPARE(key("SENSEX50", "BSE", 47), "bse_cm|SNSX50");
        QCOMPARE(key("BSECG", "BSE", 4), "bse_cm|BSE CG");
        QCOMPARE(key("NIFTYDEFENCE", "NSE", 26121), "nse_cm|26121"); // it has none for this one
        QCOMPARE(key("SENSEX", "NSE", 5), "nse_cm|5");
    }

    void asks_for_many_quotes_in_turn() {
        int asked = 0;
        ScriptedBrokerServer server([&asked](const SentRequest& r) {
            if (++asked == 1)
                return ScriptedAnswer("", 503);
            QJsonArray rows;
            const QStringList keys = QUrl::fromPercentEncoding(r.url.section('/', -2, -2).toUtf8()).split(',');
            for (const QString& key : keys)
                rows.append(QJsonObject{
                    {"exchange", key.section('|', 0, 0)}, {"exchange_token", key.section('|', 1)}, {"ltp", "1"}});
            return ScriptedAnswer(QJsonDocument(rows).toJson());
        });
        QVector<QString> many;
        for (int i = 0; i < 60; ++i) {
            many.append(QString("SHARE%1").arg(i));
            add_listing(many.last(), "NSE", many.last() + "-EQ", "NSE", 5000 + i);
        }
        KotakBroker broker;
        const auto quotes = broker.get_quotes(creds_, many);
        QCOMPARE(server.sent.size(), 3);
        QVERIFY(quotes.success);
        QCOMPARE(quotes.data->size(), 35); // what came back is worth having although a part of it did not
    }

    void reads_history() {
        QByteArray reply = R"({"status":"success","interval":"60min","data":{"candles":[
            ["2026-12-24T09:15:00+0530",12009.9,12019.35,12001.25,12001.5,163275,0],
            ["2026-12-24T10:15:00+0530",12001,12003,11998.25,12002,-2800171,0]]}})";
        ScriptedBrokerServer server([&reply](const SentRequest& r) {
            if (r.url.contains("nse_cm|26000"))
                return ScriptedAnswer(R"({"status":"ERROR","fault":{"code":400,"message":"Invalid neosymbol"}})", 400);
            return ScriptedAnswer(reply);
        });
        list_instruments();
        KotakBroker broker;
        auto bars = broker.get_history(another_user(), "NFO:NIFTY29DEC2626000CE", "60", "2026-12-24", "2026-12-24");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(server.sent.last().url,
                 "https://cis.kotaksecurities.com/market-data/1.0/historical/details?neosymbol=nse_fo|71505"
                 "&fromdate=2026-12-24&todate=2026-12-24&interval=60min");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "portal");
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->first().timestamp, kotak_test_ms("2026-12-24T09:15:00"));
        QCOMPARE(bars.data->first().high, 12019.35);
        QCOMPARE(bars.data->last().volume, 0.0);

        // The bar of a day that is not over has the hour of the opening. An index may go by its name only.
        reply = R"({"status":"success","data":{"candles":[["2026-12-23T00:00:00+0530",1,2,0.5,1.5,10,0],
            ["2026-12-24T09:15:00+0530",1.5,3,1,2.5,20,0]]}})";
        bars = broker.get_history(another_user(), "NIFTY", "1D", "2026-12-23", "2026-12-24");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QVERIFY(server.sent.last().url.contains("neosymbol=nse_cm|Nifty%2050&"));
        QVERIFY(server.sent.last().url.endsWith("&interval=D"));
        QCOMPARE(bars.data->last().timestamp, kotak_test_ms("2026-12-24T00:00:00"));
        reply = R"({"status":"ERROR","fault":{"code":400,"message":"No data found"}})";
        bars = broker.get_history(another_user(), "IDEA", "5m", "2026-12-26", "2026-12-26");
        QVERIFY(bars.success); // a weekend
        QVERIFY(bars.data->isEmpty());
        const qsizetype before = server.sent.size();
        QVERIFY(broker.get_history(another_user(), "IDEA", "D", "2010-01-01", "2010-12-31").data->isEmpty());
        QVERIFY(broker.get_history(another_user(), "GOLD30JUN27123000PE", "D", "2026-12-01", "2026-12-24")
                    .error.contains("commodities"));
        QCOMPARE(server.sent.size(), before);
        reply = R"({"status":"ERROR","fault":{"code":400,"message":"Invalid interval value"}})";
        QCOMPARE(broker.get_history(another_user(), "IDEA", "3", "2026-12-24", "2026-12-24").error,
                 "Invalid interval value");
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/quick/user/check-margin",
                      R"({"avlCash":"10197.480000","totMrgnUsd":"12540.400000","mrgnUsd":"40.400000",
            "ordMrgn":"12500.000000","rmsVldtd":"NOT_OK","reqdMrgn":"12540.400000","avlMrgn":"10197.480000",
            "insufFund":"2342.920000","stat":"Ok","stCode":200})");
        KotakBroker broker;
        const auto margin = broker.get_order_margins(creds_, order("IDEA", "NSE", OrderType::Limit, 9.39));
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 12500.0); // of this order, not of all of them
        QCOMPARE(margin.data->side, "BUY");
        const QJsonObject wanted{{"brkName", "KOTAK"}, {"brnchId", "ONLINE"}, {"exSeg", "nse_cm"}, {"prc", "9.39"},
                                 {"prcTp", "L"},       {"prod", "MIS"},       {"qty", "10"},       {"tok", "14366"},
                                 {"trgPrc", "0"},      {"trnsTp", "B"}};
        QCOMPARE(server.sent.last().jdata(), wanted);
        server.answer("/quick/user/check-margin", R"({"stat":"Not_Ok","emsg":"Invalid Exchange","stCode":1006})");
        QCOMPARE(broker.get_order_margins(creds_, order("IDEA", "NSE", OrderType::Limit, 9.39)).error,
                 "Invalid Exchange");
    }
};

QTEST_GUILESS_MAIN(TstBrokerKotak)
#include "tst_broker_kotak.moc"

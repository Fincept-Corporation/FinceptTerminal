// The Motilal Oswal adapter against answers from
// https://invest.motilaloswal.com/moapi/APIDocumentation/Introduction.

#include "BrokerTestKit.h"
#include "ScriptedBrokerServer.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/motilal/MotilalBroker.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

constexpr const char* kMoReference = "fin7f3a9c1e4b2d90812"; // its field takes ten of them
constexpr const char* kMoTag = "fin7f3a9c1";

QByteArray mo_data(const QJsonValue& data) {
    return QJsonDocument(QJsonObject{{"status", "SUCCESS"}, {"message", "Data"}, {"errorcode", ""}, {"data", data}})
        .toJson();
}

QByteArray mo_refusal(const char* code, const char* message, const char* status = "ERROR") {
    return QJsonDocument(QJsonObject{{"status", status}, {"message", message}, {"errorcode", code}}).toJson();
}

QJsonObject mo_with(QJsonObject row, const QJsonObject& more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        row.insert(it.key(), it.value());
    return row;
}

QJsonObject mo_order(const QJsonObject& more) {
    return mo_with(
        {
            {"ordercategory", "NORMAL"},
            {"clientid", "AA020"},
            {"exchange", "NSE"},
            {"symboltoken", 1660},
            {"symbol", "ITC EQ"},
            {"orderid", "1100000000131639"},
            {"ordertype", "Limit"},
            {"orderduration", "Day"},
            {"producttype", "DELIVERY"},
            {"error", ""},
            {"orderstatus", "Confirm"},
            {"buyorsell", "BUY"},
            {"totalqtyremaining", 50},
            {"orderqty", 50},
            {"qtytradedtoday", 0},
            {"disclosedqty", 0},
            {"price", 440.1},
            {"triggerprice", 0},
            {"entrydatetime", "17-Jun-2026 10:07:55"},
            {"lastmodifiedtime", "0"},
            {"uniqueorderid", "1700001AA020"},
            {"goodtilldate", "0"},
            {"averageprice", 0},
            {"totalqtytraded", 0},
            {"lotsize", 1},
            {"tag", kMoTag},
            {"recordinserttime", "17-Jun-2026 10:07:56"},
        },
        more);
}

QJsonObject mo_trade(const QJsonObject& more) {
    return mo_with(
        {
            {"clientid", "AA020"},
            {"exchange", "NSE"},
            {"symboltoken", "1660"},
            {"producttype", "DELIVERY"},
            {"symbol", "ITC"},
            {"precision", 2},
            {"multiplier", 1},
            {"tradeprice", 44000},
            {"tradeqty", 20},
            {"buyorsell", "Buy"},
            {"orderid", "1100000000131639"},
            {"tradeno", "50160094"},
            {"tradetime", "17-Jun-2026 10:08:01"},
            {"uniqueorderid", "1700001AA020"},
        },
        more);
}

} // namespace

class TstBrokerMotilal : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "motilal",
                             .api_key = "KEY:::aa020",
                             .api_secret = "PASSWORD:::APPSECRET",
                             .access_token = "AUTH_M:::ACCESS_M",
                             .user_id = "AA020"};

    static void list_instruments() {
        add_listing("ITC", "NSE", "ITC EQ", "NSE", 1660);
        add_listing("RELIANCE", "NSE", "RELIANCE EQ", "NSE", 2885).tick_size = 0.1;
        add_listing("EKANSH", "BSE", "EKANSH", "BSE", 531364);
        add_listing("NIFTY", "NSE_INDEX", "Nifty 50", "NSE", 26000, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY 29-Dec-2026 CE 26000", "NSEFO", 43854, InstrumentType::CE)
            .lot_size = 65;
        add_listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL 19-Jan-2027", "MCX", 580377, InstrumentType::FUT).lot_size =
            100;
        add_listing("USDINR27JAN27FUT", "CDS", "USDINR 27-Jan-2027", "NSECD", 1061, InstrumentType::FUT).tick_size =
            0.0025;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double quantity,
                              double price = 0, double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.quantity = quantity;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = kMoReference;
        return o;
    }

  private slots:
    void signs_in() {
        FakeBrokerServer server;
        const QJsonObject login{{"status", "SUCCESS"},
                                {"message", "Return Auth Token SUCCESS"},
                                {"errorcode", ""},
                                {"AuthToken", "AUTH_M"},
                                {"isAuthTokenVerified", "TRUE"}};
        server.answer("/authdirectapi", QJsonDocument(login).toJson());
        server.answer("/getaccesstoken",
                      R"({"status":"SUCCESS","message":"","errorcode":"","accesstoken":"ACCESS_M"})");
        MotilalBroker broker;
        auto session = broker.exchange_token(creds_.api_key, creds_.api_secret, "abcde1234f:::123456");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "AUTH_M:::ACCESS_M");
        QCOMPARE(session.user_id, "AA020");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 0));
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent[0].url, "https://openapi.motilaloswal.com/rest/login/v7/authdirectapi");
        const QString password = QCryptographicHash::hash("PASSWORDKEY", QCryptographicHash::Sha256).toHex();
        const QJsonObject wanted{
            {"userid", "AA020"}, {"password", password}, {"2FA", "ABCDE1234F"}, {"totp", "123456"}};
        QCOMPARE(server.sent[0].json(), wanted);
        QCOMPARE(server.sent[0].headers.value("ApiKey"), "KEY");
        QCOMPARE(server.sent[0].headers.value("vendorinfo"), "AA020");
        QCOMPARE(server.sent[0].headers.value("apisecretkey"), "APPSECRET");
        QVERIFY(!server.sent[0].headers.contains("Authorization"));
        QCOMPARE(server.sent[1].url, "https://openapi.motilaloswal.com/rest/login/v1/getaccesstoken");
        QCOMPARE(server.sent[1].headers.value("Authorization"), "AUTH_M");
        QVERIFY(!server.sent[1].headers.contains("accesstoken"));

        // Six digits are good for one time, the secret behind them for every day.
        BrokerCredentials creds = creds_;
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).error.contains("TOTP"));
        session = broker.exchange_token(creds.api_key, creds.api_secret, "18/10/1988:::JBSW Y3DP EHPK 3PXP");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent[2].json().value("2FA").toString(), "18/10/1988");
        QCOMPARE(server.sent[2].json().value("totp").toString().size(), 6);
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).success);

        // An API key from before there were secret keys
        session = broker.exchange_token("KEY:::AA020", "PASSWORD", "18/10/1988:::123456");
        QCOMPARE(session.access_token, "AUTH_M");
        QVERIFY(server.sent.last().url.endsWith("/authdirectapi"));

        // Its login page ends at an address with the token in it.
        const QString address = "https://www.google.com/?authtoken=d3bcc86824264c689bf18052bb724fa5_M";
        session = broker.exchange_token(creds_.api_key, creds_.api_secret, address);
        QCOMPARE(session.access_token, "d3bcc86824264c689bf18052bb724fa5_M:::ACCESS_M");
        session = broker.exchange_token(creds_.api_key, creds_.api_secret, address + ":::"); // the TOTP left empty
        QCOMPARE(session.access_token, "d3bcc86824264c689bf18052bb724fa5_M:::ACCESS_M");
        QVERIFY(server.sent.last().url.endsWith("/getaccesstoken"));
    }

    void says_why_a_sign_in_failed() {
        FakeBrokerServer server;
        MotilalBroker broker;
        const auto why = [&broker](const QString& key, const QString& secret, const QString& code) {
            return broker.exchange_token(key, secret, code).error;
        };
        QVERIFY(why("AA020", "PASSWORD", "18/10/1988:::123456").contains("client code"));
        QVERIFY(why("KEY:::AA020", ":::SECRET", "18/10/1988:::123456").contains("password"));
        QVERIFY(why("KEY:::AA020", "PASSWORD", ":::123456").contains("birth date"));
        QVERIFY(why("KEY:::AA020", "PASSWORD", "18/10/1988").contains("six digits"));
        QVERIFY(server.sent.isEmpty());

        server.answer("/authdirectapi", mo_refusal("MO1093", "Invalid TOTP", "FAILURE"));
        QCOMPARE(why("KEY:::AA020", "PASSWORD", "18/10/1988:::123456"), "Invalid TOTP");
        server.answer("/authdirectapi",
                      R"({"status":"SUCCESS","errorcode":"","AuthToken":"AUTH_M","isAuthTokenVerified":"FALSE"})");
        QVERIFY(why("KEY:::AA020", "PASSWORD", "18/10/1988:::123456").contains("SMS"));
        server.answer("/authdirectapi",
                      R"({"status":"SUCCESS","errorcode":"","AuthToken":"AUTH_M","isAuthTokenVerified":"TRUE"})");
        server.answer("/getaccesstoken", mo_refusal("MO8001", "Invalid Token"));
        const QString refused = why("KEY:::AA020", "PASSWORD:::SECRET", "18/10/1988:::123456");
        QVERIFY(refused.contains("Invalid Token"));
        QVERIFY(!refused.contains("TOKEN_EXPIRED")); // nobody is signed in yet
    }

    void sends_orders_as_motilal_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/placeorder", R"({"status":"SUCCESS","message":"Order Placed Successfully","errorcode":"",
            "uniqueorderid":"2400155AA020"})");
        MotilalBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().json() : QJsonObject{{"error", answer.error}};
        };
        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 5, 1210.5);
        o.product_type = ProductType::Delivery;
        const QJsonObject wanted{
            {"exchange", "NSE"},  {"symboltoken", 2885},    {"buyorsell", "BUY"},        {"ordertype", "LIMIT"},
            {"price", 1210.5},    {"triggerprice", 0},      {"producttype", "DELIVERY"}, {"orderduration", "DAY"},
            {"quantityinlot", 5}, {"disclosedquantity", 0}, {"amoorder", "N"},           {"tag", kMoTag},
        };
        QCOMPARE(sent(o), wanted); // and no client code: from anybody but a dealer that is refused
        QCOMPARE(server.sent.last().url, "https://openapi.motilaloswal.com/rest/trans/v2/placeorder");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "AUTH_M");
        QCOMPARE(server.sent.last().headers.value("accesstoken"), "ACCESS_M");
        QCOMPARE(broker.place_order(creds_, o).order_id, "2400155AA020");

        // In lots, whatever the instrument
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 130, 99.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("exchange").toString(), "NSEFO");
        QCOMPARE(stop_limit.value("buyorsell").toString(), "SELL");
        QCOMPARE(stop_limit.value("ordertype").toString(), "STOPLOSS");
        QCOMPARE(stop_limit.value("producttype").toString(), "NORMAL");
        QCOMPARE(stop_limit.value("quantityinlot").toInt(), 2);
        QCOMPARE(stop_limit.value("price").toDouble(), 99.5);
        QCOMPARE(stop_limit.value("triggerprice").toDouble(), 100.25);
        QCOMPARE(sent(order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, 300, 7412)).value("quantityinlot").toInt(),
                 3);
        QCOMPARE(sent(order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, 100, 7412)).value("producttype").toString(),
                 "VALUEPLUS");
        o = order("ITC", "NSE", OrderType::Limit, 1, 440);
        o.product_type = ProductType::MTF;
        QCOMPARE(sent(o).value("producttype").toString(), "MTF");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refusal = [&](const UnifiedOrder& wrong) { return sent(wrong).value("error").toString(); };
        QVERIFY(refusal(order("NOSUCH", "NSE", OrderType::Limit, 1, 1)).contains("NOSUCH on NSE"));
        QVERIFY(refusal(order("NIFTY", "NSE_INDEX", OrderType::Limit, 1, 1)).contains("index"));
        QVERIFY(refusal(order("USDINR27JAN27FUT", "CDS", OrderType::Limit, 1, 91.2)).contains("Currency"));
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 100, 99.5);
        o.product_type = ProductType::Margin;
        QVERIFY(refusal(o).contains("lots of 65"));
        QVERIFY(refusal(order("ITC", "NSE", OrderType::Limit, 0.5, 440)).contains("lots of 1"));
        o.quantity = 65;
        o.product_type = ProductType::Delivery;
        QVERIFY(refusal(o).contains("NRML"));
        o = order("ITC", "NSE", OrderType::Limit, 1, 440);
        o.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(o).contains("bracket"));
        QCOMPARE(server.sent.size(), before);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/placeorder", R"({"status":"SUCCESS","errorcode":"","uniqueorderid":"2400155AA020"})");
        MotilalBroker broker;
        UnifiedOrder o = order("ITC", "NSE", OrderType::Limit, 5, 440);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            QCOMPARE(server.sent.last().json().value("orderduration").toString(), validity);
        }
        QVERIFY(broker.profile().after_market_orders);
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().json().value("amoorder").toString(), "Y");
        const qsizetype before = server.sent.size();
        o.validity = "GTD"; // the order does not say until when
        QVERIFY(broker.place_order(creds_, o).error.contains("GTD"));
        QCOMPARE(server.sent.size(), before);
    }

    void a_market_order_goes_out_with_a_limit() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/placeorder", R"({"status":"SUCCESS","errorcode":"","uniqueorderid":"2400155AA020"})");
        server.answer("/getltpdata", mo_data(QJsonObject{{"exchange", "NSE"}, {"scripcode", 2885}, {"ltp", 121050}}));
        MotilalBroker broker;
        QVERIFY(broker.profile().market_orders_as_limit);
        auto placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market, 5));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QVERIFY(placed.note.contains("1216.60"));
        QCOMPARE(server.sent.last().json().value("ordertype").toString(), "LIMIT");
        QCOMPARE(server.sent.last().json().value("price").toDouble(), 1216.6);
        QCOMPARE(server.sent.last().json().value("triggerprice").toDouble(), 0.0);

        // A stop goes by its trigger and needs no price.
        UnifiedOrder stop = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLoss, 65, 0, 80);
        stop.side = OrderSide::Sell;
        stop.product_type = ProductType::Margin;
        const qsizetype before = server.sent.size();
        placed = broker.place_order(creds_, stop);
        QVERIFY(placed.success && !placed.note.isEmpty());
        QCOMPARE(server.sent.size(), before + 1);
        QCOMPARE(server.sent.last().json().value("ordertype").toString(), "STOPLOSS");
        QCOMPARE(server.sent.last().json().value("price").toDouble(), 77.6);
        QCOMPARE(server.sent.last().json().value("triggerprice").toDouble(), 80.0);

        // Without a price of this very instrument there is no order.
        placed = broker.place_order(creds_, order("ITC", "NSE", OrderType::Market, 5));
        QVERIFY(placed.error.contains("limit order"));
        QVERIFY(server.sent.last().url.endsWith("/getltpdata"));
    }

    void tells_a_refusal_from_an_ended_session() {
        FakeBrokerServer server;
        list_instruments();
        MotilalBroker broker;
        const UnifiedOrder o = order("ITC", "NSE", OrderType::Limit, 5, 440);
        const auto error_of = [&](const QByteArray& body, int status = 200) {
            server.answer("/placeorder", body, status);
            return broker.place_order(creds_, o).error;
        };
        QCOMPARE(error_of(mo_refusal("MO1057", "Invalid Product Type Parameter")), "Invalid Product Type Parameter");
        QCOMPARE(error_of(mo_refusal("MO1055", "Invalid Quantity Parameter")), "Invalid Quantity Parameter");
        QCOMPARE(error_of(mo_refusal("M01108", "Cannot place Market orders for Algo Orders")),
                 "Cannot place Market orders for Algo Orders");
        for (const char* code : {"MO8001", "MO8002", "MO8003", "MO1011"})
            QVERIFY(error_of(mo_refusal(code, "Invalid Token", "FAILURE")).startsWith("[TOKEN_EXPIRED] "));
        QVERIFY(error_of(mo_refusal("", "Session not found")).startsWith("[TOKEN_EXPIRED] "));
        QVERIFY(error_of("", 401).startsWith("[TOKEN_EXPIRED] "));
        QCOMPARE(error_of("<html>Forbidden</html>", 403), "HTTP 403");
        const QString address = error_of(mo_refusal("MO2035", "Unauthorized IP Address"));
        QVERIFY(address.contains("registered"));
        QVERIFY(!address.contains("TOKEN_EXPIRED"));
    }

    void finds_an_order_whose_answer_got_lost() {
        QJsonArray listed;
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            return r.url.endsWith("/getorderbook") ? ScriptedAnswer(mo_data(listed)) : ScriptedAnswer("", 504);
        });
        list_instruments();
        MotilalBroker broker;
        const UnifiedOrder o = order("ITC", "NSE", OrderType::Limit, 50, 440.1);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504");
        listed = {mo_order({{"uniqueorderid", "1700000AA020"}, {"tag", " "}}), mo_order({})};
        const auto placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "1700001AA020");
        QCOMPARE(server.count("/placeorder"), 2); // once each
    }

    void changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject stop = mo_order({{"uniqueorderid", "2AA020"},
                                           {"exchange", "NSEFO"},
                                           {"symboltoken", 43854},
                                           {"buyorsell", "SELL"},
                                           {"ordertype", "Stoploss"},
                                           {"price", 77.6},
                                           {"triggerprice", 80},
                                           {"orderqty", 130},
                                           {"lotsize", 65},
                                           {"producttype", "NORMAL"},
                                           {"lastmodifiedtime", "17-Jun-2026 11:31:25"}});
        const QJsonObject begun = mo_order(
            {{"uniqueorderid", "3AA020"}, {"totalqtytraded", 20}, {"totalqtyremaining", 30}, {"qtytradedtoday", 20}});
        server.answer("/getorderbook", mo_data(QJsonArray{mo_order({}), stop, begun}));
        server.answer("/gettradebook", mo_data(QJsonArray{}));
        server.answer("/modifyorder", R"({"status":"SUCCESS","message":"Modify Order Request Sent Successfully"})");
        server.answer("/cancelorder", R"({"status":"SUCCESS","message":"Cancel Order Request Sent","errorcode":""})");
        MotilalBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));

        OrderChange change;
        change.now = orders.data->at(0);
        change.type = OrderType::Limit;
        change.quantity = 60;
        change.price = 441.05;
        auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "1700001AA020");
        const QJsonObject wanted{
            {"uniqueorderid", "1700001AA020"},
            {"newordertype", "LIMIT"},
            {"neworderduration", "DAY"},
            {"newprice", 441.05},
            {"newtriggerprice", 0},
            {"newquantityinlot", 60},
            {"newdisclosedquantity", 0},
            {"newgoodtilldate", ""},
            {"qtytradedtoday", 0},
            {"lastmodifiedtime", "17-Jun-2026 10:07:56"}, // never changed: when it was taken
        };
        QCOMPARE(server.sent.last().json(), wanted);
        QCOMPARE(server.sent.last().url, "https://openapi.motilaloswal.com/rest/trans/v5/modifyorder");

        // The stop of a position becomes its target.
        change.now = orders.data->at(1);
        change.quantity = 130;
        change.price = 140;
        changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        const QJsonObject target = server.sent.last().json();
        QCOMPARE(target.value("newordertype").toString(), "LIMIT");
        QCOMPARE(target.value("newquantityinlot").toInt(), 2);
        QCOMPARE(target.value("newtriggerprice").toDouble(), 0.0);
        QCOMPARE(target.value("lastmodifiedtime").toString(), "17-Jun-2026 11:31:25");

        change.now = orders.data->at(2);
        change.quantity = 50;
        QVERIFY(broker.change_order(creds_, change).error.contains("Part of this order"));
        QVERIFY(server.sent.last().url.endsWith("/getorderbook"));

        change.now = orders.data->at(0);
        server.answer("/modifyorder", mo_refusal("MO1067", "Order Is Already Traded"));
        QCOMPARE(broker.change_order(creds_, change).error, "Order Is Already Traded");

        QVERIFY(broker.cancel_order(creds_, "1700001AA020").success);
        QCOMPARE(server.sent.last().json(), (QJsonObject{{"uniqueorderid", "1700001AA020"}}));
        server.answer("/cancelorder", mo_refusal("MO1060", "Invalid Order Id Input Parameter"));
        QCOMPARE(broker.cancel_order(creds_, "9").error, "Invalid Order Id Input Parameter");
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        const auto in_state = [](const char* number, const char* state, const QJsonObject& more = {}) {
            return mo_with(mo_order({{"uniqueorderid", number}, {"orderstatus", state}}), more);
        };
        // Average prices in this book are whole numbers of nobody says what.
        const QJsonObject filled{
            {"totalqtytraded", 50}, {"totalqtyremaining", 0}, {"averageprice", 4400900}, {"producttype", "VALUEPLUS"}};
        const QJsonObject stop{{"exchange", "NSEFO"},    {"symboltoken", 43854},    {"buyorsell", "Sell"},
                               {"price", 99.5},          {"ordertype", "Stoploss"}, {"triggerprice", 100.25},
                               {"producttype", "NORMAL"}};
        const QJsonObject refused{{"error", "Market/Close price not available."},
                                  {"ordertype", "Market"},
                                  {"price", 0},
                                  {"totalqtytraded", 1},
                                  {"averageprice", 394305},
                                  {"entrydatetime", "0"}};
        server.answer(
            "/getorderbook",
            mo_data(QJsonArray{in_state("1", "Confirm"), in_state("2", "Traded", filled),
                               in_state("3", "Partial", {{"totalqtytraded", 20}}), in_state("4", "Confirm", stop),
                               in_state("5", "Error", refused), in_state("6", "Cancel"), in_state("7", "Rejected"),
                               in_state("8", "Sent"), in_state("9", "Unknown", {{"producttype", "MTF"}})}));
        server.answer("/gettradebook",
                      mo_data(QJsonArray{mo_trade({{"uniqueorderid", "2"}}),
                                         mo_trade({{"uniqueorderid", "2"}, {"tradeqty", 30}, {"tradeprice", 44015}}),
                                         mo_trade({{"uniqueorderid", "77"}, {"tradeprice", 1}})}));
        MotilalBroker broker;
        const auto answer = broker.get_orders(creds_);
        QVERIFY2(answer.success, qPrintable(answer.error));
        const QVector<BrokerOrderInfo> orders = *answer.data;
        QCOMPARE(orders.size(), 9);
        QCOMPARE(orders[0].order_id, "1");
        QCOMPARE(orders[0].exchange_order_id, "1100000000131639");
        QCOMPARE(orders[0].symbol, "ITC");
        QCOMPARE(orders[0].exchange, "NSE");
        QCOMPARE(orders[0].side, "buy");
        QCOMPARE(orders[0].order_type, "limit");
        QCOMPARE(orders[0].product_type, "CNC");
        QCOMPARE(orders[0].quantity, 50.0);
        QCOMPARE(orders[0].price, 440.1);
        QCOMPARE(orders[0].status, "open");
        QCOMPARE(orders[0].timestamp, "2026-06-17T10:07:55+05:30");
        QCOMPARE(orders[1].status, "filled");
        QCOMPARE(orders[1].filled_qty, 50.0);
        QCOMPARE(orders[1].avg_price, (20 * 440.0 + 30 * 440.15) / 50);
        QCOMPARE(orders[1].product_type, "MIS");
        QCOMPARE(orders[2].status, "partial");
        QCOMPARE(orders[2].filled_qty, 20.0);
        QCOMPARE(orders[2].avg_price, 0.0); // its trades are not in the list yet
        QCOMPARE(orders[3].symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(orders[3].exchange, "NFO");
        QCOMPARE(orders[3].side, "sell");
        QCOMPARE(orders[3].status, "trigger_pending");
        QCOMPARE(orders[3].order_type, "stop_loss_limit");
        QCOMPARE(orders[3].product_type, "NRML");
        QCOMPARE(orders[3].price, 99.5);
        QCOMPARE(orders[3].trigger_price, 100.25);
        QCOMPARE(orders[3].stop_price, 100.25);
        QCOMPARE(orders[4].status, "rejected");
        QCOMPARE(orders[4].message, "Market/Close price not available.");
        QCOMPARE(orders[4].order_type, "market");
        QCOMPARE(orders[4].filled_qty, 0.0);
        QCOMPARE(orders[4].timestamp, "2026-06-17T10:07:56+05:30");
        QCOMPARE(orders[5].status, "cancelled");
        QCOMPARE(orders[6].status, "rejected");
        QCOMPARE(orders[7].status, "pending");
        QCOMPARE(orders[8].status, "open");
        QCOMPARE(orders[8].product_type, "MTF");

        // An empty book, in both forms, and one that could not be read
        server.answer("/getorderbook", mo_data(QJsonValue()));
        QVERIFY(broker.get_orders(creds_).data->isEmpty());
        server.answer("/getorderbook", mo_refusal("MO1013", "Order Not Found", "FAILURE"));
        QVERIFY(broker.get_orders(creds_).success);
        server.answer("/getorderbook", mo_refusal("MO5000", "Server Connectivity Failed", "FAILURE"));
        QCOMPARE(broker.get_orders(creds_).error, "Server Connectivity Failed");
    }

    void reads_the_trade_book() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject option{
            {"exchange", "NSEFO"},    {"symboltoken", "43854"}, {"producttype", "NORMAL"}, {"buyorsell", "Sell"},
            {"tradeqty", 65},         {"tradeprice", 10025},    {"precision", 0},          {"tradetime", "17/06/2026"},
            {"tradeno", "T27vvFpS6e"}};
        const QJsonObject currency{
            {"exchange", "NSECD"}, {"symboltoken", "1061"}, {"tradeprice", 912575}, {"precision", 4}};
        server.answer("/gettradebook", mo_data(QJsonArray{mo_trade({}), mo_trade(option), mo_trade(currency)}));
        MotilalBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 3);
        const BrokerFill first = fills.data->at(0);
        QCOMPARE(first.fill_id, "50160094");
        QCOMPARE(first.order_id, "1700001AA020");
        QCOMPARE(first.symbol, "ITC");
        QCOMPARE(first.exchange, "NSE");
        QCOMPARE(first.product_type, "CNC");
        QCOMPARE(first.side, OrderSide::Buy);
        QCOMPARE(first.quantity, 20.0);
        QCOMPARE(first.price, 440.0);
        QCOMPARE(first.timestamp, "2026-06-17T10:08:01+05:30");
        const BrokerFill second = fills.data->at(1);
        QCOMPARE(second.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(second.side, OrderSide::Sell);
        QCOMPARE(second.price, 100.25);
        QCOMPARE(second.timestamp, "2026-06-17T00:00:00+05:30");
        QCOMPARE(fills.data->at(2).price, 91.2575);
        server.answer("/gettradebook", mo_refusal("MO1014", "TradeNot Found", "FAILURE"));
        QVERIFY(broker.get_fills(creds_).data->isEmpty());
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        // 65 options bought at 90 on another day, which closed at 95 yesterday; 65 more today at 100
        const QJsonObject carried{
            {"exchange", "NSEFO"},
            {"productname", "NORMAL"},
            {"symboltoken", 43854},
            {"symbol", "NIFTY"},
            {"buyquantity", 130},
            {"buyamount", 12675},
            {"sellquantity", 0},
            {"sellamount", 0},
            {"daybuyquantity", 65},
            {"daybuyamount", 6500},
            {"daysellquantity", 0},
            {"daysellamount", 0},
            {"LTP", 110},
            {"marktomarket", 1625},
            {"bookedprofitloss", 0},
            {"cfbuyquantity", 65},
            {"cfbuyamount", 5850},
            {"cfsellquantity", 0},
            {"cfsellamount", 0},
            {"actualbookedprofitloss", 0},
            {"actualmarktomarket", 1950},
        };
        const QJsonObject untouched{{"exchange", "NSE"}, {"productname", "NORMAL"}, {"symboltoken", 1594},
                                    {"symbol", "INFY"},  {"buyquantity", 0},        {"sellquantity", 0},
                                    {"LTP", 0}};
        const QJsonObject closed{{"exchange", "NSE"},       {"productname", "VALUEPLUS"},
                                 {"symboltoken", 1660},     {"buyquantity", 10},
                                 {"sellquantity", 10},      {"LTP", 441},
                                 {"marktomarket", 0},       {"bookedprofitloss", -320},
                                 {"actualmarktomarket", 0}, {"actualbookedprofitloss", -320}};
        const QJsonObject sold{
            {"exchange", "MCX"},    {"productname", "NORMAL"},   {"symboltoken", 580377},   {"buyquantity", 0},
            {"sellquantity", 100},  {"daysellquantity", 100},    {"daysellamount", 741200}, {"LTP", 7400},
            {"marktomarket", 1200}, {"actualmarktomarket", 1200}};
        server.answer("/getposition", mo_data(QJsonArray{carried, untouched, closed, sold}));
        MotilalBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        const BrokerPosition first = positions.data->at(0);
        QCOMPARE(first.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(first.exchange, "NFO");
        QCOMPARE(first.product_type, "NRML");
        QCOMPARE(broker.product_from_wire(first.product_type), ProductType::Margin);
        QCOMPARE(first.quantity, 130.0);
        QCOMPARE(first.avg_price, 95.0); // what was paid, not yesterday's close
        QCOMPARE(first.multiplier, 1.0);
        QCOMPARE(first.pnl, 1950.0);
        QCOMPARE(first.day_pnl.value(), 1625.0);
        QCOMPARE(first.side, "LONG");
        const BrokerPosition second = positions.data->at(1);
        QCOMPARE(second.symbol, "ITC");
        QCOMPARE(second.quantity, 0.0);
        QCOMPARE(second.pnl, -320.0);
        QCOMPARE(second.product_type, "MIS");
        const BrokerPosition third = positions.data->at(2);
        QCOMPARE(third.symbol, "CRUDEOIL19JAN27FUT");
        QCOMPARE(third.quantity, -100.0);
        QCOMPARE(third.side, "SHORT");
        QCOMPARE(third.avg_price, 7412.0);
        QCOMPARE(third.multiplier, 0.0);
        QVERIFY(third.pnl_pct > 0);

        server.answer("/getposition", mo_refusal("MO1016", "Position Not Found", "FAILURE"));
        QVERIFY(broker.get_positions(creds_).data->isEmpty());
        server.answer("/getposition", "", 500);
        QVERIFY(!broker.get_positions(creds_).success);
    }

    void reads_holdings() {
        ScriptedBrokerServer server([](const SentRequest& r) {
            if (r.url.endsWith("/getdpholding"))
                return ScriptedAnswer(R"({"status":"SUCCESS","message":"DP Holding Data","errorcode":"","data":[
                    {"clientcode":"AA020","scripisinno":"INE154A01025","dpquantity":100,"blockedquantity":30,
                     "scripname":"ITC EQ","buyavgprice":400.5,"bsescripcode":500875,"nsesymboltoken":1660},
                    {"clientcode":"AA020","dpquantity":7,"scripname":"EKANSH","buyavgprice":0,"bsescripcode":531364,
                     "nsesymboltoken":0},
                    {"clientcode":"AA020","dpquantity":3,"scripname":"GONE EQ","buyavgprice":10,"bsescripcode":0,
                     "nsesymboltoken":99}]})");
            if (r.json().value("scripcode").toInt() == 1660)
                return ScriptedAnswer(mo_data(QJsonObject{{"scripcode", 1660}, {"ltp", 44010}, {"close", 44290}}));
            return ScriptedAnswer(mo_refusal("MO1058", "Invalid Scrip Code Input Parameter"));
        });
        list_instruments();
        MotilalBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 3);
        const BrokerHolding itc = holdings.data->at(0);
        QCOMPARE(itc.symbol, "ITC");
        QCOMPARE(itc.exchange, "NSE");
        QCOMPARE(itc.quantity, 100.0); // 30 of them sold today or about to be
        QCOMPARE(itc.ltp, 440.1);
        QCOMPARE(itc.prev_close, 442.9);
        QVERIFY(qAbs(itc.pnl - 100 * (440.1 - 400.5)) < 1e-9);
        QCOMPARE(holdings.data->at(1).symbol, "EKANSH");
        QCOMPARE(holdings.data->at(1).exchange, "BSE");
        QCOMPARE(holdings.data->at(1).pnl, 0.0);
        QCOMPARE(holdings.data->at(2).symbol, "GONE EQ"); // not in the list any more
    }

    void reads_funds() {
        FakeBrokerServer server;
        MotilalBroker broker;
        const auto line = [](int number, const char* what, double amount) {
            return QJsonObject{{"srno", number}, {"particulars", what}, {"amount", amount}};
        };
        server.answer(
            "/getreportmargindetail",
            mo_data(QJsonArray{line(100, "Total Available Margin(A-B-C-D)", 49833896),
                               line(102, "Available for Cash / SLBM Segment", 49833896),
                               line(201, "Cash Balance(Cash Margin)", 50000000),
                               line(220, "Non-Cash Balance(Non-Cash Margin)", 474919.06),
                               line(300, "Margin Usage Details (B)", 622432.4), line(301, "Equities", 674.75)}));
        const auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 49833896.0);
        QCOMPARE(funds.data->used_margin, 622432.4);
        QCOMPARE(funds.data->collateral, 474919.06);
        server.answer("/getreportmargindetail", mo_data(QJsonArray{}));
        QVERIFY(!broker.get_funds(creds_).success);
        server.answer("/getreportmargindetail", mo_refusal("MO8002", "Token Expired", "FAILURE"));
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
    }

    void reads_quotes_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/getltpdata",
                      R"({"status":"SUCCESS","message":"LTP DATA","errorcode":"","data":{"exchange":"NSE",
            "scripcode":1660,"open":44500,"high":44720,"low":43950,"close":44290,"ltp":44010,"volume":7017,"ask":44020,
            "bid":44010}})");
        server.answer("/getindexltpdata", R"({"status":"SUCCESS","message":"INDEX LTP DATA","errorcode":"","data":[
            {"exchange":"NSECASH","scripcode":26000,"open":17451.25,"high":17579,"low":17427.7,"close":17321.9,
             "ltp":17566.6}]})");
        MotilalBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NSE:ITC", "NIFTY", "RELIANCE"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 2); // the last one got somebody else's price
        const BrokerQuote share = quotes.data->at(0);
        QCOMPARE(share.symbol, "NSE:ITC");
        QCOMPARE(share.ltp, 440.1);
        QCOMPARE(share.close, 442.9);
        QVERIFY(qAbs(share.change + 2.8) < 1e-9);
        QCOMPARE(share.bid, 440.1);
        QCOMPARE(share.volume, 7017.0);
        QCOMPARE(quotes.data->at(1).ltp, 17566.6); // in rupees
        QCOMPARE(server.sent[0].json(), (QJsonObject{{"exchange", "NSE"}, {"scripcode", 1660}}));
        QCOMPARE(server.sent[1].json(), (QJsonObject{{"exchangename", "NSE"}, {"scripcode", "26000"}}));

        // One it does not know is no reason to give up; a dead line is.
        server.answer("/getltpdata", mo_refusal("MO1058", "Invalid Scrip Code Input Parameter"));
        server.sent.clear();
        QCOMPARE(broker.get_quotes(creds_, {"ITC", "RELIANCE"}).error, "Invalid Scrip Code Input Parameter");
        QCOMPARE(server.sent.size(), 2);
        server.answer("/getltpdata", "", 502);
        QCOMPARE(broker.get_quotes(creds_, {"ITC", "RELIANCE"}).error, "HTTP 502");
        QCOMPARE(server.sent.size(), 3);

        const auto level = [](int quantity, int price, int orders) {
            return QJsonObject{{"quantity", quantity}, {"price", price}, {"numberoforders", orders}};
        };
        const QJsonObject levels{{"exchange", "NSE"},
                                 {"scripcode", 1660},
                                 {"buy", QJsonArray{level(31, 44000, 1), level(19, 44010, 2), level(0, 0, 0)}},
                                 {"sell", QJsonArray{level(254, 44030, 8), level(84, 44020, 5)}}};
        server.answer("/getmarketdepth", mo_data(levels));
        const auto depth = broker.get_market_depth(creds_, "ITC", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->bids.size(), 2);
        QCOMPARE(depth.data->bids.first().price, 440.1);
        QCOMPARE(depth.data->bids.first().orders, 2);
        QCOMPARE(depth.data->asks.first().price, 440.2);
        QCOMPARE(depth.data->asks.first().quantity, 84);
        QVERIFY(broker.get_market_depth(creds_, "NIFTY", "NSE_INDEX").error.contains("index"));
    }

    void has_no_history() {
        FakeBrokerServer server;
        list_instruments();
        MotilalBroker broker;
        QVERIFY(broker.get_history(creds_, "ITC", "D", "2026-12-01", "2026-12-24").error.contains("no price history"));
        QVERIFY(server.sent.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstBrokerMotilal)
#include "tst_broker_motilal.moc"

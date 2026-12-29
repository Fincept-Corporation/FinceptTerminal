// The 5paisa adapter against answers from https://xstream.5paisa.com/dev-docs.

#include "BrokerTestKit.h"
#include "ScriptedBrokerServer.h"
#include "core/crypto/Totp.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/fivepaisa/FivePaisaBroker.h"

#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

constexpr const char* kFpReference = "fin0123456789abcdef0";

QByteArray fp_answer(QJsonObject body, int status = 0, const QString& message = "Success") {
    body["Status"] = status;
    body["Message"] = message;
    const QJsonObject head{{"responseCode", "5P"}, {"status", "0"}, {"statusDescription", "Success"}};
    return QJsonDocument(QJsonObject{{"head", head}, {"body", body}}).toJson();
}

QByteArray fp_book(const QJsonArray& rows) {
    return fp_answer({{"OrderBookDetail", rows}});
}

QJsonObject fp_order(QJsonObject more) {
    const QJsonObject usual{
        {"AHProcess", "N"},
        {"AfterHours", "N"},
        {"AtMarket", "N"},
        {"AveragePrice", 1210.5},
        {"BrokerOrderId", 182},
        {"BuySell", "B"},
        {"DelvIntra", "D"},
        {"Exch", "N"},
        {"ExchType", "C"},
        {"ExchOrderID", "1500000035029169"},
        {"OrderStatus", "Pending"},
        {"OrderValidity", 0},
        {"PendingQty", 5},
        {"Qty", 5},
        {"Rate", 1210.5},
        {"Reason", ""},
        {"RemoteOrderID", kFpReference},
        {"SLTriggerRate", 0},
        {"SLTriggered", "N"},
        {"ScripCode", 2885},
        {"ScripName", "RELIANCE"},
        {"TradedQty", 0},
        {"WithSL", "N"},
        {"MtfFlag", "N"},
        {"BrokerOrderTime", "/Date(1707279047230+0530)/"},
    };
    for (auto it = usual.begin(); it != usual.end(); ++it) {
        if (!more.contains(it.key()))
            more.insert(it.key(), it.value());
    }
    return more;
}

qint64 fp_test_ms(int year, int month, int day, int hour = 0, int minute = 0) {
    return QDateTime(QDate(year, month, day), QTime(hour, minute), ist_zone()).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerFivepaisa : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "fivepaisa",
                             .api_key = "APP:::USER:::50012322",
                             .api_secret = "ENCRYPTION",
                             .access_token = "TOKEN",
                             .user_id = "50012322"};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "RELIANCE", "NSE", 2885).tick_size = 0.1;
        add_listing("ITC", "NSE", "ITC", "NSE", 1660);
        add_listing("SFL", "BSE", "SFL", "BSE", 540203);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY", "NSE_INDEX", 999920000, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY 29 DEC 2026 CE 26000.00", "NFO", 43854, InstrumentType::CE);
        add_listing("GOLD05FEB27FUT", "MCX", "GOLD 05 FEB 2027", "MCX", 559933, InstrumentType::FUT).tick_size = 1;
    }

    static UnifiedOrder order(const QString& symbol, const QString& exchange, OrderType type, double price = 0,
                              double stop = 0) {
        UnifiedOrder o;
        o.symbol = symbol;
        o.exchange = exchange;
        o.order_type = type;
        o.quantity = 5;
        o.price = price;
        o.stop_price = stop;
        o.client_order_id = kFpReference;
        return o;
    }

  private slots:
    void signs_in_with_pin_and_totp() {
        FakeBrokerServer server;
        server.answer("/TOTPLogin", fp_answer({{"RequestToken", "REQUEST"}}));
        server.answer("/GetAccessToken", fp_answer({{"AccessToken", "JWT"}, {"ClientCode", "50012322"}}));
        FivePaisaBroker broker;
        auto session = broker.exchange_token("APP:::USER:::50012322", "ENCRYPTION", ":::1234:::123456");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "JWT");
        QCOMPARE(session.user_id, "50012322");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(23, 59));
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent[0].url, "https://Openapi.5paisa.com/VendorsAPI/Service1.svc/TOTPLogin");
        QCOMPARE(server.sent[0].json().value("head").toObject(), (QJsonObject{{"Key", "APP"}}));
        QCOMPARE(server.sent[0].json().value("body").toObject(),
                 (QJsonObject{{"Email_ID", "50012322"}, {"PIN", "1234"}, {"TOTP", "123456"}}));
        QCOMPARE(server.sent[1].json().value("body").toObject(),
                 (QJsonObject{{"RequestToken", "REQUEST"}, {"EncryKey", "ENCRYPTION"}, {"UserId", "USER"}}));
        QVERIFY(!server.sent[1].headers.contains("Authorization"));

        // Six digits are good for one time, the secret behind them for every day.
        BrokerCredentials creds = creds_;
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).error.contains("TOTP"));
        session = broker.exchange_token(creds.api_key, creds.api_secret, "me@example.org:::1234:::JBSW Y3DP EHPK 3PXP");
        QVERIFY2(session.success, qPrintable(session.error));
        const QJsonObject login = server.sent[2].json().value("body").toObject();
        QCOMPARE(login.value("Email_ID").toString(), "me@example.org");
        QCOMPARE(login.value("TOTP").toString().size(), 6);
        creds.additional_data = session.additional_data;
        QVERIFY(broker.refresh_session(creds).success);
        QVERIFY(server.sent.last().url.endsWith("/GetAccessToken"));
    }

    void signs_in_through_5paisas_site() {
        FakeBrokerServer server;
        server.answer("/GetAccessToken", fp_answer({{"AccessToken", "JWT"}, {"ClientCode", "50012322"}}));
        FivePaisaBroker broker;
        const auto session = broker.exchange_token("APP:::USER:::50012322", "ENCRYPTION",
                                                   "https://www.google.com/?RequestToken=eyJh.eyJ1.-Cq_o&state=MAE");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent.size(), 1);
        QCOMPARE(server.sent[0].json().value("body").toObject().value("RequestToken").toString(), "eyJh.eyJ1.-Cq_o");
        broker.exchange_token("APP:::USER:::50012322", "ENCRYPTION", " eyJh ");
        QCOMPARE(server.sent[1].json().value("body").toObject().value("RequestToken").toString(), "eyJh");
        // In the first box of the form, the other two empty
        broker.exchange_token("APP:::USER:::50012322", "ENCRYPTION", "https://a.b/?RequestToken=eyJh.eyJ1.-Cq_o::::::");
        QCOMPARE(server.sent[2].json().value("body").toObject().value("RequestToken").toString(), "eyJh.eyJ1.-Cq_o");

        // Every later question names the client code: with another one's they would all be refused.
        QVERIFY(broker.exchange_token("APP:::USER:::50099999", "ENCRYPTION", "eyJh").error.contains("50012322"));
    }

    void says_why_a_sign_in_failed() {
        FakeBrokerServer server;
        FivePaisaBroker broker;
        QVERIFY(broker.exchange_token("APP", "ENCRYPTION", ":::1234:::123456").error.contains("user id"));
        QVERIFY(broker.exchange_token("APP:::USER:::5", "", ":::1234:::123456").error.contains("encryption key"));
        QVERIFY(broker.exchange_token("APP:::USER:::5", "E", ":::1234:::12345!").error.contains("six digits"));
        QVERIFY(broker.exchange_token("APP:::USER:::5", "E", " ").error.contains("PIN"));
        QVERIFY(server.sent.isEmpty());
        server.answer("/TOTPLogin", fp_answer({{"RequestToken", ""}}, 2, "Invalid Pin."));
        QCOMPARE(broker.exchange_token("APP:::USER:::5", "E", ":::1234:::123456").error, "Invalid Pin.");
        server.answer("/TOTPLogin", fp_answer({{"RequestToken", "REQUEST"}}));
        server.answer("/GetAccessToken", fp_answer({{"AccessToken", ""}}, 2, "Token Expired."));
        const auto session = broker.exchange_token("APP:::USER:::5", "E", ":::1234:::123456");
        QVERIFY(!session.success);
        QCOMPARE(session.error, "Token Expired."); // of the request token: nobody is signed out by it
        server.answer("/TOTPLogin",
                      R"({"body":null,"head":{"status":"2","statusDescription":"Invalid Head Parameters"}})");
        QCOMPARE(broker.exchange_token("APP:::USER:::5", "E", ":::1234:::123456").error, "Invalid Head Parameters");
    }

    void sends_orders_as_5paisa_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrderRequest", fp_answer({{"BrokerOrderID", 672112769},
                                                       {"ExchOrderID", "0"},
                                                       {"RMSResponseCode", 1},
                                                       {"RemoteOrderID", kFpReference}}));
        FivePaisaBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().json().value("body").toObject()
                                  : QJsonObject{{"error", answer.error}};
        };
        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        o.product_type = ProductType::Delivery;
        const QJsonObject wanted{
            {"ClientCode", "50012322"},
            {"Exchange", "N"},
            {"ExchangeType", "C"},
            {"ScripCode", "2885"},
            {"ScripData", ""},
            {"OrderType", "B"},
            {"Qty", 5},
            {"Price", 1210.5},
            {"StopLossPrice", 0},
            {"DisQty", 0},
            {"IsIntraday", false},
            {"isMTF", false},
            {"iOrderValidity", "0"},
            {"AHPlaced", "N"},
            {"RemoteOrderID", kFpReference},
        };
        QCOMPARE(sent(o), wanted);
        QCOMPARE(server.sent.last().url, "https://Openapi.5paisa.com/VendorsAPI/Service1.svc/V1/PlaceOrderRequest");
        QCOMPARE(server.sent.last().json().value("head").toObject(), (QJsonObject{{"key", "APP"}}));
        QCOMPARE(server.sent.last().headers.value("Authorization"), "bearer TOKEN");
        // Its own number changes when a stop order fires; the reference stays.
        QCOMPARE(broker.place_order(creds_, o).order_id, kFpReference);
        o.client_order_id = "by-hand";
        QCOMPARE(broker.place_order(creds_, o).order_id, "672112769");

        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 99.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        o.validity = "ioc";
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("ExchangeType").toString(), "D");
        QCOMPARE(stop_limit.value("OrderType").toString(), "S");
        QCOMPARE(stop_limit.value("Price").toDouble(), 99.5);
        QCOMPARE(stop_limit.value("StopLossPrice").toDouble(), 100.25);
        QCOMPARE(stop_limit.value("iOrderValidity").toString(), "3");
        QCOMPARE(stop_limit.value("IsIntraday").toBool(), false);

        o = order("GOLD05FEB27FUT", "MCX", OrderType::Limit, 136500);
        o.validity = "GTC";
        o.amo = true;
        const QJsonObject commodity = sent(o); // an intraday one
        QCOMPARE(commodity.value("Exchange").toString(), "M");
        QCOMPARE(commodity.value("IsIntraday").toBool(), true);
        QCOMPARE(commodity.value("iOrderValidity").toString(), "2");
        QCOMPARE(commodity.value("AHPlaced").toString(), "Y");
        o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        o.product_type = ProductType::MTF;
        QCOMPARE(sent(o).value("isMTF").toBool(), true);

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refusal = [&](const UnifiedOrder& wrong) { return sent(wrong).value("error").toString(); };
        QVERIFY(refusal(order("NOSUCH", "NSE", OrderType::Limit, 1)).contains("NOSUCH on NSE"));
        QVERIFY(refusal(order("NIFTY", "NSE_INDEX", OrderType::Limit, 1)).contains("index"));
        o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        o.validity = "GTC";
        QVERIFY(refusal(o).contains("not GTC"));
        o.validity = "DAY";
        o.product_type = ProductType::Margin;
        QVERIFY(refusal(o).contains("CNC"));
        o.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(o).contains("bracket"));
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 99.5);
        o.product_type = ProductType::Delivery;
        QVERIFY(refusal(o).contains("NRML"));
        QCOMPARE(server.sent.size(), before);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrderRequest", fp_answer({{"BrokerOrderID", 672112769}}));
        FivePaisaBroker broker;
        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        QStringList sent;
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            sent.append(server.sent.last().json().value("body").toObject().value("iOrderValidity").toString());
            QCOMPARE(server.sent.last().json().value("body").toObject().value("AHPlaced").toString(), "N");
        }
        QCOMPARE(sent, (QStringList{"0", "3"}));
        QVERIFY(broker.profile().after_market_orders);
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().json().value("body").toObject().value("AHPlaced").toString(), "Y");
        const qsizetype before = server.sent.size();
        o.validity = "CLS";
        QVERIFY(broker.place_order(creds_, o).error.contains("CLS"));
        QCOMPARE(server.sent.size(), before);
    }

    void a_market_order_goes_out_with_a_limit() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrderRequest", fp_answer({{"BrokerOrderID", 672112769}}));
        const auto price = [&server](const QString& code, double last) {
            const QJsonObject row{
                {"Exchange", "N"}, {"ExchangeType", "C"}, {"ScripCode", code}, {"LastTradedPrice", last}};
            server.answer("/MarketSnapshot", fp_answer({{"Data", QJsonArray{row}}}));
        };
        price("2885", 1210.5);
        FivePaisaBroker broker;
        QVERIFY(broker.profile().market_orders_as_limit);
        auto placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QVERIFY(placed.note.contains("1216.60"));
        QCOMPARE(server.sent.last().json().value("body").toObject().value("Price").toDouble(), 1216.6);
        QCOMPARE(server.sent.last().json().value("body").toObject().value("StopLossPrice").toDouble(), 0.0);

        // A stop goes by its trigger and needs no price.
        UnifiedOrder stop = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLoss, 0, 80);
        stop.side = OrderSide::Sell;
        stop.product_type = ProductType::Margin;
        const qsizetype before = server.sent.size();
        placed = broker.place_order(creds_, stop);
        QVERIFY(placed.success && !placed.note.isEmpty());
        QCOMPARE(server.sent.size(), before + 1);
        QCOMPARE(server.sent.last().json().value("body").toObject().value("Price").toDouble(), 77.6);
        QCOMPARE(server.sent.last().json().value("body").toObject().value("StopLossPrice").toDouble(), 80.0);

        // Without a price of this very instrument there is no order.
        price("1660", 440.1);
        placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market));
        QVERIFY(placed.error.contains("limit order"));
        QVERIFY(server.sent.last().url.endsWith("/MarketSnapshot"));
    }

    void a_refusal_is_in_the_body() {
        FakeBrokerServer server;
        list_instruments();
        FivePaisaBroker broker;
        const UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        const auto error_of = [&](const QByteArray& body, int status = 200) {
            server.answer("/PlaceOrderRequest", body, status);
            return broker.place_order(creds_, o).error;
        };
        // The head says "Success" to all of them.
        QCOMPARE(error_of(fp_answer({{"BrokerOrderID", 0}}, 1, "Insufficient margin")), "Insufficient margin");
        QCOMPARE(error_of(fp_answer({{"BrokerOrderID", 0}}, 2, "Invalid Input Parameters.")),
                 "Invalid Input Parameters.");
        QCOMPARE(error_of(R"({"body":null,"head":{"status":"2","statusDescription":"Invalid Head Parameters"}})"),
                 "Invalid Head Parameters");
        QVERIFY(error_of(fp_answer({{"BrokerOrderID", 0}}, 9, "Invalid Session")).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error_of("Invalid Token").startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(error_of("", 401).startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(error_of("<html>Forbidden</html>", 403), "HTTP 403");
        QCOMPARE(server.sent.size(), 7);
    }

    void finds_an_order_whose_answer_got_lost() {
        QJsonArray listed;
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            return r.url.endsWith("/V4/OrderBook") ? ScriptedAnswer(fp_book(listed)) : ScriptedAnswer("", 504);
        });
        list_instruments();
        FivePaisaBroker broker;
        const UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504");
        listed = {fp_order({{"BrokerOrderId", 181}, {"RemoteOrderID", "90980441"}}), fp_order({})};
        const auto placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, kFpReference);
        QCOMPARE(server.count("/PlaceOrderRequest"), 2); // once each
    }

    void changes_and_cancels_orders() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject stop = fp_order({{"BrokerOrderId", 183},
                                           {"RemoteOrderID", "MAE"},
                                           {"WithSL", "Y"},
                                           {"SLTriggerRate", 1200},
                                           {"ExchOrderID", "1100000018012644"}});
        const QJsonObject on_its_way = fp_order({{"BrokerOrderId", 184}, {"RemoteOrderID", ""}, {"ExchOrderID", "0"}});
        server.answer("/V4/OrderBook", fp_book({fp_order({}), stop, on_its_way}));
        server.answer("/ModifyOrderRequest", fp_answer({{"BrokerOrderID", 292699}}));
        server.answer("/CancelOrderRequest", fp_answer({{"BrokerOrderID", 555919893}}));
        FivePaisaBroker broker;
        OrderChange change;
        change.now = broker.get_orders(creds_).data->at(0);
        change.type = OrderType::Limit;
        change.quantity = 7;
        change.price = 1211.2;
        auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, kFpReference);
        const QJsonObject wanted{{"ClientCode", "50012322"},
                                 {"ExchOrderID", "1500000035029169"},
                                 {"Price", 1211.2},
                                 {"Qty", 7},
                                 {"StopLossPrice", 0}};
        QCOMPARE(server.sent.last().json().value("body").toObject(), wanted);

        change.now = broker.get_orders(creds_).data->at(1);
        QCOMPARE(change.now.order_id, "183");
        change.type = OrderType::StopLossLimit;
        change.stop_price = 1198;
        changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(server.sent.last().json().value("body").toObject().value("StopLossPrice").toDouble(), 1198.0);

        // Whether a trigger of 0 takes the stop away, 5paisa does not say.
        change.type = OrderType::Limit;
        change.stop_price = 0;
        QVERIFY(broker.change_order(creds_, change).error.contains("stop order"));
        QVERIFY(server.sent.last().url.endsWith("/V4/OrderBook"));

        // "Success" in the head, and the refusal in the body
        change.type = OrderType::StopLossLimit;
        change.stop_price = 1198;
        server.answer("/ModifyOrderRequest", fp_answer({}, 1, "Exchange is closed. Cannot Modify your order."));
        QCOMPARE(broker.change_order(creds_, change).error, "Exchange is closed. Cannot Modify your order.");

        QVERIFY(broker.cancel_order(creds_, kFpReference).success);
        QCOMPARE(server.sent.last().json().value("body").toObject().value("ExchOrderID").toString(),
                 "1500000035029169");
        QVERIFY(broker.cancel_order(creds_, "184").error.contains("not confirmed"));
        QVERIFY(broker.cancel_order(creds_, "999").error.contains("no order 999"));
        server.answer("/CancelOrderRequest", fp_answer({}, 1, "Order does not exist"));
        QCOMPARE(broker.cancel_order(creds_, "183").error, "Order does not exist");
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        const auto with_state = [](int id, const char* state, QJsonObject more = {}) {
            more["BrokerOrderId"] = id;
            more["RemoteOrderID"] = "";
            more["OrderStatus"] = state;
            return fp_order(more);
        };
        server.answer(
            "/V4/OrderBook",
            fp_book({fp_order({}),
                     with_state(2, "Pending",
                                {{"ExchType", "D"},
                                 {"ScripCode", 43854},
                                 {"BuySell", "S"},
                                 {"WithSL", "Y"},
                                 {"SLTriggerRate", 100.25},
                                 {"Rate", 99.5}}),
                     with_state(3, "Modified", {{"TradedQty", 2}}),
                     with_state(4, "Rejected By 5P", {{"Reason", "Insufficient margin"}, {"AtMarket", "Y"}}),
                     with_state(5, "Fully Executed", {{"TradedQty", 5}, {"AveragePrice", 1209.8}, {"DelvIntra", "I"}}),
                     with_state(6, "AH Placed"), with_state(7, "AH Cancelled"), with_state(8, "Xmitted"),
                     with_state(9, "Pending",
                                {{"WithSL", "Y"}, {"SLTriggerRate", 5}, {"SLTriggered", "Y"}, {"MtfFlag", "Y"}}),
                     with_state(10, "Something new", {{"Exch", "M"}, {"ExchType", "D"}, {"ScripCode", 559933}})}));
        FivePaisaBroker broker;
        const auto answer = broker.get_orders(creds_);
        QVERIFY2(answer.success, qPrintable(answer.error));
        const QVector<BrokerOrderInfo> orders = *answer.data;
        QCOMPARE(orders.size(), 10);
        QCOMPARE(orders[0].order_id, kFpReference);
        QCOMPARE(orders[0].exchange_order_id, "1500000035029169");
        QCOMPARE(orders[0].symbol, "RELIANCE");
        QCOMPARE(orders[0].exchange, "NSE");
        QCOMPARE(orders[0].side, "buy");
        QCOMPARE(orders[0].order_type, "limit");
        QCOMPARE(orders[0].product_type, "CNC");
        QCOMPARE(orders[0].status, "open");
        QCOMPARE(orders[0].avg_price, 0.0); // it repeats the limit there
        QCOMPARE(orders[0].timestamp, "2024-02-07T09:40:47+05:30");
        QCOMPARE(orders[1].order_id, "2");
        QCOMPARE(orders[1].symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(orders[1].exchange, "NFO");
        QCOMPARE(orders[1].side, "sell");
        QCOMPARE(orders[1].product_type, "NRML");
        QCOMPARE(orders[1].order_type, "stop_loss_limit");
        QCOMPARE(orders[1].status, "trigger_pending");
        QCOMPARE(orders[1].price, 99.5);
        QCOMPARE(orders[1].trigger_price, 100.25);
        QCOMPARE(orders[1].stop_price, 100.25);
        QCOMPARE(orders[2].status, "partial");
        QCOMPARE(orders[2].filled_qty, 2.0);
        QCOMPARE(orders[3].status, "rejected");
        QCOMPARE(orders[3].message, "Insufficient margin");
        QCOMPARE(orders[3].order_type, "market");
        QCOMPARE(orders[4].status, "filled");
        QCOMPARE(orders[4].avg_price, 1209.8);
        QCOMPARE(orders[4].product_type, "MIS");
        QCOMPARE(orders[5].status, "pending");
        QCOMPARE(orders[6].status, "cancelled");
        QCOMPARE(orders[7].status, "pending");
        QCOMPARE(orders[8].status, "open"); // its stop has fired
        QCOMPARE(orders[8].product_type, "MTF");
        QCOMPARE(orders[9].status, "open");
        QCOMPARE(orders[9].symbol, "GOLD05FEB27FUT");

        server.answer("/V4/OrderBook",
                      fp_answer({{"OrderBookDetail", QJsonArray()}}, 1, "No Order found for this Client."));
        QVERIFY(broker.get_orders(creds_).success);
        QVERIFY(broker.get_orders(creds_).data->isEmpty());
        server.answer("/V4/OrderBook", fp_answer({{"OrderBookDetail", QJsonArray()}}, 2, "Invalid ClientCode"));
        QCOMPARE(broker.get_orders(creds_).error, "Invalid ClientCode");
    }

    void reads_the_trade_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/V1/TradeBook", R"({"body":{"Message":"","Status":0,"TradeBookDetail":[{"BuySell":"S",
            "DelvIntra":"D","Exch":"N","ExchOrderID":"1500000035029169","ExchType":"D","ExchangeTradeID":"2114466",
            "ExchangeTradeTime":"/Date(1707364850000+0530)/","Multiplier":1,"OrgQty":550,"PendingQty":0,"Qty":50,
            "Rate":2.55,"ScripCode":43854,"ScripName":"NIFTY 29 DEC 2026 CE 26000.00","TradeType":"ON"}]},
            "head":{"responseCode":"5PTrdBkV1","status":"0","statusDescription":"Success"}})");
        server.answer("/V4/OrderBook", fp_book({fp_order({})}));
        FivePaisaBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill& fill = fills.data->first();
        QCOMPARE(fill.fill_id, "2114466");
        QCOMPARE(fill.order_id, kFpReference);
        QCOMPARE(fill.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(fill.exchange, "NFO");
        QCOMPARE(fill.product_type, "NRML");
        QCOMPARE(fill.side, OrderSide::Sell);
        QCOMPARE(fill.quantity, 50.0);
        QCOMPARE(fill.price, 2.55);
        QCOMPARE(fill.timestamp, "2024-02-08T09:30:50+05:30");
        server.answer("/V1/TradeBook", fp_answer({}, 1, "No Trade found for this Client."));
        QVERIFY(broker.get_fills(creds_).data->isEmpty());
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject carried{{"BODPositionPrice", 809.2514},
                                  {"BodQty", 5},
                                  {"BookedPL", 0},
                                  {"BuyAvgRate", 0},
                                  {"BuyQty", 0},
                                  {"Exch", "N"},
                                  {"ExchType", "C"},
                                  {"LTP", 818.6},
                                  {"MTOM", 46.743},
                                  {"Multiplier", 1},
                                  {"NetQty", 5},
                                  {"OrderFor", "D"},
                                  {"PreviousClose", 814.6},
                                  {"ScripCode", 2885},
                                  {"ScripName", "RELIANCE"},
                                  {"SellQty", 0},
                                  {"MtfFlag", "Y"}};
        const QJsonObject untouched{{"BODPositionPrice", 91.1505},
                                    {"BodQty", 0},
                                    {"BookedPL", 0},
                                    {"MTOM", 0},
                                    {"NetQty", 0},
                                    {"LTP", 107.6},
                                    {"ScripCode", 3499},
                                    {"ScripName", "TATASTEEL"}};
        const QJsonObject closed{
            {"BodQty", 0},     {"BookedPL", -320},     {"BuyAvgRate", 404}, {"BuyQty", 10},       {"Exch", "N"},
            {"ExchType", "C"}, {"LTP", 410},           {"MTOM", 0},         {"Multiplier", 1},    {"NetQty", 0},
            {"OrderFor", "I"}, {"PreviousClose", 400}, {"ScripCode", 1660}, {"ScripName", "ITC"}, {"SellAvgRate", 372},
            {"SellQty", 10},   {"MtfFlag", "N"}};
        // Two lots of ten grams a hundred times: sold short today, one of them bought back
        const QJsonObject sold{{"BodQty", 0},           {"BookedPL", 10000},
                               {"BuyAvgRate", 136400},  {"BuyQty", 1},
                               {"Exch", "M"},           {"ExchType", "D"},
                               {"LTP", 136300},         {"MTOM", 20000},
                               {"Multiplier", 100},     {"NetQty", -1},
                               {"OrderFor", "D"},       {"PreviousClose", 136000},
                               {"ScripCode", 559933},   {"ScripName", "GOLD 05 FEB 2027"},
                               {"SellAvgRate", 136500}, {"SellQty", 2}};
        server.answer("/V3/NetPositionNetWise",
                      fp_answer({{"NetPositionDetail", QJsonArray{carried, untouched, closed, sold}}}));
        FivePaisaBroker broker;
        auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3);
        const BrokerPosition first = positions.data->at(0);
        QCOMPARE(first.symbol, "RELIANCE");
        QCOMPARE(first.exchange, "NSE");
        QCOMPARE(first.product_type, "MTF");
        QCOMPARE(first.quantity, 5.0);
        QCOMPARE(first.avg_price, 809.2514);
        QCOMPARE(first.pnl, 46.743);
        QVERIFY(qAbs(first.day_pnl.value() - 5 * (818.6 - 814.6)) < 1e-9);
        QVERIFY(qAbs(first.pnl_pct - (818.6 / 809.2514 - 1) * 100) < 1e-9);
        QCOMPARE(first.multiplier, 1.0);
        const BrokerPosition second = positions.data->at(1);
        QCOMPARE(second.symbol, "ITC");
        QCOMPARE(second.quantity, 0.0);
        QCOMPARE(second.pnl, -320.0);
        QCOMPARE(second.day_pnl.value(), -320.0);
        const BrokerPosition third = positions.data->at(2);
        QCOMPARE(third.symbol, "GOLD05FEB27FUT");
        QCOMPARE(third.quantity, -1.0);
        QCOMPARE(third.side, "SHORT");
        QCOMPARE(third.avg_price, 136500.0);
        QCOMPARE(third.multiplier, 100.0);
        QCOMPARE(third.pnl, 30000.0);
        QCOMPARE(third.day_pnl.value(), 30000.0);

        // An account without positions has null there; a failed question is no such account.
        server.answer("/V3/NetPositionNetWise", fp_answer({{"NetPositionDetail", QJsonValue()}}));
        QVERIFY(broker.get_positions(creds_).data->isEmpty());
        server.answer("/V3/NetPositionNetWise", "", 500);
        QVERIFY(!broker.get_positions(creds_).success);
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/V3/Holding", R"({"body":{"CacheTime":300,"Data":[
            {"AvgRate":455.7229,"BseCode":500875,"CurrentPrice":440.1,"DPQty":7,"Exch":"N","ExchType":"C",
             "FullName":"ITC LTD","NseCode":1660,"POASigned":"N","PoolQty":0,"Quantity":7,"ScripMultiplier":1,
             "Symbol":"ITC"},
            {"AvgRate":0,"BseCode":540203,"CurrentPrice":253.8,"Exch":"B","ExchType":"C","NseCode":0,"Quantity":40,
             "Symbol":"SFL"}],"Message":"Success","Status":0},
            "head":{"responseCode":"5PHoldingV3","status":"0","statusDescription":"Success"}})");
        FivePaisaBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 2);
        const BrokerHolding itc = holdings.data->at(0);
        QCOMPARE(itc.symbol, "ITC");
        QCOMPARE(itc.exchange, "NSE");
        QCOMPARE(itc.quantity, 7.0);
        QVERIFY(qAbs(itc.pnl - 7 * (440.1 - 455.7229)) < 1e-9);
        QCOMPARE(holdings.data->at(1).exchange, "BSE");
        QCOMPARE(holdings.data->at(1).pnl, 0.0); // what was paid is not known
        QCOMPARE(holdings.data->at(1).current_value, 40 * 253.8);
        server.answer("/V3/Holding", fp_answer({{"Data", QJsonArray()}}, 1, "No data found for this Client."));
        QVERIFY(broker.get_holdings(creds_).data->isEmpty());

        server.answer("/V4/Margin", R"({"body":{"ClientCode":"50011110","EquityMargin":[{"AdhocMargin":0,
            "CollateralValueAfterHairCut":1135322,"FundsPayln":0,"HairCut":-512627.25,"Ledgerbalance":27787.39,
            "MFCollateralValueAfterHaircut":363629,"MarginUtilized":1000,"NetAvailableMargin":1526738.39,
            "TotalCollateralValue":1349952.75}],"Message":"","Status":0},
            "head":{"responseCode":"5PMarginV4","status":"0","statusDescription":"Success"}})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 1526738.39); // ledger and collateral, once
        QCOMPARE(funds.data->collateral, 1498951.0);
        QCOMPARE(funds.data->used_margin, 1000.0);
        QCOMPARE(funds.data->total_balance, 1527738.39);
        server.answer("/V4/Margin", fp_answer({{"EquityMargin", QJsonArray()}}));
        QVERIFY(!broker.get_funds(creds_).success);
    }

    void reads_quotes_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        // As it answers, and as the documentation says it does
        const QJsonObject option{{"Exchange", "N"},
                                 {"ExchangeType", "D"},
                                 {"ScripCode", 43854},
                                 {"LastTradedPrice", "101.5"},
                                 {"Open", 98},
                                 {"High", 109.1},
                                 {"Low", 90.7},
                                 {"PClose", 100},
                                 {"Volume", 14085685},
                                 {"OpenInterest", 65000},
                                 {"LastTradeTime", "/Date(1706956047000+0530)/"}};
        const QJsonObject share{
            {"Exch", "N"},   {"ExchType", "C"}, {"Token", 1660},   {"LastRate", 440.1},
            {"High", 447.2}, {"Low", 439.5},    {"PClose", 442.9}, {"TickDt", "/Date(1706956150000+0530)/"},
            {"TotalQty", 9}};
        const QJsonObject quiet{{"Exch", "N"}, {"ExchType", "C"}, {"Token", 2885}, {"LastRate", 0}};
        server.answer("/MarketSnapshot", fp_answer({{"Data", QJsonArray{option, share, quiet}}}));
        FivePaisaBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NFO:NIFTY29DEC2626000CE", "ITC", "RELIANCE", "NOSUCH"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 2);
        QCOMPARE(quotes.data->at(0).symbol, "NFO:NIFTY29DEC2626000CE");
        QCOMPARE(quotes.data->at(0).ltp, 101.5);
        QCOMPARE(quotes.data->at(0).change, 1.5);
        QCOMPARE(quotes.data->at(0).oi, 65000);
        QCOMPARE(quotes.data->at(0).timestamp, 1706956047000);
        QCOMPARE(quotes.data->at(1).symbol, "ITC");
        QCOMPARE(quotes.data->at(1).volume, 9.0);
        QCOMPARE(quotes.data->at(1).close, 442.9);
        const QJsonObject asked = server.sent.last().json().value("body").toObject();
        QCOMPARE(asked.value("Data").toArray().size(), 3);
        QCOMPARE(asked.value("Data").toArray().at(0).toObject(),
                 (QJsonObject{{"Exchange", "N"}, {"ExchangeType", "D"}, {"ScripCode", "43854"}, {"ScripData", ""}}));

        QVector<QString> many;
        for (int i = 0; i < 60; ++i) {
            many.append(QString("SHARE%1").arg(i));
            add_listing(many.last(), "NSE", many.last(), "NSE", 5000 + i);
        }
        server.sent.clear();
        broker.get_quotes(creds_, many);
        QCOMPARE(server.sent.size(), 2);

        const auto level = [](int side, double price, int quantity) {
            return QJsonObject{
                {"BbBuySellFlag", side}, {"NumberOfOrders", 2}, {"Price", price}, {"Quantity", quantity}};
        };
        server.answer("/V2/MarketDepth",
                      fp_answer({{"MarketDepthData",
                                  QJsonArray{level(66, 2802, 4), level(66, 2802.05, 212), level(83, 2803.85, 54),
                                             level(83, 2803.65, 55), level(83, 0, 0)}}}));
        const auto depth = broker.get_market_depth(creds_, "RELIANCE", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->bids.size(), 2);
        QCOMPARE(depth.data->bids.first().price, 2802.05);
        QCOMPARE(depth.data->asks.size(), 2);
        QCOMPARE(depth.data->asks.first().quantity, 55);
    }

    void reads_history() {
        FakeBrokerServer server;
        list_instruments();
        const auto bars_answer = [&server](const QJsonArray& candles) {
            const QJsonObject answer{{"status", "success"}, {"data", QJsonObject{{"candles", candles}}}};
            server.answer("/historical/", QJsonDocument(answer).toJson());
        };
        bars_answer({QJsonArray{"2022-07-15T00:00:00", 292.0, 294.0, 289.5, 293.55, 11025420},
                     QJsonArray{"2022-07-16T00:00:00", 293.55, 293.55, 293.55, 293.55, 0}, // a holiday
                     QJsonArray{"2022-07-18T00:00:00", 295.0, 296.3, 293.75, 295.3, 11315876},
                     QJsonArray{"2022-07-19T09:15:00", 295.2, 295.6, 292.7, 294.45, 9149737},
                     QJsonArray{"2022-07-25T00:00:00", 1, 1, 1, 1, 1}}); // beyond what was asked for
        FivePaisaBroker broker;
        auto bars = broker.get_history(creds_, "NSE:ITC:1660", "1D", "2022-07-15", "2022-07-19");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(bars.data->size(), 3);
        QCOMPARE(bars.data->at(0).timestamp, fp_test_ms(2022, 7, 15));
        QCOMPARE(bars.data->at(2).timestamp, fp_test_ms(2022, 7, 19));
        QCOMPARE(bars.data->at(2).close, 294.45);
        QCOMPARE(server.sent.last().url,
                 "https://Openapi.5paisa.com/V2/historical/N/C/1660/1d?from=2022-07-15&end=2022-07-19");
        bars = broker.get_history(creds_, "ITC", "W", "2022-07-19", "2022-07-19");
        QCOMPARE(server.sent.last().query("from"), "2022-07-18");
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(bars.data->first().open, 295.0);

        bars_answer({QJsonArray{"2026-12-24T09:15:00", 100, 101, 99, 100.5, 7},
                     QJsonArray{"2026-12-24T10:15:00", 100.5, 103, 100, 102, 5}});
        bars = broker.get_history(creds_, "NIFTY", "60", "2026-12-24", "2026-12-24");
        QVERIFY(server.sent.last().url.contains("/N/C/999920000/60m?"));
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->last().timestamp, fp_test_ms(2026, 12, 24, 10, 15));
        bars = broker.get_history(creds_, "NIFTY", "120", "2026-12-24", "2026-12-24"); // two hours are two of them
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(bars.data->first().high, 103.0);

        server.sent.clear();
        QVERIFY(broker.get_history(creds_, "GOLD05FEB27FUT", "1m", "2026-07-01", "2026-12-24").success);
        QCOMPARE(server.sent.size(), 3);
        QVERIFY(server.sent.first().url.contains("/M/D/559933/1m?from=2026-07-01&end=2026-08-29"));

        QVERIFY(broker.get_history(creds_, "NOSUCH", "D", "2022-07-15", "2022-07-19").error.contains("NOSUCH"));
        server.answer("/historical/", R"({"head":{"ResponseCode":"RPOpenAPI","Status":1,
            "Status_description":"Error While Processing"},"body":null})");
        QCOMPARE(broker.get_history(creds_, "ITC", "D", "2022-07-15", "2022-07-19").error, "Error While Processing");
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/MultiOrderMargin", fp_answer({{"AvailableMargin", 0}, {"TotalMarginRequired", 145122}}));
        FivePaisaBroker broker;
        UnifiedOrder o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 274);
        o.side = OrderSide::Sell;
        o.quantity = 65;
        o.product_type = ProductType::Margin;
        const auto margin = broker.get_order_margins(creds_, o);
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 145122.0);
        QCOMPARE(margin.data->side, "SELL");
        const QJsonObject asked = server.sent.last().json().value("body").toObject();
        QCOMPARE(asked.value("CoverPositions").toString(), "N");
        const QJsonObject wanted{{"Exch", "N"},
                                 {"ExchType", "D"},
                                 {"ScripCode", "43854"},
                                 {"ScripData", ""},
                                 {"PlaceModifyCancel", "P"},
                                 {"OrderType", "S"},
                                 {"Price", 274},
                                 {"Qty", 65},
                                 {"IsIntraday", false}};
        QCOMPARE(asked.value("Orders").toArray().at(0).toObject(), wanted);
        QCOMPARE(broker.get_basket_margins(creds_, {o, o}).data->initial_margin, 145122.0);
        server.answer("/MultiOrderMargin", fp_answer({}, 2, "Invalid client code"));
        QCOMPARE(broker.get_order_margins(creds_, o).error, "Invalid client code");
    }
};

QTEST_GUILESS_MAIN(TstBrokerFivepaisa)
#include "tst_broker_fivepaisa.moc"

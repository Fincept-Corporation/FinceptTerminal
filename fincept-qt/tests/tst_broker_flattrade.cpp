// What Flattrade does differently from Shoonya on the platform they share (tst_broker_shoonya),
// against answers from https://pi.flattrade.in/docs.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/flattrade/FlattradeBroker.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

class TstBrokerFlattrade : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "flattrade",
                             .api_key = "FZ00000:::KEY",
                             .api_secret = "SECRET",
                             .access_token = "TOKEN",
                             .user_id = "FZ00000"};

    static void list_instruments() {
        add_listing("ACC", "NSE", "ACC-EQ", "NSE", 22);
        add_listing("J&KBANK", "NSE", "J&KBANK-EQ", "NSE", 5633);
        add_listing("NIFTY", "NSE_INDEX", "Nifty 50", "NSE", 26000, InstrumentType::INDEX);
        add_listing("SENSEX31DEC2685000PE", "BFO", "SENSEX26DEC85000PE", "BFO", 861201, InstrumentType::PE);
    }

    static GttTrigger leg(double trigger, double limit) {
        return {.trigger_price = trigger, .limit_price = limit, .quantity = 10, .side = OrderSide::Sell};
    }

  private slots:
    void signs_in_with_a_request_code() {
        FakeBrokerServer server;
        server.answer("/trade/apitoken", R"({"token":"SESSION","client":"FZ00000","status":"Ok","emsg":""})");
        FlattradeBroker broker;
        auto session = broker.exchange_token("fz00000:::KEY", "SECRET", "https://my.app/?request_code=abc123&client=x");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "SESSION");
        QCOMPARE(session.user_id, "FZ00000");
        const auto extra = QJsonDocument::fromJson(session.additional_data.toUtf8()).object();
        QCOMPARE(extra.value("token_expires_at").toInteger(), next_ist_flush_epoch(5, 0));
        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.url, "https://authapi.flattrade.in/trade/apitoken");
        QCOMPARE(sent.json().value("api_key").toString(), "KEY");
        QCOMPARE(sent.json().value("request_code").toString(), "abc123");
        QCOMPARE(sent.json().value("api_secret").toString(),
                 QCryptographicHash::hash("KEYabc123SECRET", QCryptographicHash::Sha256).toHex());

        server.answer("/trade/apitoken", R"({"stat":"Not_Ok","emsg":"INVALID REQUEST CODE"})");
        session = broker.exchange_token("FZ00000:::KEY", "SECRET", "abc123");
        QVERIFY(!session.success);
        QVERIFY(session.error.contains("INVALID REQUEST CODE"));
        QVERIFY(session.error.contains("auth.flattrade.in/?app_key=KEY"));
        QVERIFY(broker.exchange_token("FZ00000:::KEY", "SECRET", {}).error.contains("auth.flattrade.in/?app_key=KEY"));
        QVERIFY(!broker.exchange_token("FZ00000", "SECRET", "abc123").success);
    }

    void sends_the_session_with_every_request() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder",
                      R"({"request_time":"10:48:03 20-05-2020","stat":"Ok","norenordno":"20052000000017"})");
        FlattradeBroker broker;
        UnifiedOrder order;
        order.symbol = "J&KBANK";
        order.exchange = "NSE";
        order.order_type = OrderType::Limit;
        order.quantity = 50;
        order.price = 101.25;
        order.product_type = ProductType::MTF;
        const auto placed = broker.place_order(creds_, order);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "20052000000017");
        QCOMPARE(server.sent.last().url, "https://piconnect.flattrade.in/PiConnectAPI/PlaceOrder");
        QVERIFY(server.sent.last().body.endsWith("&jKey=TOKEN"));
        QCOMPARE(server.sent.last().body.count('&'), 1);
        const QJsonObject sent = server.sent.last().jdata();
        QCOMPARE(sent.value("uid").toString(), "FZ00000");
        QCOMPARE(sent.value("actid").toString(), "FZ00000");
        QCOMPARE(sent.value("tsym").toString(), "J&KBANK-EQ");
        QCOMPARE(sent.value("prd").toString(), "F");
        QCOMPARE(sent.value("prctyp").toString(), "LMT");
        QCOMPARE(broker.product_from_wire("F"), ProductType::MTF);

        order.symbol = "SENSEX31DEC2685000PE"; // an intraday one too, unlike Shoonya
        order.exchange = "BFO";
        order.product_type = ProductType::Intraday;
        QVERIFY(broker.place_order(creds_, order).success);
        QCOMPARE(server.sent.last().jdata().value("prd").toString(), "I");

        server.answer("/PlaceOrder", R"({"stat":"Not_Ok","emsg":"Session Expired : Invalid Session Key"})");
        QVERIFY(broker.place_order(creds_, order).error.startsWith("[TOKEN_EXPIRED]"));
        const char* too_fast = "Invalid Input : Order Recieved 11 in a current second exceeds Limit 10 for user";
        server.answer("/PlaceOrder", QByteArray(R"({"stat":"Not_Ok","emsg":")") + too_fast + "\"}");
        QCOMPARE(broker.place_order(creds_, order).error, too_fast);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder", R"({"stat":"Ok","norenordno":"20052000000017"})");
        FlattradeBroker broker;
        UnifiedOrder order;
        order.symbol = "ACC";
        order.exchange = "NSE";
        order.order_type = OrderType::Limit;
        order.quantity = 1;
        order.price = 1790;
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            order.validity = validity;
            QVERIFY(broker.place_order(creds_, order).success);
            QCOMPARE(server.sent.last().jdata().value("ret").toString(), validity);
        }
        QVERIFY(broker.profile().after_market_orders);
        order.amo = true;
        QVERIFY(broker.place_order(creds_, order).success);
        QCOMPARE(server.sent.last().jdata().value("amo").toString(), "Yes");
    }

    void bars_go_by_the_name_of_its_list() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/EODChartData", "[]");
        FlattradeBroker broker;
        QVERIFY(broker.get_history(creds_, "NIFTY", "D", "2022-08-31", "2022-09-21").success);
        QCOMPARE(server.sent.first().jdata().value("sym").toString(), "NSE:Nifty 50");
        QCOMPARE(broker.get_history(creds_, "ACC", "240", "2026-12-21", "2026-12-22").error,
                 "Flattrade has no 4-hour bars.");
    }

    // Four of ten shares are sold today: "usedqty" ("Holding used today") and a position of -4.
    void counts_shares_sold_today_once() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/Holdings", R"([{"stat":"Ok","exch_tsym":[{"exch":"NSE","token":"22","tsym":"ACC-EQ"}],
            "holdqty":"8","colqty":"0","btstqty":"2","btstcolqty":"0","usedqty":"4","upldprc":"1400.00"}])");
        server.answer("/PositionBook", R"([{"stat":"Ok","exch":"NSE","tsym":"ACC-EQ","token":"22","prd":"C","mult":"1",
            "prcftr":"1.000000","daybuyqty":"0","daysellqty":"4","daysellavgprc":"1500.00","netqty":"-4",
            "netavgprc":"1500.00","lp":"1490.00","urmtom":"40.00","rpnl":"0.00"}])");
        FlattradeBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->first().quantity, 10.0);
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->first().quantity, -4.0);
        QCOMPARE(positions.data->first().multiplier, 1.0);
    }

    void a_pair_cancels_each_other() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOCOOrder",
                      R"({"request_time":"18:56:26 08-10-2021","stat":"OI created","al_id":"21100800000009"})");
        FlattradeBroker broker;
        QVERIFY(broker.profile().trigger_orders_oco);
        GttOrder pair{.symbol = "ACC", .exchange = "NSE", .type = GttOrderType::OCO, .last_price = 1850};
        pair.triggers = {leg(1800, 1791), leg(1950, 1950)}; // the stop, then the target
        const auto placed = broker.gtt_place(creds_, pair);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "21100800000009");
        const QJsonObject sent = server.sent.last().jdata();
        QCOMPARE(sent.value("ai_t").toString(), "LMT_BOS_O");
        QCOMPARE(sent.value("validity").toString(), "GTT");
        QCOMPARE(sent.value("tsym").toString(), "ACC-EQ");
        const QJsonArray wanted{QJsonObject{{"var_name", "x"}, {"d", "1950.00"}},  // above
                                QJsonObject{{"var_name", "y"}, {"d", "1800.00"}}}; // below
        QCOMPARE(sent.value("oivariable").toArray(), wanted);
        QJsonObject target = sent.value("place_order_params").toObject();
        QJsonObject stop = sent.value("place_order_params_leg2").toObject();
        QCOMPARE(target.value("prc").toString(), "1950.00");
        QCOMPARE(stop.value("prc").toString(), "1791.00");
        for (QJsonObject* order : {&target, &stop}) {
            order->remove("prc");
            order->remove("remarks");
            const QJsonObject same{
                {"uid", "FZ00000"}, {"actid", "FZ00000"}, {"exch", "NSE"}, {"tsym", "ACC-EQ"}, {"trantype", "S"},
                {"prctyp", "LMT"},  {"prd", "C"},         {"ret", "DAY"},  {"qty", "10"},      {"ordersource", "API"},
            };
            QCOMPARE(*order, same);
        }

        // As it waits, and once more changed and cancelled with the calls for pairs
        server.answer("/GetPendingGTTOrder", R"([{"stat":"Ok","ai_t":"LMT_BOS_O","Al_id":"21100800000009",
            "tsym":"ACC-EQ","exch":"NSE","Token":"22","validity":"GTT","d":"",
            "oivariable":[{"var_name":"x","d":"1950.00"},{"var_name":"y","d":"1800.00"}],
            "place_order_params":{"trantype":"S","prctyp":"LMT","prd":"C","qty":10,"prc":"1950.00"},
            "place_order_params_leg2":{"trantype":"S","prctyp":"LMT","prd":"C","qty":10,"prc":"1791.00"}},
            {"stat":"Ok","ai_t":"LTP_B_O","Al_id":"21041500000002","tsym":"ACC-EQ","exch":"NSE","Token":"22",
            "trantype":"S","prctyp":"LMT","Qty":1,"Prc":"1700.00","prd":"C","d":"1710.00",
            "oivariable":[{"var_name":"x","d":"1710.00"}]}])");
        const auto waiting = broker.gtt_list(creds_);
        QVERIFY2(waiting.success, qPrintable(waiting.error));
        QCOMPARE(waiting.data->size(), 2);
        const GttOrder listed = waiting.data->first();
        QCOMPARE(listed.gtt_id, "21100800000009");
        QCOMPARE(listed.type, GttOrderType::OCO);
        QCOMPARE(listed.triggers[0].trigger_price, 1800.0);
        QCOMPARE(listed.triggers[0].limit_price, 1791.0);
        QCOMPARE(listed.triggers[1].trigger_price, 1950.0);
        QCOMPARE(waiting.data->last().triggers.first().trigger_price, 1710.0);
        QCOMPARE(waiting.data->last().triggers.first().quantity, 1.0);

        server.answer("/ModifyOCOOrder",
                      R"({"request_time":"11:14:52 11-10-2021","stat":"OI replaced","al_id":"21100800000009"})");
        pair.triggers = {leg(1820, 1811), leg(1950, 1950)};
        const auto changed = broker.gtt_modify(creds_, "21100800000009", pair);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "21100800000009");
        QCOMPARE(server.sent.last().jdata().value("al_id").toString(), "21100800000009");
        server.answer("/ModifyOCOOrder", R"({"stat":"Invalid Oi"})");
        QVERIFY(!broker.gtt_modify(creds_, "21100800000009", pair).success);

        server.answer("/CancelOCOOrder", R"({"stat":"Oi delete success","al_id":"21100800000009"})");
        server.answer("/CancelGTTOrder", R"([{"stat":"Oi delete success","Al_id":"21041500000002"}])");
        QVERIFY(broker.gtt_cancel(creds_, "21100800000009").success);
        QVERIFY(server.sent.last().url.endsWith("/CancelOCOOrder"));
        QVERIFY(broker.gtt_cancel(creds_, "21041500000002").success);
        QVERIFY(server.sent.last().url.endsWith("/CancelGTTOrder"));
        QVERIFY(!broker.gtt_cancel(creds_, "7").success);
    }

    void a_changed_trigger_stays_on_its_side() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/GetPendingGTTOrder", R"([{"stat":"Ok","ai_t":"LTP_B_O","al_id":"5","tsym":"ACC-EQ",
            "exch":"NSE","token":"22","trantype":"S","prctyp":"LMT","qty":10,"prc":"1700.00","prd":"C","d":"1710.00"}])");
        server.answer("/ModifyGTTOrder",
                      R"([{"request_time":"12:15:18 15-04-2021","stat":"Oi Replacedt","Al_id":"5"}])");
        FlattradeBroker broker;
        GttOrder stop{.symbol = "ACC", .exchange = "NSE", .last_price = 1850};
        stop.triggers = {leg(1750, 1741)};
        QVERIFY(broker.gtt_modify(creds_, "5", stop).success);
        const QJsonObject sent = server.sent.last().jdata();
        QCOMPARE(sent.value("ai_t").toString(), "LTP_B_O");
        QCOMPARE(sent.value("al_id").toString(), "5");
        QCOMPARE(sent.value("d").toString(), "1750.00");
        QCOMPARE(sent.value("prc").toString(), "1741.00");
        stop.triggers = {leg(1900, 1900)};
        const auto refused = broker.gtt_modify(creds_, "5", stop);
        QVERIFY(refused.error.contains("Cancel it"));
        QVERIFY(server.sent.last().url.endsWith("/GetPendingGTTOrder"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerFlattrade)
#include "tst_broker_flattrade.moc"

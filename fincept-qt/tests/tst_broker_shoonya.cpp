// The Noren platform (NorenBroker, NorenQuotes.h, LongerBars.h) as Shoonya runs it, against answers
// from https://shoonya.com/api-documentation. What Flattrade does differently: tst_broker_flattrade.

#include "BrokerTestKit.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/LongerBars.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/brokers/shoonya/ShoonyaBroker.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

/// A broker whose answers depend on what is asked, or change from one time to the next.
class ScriptedShoonya {
  public:
    using Script = std::function<QByteArray(const QString& call, const QJsonObject& fields)>;
    explicit ScriptedShoonya(Script script) {
        BrokerHttp::instance().set_request_handler([this, script](const QString& method, const QString& url,
                                                                  const QByteArray& body, const QString&,
                                                                  const QMap<QString, QString>& headers) {
            sent.append({method, url, body, headers});
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.raw_body = QString::fromUtf8(script(url.section('/', -1), sent.last().jdata()));
            r.json = QJsonDocument::fromJson(r.raw_body.toUtf8()).object();
            return r;
        });
    }
    ~ScriptedShoonya() { BrokerHttp::instance().clear_request_handler(); }
    Q_DISABLE_COPY_MOVE(ScriptedShoonya)

    QVector<SentRequest> sent;
};

qint64 shoonya_ms(int year, int month, int day, int hour = 0, int minute = 0) {
    return QDateTime(QDate(year, month, day), QTime(hour, minute), ist_zone()).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerShoonya : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{
        .broker_id = "shoonya", .api_key = "FA1_U", .api_secret = "SECRET", .access_token = "TOKEN", .user_id = "FA1"};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "RELIANCE-EQ", "NSE", 2885);
        add_listing("ACC", "NSE", "ACC-EQ", "NSE", 22).tick_size = 0.1;
        add_listing("M&M", "NSE", "M&M-EQ", "NSE", 2031);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY INDEX", "NSE", 26000, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY29DEC26C26000", "NFO", 43854, InstrumentType::CE);
        add_listing("SENSEX31DEC2685000PE", "BFO", "SENSEX26DEC85000PE", "BFO", 861201, InstrumentType::PE);
        add_listing("GOLD05FEB27FUT", "MCX", "GOLD05FEB27", "MCX", 454818, InstrumentType::FUT).tick_size = 1;
        add_listing("USDINR29JAN27FUT", "CDS", "USDINR29JAN27F", "CDS", 1018, InstrumentType::FUT).tick_size = 0.0025;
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
        o.client_order_id = "fin7f3a9c1e4b2d90812";
        return o;
    }

    // `more`: further fields of the answer
    static QByteArray quote(const QString& exchange, const QString& token, const QString& last, QJsonObject more = {}) {
        more["stat"] = "Ok";
        more["exch"] = exchange;
        more["token"] = token;
        more["lp"] = last;
        return QJsonDocument(more).toJson();
    }

  private slots:
    void signs_in_with_the_code_of_the_login_page() {
        FakeBrokerServer server;
        server.answer("/GenAcsTok", R"({"stat":"Ok","susertoken":"SESSION","uid":"FA1","actid":"FA1"})");
        ShoonyaBroker broker;
        auto session = broker.exchange_token(" FA1_U ", "SECRET", "https://127.0.0.1/?code=1f775888-81f1&state=x");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "SESSION");
        QCOMPARE(session.user_id, "FA1");
        const qint64 ends =
            QJsonDocument::fromJson(session.additional_data.toUtf8()).object().value("token_expires_at").toInteger();
        QVERIFY(std::abs(ends - rolling_expiry_epoch(24)) < 5);

        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.url, "https://api.shoonya.com/NorenWClientAPI/GenAcsTok");
        QCOMPARE(sent.jdata().value("code").toString(), "1f775888-81f1");
        QCOMPARE(sent.jdata().value("checksum").toString(),
                 QCryptographicHash::hash("FA1_USECRET1f775888-81f1", QCryptographicHash::Sha256).toHex());

        // What its own library reads
        server.answer("/GenAcsTok", R"({"USERID":"FA1","access_token":"BEARER","refresh_token":"R","actid":"FA1"})");
        session = broker.exchange_token("FA1_U", "SECRET", "1f775888-81f1");
        QCOMPARE(session.access_token, "BEARER");
        QCOMPARE(session.user_id, "FA1");

        server.answer("/GenAcsTok", R"({"stat":"Not_Ok","emsg":"Invalid Input : INVALID_VERIFIER","uid":"FA1"})");
        session = broker.exchange_token("FA1_U", "SECRET", "used");
        QVERIFY(!session.success);
        QVERIFY(session.error.contains("INVALID_VERIFIER"));
        QVERIFY(session.error.contains("oauth?client_id=FA1_U"));

        // An account from before the change is told what to enter now, and nothing is sent.
        const qsizetype before = server.sent.size();
        session = broker.exchange_token("FA1", "password", "VENDOR_U:::123456");
        QVERIFY(session.error.contains("API Key Generation"));
        QVERIFY(broker.exchange_token("FA1_U", "SECRET", " ").error.contains("oauth?client_id=FA1_U"));
        QCOMPARE(server.sent.size(), before);
    }

    void sends_orders_as_shoonya_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder", R"({"stat":"Ok","norenordno":"24121500001234"})");
        ShoonyaBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().jdata() : QJsonObject{{"error", answer.error}};
        };

        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        o.product_type = ProductType::Delivery;
        const QJsonObject limit = sent(o);
        const QJsonObject wanted{
            {"uid", "FA1"},         {"actid", "FA1"},   {"exch", "NSE"}, {"tsym", "RELIANCE-EQ"},
            {"qty", "5"},           {"prc", "1210.50"}, {"prd", "C"},    {"trantype", "B"},
            {"prctyp", "LMT"},      {"ret", "DAY"},     {"dscqty", "0"}, {"remarks", "fin7f3a9c1e4b2d90812"},
            {"ordersource", "API"},
        };
        QCOMPARE(limit, wanted);
        QCOMPARE(server.sent.last().url, "https://api.shoonya.com/NorenWClientAPI/PlaceOrder");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "Bearer TOKEN");
        QVERIFY(!server.sent.last().body.contains("jKey"));

        // The platform cuts the request at an ampersand.
        o = order("M&M", "NSE", OrderType::Limit, 3650);
        o.amo = true;
        const QJsonObject with_ampersand = sent(o);
        QCOMPARE(with_ampersand.value("tsym").toString(), "M&M-EQ");
        QCOMPARE(with_ampersand.value("prd").toString(), "I");
        QCOMPARE(with_ampersand.value("amo").toString(), "Yes");
        QVERIFY(!server.sent.last().body.contains('&'));

        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 99.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        o.validity = "ioc";
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("prctyp").toString(), "SL-LMT");
        QCOMPARE(stop_limit.value("trgprc").toString(), "100.25");
        QCOMPARE(stop_limit.value("prc").toString(), "99.50");
        QCOMPARE(stop_limit.value("prd").toString(), "M");
        QCOMPARE(stop_limit.value("trantype").toString(), "S");
        QCOMPARE(stop_limit.value("ret").toString(), "IOC");

        QCOMPARE(sent(order("USDINR29JAN27FUT", "CDS", OrderType::Limit, 91.2575)).value("prc").toString(), "91.2575");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        QVERIFY(sent(order("NOSUCH", "NSE", OrderType::Limit, 1)).value("error").toString().contains("NOSUCH on NSE"));
        QVERIFY(sent(order("NIFTY", "NSE_INDEX", OrderType::Market)).value("error").toString().contains("index"));
        o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        o.validity = "GTC";
        QVERIFY(sent(o).value("error").toString().contains("GTC"));
        o.validity = "DAY";
        for (const ProductType product : {ProductType::BracketOrder, ProductType::CoverOrder, ProductType::MTF}) {
            o.product_type = product;
            QVERIFY(sent(o).contains("error"));
        }
        o = order("SENSEX31DEC2685000PE", "BFO", OrderType::Limit, 210);
        QVERIFY(sent(o).value("error").toString().contains("NRML"));
        QCOMPARE(server.sent.size(), before);
        o.product_type = ProductType::Margin;
        QCOMPARE(sent(o).value("exch").toString(), "BFO");
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder", R"({"stat":"Ok","norenordno":"24121500001234"})");
        ShoonyaBroker broker;
        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            QCOMPARE(server.sent.last().jdata().value("ret").toString(), validity);
            QVERIFY(!server.sent.last().jdata().contains("amo"));
        }
        QVERIFY(broker.profile().after_market_orders);
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QCOMPARE(server.sent.last().jdata().value("amo").toString(), "Yes");
        const qsizetype before = server.sent.size();
        for (const char* other : {"GTC", "OPG", "CLS"}) {
            o.validity = other;
            QVERIFY(broker.place_order(creds_, o).error.contains(other));
        }
        QCOMPARE(server.sent.size(), before);
    }

    void a_market_order_goes_out_with_a_limit() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder", R"({"stat":"Ok","norenordno":"24121500001234"})");
        server.answer("/GetQuotes", quote("NSE", "2885", "1210.50", {{"uc", "1212.00"}, {"lc", "1089.00"}}));
        ShoonyaBroker broker;
        QVERIFY(broker.profile().market_orders_as_limit);

        auto placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QVERIFY(placed.note.contains("1212.00"));
        QCOMPARE(server.sent.last().jdata().value("prctyp").toString(), "LMT");
        QCOMPARE(server.sent.last().jdata().value("prc").toString(), "1212.00"); // the day's band ends there
        QVERIFY(!server.sent.last().jdata().contains("trgprc"));

        // A stop goes by its trigger and needs no quote.
        UnifiedOrder stop = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLoss, 0, 80);
        stop.side = OrderSide::Sell;
        stop.product_type = ProductType::Margin;
        const qsizetype before = server.sent.size();
        placed = broker.place_order(creds_, stop);
        QVERIFY(placed.success);
        QVERIFY(!placed.note.isEmpty());
        QCOMPARE(server.sent.size(), before + 1);
        QCOMPARE(server.sent.last().jdata().value("prctyp").toString(), "SL-LMT");
        QCOMPARE(server.sent.last().jdata().value("trgprc").toString(), "80.00");
        QCOMPARE(server.sent.last().jdata().value("prc").toString(), "77.60");

        // Without a price of this very instrument there is no order.
        server.answer("/GetQuotes", quote("NSE", "26000", "26105.20"));
        placed = broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market));
        QVERIFY(!placed.success);
        QVERIFY(server.sent.last().url.endsWith("/GetQuotes"));
        server.answer("/GetQuotes", quote("NSE", "2885", "0.00"));
        QVERIFY(broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Market)).error.contains("limit order"));
    }

    void tells_a_refusal_from_a_session_that_is_over() {
        FakeBrokerServer server;
        list_instruments();
        ShoonyaBroker broker;
        const auto answer_to = [&](const QByteArray& body, int status = 200) {
            server.answer("/PlaceOrder", body, status);
            return broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Limit, 1210)).error;
        };
        QCOMPARE(answer_to(R"({"stat":"Not_Ok","emsg":"RMS:Margin Exceeds"})"), "RMS:Margin Exceeds");
        for (const char* refusal : {"Invalid Input : Invalid Quantity", "Invalid Input : Invalid Token",
                                    "Order not allowed in this market session", "User Not enabled on : API"}) {
            const QString error = answer_to(QByteArray(R"({"stat":"Not_Ok","emsg":")") + refusal + "\"}");
            QCOMPARE(error, refusal);
        }
        QVERIFY(answer_to(R"({"stat":"Not_Ok","emsg":"Session Expired :  Invalid Session Key"})")
                    .startsWith("[TOKEN_EXPIRED] "));
        QVERIFY(answer_to(R"({"stat":"Not_Ok","emsg":"Invalid Session Key"})", 401).startsWith("[TOKEN_EXPIRED] "));
        QVERIFY(answer_to("", 403).startsWith("[TOKEN_EXPIRED] "));
        QCOMPARE(answer_to("<html>Forbidden</html>", 403), "HTTP 403"); // a gateway, not the broker
        const QString address = answer_to(R"({"stat":"Not_Ok","emsg":"Invalid IP"})", 403);
        QVERIFY(address.contains("registered"));
        QVERIFY(!address.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Inconclusive); // HTTP 599
    }

    void looks_for_an_order_that_got_no_answer() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceOrder", "", 504);
        server.answer("/OrderBook", R"([{"stat":"Ok","norenordno":"1","remarks":"another"},
            {"stat":"Ok","norenordno":"24121500001234","remarks":"fin7f3a9c1e4b2d90812"}])");
        ShoonyaBroker broker;
        const UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        QCOMPARE(broker.place_order(creds_, o).order_id, "24121500001234");
        server.answer("/PlaceOrder", R"({"stat":"Ok"})");
        QCOMPARE(broker.place_order(creds_, o).order_id, "24121500001234");
        server.answer("/OrderBook", "[]");
        QVERIFY(broker.place_order(creds_, o).error.contains("outcome unknown"));
        server.answer("/PlaceOrder", "", 504);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504");

        // BrokerHttp takes the words of a broken server for the error where it finds some.
        BrokerHttpResponse broken;
        broken.status_code = 504;
        broken.error = "Endpoint request timed out";
        QCOMPARE(http_failure(broken), "HTTP 504: Endpoint request timed out");
        QVERIFY(answer_lost(http_failure(broken)));
        broken.status_code = 400;
        QVERIFY(!answer_lost(http_failure(broken)));
    }

    void changes_and_cancels() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/ModifyOrder",
                      R"({"stat":"Ok","result":"24121500001234","request_time":"14:48:28 24-05-2024"})");
        server.answer("/CancelOrder", R"({"stat":"Ok","result":"24121500001234"})");
        ShoonyaBroker broker;
        OrderChange change;
        change.now.order_id = "24121500001234";
        change.now.symbol = "RELIANCE";
        change.now.exchange = "NSE";
        change.now.side = "sell";
        change.now.product_type = "CNC";
        change.now.order_type = "stop_loss_limit";
        change.type = OrderType::StopLossLimit;
        change.quantity = 7;
        change.price = 1190;
        change.stop_price = 1195;
        const auto sent = [&] {
            const auto answer = broker.change_order(creds_, change);
            return answer.success ? server.sent.last().jdata() : QJsonObject{{"error", answer.error}};
        };
        const QJsonObject wanted{
            {"uid", "FA1"},        {"norenordno", "24121500001234"},
            {"exch", "NSE"},       {"tsym", "RELIANCE-EQ"},
            {"qty", "7"},          {"prc", "1190.00"},
            {"trgprc", "1195.00"}, {"prctyp", "SL-LMT"},
            {"ret", "DAY"},        {"ordersource", "API"},
        };
        QCOMPARE(sent(), wanted);
        QCOMPARE(broker.change_order(creds_, change).order_id, "24121500001234");

        // The stop becomes a sale at the target; a trigger of 0 would be refused.
        change.type = OrderType::Limit;
        change.price = 1250;
        change.stop_price = 0;
        const QJsonObject target = sent();
        QCOMPARE(target.value("prctyp").toString(), "LMT");
        QCOMPARE(target.value("prc").toString(), "1250.00");
        QVERIFY(!target.contains("trgprc"));

        change.type = OrderType::Market;
        server.answer("/GetQuotes", quote("NSE", "2885", "1210.00"));
        QCOMPARE(sent().value("prc").toString(), "1203.95"); // half a percent below
        QVERIFY(!broker.change_order(creds_, change).note.isEmpty());

        server.answer("/ModifyOrder", R"({"stat":"Not_Ok","emsg":"Rejected : ORA:Order not found"})");
        const auto refused = broker.change_order(creds_, change);
        QCOMPARE(refused.error, "Rejected : ORA:Order not found");
        QCOMPARE(refused.order_id, "24121500001234");

        QVERIFY(broker.cancel_order(creds_, "24121500001234").success);
        QCOMPARE(server.sent.last().jdata().value("norenordno").toString(), "24121500001234");
        server.answer("/CancelOrder", R"({"stat":"Not_Ok","emsg":"Rejected : ORA:Order not found to Cancel"})");
        QCOMPARE(broker.cancel_order(creds_, "1").error, "Rejected : ORA:Order not found to Cancel");
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/OrderBook", R"([
            {"stat":"Ok","norenordno":"25121100000307","uid":"FA1","exch":"NSE","tsym":"ACC-EQ","qty":"100",
             "trantype":"B","prctyp":"LMT","ret":"DAY","token":"22","prc":"1272.30","prd":"C","status":"OPEN",
             "fillshares":"40","avgprc":"1272.10","norentm":"15:08:10 11-12-2025","exchordid":"250620000000343421"},
            {"stat":"Ok","norenordno":"2","exch":"NFO","tsym":"NIFTY29DEC26C26000","qty":"75","trantype":"S",
             "prctyp":"SL-LMT","token":"43854","prc":"99.50","trgprc":"100.25","prd":"M","status":"TRIGGER_PENDING",
             "norentm":"09:20:31 28-12-2026"},
            {"stat":"Ok","norenordno":"3","exch":"NSE","tsym":"ABB-EQ","qty":"50","trantype":"B","prctyp":"LMT",
             "prc":"1278.30","prd":"I","status":"REJECTED","rejreason":"Insufficient funds"}])");
        ShoonyaBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 3);
        const BrokerOrderInfo partial = orders.data->at(0);
        QCOMPARE(partial.order_id, "25121100000307");
        QCOMPARE(partial.exchange_order_id, "250620000000343421");
        QCOMPARE(partial.symbol, "ACC");
        QCOMPARE(partial.side, "buy");
        QCOMPARE(partial.order_type, "limit");
        QCOMPARE(partial.product_type, "CNC");
        QCOMPARE(partial.quantity, 100.0);
        QCOMPARE(partial.filled_qty, 40.0);
        QCOMPARE(partial.avg_price, 1272.1);
        QCOMPARE(partial.price, 1272.3);
        QCOMPARE(partial.status, "partial");
        QCOMPARE(partial.timestamp, "2025-12-11T15:08:10+05:30");
        const BrokerOrderInfo stop = orders.data->at(1);
        QCOMPARE(stop.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(stop.exchange, "NFO");
        QCOMPARE(stop.side, "sell");
        QCOMPARE(stop.order_type, "stop_loss_limit");
        QCOMPARE(stop.product_type, "NRML");
        QCOMPARE(stop.trigger_price, 100.25);
        QCOMPARE(stop.stop_price, 100.25);
        QCOMPARE(stop.status, "trigger_pending");
        const BrokerOrderInfo rejected = orders.data->at(2);
        QCOMPARE(rejected.symbol, "ABB-EQ"); // not in the list
        QCOMPARE(rejected.product_type, "MIS");
        QCOMPARE(rejected.status, "rejected");
        QCOMPARE(rejected.message, "Insufficient funds");

        const QHash<QByteArray, QString> states{
            {"COMPLETE", "filled"},
            {"CANCELED", "cancelled"},
            {"REJECT", "rejected"},
            {"PENDING", "pending"},
            {"INVALID_STATUS_TYPE", "open"},
            {"Open", "open"},
            {"REPLACED", "open"},
            {"TRIGGER PENDING", "trigger_pending"},
        };
        for (auto it = states.cbegin(); it != states.cend(); ++it) {
            server.answer("/OrderBook", R"([{"stat":"Ok","status":")" + it.key() + R"("}])");
            QCOMPARE(broker.get_orders(creds_).data->first().status, it.value());
        }
    }

    void an_empty_book_is_not_an_error_and_an_error_not_an_empty_book() {
        FakeBrokerServer server;
        ShoonyaBroker broker;
        const auto refusal = [](const char* why) {
            return QJsonDocument(QJsonObject{{"stat", "Not_Ok"}, {"emsg", why}}).toJson();
        };
        for (const QByteArray& nothing : {QByteArray("[]"), refusal("no data"), refusal("No Data :  "),
                                          refusal("Error Occurred : 5 \"no data\"")}) {
            server.answer("NorenWClientAPI", nothing);
            QVERIFY(broker.get_orders(creds_).success);
            QVERIFY(broker.get_orders(creds_).data->isEmpty());
            QVERIFY(broker.get_fills(creds_).success);
            QVERIFY(broker.get_positions(creds_).success);
            QVERIFY(broker.get_holdings(creds_).success);
            QVERIFY(broker.gtt_list(creds_).success);
        }
        for (const QByteArray& error : {refusal("Server Timeout :  "), QByteArray(), QByteArray("<html>"),
                                        refusal("Error Occurred : 5 no data feed")}) {
            server.answer("NorenWClientAPI", error);
            QVERIFY(!broker.get_orders(creds_).success);
            QVERIFY(!broker.get_fills(creds_).success);
            QVERIFY(!broker.get_positions(creds_).success);
            QVERIFY(!broker.get_holdings(creds_).success);
            QVERIFY(!broker.get_funds(creds_).success);
            QVERIFY(!broker.gtt_list(creds_).success);
        }
        server.answer("NorenWClientAPI", R"({"stat":"Not_Ok","emsg":"Session Expired : Invalid Session Key"})");
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
        QVERIFY(broker.get_positions(creds_).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void every_fill_is_a_row() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/TradeBook", R"([[{"stat":"Ok","norenordno":"20121300065715","exch":"NSE","tsym":"ACC-EQ",
            "trantype":"S","qty":"180","prd":"M","prctyp":"LMT","flid":"102","fltm":"01-01-1980 00:00:00","flqty":"80",
            "flprc":"800.00","fillshares":"180","avgprc":"801.00","exchordid":"6857","norentm":"15:53:32 15-01-2026"},
            {"stat":"Ok","norenordno":"20121300065715","exch":"NSE","tsym":"ACC-EQ","trantype":"S","qty":"180",
            "prd":"M","flid":"103","fltm":"15-01-2026 15:53:40","flqty":"100","flprc":"801.80"}]])");
        ShoonyaBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 2);
        const BrokerFill first = fills.data->first();
        QCOMPARE(first.fill_id, "102");
        QCOMPARE(first.order_id, "20121300065715");
        QCOMPARE(first.symbol, "ACC");
        QCOMPARE(first.side, OrderSide::Sell);
        QCOMPARE(first.quantity, 80.0);
        QCOMPARE(first.price, 800.0);
        QCOMPARE(first.product_type, "NRML");
        QCOMPARE(first.timestamp, "2026-01-15T15:53:32+05:30");
        QCOMPARE(fills.data->last().timestamp, "2026-01-15T15:53:40+05:30");
    }

    void positions_carry_the_results_of_the_day_and_in_all() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PositionBook", R"([
            {"stat":"Ok","exch":"NSE","tsym":"RELIANCE-EQ","prd":"I","token":"2885","mult":"1","prcftr":"1.000000",
             "daybuyqty":"200","daysellqty":"200","daybuyavgprc":"185.30","cfbuyqty":"0","cfsellqty":"0","netqty":"0",
             "netavgprc":"0.00","upldprc":"0.00","netupldprc":"0.00","lp":"184.75","urmtom":"0.00",
             "totbuyavgprc":"185.30","rpnl":"-320.00"},
            {"stat":"Ok","exch":"NFO","tsym":"NIFTY29DEC26C26000","prd":"M","token":"43854","mult":"1",
             "prcftr":"1.000000","cfbuyqty":"75","cfsellqty":"0","cfbuyavgprc":"110.00","netqty":"75",
             "netavgprc":"110.00","upldprc":"100.00","netupldprc":"100.00","lp":"120.00","urmtom":"750.00",
             "rpnl":"0.00"},
            {"stat":"Ok","exch":"MCX","tsym":"GOLD05FEB27","prd":"M","token":"454818","mult":"1","prcftr":"100",
             "cfbuyqty":"0","cfsellqty":"2","cfsellavgprc":"135100","netqty":"-2","netavgprc":"135100",
             "upldprc":"135000","netupldprc":"135000","lp":"134900","urmtom":"40000.00","rpnl":"0.00"},
            {"stat":"Ok","exch":"NSE","tsym":"ACC-EQ","prd":"C","token":"22","netqty":"0","urmtom":"0.00",
             "rpnl":"-0.00"}])");
        ShoonyaBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3); // a row without a position and without a result is nothing
        const BrokerPosition closed = positions.data->at(0);
        QCOMPARE(closed.symbol, "RELIANCE");
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, -320.0);
        QCOMPARE(closed.day_pnl.value(), -320.0);
        const BrokerPosition carried = positions.data->at(1); // bought at 100, 110 yesterday, 120 now
        QCOMPARE(carried.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(carried.product_type, "NRML");
        QCOMPARE(carried.quantity, 75.0);
        QCOMPARE(carried.avg_price, 100.0);
        QCOMPARE(carried.day_pnl.value(), 750.0);
        QCOMPARE(carried.pnl, 1500.0);
        QCOMPARE(carried.pnl_pct, 20.0);
        QCOMPARE(carried.side, "LONG");
        QCOMPARE(carried.multiplier, 1.0);
        const BrokerPosition gold = positions.data->at(2); // kilograms, priced for ten grams
        QCOMPARE(gold.quantity, -2.0);
        QCOMPARE(gold.day_pnl.value(), 40000.0);
        QCOMPARE(gold.pnl, 20000.0);
        QCOMPARE(gold.side, "SHORT");
        QVERIFY(gold.pnl_pct > 0);
        QCOMPARE(gold.multiplier, 100.0); // rupees a point: it counts kilograms
        QCOMPARE(gold.avg_price, 135000.0);
        QCOMPARE(broker.product_from_wire(carried.product_type), ProductType::Margin);
        QCOMPARE(broker.product_from_wire("H"), ProductType::CoverOrder);
    }

    void holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/Holdings", R"([{"stat":"Ok","exch_tsym":[{"exch":"NSE","token":"22","tsym":"ACC-EQ"},
            {"exch":"BSE","token":"500410","tsym":"ACC"}],"holdqty":"20","colqty":"0","btstqty":"3","btstcolqty":"0",
            "npoadqty":"5","dpqty":"4","usedqty":"8","upldprc":"1800.00"},
            {"stat":"Ok","exch_tsym":[{"exch":"NSE","token":"2885","tsym":"RELIANCE-EQ"}],"holdqty":"5",
            "usedqty":"5","upldprc":"1000.00"}])");
        server.answer("/GetQuotes", quote("NSE", "22", "1850.00", {{"c", "1840.00"}}));
        ShoonyaBroker broker;
        auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 2);
        const BrokerHolding acc = holdings.data->first();
        QCOMPARE(acc.symbol, "ACC");
        QCOMPARE(acc.quantity, 28.0); // the 8 sold today are a position of -8
        QCOMPARE(acc.invested_value, 50400.0);
        QCOMPARE(acc.current_value, 51800.0);
        QCOMPARE(acc.pnl, 1400.0);
        QCOMPARE(holdings.data->last().quantity, 5.0); // all of them sold today
        QCOMPARE(acc.prev_close, 1840.0);
        server.answer("/GetQuotes", R"({"stat":"Not_Ok","emsg":"Rate_Limited: too many requests"})");
        holdings = broker.get_holdings(creds_);
        QVERIFY(holdings.success);
        QCOMPARE(holdings.data->first().ltp, 0.0);
        QCOMPARE(holdings.data->first().pnl, 0.0);

        server.answer("/Limits", R"({"stat":"Ok","request_time":"18:07:31 15-12-2024","cash":"1500000.00",
            "payin":"5000.00","payout":"1000.00","brkcollamt":"0.00","marginused":"394554.00","collateral":"250000.00",
            "rpnl":"1200.00","unmtom":"3054.00"})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY(funds.success);
        QCOMPARE(funds.data->available_balance, 1504000.0 - 394554.0);
        QCOMPARE(funds.data->used_margin, 394554.0);
        QCOMPARE(funds.data->total_balance, 1504000.0);
        QCOMPARE(funds.data->collateral, 250000.0);
    }

    void quotes_come_back_as_asked() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/GetQuotes", R"({"stat":"Ok","exch":"NSE","tsym":"RELIANCE-EQ","token":"2885","lp":"1210.50",
            "c":"1200.00","o":"1201.00","h":"1215.00","l":"1199.00","v":"1000","bp1":"1210.45","bq1":"7","bo1":"2",
            "sp1":"1210.55","sq1":"9","so1":"3","bp2":"1210.40","bq2":"4","ltt":"15:29:59","ltd":"28-12-2026"})");
        ShoonyaBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NSE:RELIANCE", "NOSUCH"});
        QVERIFY(quotes.success);
        QCOMPARE(quotes.data->size(), 1);
        const BrokerQuote q = quotes.data->first();
        QCOMPARE(q.symbol, "NSE:RELIANCE");
        QCOMPARE(q.exchange, "NSE");
        QCOMPARE(q.ltp, 1210.5);
        QCOMPARE(q.change, 10.5);
        QCOMPARE(q.bid, 1210.45);
        QCOMPARE(q.ask_size, 9.0);
        QCOMPARE(q.timestamp, 1798451999000LL); // 28 Dec 2026, 15:29:59 in India
        QCOMPARE(server.sent.size(), 1);
        QCOMPARE(server.sent.first().jdata().value("token").toString(), "2885");

        const auto depth = broker.get_market_depth(creds_, "RELIANCE", "NSE");
        QVERIFY(depth.success);
        QCOMPARE(depth.data->bids.size(), 2);
        QCOMPARE(depth.data->bids.first().orders, 2);
        QCOMPARE(depth.data->asks.size(), 1);
    }

    void the_price_of_another_instrument_is_never_taken() {
        int asked = 0;
        ScriptedShoonya server([&asked](const QString&, const QJsonObject&) {
            return ++asked % 3 == 0 ? quote("NSE", "2885", "1210.50", {{"lut", "1798451999"}})
                                    : quote("NSE", "26000", "26105.20");
        });
        InstrumentService::instance().rows.clear();
        list_instruments();
        ShoonyaBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"RELIANCE"});
        QCOMPARE(quotes.data->first().ltp, 1210.5);
        QCOMPARE(quotes.data->first().timestamp, 1798451999000LL);
        QCOMPARE(asked, 3);
        QVERIFY(!broker.get_quotes(creds_, {"ACC"}).success); // nothing but others
        QVERIFY(!broker.get_market_depth(creds_, "ACC", "NSE").success);

        // Too many requests end the round and keep what came before.
        ScriptedShoonya busy([](const QString&, const QJsonObject& fields) {
            return fields.value("token") == QLatin1String("2885")
                       ? quote("NSE", "2885", "1210.50")
                       : QByteArray(R"({"stat":"Not_Ok","emsg":"Rate_Limited: too many requests"})");
        });
        const auto some = broker.get_quotes(creds_, {"RELIANCE", "ACC", "M&M"});
        QCOMPARE(some.data->size(), 1);
        QCOMPARE(busy.sent.size(), 2);
    }

    void the_last_bar_of_a_day_is_its_own() {
        ScriptedShoonya server([](const QString& call, const QJsonObject& fields) -> QByteArray {
            if (call != QLatin1String("TPSeries"))
                return "{}";
            if (fields.value("intrv") == QLatin1String("1"))
                return R"([{"stat":"Ok","time":"21-12-2026 15:29:00","into":"961.50","inth":"962.00","intl":"961.40",
                    "intc":"961.85","intv":"300","oi":"0"},
                    {"stat":"Ok","time":"21-12-2026 15:26:00","into":"961.20","inth":"961.60","intl":"960.90",
                    "intc":"961.50","intv":"200","oi":"0"},
                    {"stat":"Ok","time":"21-12-2026 15:24:00","into":"900","inth":"900","intl":"900","intc":"900",
                    "intv":"1","oi":"0"}])";
            // The newest first; the close of 15:25 is the price of the next morning.
            return R"([{"stat":"Ok","time":"22-12-2026 09:15:00","into":"964.00","inth":"966.00","intl":"963.50",
                "intc":"965.50","intv":"-900","oi":"0"},
                {"stat":"Ok","time":"22-12-2026 09:10:00","into":"0.00","inth":"0.00","intl":"0.00","intc":"0.00"},
                {"stat":"Ok","time":"21-12-2026 15:25:00","into":"961.20","inth":"965.00","intl":"960.90",
                "intc":"965.00","intv":"700","oi":"0"},
                {"stat":"Ok","time":"21-12-2026 15:20:00","into":"960.00","inth":"961.30","intl":"959.80",
                "intc":"961.20","intv":"400","oi":"0"}])";
        });
        InstrumentService::instance().rows.clear();
        list_instruments();
        ShoonyaBroker broker;
        const auto bars = broker.get_history(creds_, "NSE:RELIANCE:2885", "5m", "2026-12-21", "2026-12-22 12:00");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(bars.data->size(), 3);
        QCOMPARE(bars.data->at(0).timestamp, shoonya_ms(2026, 12, 21, 15, 20));
        const BrokerCandle last = bars.data->at(1);
        QCOMPARE(last.timestamp, shoonya_ms(2026, 12, 21, 15, 25));
        QCOMPARE(last.open, 961.2);
        QCOMPARE(last.high, 962.0);
        QCOMPARE(last.close, 961.85);
        QCOMPARE(last.volume, 500.0);
        QCOMPARE(bars.data->at(2).volume, 0.0); // -900 cannot be

        const QJsonObject first = server.sent.first().jdata();
        QCOMPARE(first.value("intrv").toString(), "5");
        QCOMPARE(first.value("token").toString(), "2885");
        QCOMPARE(first.value("st").toString(), QString::number(shoonya_ms(2026, 12, 21) / 1000));
        QCOMPARE(first.value("et").toString(), QString::number(shoonya_ms(2026, 12, 22, 12) / 1000));
        QVERIFY(server.sent.first().body.endsWith("&jKey=TOKEN")); // the chart calls look for it only there
        QCOMPARE(server.sent.size(), 2);

        // A longer time is asked for in pieces.
        server.sent.clear();
        QVERIFY(broker.get_history(creds_, "RELIANCE", "1", "2026-11-01", "2026-11-12").success);
        QCOMPARE(server.sent.size(), 3);
        QCOMPARE(broker.get_history(creds_, "RELIANCE", "45", "2026-12-21", "2026-12-22").error,
                 "Shoonya has no 45-minute bars.");
        QVERIFY(broker.get_history(creds_, "NOSUCH", "D", "2026-12-21", "2026-12-22").error.contains("NOSUCH"));
    }

    void days_weeks_and_months() {
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        QString quote_date = today.toString("dd-MM-yyyy");
        ScriptedShoonya server([&quote_date](const QString& call, const QJsonObject&) -> QByteArray {
            if (call == QLatin1String("GetQuotes"))
                return quote("NSE", "26000", "26105.20",
                             {{"o", "26000.00"},
                              {"h", "26150.00"},
                              {"l", "25990.00"},
                              {"v", "0"},
                              {"ltt", "11:00:00"},
                              {"ltd", quote_date}});
            // Rows that are texts, of a Wednesday, the Tuesday before and a day in the month before
            const QJsonArray rows{R"({"time":"21-SEP-2022","into":"17766.35","inth":"17838.70","intl":"17663.60",
                                       "intc":"17718.35","ssboe":"1663718400","intv":"4249172.00"})",
                                  R"({"time":"20-SEP-2022","into":"17770.40","inth":"17919.30","intl":"17744.40",
                                       "intc":"17816.25","ssboe":"1663632000","intv":"1000.00"})",
                                  R"({"time":"31-AUG-2022","into":"17500.00","inth":"17700.00","intl":"17400.00",
                                       "intc":"17759.30","ssboe":"1661904000","intv":"500.00"})"};
            return QJsonDocument(rows).toJson();
        });
        InstrumentService::instance().rows.clear();
        list_instruments();
        ShoonyaBroker broker;
        const auto days = broker.get_history(creds_, "NIFTY", "1D", "2022-08-31", "2022-09-21");
        QVERIFY2(days.success, qPrintable(days.error));
        QCOMPARE(days.data->size(), 3);
        QCOMPARE(days.data->first().timestamp, shoonya_ms(2022, 8, 31));
        QCOMPARE(days.data->first().high, 17759.3); // 17700 missed the close
        QCOMPARE(days.data->last().volume, 4249172.0);
        QCOMPARE(server.sent.size(), 1);
        QCOMPARE(server.sent.first().jdata().value("sym").toString(), "NSE:Nifty 50");
        QVERIFY(server.sent.first().url.endsWith("/EODChartData"));

        const auto weeks = broker.get_history(creds_, "NIFTY", "1w", "2022-08-31", "2022-09-21");
        QCOMPARE(weeks.data->size(), 2);
        QCOMPARE(server.sent.last().jdata().value("from").toString(),
                 QString::number(shoonya_ms(2022, 8, 29) / 1000)); // that week's Monday
        const BrokerCandle week = weeks.data->last();
        QCOMPARE(week.timestamp, shoonya_ms(2022, 9, 19));
        QCOMPARE(week.open, 17770.4);
        QCOMPARE(week.high, 17919.3);
        QCOMPARE(week.low, 17663.6);
        QCOMPARE(week.close, 17718.35);
        QCOMPARE(week.volume, 4250172.0);
        const auto months = broker.get_history(creds_, "NIFTY", "M", "2022-08-31", "2022-09-21");
        QCOMPARE(months.data->size(), 2);
        QCOMPARE(months.data->last().timestamp, shoonya_ms(2022, 9, 1));

        // Until the evening today's bar is in the quote, unless the quote is of another day.
        const QString start = today.addDays(-30).toString(Qt::ISODate);
        const auto running = broker.get_history(creds_, "NIFTY", "D", start, today.toString(Qt::ISODate));
        QCOMPARE(running.data->size(), 4);
        QCOMPARE(running.data->last().timestamp, QDateTime(today, QTime(0, 0), ist_zone()).toMSecsSinceEpoch());
        QCOMPARE(running.data->last().open, 26000.0);
        QCOMPARE(running.data->last().close, 26105.2);
        quote_date = today.addDays(-1).toString("dd-MM-yyyy");
        QCOMPARE(broker.get_history(creds_, "NIFTY", "D", start, today.toString(Qt::ISODate)).data->size(), 3);
    }

    void history_errors_are_errors() {
        FakeBrokerServer server;
        list_instruments();
        ShoonyaBroker broker;
        const auto history = [&](const QByteArray& body, const QString& size) {
            server.answer("NorenWClientAPI", body);
            return broker.get_history(creds_, "RELIANCE", size, "2026-12-21", "2026-12-22");
        };
        QVERIFY(history(R"({"stat":"Not_Ok","emsg":"Session Expired : Invalid Session Key"})", "5")
                    .error.startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(history(R"({"stat":"Not_Ok","emsg":"Server Timeout :  "})", "D").error, "Server Timeout :");
        for (const QString& size : {QStringLiteral("5"), QStringLiteral("D")}) {
            const auto none = history(R"({"stat":"Not_Ok","emsg":"no data"})", size);
            QVERIFY(none.success);
            QVERIFY(none.data->isEmpty());
        }
        QVERIFY(history("", "D").success); // no trading days
    }

    void works_out_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/GetBasketMargin", R"({"request_time":"12:06:36 11-12-2025","stat":"Ok",
            "marginused":"112000.00","marginusedtrade":"95000.00","marginusedprev":"12000.00","remarks":""})");
        ShoonyaBroker broker;
        UnifiedOrder call = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 100);
        call.product_type = ProductType::Margin;
        const auto one = broker.get_order_margins(creds_, call);
        QVERIFY2(one.success, qPrintable(one.error));
        QCOMPARE(one.data->total, 100000.0);
        QCOMPARE(server.sent.last().jdata().value("tsym").toString(), "NIFTY29DEC26C26000");
        QVERIFY(server.sent.last().jdata().value("basketlists").toArray().isEmpty());

        const auto both = broker.get_basket_margins(creds_, {call, order("RELIANCE", "NSE", OrderType::Limit, 1210)});
        QCOMPARE(both.data->initial_margin, 100000.0);
        QCOMPARE(both.data->final_margin, 83000.0);
        const QJsonArray others = server.sent.last().jdata().value("basketlists").toArray();
        QCOMPARE(others.size(), 1);
        QCOMPARE(others.first().toObject().value("tsym").toString(), "RELIANCE-EQ");

        // Without the margin from before, the account knows it.
        server.answer("/GetBasketMargin", R"({"stat":"Ok","marginused":"112000.00"})");
        server.answer("/Limits", R"({"stat":"Ok","cash":"1000000","marginused":"100000"})");
        QCOMPARE(broker.get_order_margins(creds_, call).data->total, 12000.0);
        server.answer("/GetBasketMargin", R"({"stat":"Not_Ok","emsg":"Invalid Input : Invalid Trading Symbol"})");
        QCOMPARE(broker.get_order_margins(creds_, call).error, "Invalid Input : Invalid Trading Symbol");
        QVERIFY(!broker.get_basket_margins(creds_, {}).success);
    }

    void orders_that_wait_for_a_price() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/PlaceGTTOrder",
                      R"({"request_time":"10:02:06 15-04-2021","stat":"Oi created","al_id":"210415000000010"})");
        ShoonyaBroker broker;
        QVERIFY(broker.profile().trigger_orders);
        QVERIFY(!broker.profile().trigger_orders_oco);
        QVERIFY(!broker.profile().trigger_orders_intraday);
        GttOrder stop{.symbol = "ACC", .exchange = "NSE", .last_price = 1850};
        stop.triggers = {{.trigger_price = 1800, .limit_price = 1790.5, .quantity = 3, .side = OrderSide::Sell}};
        const auto placed = broker.gtt_place(creds_, stop);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "210415000000010");
        QJsonObject sent = server.sent.last().jdata();
        QVERIFY(sent.value("remarks").toString().startsWith("fin"));
        sent.remove("remarks");
        const QJsonObject wanted{
            {"uid", "FA1"},     {"actid", "FA1"},    {"exch", "NSE"},   {"tsym", "ACC-EQ"}, {"ai_t", "LTP_B_O"},
            {"d", "1800.00"},   {"validity", "GTT"}, {"trantype", "S"}, {"prctyp", "LMT"},  {"prd", "C"},
            {"prc", "1790.50"}, {"qty", "3"},        {"ret", "DAY"},    {"dscqty", "0"},    {"ordersource", "API"},
        };
        QCOMPARE(sent, wanted);

        // Above the last price, which it has to ask for here; "at the market" becomes a limit.
        server.answer("/GetQuotes", quote("NFO", "43854", "90.00"));
        GttOrder breakout{.symbol = "NIFTY29DEC2626000CE", .exchange = "NFO"};
        breakout.triggers = {
            {.trigger_price = 100, .quantity = 75, .order_type = OrderType::Market, .product = ProductType::Margin}};
        QVERIFY(broker.gtt_place(creds_, breakout).success);
        sent = server.sent.last().jdata();
        QCOMPARE(sent.value("ai_t").toString(), "LTP_A_O");
        QCOMPARE(sent.value("prctyp").toString(), "LMT");
        QCOMPARE(sent.value("prc").toString(), "103.00");
        QVERIFY(!sent.contains("trgprc"));

        const qsizetype before = server.sent.size();
        breakout.last_price = 100;
        QVERIFY(broker.gtt_place(creds_, breakout).error.contains("above or below"));
        stop.triggers.first().product = ProductType::Intraday;
        QVERIFY(broker.gtt_place(creds_, stop).error.contains("CNC"));
        stop.triggers = {stop.triggers.first(), stop.triggers.first()};
        stop.type = GttOrderType::OCO;
        QVERIFY(broker.gtt_place(creds_, stop).error.contains("no pair"));
        QCOMPARE(server.sent.size(), before);

        server.answer("/GetPendingGTTOrder", R"({"stat":"OK","ai_t":"LTP_A","al_id":"210415000000002","tsym":"ACC-EQ",
            "exch":"NSE","token":"22","Remarks":"test","validity":"DAY","trantype":"B","prctyp":"LMT","qty":1,
            "prc":"1305.00","prd":"C","ordersource":"MOB","d":"1900.00","norentm":"15:53:32 15-01-2026"})");
        const auto waiting = broker.gtt_list(creds_);
        QVERIFY2(waiting.success, qPrintable(waiting.error));
        QCOMPARE(waiting.data->size(), 1);
        const GttOrder listed = waiting.data->first();
        QCOMPARE(listed.gtt_id, "210415000000002");
        QCOMPARE(listed.symbol, "ACC");
        QCOMPARE(listed.status, "active");
        QCOMPARE(listed.created_at, "2026-01-15T15:53:32+05:30");
        QCOMPARE(listed.triggers.first().trigger_price, 1900.0);
        QCOMPARE(listed.triggers.first().limit_price, 1305.0);
        QCOMPARE(listed.triggers.first().quantity, 1.0);
        QCOMPARE(listed.triggers.first().product, ProductType::Delivery);
        QVERIFY(broker.gtt_get(creds_, "210415000000002").success);
        QVERIFY(broker.gtt_get(creds_, "7").error.contains("fired"));

        server.answer("/CancelGTTOrder",
                      R"({"request_time":"12:20:01 15-04-2021","stat":"Oi delete success","al_id":"210415000000002"})");
        QVERIFY(broker.gtt_cancel(creds_, "210415000000002").success);
        QCOMPARE(server.sent.last().jdata().value("al_id").toString(), "210415000000002");
        server.answer("/CancelGTTOrder", R"({"stat":"Not_Ok","emsg":"Invalid Input : Invalid Oi"})");
        QVERIFY(!broker.gtt_cancel(creds_, "7").success);
        QVERIFY(broker.gtt_modify(creds_, "210415000000002", listed).error.contains("Cancel it"));

        // No answer: it is in the list, or it is not known.
        server.answer("/PlaceGTTOrder", "", 504);
        QCOMPARE(broker
                     .gtt_place(creds_,
                                breakout =
                                    GttOrder{.symbol = "ACC",
                                             .exchange = "NSE",
                                             .last_price = 1850,
                                             .triggers = {{.trigger_price = 1900, .limit_price = 1900, .quantity = 1}}})
                     .error,
                 "HTTP 504");
        QVERIFY(server.sent.last().url.endsWith("/GetPendingGTTOrder"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerShoonya)
#include "tst_broker_shoonya.moc"

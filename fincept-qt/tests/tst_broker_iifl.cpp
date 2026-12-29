// The IIFL adapter against answers from https://ttblaze.iifl.com/doc/interactive and its companion for
// prices, and against positions and order numbers as users of the platform have published them.

#include "BrokerTestKit.h"
#include "ScriptedBrokerServer.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/iifl/IIFLBroker.h"

#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

constexpr const char* kIiflLogin = R"({"type":"success","code":"s-user-0001","description":"Valid User.","result":{
    "clientCodes":["SYMP"],"token":"v2.local.TRADE","userID":"SYMP","isInvestorClient":true,"isOneTouchUser":false}})";
constexpr const char* kIiflPriceLogin = R"([{"type":"success","code":"s-response-0001",
    "description":"Provided Valid Credentials","result":{"token":"eyJPRICES","userID":"ABC","appVersion":"5.0.15",
    "application_expiry_date":"29-09-2027"}}])";
constexpr const char* kIiflExtra = R"({"client_id":"SYMP","trade_url":"https://ttblaze.iifl.com/1interactive"})";

QJsonObject iifl_message(int segment, int id, QJsonObject touchline, QJsonObject more = {}) {
    more["MessageCode"] = 1502;
    more["ExchangeSegment"] = segment;
    more["ExchangeInstrumentID"] = id;
    more["Touchline"] = touchline;
    return more;
}

// Its quotes are JSON texts in a list.
QByteArray iifl_quotes(std::initializer_list<QJsonObject> messages) {
    QJsonArray texts;
    for (const QJsonObject& message : messages)
        texts.append(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
    const QJsonObject result{{"mdp", 1502}, {"listQuotes", texts}};
    return QJsonDocument(QJsonObject{{"type", "success"}, {"result", result}}).toJson();
}

QByteArray iifl_result_of(const QByteArray& result) {
    return R"({"type":"success","code":"s","description":"ok","result":)" + result + "}";
}

qint64 iifl_ms(int year, int month, int day, int hour = 0, int minute = 0) {
    return QDateTime(QDate(year, month, day), QTime(hour, minute), ist_zone()).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerIifl : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{.broker_id = "iifl",
                             .api_key = "APP:::SECRET",
                             .api_secret = "PAPP:::PSECRET",
                             .access_token = "TRADE:::PRICES",
                             .user_id = "ABC",
                             .additional_data = kIiflExtra};

    static void list_instruments() {
        add_listing("RELIANCE", "NSE", "RELIANCE", "NSECM", 2885);
        add_listing("ACC", "NSE", "ACC", "NSECM", 22);
        add_listing("SFL", "BSE", "SFL", "BSECM", 540203);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 26000, InstrumentType::INDEX);
        add_listing("NIFTY26MAY26FUT", "NFO", "NIFTY 26MAY2026", "NSEFO", 66071, InstrumentType::FUT);
        add_listing("NIFTY16DEC2525950CE", "NFO", "NIFTY 16DEC2025 CE 25950", "NSEFO", 48222, InstrumentType::CE);
        add_listing("CRUDEOIL19JAN27FUT", "MCX", "CRUDEOIL 19JAN2027", "MCXFO", 560977, InstrumentType::FUT).tick_size =
            1;
        add_listing("USDINR29JAN27FUT", "CDS", "USDINR 29JAN2027", "NSECD", 1018, InstrumentType::FUT).tick_size =
            0.0025;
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

  private slots:
    void signs_in_with_the_keys_alone() {
        FakeBrokerServer server;
        server.answer("/user/session", kIiflLogin);
        server.answer("/auth/login", kIiflPriceLogin);
        IIFLBroker broker;
        const auto session = broker.exchange_token(" APP:::SECRET", "PAPP:::PSECRET ", {});
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "v2.local.TRADE:::eyJPRICES");
        QCOMPARE(session.user_id, "ABC"); // the price feed signs in with this one
        const QJsonObject extra = QJsonDocument::fromJson(session.additional_data.toUtf8()).object();
        QCOMPARE(extra.value("client_id").toString(), "SYMP");
        QVERIFY(std::abs(token_expires_at_of(session.additional_data) - rolling_expiry_epoch(24)) < 5);

        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent[0].url, "https://ttblaze.iifl.com/interactive/user/session");
        QCOMPARE(server.sent[0].json(),
                 (QJsonObject{{"appKey", "APP"}, {"secretKey", "SECRET"}, {"source", "WEBAPI"}}));
        QCOMPARE(server.sent[1].url, "https://ttblaze.iifl.com/apibinarymarketdata/auth/login");
        QCOMPARE(server.sent[1].json(), (QJsonObject{{"appKey", "PAPP"}, {"secretKey", "PSECRET"}}));

        QVERIFY(broker.refresh_session(creds_).success);
    }

    void signs_in_through_iifls_site() {
        FakeBrokerServer server;
        const auto looked_up = [&server](const char* address) {
            const QJsonObject where{{"UniqueKey", "O+UTBgtksswxyU0gRFCh2vsq5M2Ft+qVV"}, {"connectionString", address}};
            server.answer("/hostlookup", iifl_result_of(QJsonDocument(where).toJson()));
        };
        looked_up("https://ttblaze.iifl.com/1interactive");
        server.answer("/user/session", kIiflLogin);
        server.answer("/auth/login", kIiflPriceLogin);
        IIFLBroker broker;
        const auto session =
            broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET",
                                  "https://ttblaze.iifl.com/interactive/testapi?accessToken=dd273f43#!/logIn");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(server.sent[0].json(),
                 (QJsonObject{{"accesspassword", "2021HostLookUpAccess"}, {"version", "interactive_1.0.2"}}));
        QCOMPARE(server.sent[1].url, "https://ttblaze.iifl.com/1interactive/user/session");
        QCOMPARE(server.sent[1].json(), (QJsonObject{{"appKey", "APP"},
                                                     {"secretKey", "SECRET"},
                                                     {"uniqueKey", "O+UTBgtksswxyU0gRFCh2vsq5M2Ft+qVV"},
                                                     {"accessToken", "dd273f43"}}));
        // Later requests go where the look-up said.
        server.answer("/user/balance", iifl_result_of(R"({"BalanceList":{}})"));
        BrokerCredentials creds = creds_;
        creds.access_token = session.access_token;
        creds.additional_data = session.additional_data;
        broker.get_funds(creds);
        QCOMPARE(server.sent.last().url, "https://ttblaze.iifl.com/1interactive/user/balance");
        QCOMPARE(server.sent.last().headers.value("authorization"), "v2.local.TRADE");

        // No other address gets the keys.
        for (const char* address :
             {"https://iifl.com.example.org/1interactive", "http://ttblaze.iifl.com/1interactive"}) {
            looked_up(address);
            server.sent.clear();
            QVERIFY(!broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET", "dd273f43").success);
            QCOMPARE(server.sent.size(), 1);
        }
    }

    void says_why_a_sign_in_failed() {
        FakeBrokerServer server;
        IIFLBroker broker;
        QVERIFY(broker.exchange_token("APP", "PAPP:::PSECRET", {}).error.contains("secret key"));
        QVERIFY(broker.exchange_token("APP:::SECRET", {}, {}).error.contains("Binary Marketdata"));
        QVERIFY(server.sent.isEmpty());

        server.answer("/user/session", R"({"type":"error","code":"e-user-0001","description":"Invalid App Key"})", 400);
        QString why = broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET", {}).error;
        QVERIFY(why.startsWith("Invalid App Key"));
        QVERIFY(why.contains("thirdparty"));
        QVERIFY(!why.contains("SECRET"));

        // Without a word from IIFL itself the keys are not to blame.
        server.answer("/user/session", "", 502);
        QCOMPARE(broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET", {}).error, "HTTP 502");

        server.answer("/user/session", QByteArray(kIiflLogin).replace("Client\":true", "Client\":false"));
        QVERIFY(broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET", {}).error.contains("dealer"));

        server.answer("/user/session", kIiflLogin);
        server.answer("/auth/login", R"({"type":"error","code":"e-auth-0001","description":"Invalid Credentials"})",
                      400);
        why = broker.exchange_token("APP:::SECRET", "PAPP:::PSECRET", {}).error;
        QCOMPARE(why, "Binary Marketdata API: Invalid Credentials");
    }

    void sends_orders_as_iifl_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", R"({"type":"success","code":"s-orders-0001","description":"Request sent",
            "result":{"AppOrderID":2190766863,"OrderUniqueIdentifier":"123abc","ClientID":"SYMP1"}})");
        IIFLBroker broker;
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? server.sent.last().json() : QJsonObject{{"error", answer.error}};
        };

        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        o.product_type = ProductType::Delivery;
        const QJsonObject wanted{
            {"exchangeSegment", "NSECM"},
            {"exchangeInstrumentID", 2885},
            {"productType", "CNC"},
            {"orderType", "LIMIT"},
            {"orderSide", "BUY"},
            {"timeInForce", "DAY"},
            {"disclosedQuantity", 0},
            {"orderQuantity", 65},
            {"limitPrice", 1210.5},
            {"stopPrice", 0},
            {"orderUniqueIdentifier", "fin7f3a9c1e4b2d90817"},
        };
        QCOMPARE(sent(o), wanted);
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().url, "https://ttblaze.iifl.com/1interactive/orders");
        QCOMPARE(server.sent.last().headers.value("authorization"), "TRADE");
        QCOMPARE(broker.place_order(creds_, o).order_id, "2190766863");

        o = order("NIFTY16DEC2525950CE", "NFO", OrderType::StopLossLimit, 99.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        o.validity = "ioc";
        const QJsonObject stop_limit = sent(o);
        QCOMPARE(stop_limit.value("exchangeSegment").toString(), "NSEFO");
        QCOMPARE(stop_limit.value("exchangeInstrumentID").toInt(), 48222);
        QCOMPARE(stop_limit.value("orderType").toString(), "STOPLIMIT");
        QCOMPARE(stop_limit.value("limitPrice").toDouble(), 99.5);
        QCOMPARE(stop_limit.value("stopPrice").toDouble(), 100.25);
        QCOMPARE(stop_limit.value("productType").toString(), "NRML");
        QCOMPARE(stop_limit.value("orderSide").toString(), "SELL");
        QCOMPARE(stop_limit.value("timeInForce").toString(), "IOC");

        const QJsonObject stop = sent(order("RELIANCE", "NSE", OrderType::StopLoss, 0, 1200));
        QCOMPARE(stop.value("orderType").toString(), "STOPMARKET");
        QCOMPARE(stop.value("limitPrice").toDouble(), 0.0);
        QCOMPARE(stop.value("stopPrice").toDouble(), 1200.0);
        QCOMPARE(stop.value("productType").toString(), "MIS");

        // A price the ticket happened to hold stays out of a market order.
        const QJsonObject market = sent(order("RELIANCE", "NSE", OrderType::Market, 1210, 1200));
        QCOMPARE(market.value("orderType").toString(), "MARKET");
        QCOMPARE(market.value("limitPrice").toDouble(), 0.0);
        QCOMPARE(market.value("stopPrice").toDouble(), 0.0);

        QCOMPARE(sent(order("USDINR29JAN27FUT", "CDS", OrderType::Limit, 91.2575)).value("limitPrice").toDouble(),
                 91.2575);
        o = order("CRUDEOIL19JAN27FUT", "MCX", OrderType::Limit, 5412);
        o.validity = "GTC";
        QCOMPARE(sent(o).value("timeInForce").toString(), "GTC");
        o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        o.product_type = ProductType::MTF;
        QCOMPARE(sent(o).value("productType").toString(), "MTF");

        // What it does not take is refused before anything is sent.
        const qsizetype before = server.sent.size();
        const auto refusal = [&](const UnifiedOrder& wrong) { return sent(wrong).value("error").toString(); };
        QVERIFY(refusal(order("NOSUCH", "NSE", OrderType::Limit, 1)).contains("NOSUCH on NSE"));
        QVERIFY(refusal(order("NIFTY", "NSE_INDEX", OrderType::Limit, 1)).contains("index"));
        o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        o.validity = "GTC";
        QVERIFY(refusal(o).contains("not GTC"));
        o.validity = "DAY";
        o.amo = true;
        QVERIFY(refusal(o).contains("after-market"));
        o.amo = false;
        o.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(o).contains("Bracket"));
        o = order("NIFTY26MAY26FUT", "NFO", OrderType::Limit, 24370);
        o.product_type = ProductType::Delivery;
        QVERIFY(refusal(o).contains("NRML"));
        QCOMPARE(server.sent.size(), before);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", R"({"type":"success","code":"s-orders-0001","result":{"AppOrderID":2190766863}})");
        IIFLBroker broker;
        UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210.5);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            QCOMPARE(server.sent.last().json().value("timeInForce").toString(), validity);
        }
        const qsizetype before = server.sent.size();
        QVERIFY(!broker.profile().after_market_orders); // its API has none
        o.amo = true;
        QVERIFY(!broker.place_order(creds_, o).success);
        o.amo = false;
        o.validity = "OPG";
        QVERIFY(broker.place_order(creds_, o).error.contains("OPG"));
        QCOMPARE(server.sent.size(), before);
    }

    void finds_an_order_whose_answer_got_lost() {
        QByteArray listed = "[]";
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            return r.method == "POST" ? ScriptedAnswer("", 504) : ScriptedAnswer(iifl_result_of(listed));
        });
        list_instruments();
        IIFLBroker broker;
        const UnifiedOrder o = order("RELIANCE", "NSE", OrderType::Limit, 1210);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504");
        listed = R"([{"AppOrderID":11001263160000030117,"OrderUniqueIdentifier":"other"},
                     {"AppOrderID":11001263160000030116,"OrderUniqueIdentifier":"fin7f3a9c1e4b2d90817"}])";
        const auto placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "11001263160000030116"); // all of its digits
        QCOMPARE(server.count("/orders"), 4);              // one try and one look each
    }

    void changes_an_order() {
        const QByteArray resting = R"([{"AppOrderID":11001263160000030116,"OrderType":"StopLimit","OrderStatus":"New",
            "ProductType":"NRML","TimeInForce":"GTC","OrderQuantity":65,"CumulativeQuantity":%1,
            "OrderDisclosedQuantity":10,"OrderUniqueIdentifier":"123abc"}])";
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", iifl_result_of(QByteArray(resting).replace("%1", "0")));
        IIFLBroker broker;
        OrderChange change;
        change.now.order_id = "11001263160000030116";
        change.now.symbol = "CRUDEOIL19JAN27FUT";
        change.now.exchange = "MCX";
        change.type = OrderType::Limit; // a stop on its way to the target
        change.quantity = 65;
        change.price = 5412;
        const auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "11001263160000030116");
        QCOMPARE(server.sent.last().method, "PUT");
        const QJsonObject wanted{
            {"appOrderID", "11001263160000030116"},
            {"modifiedProductType", "NRML"},
            {"modifiedOrderType", "LIMIT"},
            {"modifiedOrderQuantity", 65},
            {"modifiedDisclosedQuantity", 10},
            {"modifiedLimitPrice", 5412},
            {"modifiedStopPrice", 0},
            {"modifiedTimeInForce", "GTC"},
            {"orderUniqueIdentifier", "123abc"},
        };
        QCOMPARE(server.sent.last().json(), wanted);

        // Whether the new quantity would count what has filled, IIFL does not say.
        server.answer("/orders", iifl_result_of(QByteArray(resting).replace("%1", "30")));
        QVERIFY(broker.change_order(creds_, change).error.contains("partly filled"));
        QCOMPARE(server.sent.last().method, "GET");
        change.now.order_id = "1";
        QVERIFY(broker.change_order(creds_, change).error.contains("no order 1"));

        server.answer("/orders", R"({"type":"success","code":"s-user-0001","description":"Request sent",
            "result":[{"AppOrderID":1200043151,"ClientID":"SYMP"}]})");
        QVERIFY(broker.cancel_order(creds_, "1200043151").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().query("appOrderID"), "1200043151");
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", R"({"type":"success","code":"s-user-0001","description":"Success order book","result":[
            {"LoginID":"SYMP1","ClientID":"SYMP1","AppOrderID":11001263160000030116,"OrderReferenceID":"",
             "GeneratedBy":"TWSAPI","ExchangeOrderID":"1005239196374108","OrderCategoryType":"NORMAL",
             "ExchangeSegment":"NSECM","ExchangeInstrumentID":2885,"OrderSide":"BUY","OrderType":"Limit",
             "ProductType":"NRML","TimeInForce":"DAY","OrderPrice":254.55,"OrderQuantity":15,"OrderStopPrice":0,
             "OrderStatus":"Replaced","OrderAverageTradedPrice":"","LeavesQuantity":15,"CumulativeQuantity":0,
             "OrderDisclosedQuantity":0,"OrderGeneratedDateTime":"14-05-2021 11:17:29","CancelRejectReason":""},
            {"AppOrderID":2,"ExchangeSegment":"NSEFO","ExchangeInstrumentID":"48222","OrderSide":"SELL",
             "OrderType":"StopLimit","ProductType":"MIS","OrderPrice":"99.5","OrderQuantity":"130",
             "OrderStopPrice":"100.25","OrderStatus":"New","CumulativeQuantity":"0",
             "OrderGeneratedDateTime":"01-01-1980 00:00:00"},
            {"AppOrderID":3,"ExchangeSegment":"NSEFO","ExchangeInstrumentID":48222,"OrderSide":"SELL","OrderType":"Limit",
             "OrderStatus":"PartiallyFilled","OrderQuantity":130,"CumulativeQuantity":65,"LeavesQuantity":65,
             "OrderAverageTradedPrice":"101.4"},
            {"AppOrderID":4,"ExchangeSegment":"NSECM","ExchangeInstrumentID":99999,"OrderSide":"BUY",
             "OrderType":"Market","OrderStatus":"Rejected","CancelRejectReason":"RMS:Margin Exceeds"},
            {"AppOrderID":5,"ExchangeSegment":"MCXFO","ExchangeInstrumentID":560977,"OrderSide":"BUY",
             "OrderType":"StopMarket","OrderStatus":"PendingNew"},
            {"AppOrderID":6,"OrderStatus":"Cancelled"},{"AppOrderID":7,"OrderStatus":"Filled"},
            {"AppOrderID":8,"OrderStatus":"PendingCancel"},{"AppOrderID":9,"OrderStatus":"SomethingNew"}]})");
        IIFLBroker broker;
        const auto answer = broker.get_orders(creds_);
        QVERIFY2(answer.success, qPrintable(answer.error));
        const QVector<BrokerOrderInfo> orders = *answer.data;
        QCOMPARE(orders.size(), 9);
        QCOMPARE(orders[0].order_id, "11001263160000030116");
        QCOMPARE(orders[0].exchange_order_id, "1005239196374108");
        QCOMPARE(orders[0].symbol, "RELIANCE");
        QCOMPARE(orders[0].exchange, "NSE");
        QCOMPARE(orders[0].side, "buy");
        QCOMPARE(orders[0].order_type, "limit");
        QCOMPARE(orders[0].status, "open"); // "replaced" by itself, with new terms
        QCOMPARE(orders[0].price, 254.55);
        QCOMPARE(orders[0].quantity, 15.0);
        QCOMPARE(orders[0].timestamp, "2021-05-14T11:17:29+05:30");
        QCOMPARE(orders[1].symbol, "NIFTY16DEC2525950CE");
        QCOMPARE(orders[1].exchange, "NFO");
        QCOMPARE(orders[1].status, "trigger_pending");
        QCOMPARE(orders[1].order_type, "stop_loss_limit");
        QCOMPARE(orders[1].price, 99.5);
        QCOMPARE(orders[1].trigger_price, 100.25);
        QCOMPARE(orders[1].stop_price, 100.25);
        QVERIFY(orders[1].timestamp.isEmpty());
        QCOMPARE(orders[2].status, "partial");
        QCOMPARE(orders[2].filled_qty, 65.0);
        QCOMPARE(orders[2].avg_price, 101.4);
        QCOMPARE(orders[3].status, "rejected");
        QCOMPARE(orders[3].message, "RMS:Margin Exceeds");
        QCOMPARE(orders[3].symbol, "99999"); // not in the list, and it gives no name
        QCOMPARE(orders[4].status, "pending");
        QCOMPARE(orders[4].order_type, "stop_loss");
        QCOMPARE(orders[5].status, "cancelled");
        QCOMPARE(orders[6].status, "filled");
        QCOMPARE(orders[7].status, "open");
        QCOMPARE(orders[8].status, "open");

        server.answer("/orders", iifl_result_of("[]"));
        QVERIFY(broker.get_orders(creds_).success);
        QVERIFY(broker.get_orders(creds_).data->isEmpty());
    }

    void reads_the_trade_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/trades", R"({"type":"success","code":"s-orders-0001","description":"Success trade book",
            "result":[{"LoginID":"SYMP","ClientID":"SYMP","AppOrderID":1211010442,"GeneratedBy":"ClientAPI",
            "ExchangeOrderID":"X_201256262","ExchangeSegment":"NSEFO","ExchangeInstrumentID":66071,"OrderSide":"BUY",
            "OrderType":"Limit","ProductType":"NRML","TimeInForce":"DAY","OrderPrice":0,"OrderQuantity":130,
            "OrderStatus":"Filled","OrderAverageTradedPrice":"24370","LeavesQuantity":0,"CumulativeQuantity":130,
            "OrderGeneratedDateTime":"18-05-2026 16:05:21","LastTradedPrice":24370,"LastTradedQuantity":65,
            "LastExecutionTransactTime":"18-05-2026 16:05:21","ExecutionID":"203913480",
            "TradingSymbol":"NIFTY 26MAY2026","ExecutionReportIndex":3}]})");
        IIFLBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill& fill = fills.data->first();
        QCOMPARE(fill.fill_id, "203913480");
        QCOMPARE(fill.order_id, "1211010442");
        QCOMPARE(fill.symbol, "NIFTY26MAY26FUT");
        QCOMPARE(fill.exchange, "NFO");
        QCOMPARE(fill.product_type, "NRML");
        QCOMPARE(fill.side, OrderSide::Buy);
        QCOMPARE(fill.quantity, 65.0);
        QCOMPARE(fill.price, 24370.0);
        QCOMPARE(fill.timestamp, "2026-05-18T16:05:21+05:30");
    }

    void works_out_what_positions_brought() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/portfolio/positions", R"({"type":"success","code":"s-portfolio-0009",
          "description":"Success get position","result":{"positionList":[
           {"TradingSymbol":"NIFTY 16DEC2025 CE 25950","ExchangeSegment":"NSEFO","ExchangeInstrumentId":"48222",
            "ProductType":"NRML","Marketlot":"75","Multiplier":"1","BuyAveragePrice":"0","SellAveragePrice":"116.075",
            "OpenBuyQuantity":"0","OpenSellQuantity":"300","Quantity":"-300","UnrealizedMTM":"0.00",
            "RealizedMTM":"0.00","MTM":"0.00","SumOfTradedQuantityAndPriceBuy":"0",
            "SumOfTradedQuantityAndPriceSell":"34822.5","ActualSellAveragePrice":116.075,"ActualBuyAveragePrice":0,
            "SumOfTradedQuantityAndActualPriceBuy":0,"SumOfTradedQuantityAndActualPriceSell":34822.5},
           {"TradingSymbol":"NIFTY 09DEC2025 PE 25900","ExchangeSegment":"NSEFO","ExchangeInstrumentId":"41880",
            "ProductType":"MIS","Multiplier":"1","BuyAveragePrice":"18.34","SellAveragePrice":"14.35",
            "OpenBuyQuantity":"750","OpenSellQuantity":"750","Quantity":"0","SumOfTradedQuantityAndPriceBuy":"13755",
            "SumOfTradedQuantityAndPriceSell":"10762.5","ActualSellAveragePrice":14.35,"ActualBuyAveragePrice":18.34,
            "SumOfTradedQuantityAndActualPriceBuy":13755,"SumOfTradedQuantityAndActualPriceSell":10762.5},
           {"TradingSymbol":"ACC","ExchangeSegment":"NSECM","ExchangeInstrumentId":"22","ProductType":"CNC",
            "Multiplier":"1","BuyAveragePrice":"244","SellAveragePrice":"250","OpenBuyQuantity":"100",
            "OpenSellQuantity":"40","Quantity":"60","SumOfTradedQuantityAndPriceBuy":"24400",
            "SumOfTradedQuantityAndPriceSell":"10000","ActualSellAveragePrice":250,"ActualBuyAveragePrice":154.65,
            "SumOfTradedQuantityAndActualPriceBuy":15465,"SumOfTradedQuantityAndActualPriceSell":10000},
           {"TradingSymbol":"RELIANCE","ExchangeSegment":"NSECM","ExchangeInstrumentId":"2885","ProductType":"MIS",
            "OpenBuyQuantity":"0","OpenSellQuantity":"0","Quantity":"0","Multiplier":"1"}]}})");
        const QByteArray prices = iifl_quotes({iifl_message(2, 48222, {{"LastTradedPrice", 100.075}}),
                                               iifl_message(1, 22, {{"LastTradedPrice", 248.0}})});
        server.answer("/instruments/quotes", prices);
        IIFLBroker broker;
        auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 3); // nothing was done in the last one

        const BrokerPosition sold = positions.data->at(0);
        QCOMPARE(sold.symbol, "NIFTY16DEC2525950CE");
        QCOMPARE(sold.exchange, "NFO");
        QCOMPARE(sold.quantity, -300.0);
        QCOMPARE(sold.side, "SHORT");
        QCOMPARE(sold.avg_price, 116.075);
        QCOMPARE(sold.multiplier, 1.0);
        QCOMPARE(sold.ltp, 100.075);
        QVERIFY(qAbs(sold.pnl - 4800.0) < 1e-6);
        QVERIFY(qAbs(sold.day_pnl.value() - 4800.0) < 1e-6);
        QVERIFY(qAbs(sold.pnl_pct - 16.0 / 116.075 * 100) < 1e-6);

        const BrokerPosition closed = positions.data->at(1);
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.symbol, "NIFTY 09DEC2025 PE 25900"); // expired: gone from the list
        QVERIFY(qAbs(closed.pnl + 2992.5) < 1e-6);
        QVERIFY(qAbs(closed.day_pnl.value() + 2992.5) < 1e-6);

        // 100 came in from earlier days, bought at 154.65; yesterday's close was 244.
        const BrokerPosition carried = positions.data->at(2);
        QCOMPARE(carried.avg_price, 154.65);
        QVERIFY(qAbs(carried.pnl - (40 * (250 - 154.65) + 60 * (248 - 154.65))) < 1e-6);
        QVERIFY(qAbs(carried.day_pnl.value() - (40 * (250 - 244.0) + 60 * (248 - 244.0))) < 1e-6);

        QCOMPARE(server.sent[0].query("dayOrNet"), "NetWise");
        QCOMPARE(server.sent[1].json().value("instruments").toArray().size(), 2); // the open ones

        // No prices: what was closed still counts, and nothing is made up.
        server.answer("/instruments/quotes", "", 500);
        positions = broker.get_positions(creds_);
        QVERIFY(positions.success);
        QCOMPARE(positions.data->at(0).ltp, 0.0);
        QCOMPARE(positions.data->at(0).pnl, 0.0);
        QVERIFY(!positions.data->at(0).day_pnl);
        QVERIFY(qAbs(positions.data->at(2).pnl - 40 * (250 - 154.65)) < 1e-6);

        // A question that failed is no empty account.
        server.answer("/portfolio/positions",
                      R"({"type":"error","code":"e-portfolio-0001","description":"Try later"})");
        positions = broker.get_positions(creds_);
        QVERIFY(!positions.success);
        QCOMPARE(positions.error, "Try later");
    }

    void a_commodity_counts_by_its_contract() {
        FakeBrokerServer server;
        list_instruments();
        // As IIFL's own documentation has it: a list, and numbers as numbers
        server.answer("/portfolio/positions", R"({"type":"success","result":[{"AccountID":"SYMP1",
            "TradingSymbol":"CRUDEOIL 19JAN2027","ExchangeSegment":"MCXFO","ExchangeInstrumentID":560977,
            "ProductType":"NRML","Marketlot":1,"Multiplier":1,"BuyAveragePrice":5400,"SellAveragePrice":0,
            "OpenBuyQuantity":2,"OpenSellQuantity":0,"Quantity":2,"SumOfTradedQuantityAndPriceBuy":10800,
            "SumOfTradedQuantityAndPriceSell":0,"statisticsLevel":"ParentLevel"}]})");
        server.answer("/instruments/quotes", iifl_quotes({iifl_message(51, 560977, {{"LastTradedPrice", 5412}})}));
        IIFLBroker broker;
        // Without its contract nobody knows what a point is worth.
        QCOMPARE(broker.get_positions(creds_).data->first().pnl, 0.0);
        QCOMPARE(broker.get_positions(creds_).data->first().multiplier, 0.0);
        server.answer("/search/instrumentsbyid", R"([{"type":"success","result":[{"ExchangeInstrumentID":560977,
            "QuantityMutliplier":1,"PriceNumerator":100,"PriceDenominator":1,"LotSize":1}]}])");
        const auto positions = broker.get_positions(creds_);
        QCOMPARE(positions.data->first().pnl, 2400.0);
        QCOMPARE(positions.data->first().multiplier, 100.0);
        QCOMPARE(positions.data->first().symbol, "CRUDEOIL19JAN27FUT");
        QVERIFY(!positions.data->first().day_pnl); // it does not say what the average is counted from
        broker.get_positions(creds_);
        QCOMPARE(std::count_if(server.sent.cbegin(), server.sent.cend(),
                               [](const SentRequest& r) { return r.url.endsWith("instrumentsbyid"); }),
                 3); // the last answer was kept
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/portfolio/holdings",
                      R"({"type":"success","code":"s-portfolio-0012","description":"Success holding",
          "result":{"ClientId":"SYMP1","RMSHoldingList":[{"Holdings":{
            "INE002A01018":{"ISIN":"INE002A01018","ExchangeNSEInstrumentId":2885,"ExchangeBSEInstrumentId":500325,
              "HoldingQuantity":12,"CollateralQuantity":2,"UsedQuantity":2,"IsCollateralHolding":true,"BuyAvgPrice":1000,
              "IsBuyAvgPriceProvided":true},
            "INE012A01025":{"ISIN":"INE012A01025","ExchangeNSEInstrumentId":22,"HoldingQuantity":5,"BuyAvgPrice":0,
              "IsBuyAvgPriceProvided":false},
            "INE999A01011":{"ISIN":"INE999A01011","ExchangeNSEInstrumentId":0,"ExchangeBSEInstrumentId":540203,
              "HoldingQuantity":"7","BuyAvgPrice":"10"},
            "INE000A01000":{"ISIN":"INE000A01000","ExchangeNSEInstrumentId":1,"HoldingQuantity":3,"UsedQuantity":3}}}],
          "CollateralHoldingList":[{"Holdings":{
            "INE002A01018":{"ISIN":"INE002A01018","ExchangeNSEInstrumentId":2885,"HoldingQuantity":12}}}]}})");
        server.answer("/instruments/quotes",
                      iifl_quotes({iifl_message(1, 2885, {{"LastTradedPrice", 1210}, {"Close", 1200}}),
                                   iifl_message(1, 22, {{"LastTradedPrice", 300}, {"Close", 290}})}));
        IIFLBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 4);
        QCOMPARE(holdings.data->at(0).quantity, 3.0); // all of them sold today
        const BrokerHolding reliance = holdings.data->at(1);
        QCOMPARE(reliance.symbol, "RELIANCE");
        QCOMPARE(reliance.exchange, "NSE");
        QCOMPARE(reliance.quantity, 12.0); // the pledged ones, once, and the 2 sold today, a position of -2
        QCOMPARE(reliance.ltp, 1210.0);
        QCOMPARE(reliance.prev_close, 1200.0);
        QCOMPARE(reliance.pnl, 2520.0);
        QCOMPARE(reliance.current_value, 14520.0);
        const BrokerHolding acc = holdings.data->at(2);
        QCOMPARE(acc.symbol, "ACC");
        QCOMPARE(acc.pnl, 0.0); // what was paid for it is not known
        QCOMPARE(acc.current_value, 1500.0);
        const BrokerHolding sfl = holdings.data->at(3);
        QCOMPARE(sfl.symbol, "SFL");
        QCOMPARE(sfl.exchange, "BSE");
        QCOMPARE(sfl.ltp, 0.0);
        QCOMPARE(sfl.invested_value, 70.0);

        server.answer("/user/balance", R"({"type":"success","code":"s-user-0002","description":"OK","result":{
            "BalanceList":{"limitHeader":"ALL|ALL|ALL","limitObject":{"RMSSubLimits":{"cashAvailable":100000,
            "collateral":"20000","marginUtilized":52955.278,"netMarginAvailable":67044.722,"MTM":0},
            "AccountID":"SYMP1"}}}})");
        auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 67044.722);
        QCOMPARE(funds.data->used_margin, 52955.278);
        QCOMPARE(funds.data->total_balance, 120000.0);
        QCOMPARE(funds.data->collateral, 20000.0);
        // As it was before, and a number that is none
        server.answer("/user/balance", R"({"type":"success","result":{"BalanceList":[{"limitHeader":"ALL|ALL|ALL",
            "limitObject":{"RMSSubLimits":{"netMarginAvailable":"5000","marginUtilized":"NaN"}}}]}})");
        funds = broker.get_funds(creds_);
        QCOMPARE(funds.data->available_balance, 5000.0);
        QCOMPARE(funds.data->used_margin, 0.0);
        server.answer("/user/balance", iifl_result_of("{}"));
        QVERIFY(!broker.get_funds(creds_).success);
    }

    void reads_quotes_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        // Seconds since 1980 on India's clock: 28 December 2026, 15:29:58
        const qint64 traded = iifl_ms(2026, 12, 28, 15, 29) / 1000 + 58 - 315'513'000;
        const QJsonObject touch{{"BidInfo", QJsonObject{{"Size", 65}, {"Price", 101.4}, {"TotalOrders", 2}}},
                                {"AskInfo", QJsonObject{{"Size", 130}, {"Price", 101.6}, {"TotalOrders", 3}}},
                                {"LastTradedPrice", 101.5},
                                {"TotalTradedQuantity", 14085685},
                                {"LastTradedTime", traded},
                                {"Open", 98.0},
                                {"High", 109.1},
                                {"Low", 90.7},
                                {"Close", 100.0}};
        const QJsonArray bids{QJsonObject{{"Size", 65}, {"Price", 101.4}, {"TotalOrders", 2}},
                              QJsonObject{{"Size", 0}, {"Price", 0}, {"TotalOrders", 0}}};
        const QByteArray answer = iifl_quotes(
            {iifl_message(2, 48222, touch, {{"Bids", bids}, {"Asks", QJsonArray{}}, {"OpenInterest", 65000}}),
             iifl_message(1, 26000, {{"LastTradedPrice", 25966.4}, {"Close", 26000}}),
             iifl_message(1, 22, {{"LastTradedPrice", 0}, {"Close", 290}})});
        server.answer("/instruments/quotes", answer);
        IIFLBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"NFO:NIFTY16DEC2525950CE", "NIFTY", "ACC", "NOSUCH"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->size(), 2); // one has not traded, one there is not
        const BrokerQuote option = quotes.data->at(0);
        QCOMPARE(option.symbol, "NFO:NIFTY16DEC2525950CE");
        QCOMPARE(option.exchange, "NFO");
        QCOMPARE(option.ltp, 101.5);
        QCOMPARE(option.close, 100.0);
        QCOMPARE(option.change, 1.5);
        QCOMPARE(option.change_pct, 1.5);
        QCOMPARE(option.volume, 14085685.0);
        QCOMPARE(option.bid, 101.4);
        QCOMPARE(option.ask_size, 130.0);
        QCOMPARE(option.oi, 65000);
        QCOMPARE(option.timestamp, iifl_ms(2026, 12, 28, 15, 29) + 58'000);
        QCOMPARE(quotes.data->at(1).symbol, "NIFTY");

        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent[0].url, "https://ttblaze.iifl.com/apibinarymarketdata/instruments/quotes");
        QCOMPARE(server.sent[0].headers.value("authorization"), "PRICES");
        const QJsonObject asked = server.sent[0].json();
        QCOMPARE(asked.value("xtsMessageCode").toInt(), 1502);
        QCOMPARE(asked.value("instruments").toArray().at(0).toObject(),
                 (QJsonObject{{"exchangeSegment", 2}, {"exchangeInstrumentID", 48222}}));
        QCOMPARE(server.sent[1].json().value("xtsMessageCode").toInt(), 1510); // open interest, of the contract
        QCOMPARE(server.sent[1].json().value("instruments").toArray().size(), 1);

        const auto depth = broker.get_market_depth(creds_, "NIFTY16DEC2525950CE", "NFO");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->bids.size(), 1);
        QCOMPARE(depth.data->bids.first().price, 101.4);
        QCOMPARE(depth.data->bids.first().orders, 2);
        QCOMPARE(depth.data->ltp, 101.5);

        QVERIFY(broker.get_quotes(creds_, {"NOSUCH"}).data->isEmpty()); // nothing to ask for
    }

    void renews_the_session_for_prices() {
        QStringList signed_with;
        ScriptedBrokerServer server([&signed_with](const SentRequest& r) -> ScriptedAnswer {
            if (r.url.endsWith("/auth/login"))
                return kIiflPriceLogin;
            signed_with << r.headers.value("authorization");
            if (signed_with.last() != "eyJPRICES")
                return R"({"type":"error","description":"Invalid Token"})";
            return iifl_quotes({iifl_message(1, 2885, {{"LastTradedPrice", 1210}})});
        });
        list_instruments();
        IIFLBroker broker;
        const auto quotes = broker.get_quotes(creds_, {"RELIANCE"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(quotes.data->first().ltp, 1210.0);
        QCOMPARE(broker.get_quotes(creds_, {"RELIANCE"}).data->size(), 1);
        QCOMPARE(signed_with, (QStringList{"PRICES", "eyJPRICES", "eyJPRICES"})); // and keeps the new one
        QCOMPARE(server.count("/auth/login"), 1);
    }

    void tells_a_refusal_from_a_session_that_is_over() {
        FakeBrokerServer server;
        list_instruments();
        IIFLBroker broker;
        const auto answer_to = [&](const QByteArray& body, int status) {
            server.answer("/user/balance", body, status);
            return broker.validate_session(creds_);
        };
        // Its own answer to a request without a session
        auto check =
            answer_to(R"({"type":"error","code":"e-token-0002","description":"Authorization not found"})", 400);
        QCOMPARE(check.status, SessionCheck::Status::Expired);
        check = answer_to(R"({"type":"error","code":"e-session-0002","description":"Invalid Token"})", 400);
        QCOMPARE(check.status, SessionCheck::Status::Expired);
        check = answer_to("", 401);
        QCOMPARE(check.status, SessionCheck::Status::Expired);
        for (int status : {400, 403, 500}) {
            check = answer_to(R"({"type":"error","code":"e-user-0004","description":"Data not available"})", status);
            QCOMPARE(check.status, SessionCheck::Status::Inconclusive);
            QCOMPARE(check.detail, "Data not available");
        }
        QCOMPARE(answer_to("<html>", 502).status, SessionCheck::Status::Inconclusive);
        QCOMPARE(answer_to("<html>", 200).status, SessionCheck::Status::Inconclusive);

        server.answer("/orders", R"({"type":"error","code":"e-orders-0001","description":"Invalid Quantity"})", 400);
        QCOMPARE(broker.place_order(creds_, order("RELIANCE", "NSE", OrderType::Limit, 1210)).error,
                 "Invalid Quantity");
    }

    void reads_history() {
        // The platform stamps a bar with its last second, on India's clock read as UTC; the one still
        // running with the time of its last trade.
        const auto stamp = [](int hour, int minute, int second) {
            return QString::number(
                QDateTime(QDate(2026, 12, 24), QTime(hour, minute, second), QTimeZone::UTC).toSecsSinceEpoch());
        };
        const QString half_hours = stamp(9, 44, 59) + "|100|105|99|104|1000|0|," + stamp(10, 14, 59) +
                                   "|104|106|103|105|500|0|," + stamp(10, 20, 3) + "|105|107|105|106|20|0|,";
        FakeBrokerServer server;
        list_instruments();
        const auto bars_answer = [&server](const QString& text) {
            const QJsonObject result{{"exchangeSegment", "NSECM"}, {"dataReponse", text}};
            server.answer("/instruments/ohlc", iifl_result_of(QJsonDocument(result).toJson()));
        };
        bars_answer(half_hours);
        IIFLBroker broker;
        auto bars = broker.get_history(creds_, "NSE:RELIANCE:2885", "30m", "2026-12-24", "2026-12-24");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(bars.data->size(), 3);
        QCOMPARE(bars.data->at(0).timestamp, iifl_ms(2026, 12, 24, 9, 15));
        QCOMPARE(bars.data->at(1).timestamp, iifl_ms(2026, 12, 24, 9, 45));
        QCOMPARE(bars.data->at(2).timestamp, iifl_ms(2026, 12, 24, 10, 15));
        QCOMPARE(bars.data->at(0).high, 105.0);
        QCOMPARE(bars.data->at(0).volume, 1000.0);
        const SentRequest asked = server.sent.last();
        QCOMPARE(asked.query("exchangeSegment"), "1");
        QCOMPARE(asked.query("exchangeInstrumentID"), "2885");
        QCOMPARE(asked.query("compressionValue"), "1800");
        QCOMPARE(asked.query("startTime"), "Dec 24 2026 000000");
        QCOMPARE(asked.query("endTime"), "Dec 24 2026 235959");
        QVERIFY(!asked.url.contains(' '));

        // A longer time is asked for in pieces; the two-hour bars it has only on paper come from hours.
        server.sent.clear();
        QVERIFY(broker.get_history(creds_, "RELIANCE", "120", "2026-10-01", "2026-12-24").success);
        QCOMPARE(server.sent.size(), 3);
        QCOMPARE(server.sent.first().query("compressionValue"), "3600");

        // 20 and 21 January 2025, and the open interest
        bars_answer("1737331200|1316|1316|1300.25|1305.45|14040244|0|,1737417600|1305|1310|1290|1295|100|7|");
        bars = broker.get_history(creds_, "RELIANCE", "D", "2025-01-20", "2025-01-21");
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->at(0).timestamp, iifl_ms(2025, 1, 20));
        QCOMPARE(bars.data->at(0).close, 1305.45);
        QCOMPARE(bars.data->at(1).oi, 7.0);
        bars = broker.get_history(creds_, "RELIANCE", "1w", "2025-01-21", "2025-01-21");
        QCOMPARE(server.sent.last().query("startTime"), "Jan 20 2025 000000"); // the week's first day
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(bars.data->first().volume, 14040344.0);

        QVERIFY(broker.get_history(creds_, "RELIANCE", "Q", "2025-01-20", "2025-01-21").error.contains("Q"));
        QVERIFY(broker.get_history(creds_, "NOSUCH", "D", "2025-01-20", "2025-01-21").error.contains("NOSUCH"));
        bars_answer({});
        QVERIFY(broker.get_history(creds_, "NIFTY", "5", "2025-01-18", "2025-01-19").data->isEmpty()); // a weekend
        server.answer("/instruments/ohlc", R"({"type":"error","code":"e-ohlc-0001","description":"Try later"})", 400);
        QCOMPARE(broker.get_history(creds_, "NIFTY", "5", "2025-01-20", "2025-01-21").error, "Try later");
    }

    void the_bar_of_today_comes_from_the_quote() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/instruments/ohlc",
                      iifl_result_of(R"({"dataReponse":"1737331200|1316|1316|1300.25|1305.45|10|0|"})"));
        const QDate today = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).date();
        const qint64 midnight = QDateTime(today, QTime(0, 0), ist_zone()).toSecsSinceEpoch();
        const auto quote_from = [&](qint64 seconds) {
            server.answer("/instruments/quotes",
                          iifl_quotes({iifl_message(1, 26000,
                                                    {{"LastTradedPrice", 25966},
                                                     {"Open", 25900},
                                                     {"High", 25999},
                                                     {"Low", 25880},
                                                     {"LastUpdateTime", seconds - 315'513'000}})}));
        };
        IIFLBroker broker;
        quote_from(midnight + 1);
        auto bars = broker.get_history(creds_, "NIFTY", "D", "2025-01-20", today.toString(Qt::ISODate));
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->last().timestamp, midnight * 1000);
        QCOMPARE(bars.data->last().open, 25900.0);
        QCOMPARE(bars.data->last().close, 25966.0);
        quote_from(midnight - 1); // yesterday's, before the opening or on a holiday
        bars = broker.get_history(creds_, "NIFTY", "D", "2025-01-20", today.toString(Qt::ISODate));
        QCOMPARE(bars.data->size(), 1);
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders/margindetails", R"({"type":"success","code":"s-calculatemargin-0001",
            "description":"calculate Margin Data","result":{"brokerageDeatils":{"IsValid":true,"MarginRequired":150000,
            "MarginAvailable":9816624.5775,"MarginShortfall":0,"ErrorMessage":""}}})");
        IIFLBroker broker;
        UnifiedOrder o = order("NIFTY26MAY26FUT", "NFO", OrderType::Limit, 24000);
        o.product_type = ProductType::Margin;
        const auto margin = broker.get_order_margins(creds_, o);
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 150000.0);
        QCOMPARE(margin.data->leverage, 24000.0 * 65 / 150000);
        QVERIFY(margin.data->error.isEmpty());
        const QJsonObject wanted{
            {"exchange", 2},         {"exchangeInstrumentId", 66071},
            {"productType", "NRML"}, {"orderType", "LIMIT"},
            {"orderSide", "BUY"},    {"quantity", 65},
            {"price", 24000},        {"stopPrice", 0},
            {"userID", "SYMP"},      {"orderSessionType", "NORMAL"},
        };
        QCOMPARE(server.sent.last().json().value("portfolio").toArray().at(0).toObject(), wanted);
        QCOMPARE(broker.get_basket_margins(creds_, {o, o}).data->initial_margin, 150000.0);
        QCOMPARE(server.sent.last().json().value("portfolio").toArray().size(), 2);

        server.answer("/orders/margindetails",
                      iifl_result_of(R"({"brokerageDeatils":{"IsValid":false,"MarginRequired":0,
            "ErrorMessage":"RMS: segment not enabled"}})"));
        QCOMPARE(broker.get_order_margins(creds_, o).error, "RMS: segment not enabled");
        QVERIFY(!broker.get_basket_margins(creds_, {}).success);
    }

    void places_trigger_orders() {
        const QByteArray older =
            R"({"AppOrderID":"18001262460000039277","ExchangeSegment":"NSECM","ExchangeInstrumentID":2885,
            "OrderSide":"SELL","OrderType":"Limit","ProductType":"CNC","OrderPrice":1290,"OrderQuantity":10,
            "OrderStopPrice":1300,"OrderStatus":"New","OrderUniqueIdentifier":""})";
        const QByteArray placed = QByteArray(older).replace("39277", "39278");
        QByteArray state = "New";
        bool taken = false;
        ScriptedBrokerServer server([&](const SentRequest& r) -> ScriptedAnswer {
            if (r.method == "GET")
                return iifl_result_of('[' + older +
                                      (taken ? ',' + QByteArray(placed).replace("New", state) : QByteArray()) + ']');
            taken = true;
            return R"({"type":"success","code":"s-gttOrderRequest-0001","description":"GTT order request send."})";
        });
        list_instruments();
        IIFLBroker broker;
        QVERIFY(broker.profile().trigger_orders);
        QVERIFY(!broker.profile().trigger_orders_oco);
        GttOrder stop;
        stop.symbol = "RELIANCE";
        stop.exchange = "NSE";
        stop.triggers = {{1300, 1290, 10, OrderSide::Sell, OrderType::Limit, ProductType::Delivery}};
        // It has one just like it already, and names the new one in the list only.
        auto answer = broker.gtt_place(creds_, stop);
        QVERIFY2(answer.success, qPrintable(answer.error));
        QCOMPARE(answer.gtt_id, "18001262460000039278");
        const QJsonObject sent = server.sent[1].json();
        QCOMPARE(server.sent[1].url, "https://ttblaze.iifl.com/1interactive/orders/gttorder");
        QCOMPARE(sent.value("exchangeInstrumentID").toInt(), 2885);
        QCOMPARE(sent.value("orderSide").toString(), "SELL");
        QCOMPARE(sent.value("orderType").toString(), "LIMIT");
        QCOMPARE(sent.value("stopPrice").toDouble(), 1300.0);
        QCOMPARE(sent.value("limitPrice").toDouble(), 1290.0);
        QCOMPARE(sent.value("orderQuantity").toInt(), 10);
        QCOMPARE(sent.value("clientID").toString(), "SYMP");
        QCOMPARE(server.sent[2].query("clientID"), "SYMP");

        taken = false;
        state = "Rejected\",\"CancelRejectReason\":\"RMS: no holdings";
        answer = broker.gtt_place(creds_, stop);
        QVERIFY(!answer.success);
        QCOMPARE(answer.error, "RMS: no holdings");

        // What it has no trigger orders for
        const qsizetype before = server.sent.size();
        stop.triggers.first().product = ProductType::Intraday;
        QVERIFY(broker.gtt_place(creds_, stop).error.contains("NRML"));
        stop.triggers.first().product = ProductType::Delivery;
        stop.type = GttOrderType::OCO;
        QVERIFY(!broker.gtt_place(creds_, stop).success);
        QCOMPARE(server.sent.size(), before);
    }

    void lists_changes_and_cancels_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        // As documented: the one order there is, without a frame around it
        server.answer("/orders/gttorderbook",
                      R"({"LoginID":"SYMP","ClientID":"SYMP","AppOrderID":"18001262460000039278",
            "ExchangeSegment":"NSECM","ExchangeInstrumentID":2885,"OrderSide":"BUY","OrderType":"Limit",
            "ProductType":"CNC","TimeInForce":"None","IsAMO":"false","OrderPrice":1300,"OrderQuantity":1,
            "OrderStopPrice":1290,"TradingSymbol":"RELIANCE","OrderStatus":"New","OrderAverageTradedPrice":"",
            "LeavesQuantity":1,"CumulativeQuantity":0,"OrderGeneratedDateTime":"03-09-2026 11.51.23.968",
            "LastUpdateDateTime":"03-09-2026 11.51.23.968","OrderExpiryDate":"03-09-2027 11.51.23.000"})");
        IIFLBroker broker;
        const auto orders = broker.gtt_list(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));
        QCOMPARE(orders.data->size(), 1);
        const GttOrder order = orders.data->first();
        QCOMPARE(order.gtt_id, "18001262460000039278");
        QCOMPARE(order.symbol, "RELIANCE");
        QCOMPARE(order.exchange, "NSE");
        QCOMPARE(order.status, "active");
        QCOMPARE(order.created_at, "2026-09-03T11:51:23+05:30");
        QCOMPARE(order.triggers.first().trigger_price, 1290.0);
        QCOMPARE(order.triggers.first().limit_price, 1300.0);
        QCOMPARE(order.triggers.first().product, ProductType::Delivery);

        GttOrder updated = order;
        updated.triggers.first().trigger_price = 1340;
        updated.triggers.first().limit_price = 1350;
        server.answer("/orders/gttorder", R"({"type":"success","code":"s-modifygttOrder-0001",
            "description":"Modify GTT order request send."})");
        server.answer("/orders/gttorderbook", iifl_result_of(R"([{"AppOrderID":"18001262460000039278",
            "ExchangeSegment":"NSECM","ExchangeInstrumentID":2885,"OrderSide":"BUY","OrderStatus":"Filled"}])"));
        QCOMPARE(broker.gtt_get(creds_, order.gtt_id).data->status, "triggered");
        const auto changed = broker.gtt_modify(creds_, order.gtt_id, updated);
        QVERIFY2(changed.success, qPrintable(changed.error));
        const QJsonObject wanted{
            {"clientID", "SYMP"},           {"orderSide", "BUY"},
            {"orderSessionType", "GTT"},    {"exchangeInstrumentID", 2885},
            {"exchangeSegment", "NSECM"},   {"appOrderID", "18001262460000039278"},
            {"modifiedLimitPrice", 1350},   {"modifiedStopPrice", 1340},
            {"modifiedOrderQuantity", 1},   {"orderCategoryType", "NORMAL"},
            {"modifiedOrderType", "Limit"}, {"modifiedProductType", "CNC"},
        };
        QCOMPARE(server.sent.last().method, "PUT");
        QCOMPARE(server.sent.last().json(), wanted);
        updated.triggers.first().side = OrderSide::Sell;
        QVERIFY(!broker.gtt_modify(creds_, order.gtt_id, updated).success);

        QVERIFY(broker.gtt_cancel(creds_, order.gtt_id).success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QCOMPARE(server.sent.last().query("appOrderID"), "18001262460000039278");
        QCOMPARE(server.sent.last().query("exchangeSegment"), "NSECM");
        QCOMPARE(server.sent.last().query("exchangeInstrumentID"), "2885");
        QVERIFY(broker.gtt_cancel(creds_, "1").error.contains("no trigger order 1"));
    }
};

QTEST_GUILESS_MAIN(TstBrokerIifl)
#include "tst_broker_iifl.moc"

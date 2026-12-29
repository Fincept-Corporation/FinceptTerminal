// The MetaTrader 5 adapter against answers from TickerAll's API description (tickerall.com/docs).
// What it shares with MetaTrader 4 is covered by tst_broker_metaapi.cpp.

#include "BrokerScript.h"
#include "trading/brokers/tickerall/TickerAllBroker.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::trading;

namespace {

QString utc(const QDateTime& time) {
    return time.toUTC().toString(Qt::ISODateWithMs);
}

BrokerCredentials account() {
    static int number = 0;
    BrokerCredentials creds;
    creds.broker_id = "metatrader5";
    creds.api_key = "cf_test_KEY";
    creds.access_token = "acc_" + QString::number(++number) + 'x';
    creds.user_id = "12345678";
    return creds;
}

QJsonObject position(qint64 ticket, const char* side, double lots, double open, double price, double profit,
                     const QDateTime& opened, const QString& symbol = "EURUSD") {
    return {{"ticket", ticket}, {"symbol", symbol}, {"side", side},           {"volume", lots},   {"entryPrice", open},
            {"stopLoss", 0},    {"takeProfit", 0},  {"currentPrice", price},  {"profit", profit}, {"swap", 0},
            {"commission", 0},  {"comment", ""},    {"openTime", utc(opened)}};
}

// What GET /v1/accounts/{id} answers.
QByteArray online(const QJsonArray& positions = {}, const QJsonArray& orders = {}, const char* currency = "USD") {
    return QJsonDocument(QJsonObject{{"isDemo", true},
                                     {"status", "online"},
                                     {"account", QJsonObject{{"balance", 9871.42},
                                                             {"currency", currency},
                                                             {"equity", 9863.1},
                                                             {"margin", 142.5},
                                                             {"freeMargin", 9720.6}}},
                                     {"positions", positions},
                                     {"orders", orders},
                                     {"ordersTruncated", false}})
        .toJson();
}

UnifiedOrder ticket(OrderType type, double lots, double price = 0, double stop = 0) {
    UnifiedOrder order;
    order.symbol = "EURUSD";
    order.exchange = "FOREX";
    order.order_type = type;
    order.quantity = lots;
    order.price = price;
    order.stop_price = stop;
    order.validity = "GTC";
    order.product_type = ProductType::Margin;
    order.client_order_id = "fin7f3a9c1e4b2d9081a";
    return order;
}

} // namespace

class TstBrokerTickerAll : public QObject {
    Q_OBJECT

    TickerAllBroker broker_;

    static void script_account(BrokerScript& mt, const BrokerCredentials& creds) {
        const QString own = "/v1/accounts/" + creds.access_token;
        mt.on("GET " + own, online());
        mt.on("GET " + own + "/symbols", R"({"symbols":["EURUSD","GBPUSDm","PETR4"],"watched":[]})");
        mt.on("GET " + own + "/symbols/", R"({"error":{"code":"SYMBOL_NOT_FOUND","message":"No such symbol"}})", 404);
        mt.on("GET " + own + "/symbols/EURUSD/spec", R"({"spec":{"name":"EURUSD","volumeMin":0.01,"volumeMax":200,
            "volumeStep":0.01,"specSource":"broker","tickSize":0.00001,"contractSize":100000,"baseCurrency":"EUR",
            "profitCurrency":"USD","allowedTimeTypes":["GTC","DAY","GTD"]}})");
        mt.on("GET " + own + "/symbols/GER40/spec",
              R"({"spec":{"name":"GER40","tickSize":0.1,"point":0.1,"contractSize":1,
            "tickValue":0.1,"tickValueAccount":0.117,"baseCurrency":"EUR","profitCurrency":"EUR"}})");
        mt.on("GET " + own + "/deals-history", R"({"deals":[],"hasMore":false})");
        mt.on("GET " + own + "/orders-history", R"({"orders":[],"hasMore":false})");
        mt.on("GET " + own + "/candles", R"({"candles":[]})");
    }

    // The one trade request that `order` leads to.
    SentRequest sent_for(const UnifiedOrder& order) {
        const auto creds = account();
        BrokerScript mt;
        script_account(mt, creds);
        mt.on("POST /orders", R"({"ticket":4072808150,"status":"open"})", 201);
        const auto placed = broker_.place_order(creds, order);
        const auto posted = mt.made("POST /orders");
        if (!placed.success || placed.order_id != "4072808150" || posted.size() != 1)
            return {{}, {}, QJsonDocument(QJsonObject{{"refused", placed.error}}).toJson(), {}};
        return posted.first();
    }

  private slots:
    // ── Orders ──

    void a_market_order() {
        const SentRequest sent = sent_for(ticket(OrderType::Market, 0.1));
        QCOMPARE(sent.json(), (QJsonObject{{"type", "market"},
                                           {"symbol", "EURUSD"},
                                           {"side", "BUY"},
                                           {"volume", 0.1},
                                           {"comment", "fin7f3a9c1e4b2d9081a"}})); // a lifetime would be refused
        QCOMPARE(sent.headers.value("Idempotency-Key"), "fin7f3a9c1e4b2d9081a");
        QCOMPARE(sent.headers.value("Authorization"), "Bearer cf_test_KEY");
    }

    void orders_that_wait() {
        auto order = ticket(OrderType::StopLoss, 0.1, 0, 1.2000001);
        order.side = OrderSide::Sell;
        QJsonObject form = sent_for(order).json();
        QCOMPARE(form.value("type").toString(), "stop");
        QCOMPARE(form.value("price").toDouble(), 1.2); // the trigger used to be left out
        QCOMPARE(form.value("timeType").toString(), "GTC");
        QVERIFY(!form.contains("stopLoss"));
        order = ticket(OrderType::Limit, 0.1, 1.05);
        order.validity = "";
        order.stop_loss = 1.04;
        order.take_profit = 1.08;
        form = sent_for(order).json();
        QCOMPARE(form.value("type").toString(), "limit");
        QCOMPARE(form.value("timeType").toString(), "DAY");
        QCOMPARE(form.value("stopLoss").toDouble(), 1.04);
        QCOMPARE(form.value("takeProfit").toDouble(), 1.08);
        QVERIFY(sent_for(ticket(OrderType::StopLossLimit, 0.1, 1, 1))
                    .json()
                    .value("refused")
                    .toString()
                    .contains("stop-limit"));
        order = ticket(OrderType::Market, 0.1);
        order.symbol = "GBPUSD";
        QCOMPARE(sent_for(order).json().value("refused").toString(),
                 "Your broker does not have GBPUSD. Similar names there: GBPUSDm.");
    }

    void a_refusal_in_the_brokers_words() {
        const auto told = [this](const QByteArray& body, int status) {
            const auto creds = account();
            BrokerScript mt;
            script_account(mt, creds);
            mt.on("POST /orders", body, status);
            const QString error = broker_.place_order(creds, ticket(OrderType::Market, 0.1)).error;
            return mt.made("POST /orders").size() == 1 ? error : "sent again";
        };
        QCOMPARE(told(R"({"error":{"code":"NO_MONEY","message":"Not enough money"}})", 422), "Not enough money");
        QCOMPARE(told(R"({"error":{"code":"EDGE_UNREACHABLE","message":"Reconnecting","outcome":"not_sent"}})", 503),
                 "Reconnecting");
        QVERIFY(told(R"({"error":{"code":"UNAUTHORIZED","message":"no"}})", 401).startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(
            told(R"({"error":{"code":"BROKER_ACCOUNT_NOT_HOT","message":"no"}})", 409).startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(told(R"({"error":{"code":"RATE_LIMITED","message":"Too many requests"}})", 429), "Too many requests");
    }

    void an_order_without_an_answer_is_looked_for() {
        const QList<QPair<QByteArray, int>> answers{
            {"", 0},
            {"", 502},
            {R"({"error":{"code":"TRADE_UNCONFIRMED","message":"No answer","outcome":"unknown"}})", 409}};
        for (const auto& [body, status] : answers) {
            for (const char* list : {"positions", "orders", ""}) {
                const auto creds = account();
                BrokerScript mt;
                script_account(mt, creds);
                mt.on("POST /orders", body, status);
                const QJsonArray other{QJsonObject{{"ticket", 5}, {"comment", "other"}}};
                const QJsonArray ours{QJsonObject{{"ticket", 77}, {"comment", "fin7f3a9c1e4b2d9081a"}}};
                const QString where = list;
                mt.change("GET /v1/accounts/" + creds.access_token,
                          online(where == "positions" ? ours : other, where == "orders" ? ours : other));
                const auto placed = broker_.place_order(creds, ticket(OrderType::Market, 0.1));
                QCOMPARE(placed.success, !where.isEmpty());
                if (placed.success)
                    QCOMPARE(placed.order_id, "77");
                else
                    QVERIFY(placed.error.contains("outcome unknown"));
                QCOMPARE(mt.made("POST /orders").size(), 1); // the same key would not stop a second order
            }
        }
    }

    void changing_and_cancelling() {
        const auto creds = account();
        BrokerScript mt;
        script_account(mt, creds);
        mt.on("PATCH /orders/4072809988", R"({"ticket":4072809988,"price":66000})");
        mt.on("DELETE /orders/4072809988", R"({"ticket":4072809988,"cancelled":true})");
        mt.on("POST /orders/cancel-all", R"({"results":[{"ticket":1,"status":"ok","cancelled":true},
            {"ticket":2,"status":"failed","code":"TRADE_UNCONFIRMED","reason":"No answer","outcome":"unknown"}]})");
        OrderChange change;
        change.now.order_id = "4072809988";
        change.now.symbol = "EURUSD";
        change.now.order_type = order_type_str(OrderType::StopLoss);
        change.now.quantity = 0.1;
        change.type = OrderType::StopLoss;
        change.quantity = 0.1;
        change.stop_price = 1.0450049;
        const auto changed = broker_.change_order(creds, change);
        QCOMPARE(changed.order_id, "4072809988");
        QCOMPARE(mt.made("PATCH ").last().json(), (QJsonObject{{"price", 1.045}})); // the levels it carries stay
        change.quantity = 0.3;                                                      // which used to be ignored
        QVERIFY(broker_.change_order(creds, change).error.contains("size"));

        QVERIFY(broker_.cancel_order(creds, "4072809988").success);
        QVERIFY(mt.made("DELETE ").last().body.isEmpty());
        const auto all = broker_.cancel_all_orders(creds);
        QCOMPARE(mt.made("POST /orders/cancel-all").last().body, QByteArray("{}"));
        QCOMPARE(all.data->total_attempted, 2);
        QCOMPARE(all.data->canceled_order_ids, QStringList{"1"});
        QCOMPARE(all.data->failed.first().second, "No answer");
        QSet<QString> keys;
        for (const SentRequest& s : mt.sent) {
            if (s.method != "GET")
                keys.insert(s.headers.value("Idempotency-Key"));
        }
        QCOMPARE(keys.size(), 3);
        QVERIFY(!keys.contains(""));
    }

    void closing() {
        const auto creds = account();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        BrokerScript mt;
        script_account(mt, creds);
        mt.change("GET /v1/accounts/" + creds.access_token,
                  online({position(4072808150, "BUY", 0.5, 1.1, 1.2, 5, now)}));
        mt.on("DELETE /positions/4072808150", R"({"ticket":4072808150,"closed":true})");
        const BrokerPosition held = broker_.get_positions(creds).data->first();
        QVERIFY(broker_.close(creds, held).success);
        QVERIFY(mt.made("DELETE ").last().body.isEmpty()); // all of it
        BrokerPosition part = held;
        part.quantity = 0.2;
        QVERIFY(broker_.close(creds, part).success);
        QCOMPARE(mt.made("DELETE ").last().json(), (QJsonObject{{"volume", 0.2}}));
        mt.change("DELETE /positions/4072808150", R"({"error":{"code":"MARKET_CLOSED","message":"Market closed"}})",
                  422);
        QCOMPARE(broker_.close(creds, held).error, "Market closed");
    }

    void an_account_with_one_position_a_symbol() {
        const auto creds = account();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        auto order = ticket(OrderType::Market, 0.2);
        order.side = OrderSide::Sell;
        BrokerScript mt;
        script_account(mt, creds);
        mt.on("POST /orders", R"({"ticket":2,"status":"open"})", 201);
        mt.change("GET /v1/accounts/" + creds.access_token, online({position(1, "BUY", 0.3, 1.1, 1.2, 5, now)}));
        QVERIFY(broker_.place_order(creds, order).note.isEmpty()); // it was reduced
        mt.change("GET /v1/accounts/" + creds.access_token,
                  online({position(1, "BUY", 0.3, 1.1, 1.2, 5, now), position(2, "SELL", 0.2, 1.1, 1.2, 5, now)}));
        QVERIFY(broker_.place_order(creds, order).note.contains("both stay open"));
    }

    void the_stop_and_target_of_a_position() {
        const auto creds = account();
        BrokerScript mt;
        script_account(mt, creds);
        mt.change("GET /v1/accounts/" + creds.access_token,
                  online({position(9, "SELL", 0.5, 1.1, 1.2, 5, QDateTime::currentDateTimeUtc())}));
        mt.on("PATCH /positions/9", R"({"ticket":9})");
        GttOrder order;
        order.symbol = "EURUSD";
        order.triggers = {GttTrigger{1.3, 0, 0.5, OrderSide::Buy, OrderType::Market, ProductType::Margin},
                          GttTrigger{1.0, 0, 0.5, OrderSide::Buy, OrderType::Market, ProductType::Margin}};
        QCOMPARE(broker_.gtt_place(creds, order).gtt_id, "#9");
        QCOMPARE(mt.made("PATCH ").last().json(), (QJsonObject{{"stopLoss", 1.3}, {"takeProfit", 1.0}}));
        QVERIFY(broker_.gtt_cancel(creds, "#9").success);
        QCOMPARE(mt.made("PATCH ").last().json(), (QJsonObject{{"stopLoss", 0}, {"takeProfit", 0}}));
        mt.change("PATCH /positions/9", R"({"error":{"code":"INVALID_STOPS","message":"Too close"}})", 422);
        QCOMPARE(broker_.gtt_place(creds, order).error, "Too close");
    }

    // ── What is held ──

    void one_answer_for_the_whole_account() {
        const auto creds = account();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QDateTime began = now.addSecs(-3600);
        QJsonObject no_price = position(3, "BUY", 100, 30, 0, 0, now, "PETR4");
        no_price["currentPrice"] = QJsonValue::Null;
        no_price["profit"] = QJsonValue::Null;
        QJsonObject old = position(1, "BUY", 0.5, 1.10, 1.12, 1000, now.addDays(-9));
        old["swap"] = -7;
        BrokerScript mt;
        script_account(mt, creds);
        mt.change("GET /v1/accounts/" + creds.access_token,
                  online({old, position(2, "SELL", 0.1, 1.13, 1.12, 100, now), no_price,
                          position(4, "BUY", 2, 24000, 24010, 23.4, now, "GER40")}));
        mt.on("GET /candles?symbol=EURUSD&timeframe=D1",
              QJsonDocument(
                  QJsonObject{
                      {"candles",
                       QJsonArray{QJsonObject{{"timestamp", began.addDays(-1).toSecsSinceEpoch()}, {"close", 1.11}},
                                  QJsonObject{{"timestamp", began.toSecsSinceEpoch()}, {"close", 1.12}}}}})
                  .toJson());
        mt.change("GET /v1/accounts/" + creds.access_token + "/deals-history",
                  QByteArray(R"({"hasMore":false,"deals":[
            {"ticket":"d2","positionId":"1","symbol":"EURUSD","side":"SELL","entry":"OUT","volume":0.2,"price":1.12,"profit":400,"swap":-2,"commission":-1,"time":"NOW"},
            {"ticket":"d1","positionId":"2","symbol":"EURUSD","side":"SELL","entry":"IN","volume":0.1,"price":1.13,"time":"NOW"},
            {"ticket":"d0","positionId":"0","symbol":"EURUSD","side":"SELL","entry":"OUT","volume":0.1,"price":1.13,"profit":-900,"time":"BEFORE"}]})")
                      .replace("NOW", utc(now).toUtf8())
                      .replace("BEFORE", utc(began.addSecs(-5)).toUtf8()));

        const auto book = broker_.get_positions(creds);
        QVERIFY2(book.success, qPrintable(book.error));
        QCOMPARE(book.data->size(), 4);
        QCOMPARE(book.data->at(3).multiplier, 1.17); // an index in euros, an account in dollars
        const BrokerPosition& euro = book.data->at(0);
        QCOMPARE(euro.multiplier, 100000.0);
        QCOMPARE(euro.instrument_token, "1");
        QCOMPARE(euro.product_type, "#1");
        QCOMPARE(euro.quantity, 0.5);
        QCOMPARE(euro.pnl, 993.0);
        QVERIFY(std::abs(*euro.day_pnl - (500 + 397)) < 1e-6);
        QCOMPARE(book.data->at(1).quantity, -0.1);
        QCOMPARE(book.data->at(1).side, "short");
        QCOMPARE(*book.data->at(1).day_pnl, 100.0);
        QCOMPARE(book.data->at(2).symbol, "PETR4");
        QCOMPARE(book.data->at(2).ltp, 0.0);
        const auto funds = broker_.get_funds(creds);
        QCOMPARE(funds.data->total_balance, 9863.1);
        QCOMPARE(funds.data->available_balance, 9720.6);
        QCOMPARE(funds.data->used_margin, 142.5);
        QCOMPARE(funds.data->raw_data.value("currency").toString(), "USD");
        const auto fills = broker_.get_fills(creds);
        QCOMPARE(fills.data->size(), 2);
        QCOMPARE(fills.data->at(0).order_id, ""); // which order closed it is not said
        QCOMPARE(fills.data->at(1).order_id, "2");
        QCOMPARE(fills.data->at(1).side, OrderSide::Sell);
        int whole = 0;
        for (const SentRequest& s : mt.sent)
            whole += s.url.endsWith(creds.access_token);
        QCOMPARE(whole, 1);
    }

    void cents() {
        const auto creds = account();
        BrokerScript mt;
        script_account(mt, creds);
        mt.change("GET /v1/accounts/" + creds.access_token,
                  online({position(1, "BUY", 0.5, 1.1, 1.2, 250, QDateTime::currentDateTimeUtc())}, {}, "USC"));
        QVERIFY(std::abs(broker_.get_funds(creds).data->total_balance - 98.631) < 1e-9);
        QCOMPARE(broker_.get_funds(creds).data->raw_data.value("currency").toString(), "USD");
        QCOMPARE(broker_.get_positions(creds).data->first().pnl, 2.5);
    }

    void an_account_that_is_not_there() {
        const auto creds = account();
        const QString own = "GET /v1/accounts/" + creds.access_token;
        {
            BrokerScript mt; // the first answer after connecting may come without the figures
            mt.on(own, R"({"status":"offline","hot":true})");
            mt.on(own, online());
            QVERIFY(broker_.get_funds(creds).success);
        }
        BrokerScript mt;
        const auto cold = account();
        mt.on("GET /v1/accounts/" + cold.access_token, R"({"status":"offline","hot":false})");
        QVERIFY(broker_.get_funds(cold).error.startsWith("[TOKEN_EXPIRED]"));
        QVERIFY(broker_.get_positions(cold).error.startsWith("[TOKEN_EXPIRED]")); // not "nothing held"
        QCOMPARE(broker_.validate_session(cold).status, SessionCheck::Status::Expired);
        const auto away = account();
        mt.on("GET /v1/accounts/" + away.access_token, "", 503);
        QVERIFY(!broker_.get_orders(away).success);
        QCOMPARE(broker_.validate_session(away).status, SessionCheck::Status::Inconclusive);
    }

    void the_order_book() {
        const auto creds = account();
        const QByteArray now = utc(QDateTime::currentDateTimeUtc()).toUtf8();
        BrokerScript mt;
        script_account(mt, creds);
        const auto open = QJsonDocument::fromJson(R"([
            {"ticket":"4072809988","symbol":"EURUSD","type":"BUY_LIMIT","side":"BUY","orderType":"LIMIT","volume":0.1,"price":1.05,
             "limitPrice":null,"stopLoss":1.04,"setTime":"2026-08-14T09:12:44.000Z"},
            {"ticket":"2","symbol":"EURUSD","type":"SELL_STOP","side":"SELL","orderType":"STOP","volume":0.2,"price":1.02,"limitPrice":null},
            {"ticket":"3","symbol":"EURUSD","type":"BUY_STOP_LIMIT","side":"BUY","orderType":"STOP_LIMIT","volume":0.2,"price":1.2,"limitPrice":1.19}])");
        mt.change("GET /v1/accounts/" + creds.access_token, online({}, open.array()));
        const QString history = "GET /v1/accounts/" + creds.access_token + "/orders-history";
        mt.change(history, QByteArray(R"({"hasMore":true,"nextCursor":"a+b=","orders":[
            {"orderTicket":"5","positionId":"5","symbol":"EURUSD","side":"BUY","volume":0.1,"price":1.1,"state":"FILLED","dealCount":1,"time":"NOW"}]})")
                               .replace("NOW", now));
        mt.on(history, QByteArray(R"({"hasMore":false,"nextCursor":null,"orders":[
            {"orderTicket":"6","positionId":"0","symbol":"EURUSD","side":"SELL","volume":0.1,"price":1.3,"state":"EXPIRED","dealCount":0,"time":"NOW"},
            {"orderTicket":"7","positionId":"0","symbol":"EURUSD","side":"SELL","volume":0.1,"price":1.3,"state":"CANCELED","dealCount":0,"time":"2026-05-01T00:00:00.000Z"}]})")
                           .replace("NOW", now));
        const auto book = broker_.get_orders(creds);
        QVERIFY2(book.success, qPrintable(book.error));
        const auto& o = *book.data;
        QCOMPARE(o.size(), 5);
        QCOMPARE(o[0].order_id, "4072809988");
        QCOMPARE(o[0].status, "open");
        QCOMPARE(o[0].price, 1.05);
        QCOMPARE(o[0].side, "buy");
        QCOMPARE(o[0].exchange, "FOREX");
        QCOMPARE(o[0].order_type, order_type_str(OrderType::Limit));
        QCOMPARE(o[1].status, "trigger_pending");
        QCOMPARE(o[1].stop_price, 1.02);
        QCOMPARE(o[1].price, 0.0);
        QCOMPARE(o[2].order_type, order_type_str(OrderType::StopLossLimit));
        QCOMPARE(o[2].trigger_price, 1.2);
        QCOMPARE(o[2].price, 1.19);
        QCOMPARE(o[3].status, "filled");
        QCOMPARE(o[3].avg_price, 1.1);
        QCOMPARE(o[3].filled_qty, 0.1);
        QCOMPARE(o[3].product_type, "#5");
        QCOMPARE(o[4].status, "expired");
        QCOMPARE(o[4].filled_qty, 0.0);
        QCOMPARE(mt.made("GET /orders-history").last().query("cursor"), "a+b=");
    }

    // ── Prices ──

    void quotes() {
        const auto creds = account();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QDateTime began = now.addSecs(-3600);
        const QString asked = "GET /v1/accounts/" + creds.access_token + "/quotes?symbols=";
        BrokerScript mt;
        script_account(mt, creds);
        mt.change("GET /v1/accounts/" + creds.access_token, online({}, {}, "BRL"));
        mt.on(asked,
              R"({"quotes":[{"symbol":"EURUSD","bid":1.07241,"ask":1.07249},{"symbol":"PETR4","bid":null,"ask":null}],
            "unknown":["NOPE"]})");
        const auto days = [&began](double before, double close) {
            return QJsonDocument(QJsonObject{{"candles", QJsonArray{QJsonObject{{"timestamp",
                                                                                 began.addDays(-1).toSecsSinceEpoch()},
                                                                                {"close", before}},
                                                                    QJsonObject{{"timestamp", began.toSecsSinceEpoch()},
                                                                                {"open", before},
                                                                                {"high", close},
                                                                                {"low", before},
                                                                                {"close", close}}}}})
                .toJson();
        };
        mt.on("GET /candles?symbol=EURUSD&timeframe=D1", days(1.07, 1.0720));
        mt.on("GET /candles?symbol=PETR4&timeframe=D1", days(30, 33));
        const auto got = broker_.get_quotes(creds, {"EURUSD=X", "PETR4.SA", "NOPE", "EURUSD"});
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(mt.made("GET /quotes").size(), 1);
        QCOMPARE(mt.made("GET /quotes").first().query("symbols"), "EURUSD,PETR4,NOPE");
        QCOMPARE(got.data->size(), 3);
        const BrokerQuote& euro = got.data->at(0);
        QCOMPARE(euro.symbol, "EURUSD=X");
        QCOMPARE(euro.ltp, 1.07241);
        QCOMPARE(euro.ask, 1.07249);
        QCOMPARE(euro.close, 1.07);
        QCOMPARE(euro.high, 1.07241);
        QVERIFY(std::abs(euro.timestamp - now.toMSecsSinceEpoch()) < 5'000); // milliseconds
        const BrokerQuote& share = got.data->at(1);                          // closed: the last session
        QCOMPARE(share.symbol, "PETR4.SA");
        QCOMPARE(share.exchange, "B3");
        QCOMPARE(share.ltp, 33.0);
        QCOMPARE(share.bid, 0.0);
        QVERIFY(std::abs(share.change_pct - 10) < 1e-9);
        mt.change(asked, "", 503);
        QVERIFY(!broker_.get_quotes(creds, {"EURUSD"}).success); // it used to be an empty list
    }

    void history() {
        const auto creds = account();
        BrokerScript mt;
        script_account(mt, creds);
        mt.on("GET /candles?symbol=EURUSD&timeframe=W1", R"({"candles":[
            {"timestamp":1747699200,"open":1,"high":3,"low":0.5,"close":2,"tickVolume":7},{"timestamp":1747094400,"open":1,"high":3,"low":0.5,"close":1.5}],"coverage":"complete"})");
        const auto got = broker_.get_history(creds, "EURUSD", "W", "2025-05-01", "2025-05-25");
        QCOMPARE(got.data->size(), 2);
        QCOMPARE(got.data->at(0).timestamp, 1747094400000LL);
        QCOMPARE(got.data->at(1).volume, 7.0);
        QCOMPARE(mt.made("GET /candles").last().query("from"), "2025-05-01T00:00:00.000Z");
        QCOMPARE(mt.made("GET /candles").last().query("to"), "2025-05-25T23:59:59.000Z");
        for (const char* other : {"3", "2h", "8h"})
            QVERIFY(broker_.get_history(creds, "EURUSD", other, "2025-05-01", "2025-05-25").error.contains("no bars"));
        mt.change("GET /candles?symbol=EURUSD&timeframe=W1",
                  R"({"error":"invalid_range","message":"from must be before to"})", 400);
        QCOMPARE(broker_.get_history(creds, "EURUSD", "1w", "2025-05-01", "2025-05-25").error,
                 "from must be before to");
    }

    // ── Signing in ──

    void signing_in() {
        const QString form =
            R"({"login":"12345678","password":"pw","server":"Exness-MT5Trial14","account_type":"live"})";
        {
            BrokerScript mt;
            mt.on("POST /v1/sessions", "", 0); // still connecting
            mt.on("POST /v1/sessions", R"({"accountId":"acc_new1","isDemo":true,"status":"connected"})");
            mt.on("GET /v1/accounts/acc_new1", online());
            const auto got = broker_.exchange_token(" cf_test_KEY ", {}, form);
            QVERIFY2(got.success, qPrintable(got.error));
            QCOMPARE(got.access_token, "acc_new1");
            QCOMPARE(
                mt.made("POST ").last().json(),
                (QJsonObject{
                    {"broker", "mt5"}, {"server", "Exness-MT5Trial14"}, {"account", 12345678}, {"password", "pw"}}));
            BrokerCredentials creds;
            creds.additional_data = got.additional_data;
            QVERIFY(broker_.is_paper_environment(creds)); // the server's word, not the form's
            QVERIFY(!got.additional_data.contains("pw"));
        }
        BrokerScript mt;
        mt.on("POST /v1/sessions",
              R"({"error":{"code":"BROKER_AUTH_FAILED","message":"The broker rejected the login"}})", 401);
        QCOMPARE(broker_.exchange_token("cf_test_KEY", {}, form).error, "The broker rejected the login");
        QCOMPARE(mt.sent.size(), 1); // a refusal is not tried again
        QVERIFY(broker_.exchange_token("", {}, form).error.contains("API key"));
        QVERIFY(
            broker_.exchange_token("K", {}, R"({"login":"abc","password":"p","server":"s"})").error.contains("number"));
        QCOMPARE(mt.sent.size(), 1);
    }

    void what_the_ticket_may_offer() {
        const BrokerProfile profile = broker_.profile();
        QCOMPARE(profile.validities, (QStringList{"GTC", "DAY"}));
        QVERIFY(!profile.after_market_orders);
        QVERIFY(profile.supports_bracket_sl_tp);
        QVERIFY(profile.trigger_orders && profile.trigger_orders_oco && profile.trigger_orders_intraday);
        QCOMPARE(broker_.product_from_wire("#4072808150"), profile.product_types.first().value);
        QCOMPARE(broker_.product_from_wire(""), profile.product_types.first().value);
    }
};

QTEST_GUILESS_MAIN(TstBrokerTickerAll)
#include "tst_broker_tickerall.moc"

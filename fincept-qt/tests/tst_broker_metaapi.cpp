// The MetaTrader 4 adapter, and what it shares with MetaTrader 5 (MetaTraderBroker.h), against
// answers from MetaApi's documentation (metaapi.cloud/docs).

#include "BrokerScript.h"
#include "trading/brokers/metaapi/MetaApiBroker.h"
#include "trading/brokers/metaapi/MetaApiRateLimiter.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::trading;

namespace {

const char* const kDone = R"({"numericCode":10009,"stringCode":"TRADE_RETCODE_DONE","message":"Request completed",
    "orderId":"47137555"})";
const char* const kInfo =
    R"({"broker":"True ECN Trading Ltd","currency":"USD","server":"ICMarketsSC-Demo","balance":7319.9,
    "equity":7306.65,"margin":184.1,"freeMargin":7120.22,"leverage":100,"type":"ACCOUNT_TRADE_MODE_DEMO"})";
const char* const kEuro = R"({"symbol":"EURUSD","tickSize":0.00001,"minVolume":0.01,"maxVolume":100,"volumeStep":0.01,
    "contractSize":100000,"baseCurrency":"EUR","profitCurrency":"USD","allowedExpirationModes":["SYMBOL_EXPIRATION_GTC","SYMBOL_EXPIRATION_SPECIFIED"]})";

// An account of its own for every test: the adapter remembers what it has read.
BrokerCredentials account(const QString& region = "new-york-server") {
    static int number = 0;
    BrokerCredentials creds;
    creds.broker_id = "metatrader4";
    creds.api_key = "TOKEN";
    creds.access_token = "ACC" + QString::number(++number) + 'x';
    creds.user_id = "367906877";
    creds.additional_data = QString(R"({"region":"%1","server":"ICMarketsSC-Demo","platform":"mt4"})").arg(region);
    return creds;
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

QString utc(const QDateTime& time) {
    return time.toUTC().toString(Qt::ISODateWithMs);
}

QJsonObject position(const QString& id, const char* side, double lots, double open, double price, double profit,
                     const QDateTime& opened, double stop = 0, double target = 0, const QString& symbol = "EURUSD") {
    return {{"id", id},          {"type", QString("POSITION_TYPE_") + side},
            {"symbol", symbol},  {"volume", lots},
            {"openPrice", open}, {"currentPrice", price},
            {"profit", profit},  {"time", utc(opened)},
            {"stopLoss", stop},  {"takeProfit", target}};
}

QByteArray list(const QJsonArray& rows) {
    return QJsonDocument(rows).toJson();
}

QJsonObject bar(const QDateTime& time, double open, double high, double low, double close) {
    return {{"time", utc(time)}, {"open", open}, {"high", high}, {"low", low}, {"close", close}, {"tickVolume", 5}};
}

} // namespace

class TstBrokerMetaApi : public QObject {
    Q_OBJECT

    MetaApiBroker broker_;

    // What every account answers.
    static void script_account(BrokerScript& mt) {
        mt.on("GET mt-provisioning-api-v1", R"({"region":"london","state":"DEPLOYED","connectionStatus":"CONNECTED"})");
        mt.on("GET /account-information", kInfo);
        mt.on("GET /symbols", list({"EURUSD", "GBPUSD.r", "GBPUSD.ecn", "XAUUSD#"}));
        mt.on("GET /specification", R"({"id":1,"error":"NotFoundError","message":"Specified symbol not found"})", 404);
        mt.on("GET /symbols/EURUSD/specification", kEuro);
        mt.on("GET /history-deals/time/", "[]");
        mt.on("GET /history-orders/time/", "[]");
        mt.on("GET /positions", "[]");
        mt.on("GET /orders", "[]");
    }

    QJsonObject sent_command(const UnifiedOrder& order) {
        BrokerScript mt;
        script_account(mt);
        mt.on("POST /trade", kDone);
        const auto placed = broker_.place_order(account(), order);
        const auto posted = mt.made("POST /trade");
        if (!placed.success || placed.order_id != "47137555" || posted.size() != 1)
            return {{"refused", placed.error}};
        return posted.first().json();
    }

    QString refusal(const UnifiedOrder& order) {
        BrokerScript mt;
        script_account(mt);
        const auto placed = broker_.place_order(account(), order);
        return placed.success || !mt.made("POST /trade").isEmpty() ? QString() : placed.error;
    }

  private slots:
    void initTestCase() { MetaApiBroker::ready_check_ms = 1; }

    // ── Where the account runs ──

    void the_region_is_the_one_metaapi_names() {
        {
            BrokerScript mt;
            script_account(mt);
            const auto creds = account(); // chosen: "new-york-server", which does not exist
            QVERIFY(broker_.get_funds(creds).success);
            QVERIFY(mt.sent.last().url.startsWith(
                "https://mt-client-api-v1.london.agiliumtrade.ai/users/current/accounts/" + creds.access_token + '/'));
            QCOMPARE(mt.sent.last().headers.value("auth-token"), "TOKEN");
            QVERIFY(broker_.get_positions(creds).success);
            QCOMPARE(mt.made("GET mt-provisioning-api-v1").size(), 1); // asked once
        }
        BrokerScript mt;
        mt.on("GET mt-provisioning-api-v1", "", 503);
        mt.on("GET /account-information", kInfo);
        QVERIFY(broker_.get_funds(account("singapore-server")).success);
        QVERIFY(mt.sent.last().url.contains("mt-client-api-v1.singapore.agiliumtrade.ai"));
        QVERIFY(broker_.get_funds(account("")).success);
        QVERIFY(mt.sent.last().url.contains("mt-client-api-v1.new-york.agiliumtrade.ai"));
    }

    void a_stopped_terminal_is_started_again() {
        BrokerScript mt;
        mt.on("GET mt-provisioning-api-v1", R"({"region":"london","state":"UNDEPLOYED"})");
        mt.on("POST /deploy", "", 204);
        mt.on("POST /trade",
              R"({"id":1,"error":"NotFoundError","message":"MetaTrader account not found or not provisioned yet"})",
              404);
        mt.on("GET /positions", R"({"error":"NotFoundError","message":"Not found"})", 404);
        const auto creds = account();
        QVERIFY(broker_.get_positions(creds).error.contains("starting again"));
        QVERIFY(broker_.get_positions(creds).error.contains("starting again"));
        QCOMPARE(mt.made("POST /deploy").size(), 1);
        QVERIFY(!broker_.cancel_order(creds, "1").success);
        QCOMPARE(mt.made("POST /trade").size(), 1); // no order is sent twice
    }

    // ── Orders ──

    void a_market_order() {
        const QJsonObject form = sent_command(ticket(OrderType::Market, 0.1));
        QCOMPARE(form.value("actionType").toString(), "ORDER_TYPE_BUY");
        QCOMPARE(form.value("symbol").toString(), "EURUSD");
        QCOMPARE(form.value("volume").toDouble(), 0.1);
        QCOMPARE(form.value("clientId").toString(), "FT_fin7f3a9c1e4b2d9081a_1");
        QVERIFY(form.value("clientId").toString().size() <= 26);
        for (const char* key : {"openPrice", "stopLoss", "takeProfit", "expiration", "stopLimitPrice"})
            QVERIFY(!form.contains(key));
    }

    void metatrader_4_says_no_error() {
        BrokerScript mt;
        script_account(mt);
        mt.on("POST /trade",
              R"({"numericCode":0,"stringCode":"ERR_NO_ERROR","message":"No error returned","orderId":47138322})");
        const auto placed = broker_.place_order(account(), ticket(OrderType::Market, 0.1));
        QVERIFY(placed.success); // it used to be taken for a failure
        QCOMPARE(placed.order_id, "47138322");
    }

    void orders_that_wait() {
        auto order = ticket(OrderType::Limit, 0.5, 1.123456789);
        order.side = OrderSide::Sell;
        QJsonObject form = sent_command(order);
        QCOMPARE(form.value("actionType").toString(), "ORDER_TYPE_SELL_LIMIT");
        QCOMPARE(form.value("openPrice").toDouble(), 1.12346);
        QVERIFY(!form.contains("expiration"));

        form = sent_command(ticket(OrderType::StopLoss, 0.5, 0, 1.2));
        QCOMPARE(form.value("actionType").toString(), "ORDER_TYPE_BUY_STOP");
        QCOMPARE(form.value("openPrice").toDouble(), 1.2); // the trigger
        QVERIFY(!form.contains("stopLoss"));

        order = ticket(OrderType::Limit, 0.5, 1.1);
        order.validity = "DAY";
        const QJsonObject end = sent_command(order).value("expiration").toObject();
        QCOMPARE(end.value("type").toString(), "ORDER_TIME_SPECIFIED"); // all that MetaTrader 4 has
        const QDateTime time = QDateTime::fromString(end.value("time").toString(), Qt::ISODateWithMs);
        QVERIFY(time > QDateTime::currentDateTimeUtc());
        QCOMPARE(time.toTimeZone(QTimeZone("America/New_York")).time(), QTime(17, 0));
    }

    void the_stop_and_the_target_go_with_the_entry() {
        auto order = ticket(OrderType::Limit, 0.1, 1.1);
        order.stop_loss = 1.09;
        order.take_profit = 1.120004;
        const QJsonObject form = sent_command(order);
        QCOMPARE(form.value("stopLoss").toDouble(), 1.09);
        QCOMPARE(form.value("takeProfit").toDouble(), 1.12);
        order.stop_loss = 1.11;
        QVERIFY(refusal(order).contains("below its price"));
        order.stop_loss = 0;
        order.take_profit = 1.05;
        QVERIFY(refusal(order).contains("above its price"));
        order.side = OrderSide::Sell;
        QVERIFY(refusal(order).isEmpty());
    }

    void what_cannot_be_ordered() {
        QVERIFY(refusal(ticket(OrderType::StopLossLimit, 0.1, 1.1, 1.2)).contains("stop-limit"));
        QVERIFY(refusal(ticket(OrderType::Limit, 0.1)).contains("price"));
        QVERIFY(refusal(ticket(OrderType::Market, 0)).contains("quantity"));
        QVERIFY(refusal(ticket(OrderType::Market, 0.015)).contains("steps of 0.01"));
        QVERIFY(refusal(ticket(OrderType::Market, 10000)).contains("in lots")); // typed in units
        auto order = ticket(OrderType::Limit, 0.1, 1.1);
        for (const char* validity : {"IOC", "OPG", "FOK"}) {
            order.validity = validity;
            QVERIFY(refusal(order).contains("GTC or DAY"));
        }
        order.validity = "GTC";
        order.amo = true;
        QVERIFY(refusal(order).contains("after the session"));
        order = ticket(OrderType::Market, 0.1);
        order.symbol = "GBPUSD";
        QCOMPARE(refusal(order), "Your broker does not have GBPUSD. Similar names there: GBPUSD.r, GBPUSD.ecn.");
        order.symbol = "NVDA";
        QCOMPARE(refusal(order), "Your broker does not have NVDA.");
    }

    void a_refusal_in_the_brokers_words() {
        const auto told = [this](const QByteArray& body, int status) {
            BrokerScript mt;
            script_account(mt);
            mt.on("POST /trade", body, status);
            return broker_.place_order(account(), ticket(OrderType::Market, 0.1)).error;
        };
        QCOMPARE(told(R"({"numericCode":134,"stringCode":"ERR_NOT_ENOUGH_MONEY","message":"Not enough money"})", 200),
                 "Not enough money");
        QCOMPARE(told(R"({"id":1,"error":"ValidationError","message":"volume must be positive"})", 400),
                 "volume must be positive");
        QVERIFY(told(R"({"id":1,"error":"UnauthorizedError","message":"no"})", 401).startsWith("[TOKEN_EXPIRED]"));
        const QString wait = told(R"({"error":"TooManyRequestsError","message":"The API allows 1000 cpu credits per 1s",
            "metadata":{"recommendedRetryTime":"2026-05-31T09:00:52.361Z"}})",
                                  429);
        QVERIFY(wait.contains("allowance"));
        QVERIFY(!wait.startsWith("[TOKEN_EXPIRED]"));
    }

    void an_order_without_an_answer_is_looked_for() {
        const char* const kThere = R"([{"id":"9","clientId":"FT_other_1","type":"POSITION_TYPE_BUY"},
            {"id":"77","clientId":"FT_fin7f3a9c1e4b2d9081a_1","type":"POSITION_TYPE_BUY"}])";
        const QList<QPair<QByteArray, int>> answers{
            {"", 0},
            {"", 504},
            {R"({"numericCode":128,"stringCode":"ERR_TRADE_TIMEOUT","message":"Trade timeout"})", 200},
            {R"({"numericCode":-11,"stringCode":"TRADE_RETCODE_DISCONNECTED_DURING_TRADE","message":"?"})", 200}};
        for (const auto& [body, status] : answers) {
            {
                BrokerScript mt;
                script_account(mt);
                mt.on("POST /trade", body, status);
                const auto creds = account();
                mt.on("GET /" + creds.access_token + "/positions", kThere);
                const auto placed = broker_.place_order(creds, ticket(OrderType::Market, 0.1));
                QVERIFY2(placed.success, qPrintable(placed.error));
                QCOMPARE(placed.order_id, "77");
                QCOMPARE(mt.made("POST /trade").size(), 1);
            }
            BrokerScript mt;
            script_account(mt);
            mt.on("POST /trade", body, status);
            const auto placed = broker_.place_order(account(), ticket(OrderType::Market, 0.1));
            QVERIFY(!placed.success);
            QVERIFY(placed.error.contains("outcome unknown"));
            QCOMPARE(mt.made("POST /trade").size(), 1);
        }
    }

    void changing_an_order() {
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /orders",
                  R"([{"id":"47067192","type":"ORDER_TYPE_BUY_LIMIT","state":"ORDER_STATE_PLACED","symbol":"EURUSD",
            "openPrice":1.05,"stopLoss":1.04,"volume":0.1,"currentVolume":0.1}])");
        mt.on("POST /trade", R"({"stringCode":"ERR_NO_ERROR","orderId":"47067192"})");
        OrderChange change;
        change.now = broker_.get_orders(account()).data->first();
        QCOMPARE(change.now.order_id, "47067192");
        change.type = OrderType::Limit;
        change.quantity = 0.1;
        change.price = 1.0450049;
        const auto changed = broker_.change_order(account(), change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "47067192");
        const QJsonObject form = mt.made("POST /trade").last().json();
        QCOMPARE(form.value("actionType").toString(), "ORDER_MODIFY");
        QCOMPARE(form.value("openPrice").toDouble(), 1.045);
        QCOMPARE(form.value("stopLoss").toDouble(), 1.04); // stays
        change.quantity = 0.2;
        QVERIFY(broker_.change_order(account(), change).error.contains("size"));
        change.quantity = 0.1;
        change.type = OrderType::StopLoss;
        QVERIFY(broker_.change_order(account(), change).error.contains("type"));
        QCOMPARE(mt.made("POST /trade").size(), 1);
    }

    // ── Closing ──

    void a_position_is_closed_by_its_ticket() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /positions",
                  list({position("1", "BUY", 0.5, 1.1, 1.2, 5, now), position("2", "SELL", 0.5, 1.1, 1.2, -5, now)}));
        mt.on("POST /trade", kDone);
        BrokerPosition row;
        row.symbol = "EURUSD";
        row.instrument_token = "2";
        row.quantity = -0.5;
        QVERIFY(broker_.close(account(), row).success);
        QCOMPARE(mt.made("POST /trade").last().json(),
                 (QJsonObject{{"actionType", "POSITION_CLOSE_ID"}, {"positionId", "2"}}));
        row.quantity = -0.2;
        QVERIFY(broker_.close(account(), row).success);
        QCOMPARE(mt.made("POST /trade").last().json(),
                 (QJsonObject{{"actionType", "POSITION_PARTIAL"}, {"positionId", "2"}, {"volume", 0.2}}));
        row.instrument_token = "3";
        QVERIFY(broker_.close(account(), row).error.contains("not open any more"));
        QCOMPARE(mt.made("POST /trade").size(), 2);
    }

    void orders_that_get_out_close_positions() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QByteArray book = list({position("old", "BUY", 0.3, 1.1, 1.2, 5, now.addDays(-2)),
                                      position("short", "SELL", 0.4, 1.1, 1.2, 5, now.addDays(-3)),
                                      position("new", "BUY", 0.4, 1.1, 1.2, 5, now)});
        const auto closed = [&](const QString& source, const QString& named, double lots) {
            BrokerScript mt;
            script_account(mt);
            mt.change("GET /positions", book);
            mt.on("POST /trade", kDone);
            auto order = ticket(OrderType::Market, lots);
            order.side = OrderSide::Sell;
            order.source = source;
            order.instrument_token = named;
            const auto placed = broker_.place_order(account(), order);
            QStringList out;
            for (const auto& s : mt.made("POST /trade"))
                out << s.json().value("actionType").toString().section('_', 1) + ' ' +
                           s.json().value("positionId").toString() +
                           (s.json().contains("volume") ? ' ' + QString::number(s.json().value("volume").toDouble())
                                                        : QString());
            return placed.success ? out.join(", ") : placed.error;
        };
        QCOMPARE(closed("exit_plan:4", {}, 0.4), "CLOSE_ID new");                  // the one of that size
        QCOMPARE(closed("algo_exit:7", {}, 0.5), "CLOSE_ID old, PARTIAL new 0.2"); // the oldest first
        QCOMPARE(closed("smart", "new", 0.1), "PARTIAL new 0.1");
        QCOMPARE(closed("smart", "new", 0.7), "CLOSE_ID new, CLOSE_ID old");
        QVERIFY(closed("algo_exit:7", {}, 0.8).contains("0.7 are open"));
        QVERIFY(closed("smart", "gone", 0.1).contains("not open any more"));
        QCOMPARE(closed("algo:7", {}, 0.4), "TYPE_SELL  0.4"); // a new position

        auto waits = ticket(OrderType::StopLoss, 0.4, 0, 1.0);
        waits.side = OrderSide::Sell;
        waits.source = "exit_plan:4";
        QVERIFY(refusal(waits).contains("position of its own"));
    }

    void the_other_side_stays_open() {
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /positions", list({position("1", "BUY", 0.5, 1.1, 1.2, 5, QDateTime::currentDateTimeUtc())}));
        mt.on("POST /trade", kDone);
        auto order = ticket(OrderType::Market, 0.5);
        QVERIFY(broker_.place_order(account(), order).note.isEmpty());
        order.side = OrderSide::Sell;
        const auto placed = broker_.place_order(account(), order);
        QVERIFY(placed.success);
        QVERIFY(placed.note.contains("both stay open"));
    }

    // ── What is held ──

    void positions() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QDateTime earlier = now.addDays(-10);
        const QDateTime began = now.addSecs(-3600); // the day of this account's server
        BrokerScript mt;
        script_account(mt);
        QJsonObject partly = position("1", "BUY", 0.5, 1.10, 1.12, 1397, earlier);
        partly["unrealizedProfit"] = 1000; // "profit" is that of all of it, the closed part too
        partly["unrealizedSwap"] = -6;
        mt.change("GET /positions", list({partly, position("2", "SELL", 0.1, 1.13, 1.12, 100, now)}));
        mt.on("GET /timeframes/1d/candles",
              list({bar(began.addDays(-1), 1, 2, 0.5, 1.11), bar(began, 1.11, 1.13, 1.10, 1.12)}));
        mt.change("GET /history-deals/time/", QByteArray(R"([
            {"id":"d0","type":"DEAL_TYPE_SELL","entryType":"DEAL_ENTRY_OUT","positionId":"7","orderId":"7","symbol":"EURUSD",
             "volume":0.1,"price":1.1,"profit":-900,"time":"YESTERDAY"},
            {"id":"d1","type":"DEAL_TYPE_BUY","entryType":"DEAL_ENTRY_IN","positionId":"1","orderId":"1","symbol":"EURUSD",
             "volume":0.7,"price":1.10,"profit":0,"commission":-3,"time":"NOW"},
            {"id":"d2","type":"DEAL_TYPE_SELL","entryType":"DEAL_ENTRY_OUT","positionId":"1","orderId":"1","symbol":"EURUSD",
             "volume":0.2,"price":1.12,"profit":400,"commission":-1,"swap":-2,"time":"NOW"},
            {"id":"d3","type":"DEAL_TYPE_SELL","entryType":"DEAL_ENTRY_OUT","positionId":"8","orderId":"8","symbol":"XAUUSD",
             "volume":0.1,"price":4000,"profit":-50,"time":"NOW"},
            {"id":"d4","type":"DEAL_TYPE_BALANCE","profit":5000,"time":"NOW"}])")
                                                  .replace("NOW", utc(now).toUtf8())
                                                  .replace("YESTERDAY", utc(began.addSecs(-60)).toUtf8()));
        const auto creds = account();
        const auto book = broker_.get_positions(creds);
        QVERIFY2(book.success, qPrintable(book.error));
        QCOMPARE(book.data->size(), 3);
        const BrokerPosition& euro = book.data->at(0);
        QCOMPARE(euro.symbol, "EURUSD");
        QCOMPARE(euro.exchange, "FOREX");
        QCOMPARE(euro.product_type, "#1");
        QCOMPARE(euro.instrument_token, "1");
        QCOMPARE(euro.quantity, 0.5);
        QCOMPARE(euro.side, "long");
        QCOMPARE(euro.pnl, 994.0);
        QCOMPARE(euro.multiplier, 100000.0); // a lot
        QVERIFY(std::abs(euro.pnl_pct - (1.12 / 1.10 - 1) * 100) <
                1e-9);                                         // of the price; lots times price means nothing
        QVERIFY(std::abs(*euro.day_pnl - (500 + 397)) < 1e-6); // half of it is today's, and what was booked
        const BrokerPosition& sold = book.data->at(1);
        QCOMPARE(sold.quantity, -0.1);
        QCOMPARE(sold.side, "short");
        QCOMPARE(*sold.day_pnl, 100.0);
        const BrokerPosition& closed = book.data->at(2);
        QCOMPARE(closed.symbol, "XAUUSD");
        QCOMPARE(closed.quantity, 0.0);
        QCOMPARE(closed.pnl, -50.0);
        QCOMPARE(*closed.day_pnl, -50.0);
        QCOMPARE(broker_.product_from_wire(euro.product_type), ProductType::Margin);
        QVERIFY(broker_.get_holdings(creds).data->isEmpty()); // the same money is not counted twice

        const auto fills = broker_.get_fills(creds);
        QCOMPARE(fills.data->size(), 3); // a deposit is none
        QCOMPARE(fills.data->at(1).fill_id, "d2");
        QCOMPARE(fills.data->at(1).side, OrderSide::Sell);
        QCOMPARE(fills.data->at(1).quantity, 0.2);
        QCOMPARE(fills.data->at(1).timestamp, utc(now));
    }

    void nothing_and_not_known_are_different() {
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /positions", R"({"surprise":true})");
        mt.change("GET /orders", "", 503);
        QVERIFY(!broker_.get_positions(account()).success);
        QVERIFY(!broker_.get_orders(account()).success);
        QVERIFY(!broker_.gtt_list(account()).success);
        QVERIFY(!broker_.cancel_all_orders(account()).success);
    }

    void money_and_cents() {
        {
            BrokerScript mt;
            script_account(mt);
            const auto funds = broker_.get_funds(account());
            QCOMPARE(funds.data->total_balance, 7306.65);
            QCOMPARE(funds.data->available_balance, 7120.22);
            QCOMPARE(funds.data->used_margin, 184.1);
            QCOMPARE(funds.data->raw_data.value("currency").toString(), "USD");
        }
        BrokerScript mt;
        script_account(mt);
        mt.on("GET x/account-information", R"({"currency":"USC","equity":730665,"freeMargin":712022,"margin":18410})");
        mt.change("GET /positions",
                  list({position("1", "BUY", 0.5, 1.10, 1.12, 1000, QDateTime::currentDateTimeUtc())}));
        const auto creds = account();
        const auto funds = broker_.get_funds(creds);
        QCOMPARE(funds.data->total_balance, 7306.65);
        QCOMPARE(funds.data->raw_data.value("currency").toString(), "USD");
        QCOMPARE(broker_.get_positions(creds).data->first().pnl, 10.0);
    }

    void what_a_lot_is_worth() {
        metatrader::Position p;
        p.lots = 0.5;
        p.open = 150;
        p.price = 160;
        p.profit = 3125;
        metatrader::Rules rules;
        rules.contract = 100000;
        rules.base = "USD";
        rules.earns = "JPY";
        p.symbol = "USDJPY";
        QCOMPARE(metatrader::lot_worth(p, rules, "JPY"), 100000.0);
        QCOMPARE(metatrader::lot_worth(p, rules, "USD"), 625.0); // it earns yen, of which a dollar buys 160
        QCOMPARE(metatrader::lot_worth(p, rules, "EUR"), 625.0); // from its own result: 3125 for 0.5 x 10
        p.profit = 0.02;
        QCOMPARE(metatrader::lot_worth(p, rules, "EUR"), 0.0); // which is too small to tell
        rules.tick = 0.5;
        rules.tick_worth = 0.6;
        QCOMPARE(metatrader::lot_worth(p, rules, "EUR"), 1.2);
        QCOMPARE(metatrader::lot_worth(p, {}, "EUR"), 0.0);
    }

    // ── The stop and target of a position ──

    void a_stop_is_set_on_the_position() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QByteArray book = list({position("1", "BUY", 0.5, 1.10, 1.12, 5, now.addDays(-1)),
                                      position("2", "BUY", 0.5, 1.10, 1.12, 5, now, 0, 1.2),
                                      position("3", "SELL", 0.5, 1.10, 1.12, 5, now)});
        const auto placed = [&](const QVector<GttTrigger>& triggers, QJsonObject* command) {
            BrokerScript mt;
            script_account(mt);
            mt.change("GET /positions", book);
            mt.on("POST /trade", R"({"stringCode":"ERR_NO_ERROR","positionId":"1"})");
            GttOrder order;
            order.symbol = "EURUSD";
            order.exchange = "FOREX";
            order.triggers = triggers;
            const auto answer = broker_.gtt_place(account(), order);
            if (command)
                *command = mt.made("POST /trade").value(0).json();
            return answer.success ? answer.gtt_id : answer.error;
        };
        const auto leg = [](double price, double lots, OrderSide side = OrderSide::Sell) {
            return GttTrigger{price, price, lots, side, OrderType::Limit, ProductType::Margin};
        };
        QJsonObject command;
        QCOMPARE(placed({leg(1.09, 0.5), leg(1.15, 0.5)}, &command), "#1"); // "2" has a level already
        QCOMPARE(
            command,
            (QJsonObject{
                {"actionType", "POSITION_MODIFY"}, {"positionId", "1"}, {"stopLoss", 1.09}, {"takeProfit", 1.15}}));
        QCOMPARE(placed({leg(1.13, 0.5, OrderSide::Buy)}, &command), "#3"); // out of a short: above is the stop
        QCOMPARE(command.value("stopLoss").toDouble(), 1.13);
        QCOMPARE(command.value("takeProfit").toDouble(), 0.0);
        QCOMPARE(placed({leg(1.10, 0.5, OrderSide::Buy)}, &command), "#3");
        QCOMPARE(command.value("takeProfit").toDouble(), 1.10);
        QVERIFY(placed({leg(1.09, 0.2)}, nullptr).contains("whole position"));
        QVERIFY(placed({leg(1.09, 0.5), leg(1.15, 0.4)}, nullptr).contains("same quantity"));
        QVERIFY(!placed({}, nullptr).startsWith('#'));
    }

    void levels_as_trigger_orders() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const auto creds = account();
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /positions", list({position("1", "BUY", 0.5, 1.10, 1.12, 5, now, 0, 1.2),
                                          position("2", "BUY", 0.1, 1.10, 1.12, 5, now)}));
        mt.on("POST /trade", R"({"stringCode":"ERR_NO_ERROR"})");
        GttOrder order;
        order.symbol = "EURUSD";
        order.triggers = {GttTrigger{1.09, 0, 0.5, OrderSide::Sell, OrderType::Market, ProductType::Margin}};
        const auto placed = broker_.gtt_place(creds, order);
        QCOMPARE(placed.gtt_id, "#1");
        QCOMPARE(mt.made("POST /trade").last().json().value("takeProfit").toDouble(), 1.2); // of the entry: it stays

        mt.on("GET /" + creds.access_token + "/positions",
              list({position("1", "BUY", 0.5, 1.10, 1.12, 5, now, 1.09, 1.2),
                    position("2", "BUY", 0.1, 1.10, 1.12, 5, now)}));
        const auto all = broker_.gtt_list(creds);
        QCOMPARE(all.data->size(), 1);
        QCOMPARE(all.data->first().gtt_id, placed.gtt_id); // found again under its id
        QCOMPARE(all.data->first().status, "active");
        QCOMPARE(all.data->first().type, GttOrderType::OCO);
        QCOMPARE(all.data->first().triggers.at(0).trigger_price, 1.09);
        QCOMPARE(all.data->first().triggers.at(0).side, OrderSide::Sell);
        QCOMPARE(all.data->first().triggers.at(1).trigger_price, 1.2);

        order.triggers.first().trigger_price = 1.095; // it follows the price
        const auto moved = broker_.gtt_modify(creds, "#1", order);
        QVERIFY2(moved.success, qPrintable(moved.error));
        QCOMPARE(moved.data->gtt_id, "#1");
        QCOMPARE(mt.made("POST /trade").last().json().value("stopLoss").toDouble(), 1.095);
        QCOMPARE(mt.made("POST /trade").last().json().value("takeProfit").toDouble(), 1.2);

        QVERIFY(broker_.gtt_cancel(creds, "#1").success); // only what it had set
        QCOMPARE(mt.made("POST /trade").last().json().value("stopLoss").toDouble(), 0.0);
        QCOMPARE(mt.made("POST /trade").last().json().value("takeProfit").toDouble(), 1.2);
        QVERIFY(broker_.gtt_cancel(creds, "#1").success); // and then the rest
        QCOMPARE(mt.made("POST /trade").last().json().value("takeProfit").toDouble(), 0.0);

        const auto count = mt.made("POST /trade").size();
        QVERIFY(broker_.gtt_cancel(creds, "#9").success); // closed: nothing waits any more
        QVERIFY(!broker_.gtt_modify(creds, "#9", order).success);
        QVERIFY(!broker_.gtt_get(creds, "#9").success);
        QCOMPARE(mt.made("POST /trade").size(), count);
    }

    // ── The order book ──

    void open_orders_and_todays() {
        const QByteArray now = utc(QDateTime::currentDateTimeUtc()).toUtf8();
        BrokerScript mt;
        script_account(mt);
        mt.change("GET /orders", R"([
            {"id":"1","type":"ORDER_TYPE_BUY_LIMIT","state":"ORDER_STATE_PLACED","symbol":"EURUSD","openPrice":1.05,"volume":0.1,
             "currentVolume":0.1,"time":"2026-12-28T07:39:18.904Z"},
            {"id":"2","type":"ORDER_TYPE_SELL_STOP","state":"ORDER_STATE_PLACED","symbol":"EURUSD","openPrice":1.02,"stopLoss":1.04,
             "volume":0.1,"currentVolume":0.1}])");
        mt.change("GET /history-orders/time/", QByteArray(R"([
            {"id":"2","type":"ORDER_TYPE_BUY","state":"ORDER_STATE_FILLED","symbol":"EURUSD","volume":0.2,"doneTime":"2026-05-01T05:30:04.361Z"},
            {"id":"3","type":"ORDER_TYPE_BUY","state":"ORDER_STATE_FILLED","symbol":"EURUSD","volume":0.2,"currentVolume":0,"positionId":"3",
             "time":"NOW","doneTime":"NOW"},
            {"id":"4","type":"ORDER_TYPE_SELL","state":"ORDER_STATE_FILLED","symbol":"EURUSD","volume":0.2,"positionId":"3","reason":"ORDER_REASON_SL"},
            {"id":"5","type":"ORDER_TYPE_BUY_LIMIT","state":"ORDER_STATE_EXPIRED","symbol":"EURUSD","volume":0.2,"openPrice":1.01},
            {"id":"6","type":"ORDER_TYPE_BUY_STOP_LIMIT","state":"ORDER_STATE_CANCELED","symbol":"EURUSD","volume":0.2,"openPrice":1.3,
             "stopLimitPrice":1.29}])")
                                                   .replace("NOW", now));
        mt.change("GET /history-deals/time/", QByteArray(R"([
            {"id":"d1","type":"DEAL_TYPE_BUY","orderId":"3","volume":0.1,"price":1.10,"time":"NOW"},
            {"id":"d2","type":"DEAL_TYPE_BUY","orderId":"3","volume":0.1,"price":1.12,"time":"NOW"},
            {"id":"d3","type":"DEAL_TYPE_SELL","orderId":"3","volume":0.2,"price":1.50,"time":"NOW"}])")
                                                  .replace("NOW", now));
        const auto book = broker_.get_orders(account());
        QVERIFY2(book.success, qPrintable(book.error));
        const auto& o = *book.data;
        QCOMPARE(o.size(), 6);
        QCOMPARE(o[0].status, "open");
        QCOMPARE(o[0].order_type, order_type_str(OrderType::Limit));
        QCOMPARE(o[0].price, 1.05);
        QCOMPARE(o[0].exchange, "FOREX");
        QCOMPARE(o[0].timestamp, "2026-12-28T07:39:18.904Z");
        QCOMPARE(o[1].status, "trigger_pending");
        QCOMPARE(o[1].order_type, order_type_str(OrderType::StopLoss));
        QCOMPARE(o[1].stop_price, 1.02); // its trigger, not the stop-loss it carries
        QCOMPARE(o[1].trigger_price, 1.02);
        QCOMPARE(o[1].side, "sell");
        QCOMPARE(o[2].status, "filled");
        QCOMPARE(o[2].filled_qty, 0.2);
        QVERIFY(std::abs(o[2].avg_price - 1.11) < 1e-9); // of its own deals: "3" is also what closed it
        QCOMPARE(o[2].product_type, "#3");
        QCOMPARE(o[3].status, "filled");
        QVERIFY(o[3].message.contains("stop-loss"));
        QCOMPARE(o[4].status, "expired");
        QCOMPARE(o[5].status, "cancelled");
        QCOMPARE(o[5].price, 1.29);
        QCOMPARE(o[5].stop_price, 1.3);
    }

    // ── What asking costs ──

    void an_answer_is_used_as_long_as_it_can_be_trusted() {
        BrokerScript mt;
        script_account(mt);
        mt.on("POST /trade", kDone);
        const auto creds = account();
        QVERIFY(broker_.get_positions(creds).success);
        QVERIFY(broker_.get_positions(creds).success);
        QCOMPARE(mt.made("GET /positions").size(), 1); // a moment ago
        QVERIFY(broker_.cancel_order(creds, "1").success);
        QVERIFY(broker_.get_positions(creds).success);
        QCOMPARE(mt.made("GET /positions").size(), 2); // an order changes everything
        QTest::qWait(2100);
        QVERIFY(broker_.get_positions(creds).success);
        QCOMPARE(mt.made("GET /positions").size(), 3);

        auto& budget = MetaApiRateLimiter::instance();
        QVERIFY(!budget.tight(creds.access_token));
        budget.spend(creds.access_token, 5'000);
        QVERIFY(budget.tight(creds.access_token));
        QTest::qWait(2100);
        QVERIFY(broker_.get_positions(creds).success);
        QCOMPARE(mt.made("GET /positions").size(), 3); // older than usual, while credits are short
        budget.spend(creds.access_token, 3'000);
        const auto refused = broker_.get_orders(creds);
        QVERIFY(!refused.success);
        QVERIFY(refused.error.contains("kept for orders"));
        QVERIFY(broker_.cancel_order(creds, "2").success); // orders always go out
    }

    void the_credits_last_for_the_day() {
        // Never more than MetaApi grants: 18,000 in an hour, 43,200 in six.
        QVERIFY(MetaApiRateLimiter::kFull + 3'600 * MetaApiRateLimiter::kPerSecond <= 18'000);
        QVERIFY(MetaApiRateLimiter::kFull + 6 * 3'600 * MetaApiRateLimiter::kPerSecond <= 43'200 + 1e-6);
        // And while they are short, reading every 75 seconds costs no more than comes in.
        QVERIFY(2 * metaapi_credits::kRead / 75 + metaapi_credits::kRead / 300 < MetaApiRateLimiter::kPerSecond);
    }

    // ── Prices ──

    void quotes_come_from_bars() {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        BrokerScript mt;
        script_account(mt);
        mt.on("GET /symbols/EURUSD/timeframes/1m/candles", list({bar(now.addSecs(-20), 1.1, 1.13, 1.1, 1.125)}));
        mt.on("GET /symbols/EURUSD/timeframes/1d/candles",
              list({bar(now.addDays(-1), 1, 2, 0.5, 1.10), bar(now, 1.105, 1.12, 1.10, 1.12)}));
        mt.on("GET /symbols/XAUUSD%23/timeframes/1m/candles",
              list({bar(now.addSecs(-3600), 4000, 4001, 3999, 4000.5)}));
        mt.on("GET /symbols/XAUUSD%23/timeframes/1d/candles", "[]");
        mt.on("GET /symbols/NOPE/timeframes/1m/candles",
              R"({"error":"NotFoundError","message":"Specified symbol NOPE not found"})", 404);
        const auto creds = account();
        const auto got = broker_.get_quotes(creds, {"FOREX:EURUSD", "NOPE", "XAUUSD#"});
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.data->size(), 2);
        const BrokerQuote& euro = got.data->at(0);
        QCOMPARE(euro.symbol, "FOREX:EURUSD"); // as asked
        QCOMPARE(euro.ltp, 1.125);
        QCOMPARE(euro.bid, 1.125);
        QCOMPARE(euro.ask, 0.0); // not known, so not made up
        QCOMPARE(euro.close, 1.10);
        QVERIFY(std::abs(euro.change - 0.025) < 1e-9);
        QCOMPARE(euro.open, 1.105);
        QCOMPARE(euro.high, 1.125);
        QVERIFY(std::abs(euro.timestamp - now.toMSecsSinceEpoch()) < 5'000);
        const BrokerQuote& gold = got.data->at(1);
        QCOMPARE(gold.ltp, 4000.5);
        QCOMPARE(gold.bid, 0.0); // an hour old: nothing to deal at
        QCOMPARE(gold.close, 0.0);
        QCOMPARE(gold.change, 0.0);
        QVERIFY(now.toMSecsSinceEpoch() - gold.timestamp > 3'000'000);
        QVERIFY(mt.made("GET /timeframes/").first().url.startsWith("https://mt-market-data-client-api-v1.london."));
        QVERIFY(mt.made("GET /current-price").isEmpty()); // which costs five hundred times as much

        BrokerScript down;
        script_account(down);
        down.on("GET /timeframes/1m/candles", "", 503);
        const auto none = broker_.get_quotes(account(), {"EURUSD", "GBPUSD"});
        QVERIFY(!none.success);
        QCOMPARE(down.made("GET /timeframes/1m/candles").size(), 1); // the next one would fare no better
    }

    void the_best_prices() {
        BrokerScript mt;
        script_account(mt);
        mt.on("GET /symbols/EURUSD/current-price", R"({"symbol":"EURUSD","bid":1.05297,"ask":1.05309})");
        const auto depth = broker_.get_market_depth(account(), "EURUSD", "FOREX");
        QCOMPARE(depth.data->bids.first().price, 1.05297);
        QCOMPARE(depth.data->asks.first().price, 1.05309);
        QVERIFY(depth.data->top_of_book_only);
    }

    void history() {
        const QDateTime last(QDate(2026, 12, 21), QTime(0, 0), QTimeZone::utc());
        const auto page = [](const QDateTime& newest, int count) {
            QJsonArray rows;
            for (int i = 0; i < count; ++i)
                rows.append(bar(newest.addSecs(-3600 * i), 1, 2, 0.5, 1.5));
            return list(rows);
        };
        BrokerScript mt;
        script_account(mt);
        mt.on("GET /timeframes/1h/candles", page(last, 1000));
        mt.on("GET /timeframes/1h/candles", page(last.addSecs(-3600 * 1000), 300));
        const auto got = broker_.get_history(account(), "EURUSD", "60", "2026-11-01", "2026-12-21");
        QVERIFY2(got.success, qPrintable(got.error));
        const auto asked = mt.made("GET /timeframes/1h/candles");
        QCOMPARE(asked.size(), 2);
        QCOMPARE(asked[0].query("startTime"), "2026-12-21T23:59:59.000Z");
        QCOMPARE(asked[0].query("limit"), "1000");
        QCOMPARE(got.data->first().timestamp,
                 QDateTime(QDate(2026, 11, 1), QTime(0, 0), QTimeZone::utc()).toMSecsSinceEpoch());
        QCOMPARE(got.data->last().timestamp, last.toMSecsSinceEpoch());
        QCOMPARE(got.data->size(), 50 * 24 + 1);

        for (const char* other : {"3", "10m", "2h", "8h", "2D", "", "tick"})
            QVERIFY(
                broker_.get_history(account(), "EURUSD", other, "2026-11-01", "2026-12-21").error.contains("no bars"));
        BrokerScript broken; // a piece that is missing is an error, not a shorter history
        script_account(broken);
        broken.on("GET /timeframes/1h/candles", page(last, 1000));
        broken.on("GET /timeframes/1h/candles", "", 503);
        QVERIFY(!broker_.get_history(account(), "EURUSD", "1h", "2026-11-01", "2026-12-21").success);
    }

    void what_an_order_needs() {
        BrokerScript mt;
        script_account(mt);
        mt.on("POST /calculate-margin", R"({"margin":110})");
        const auto margin = broker_.get_order_margins(account(), ticket(OrderType::Limit, 0.1, 1.1));
        QCOMPARE(margin.data->total, 110.0);
        QCOMPARE(mt.made("POST /calculate-margin").first().json(),
                 (QJsonObject{{"symbol", "EURUSD"}, {"type", "ORDER_TYPE_BUY"}, {"volume", 0.1}, {"openPrice", 1.1}}));
        BrokerScript other;
        script_account(other);
        other.on("POST /calculate-margin", "{}"); // "if margin can not be calculated, then this field is not defined"
        QVERIFY(!broker_.get_order_margins(account(), ticket(OrderType::Limit, 0.1, 1.1)).success);
    }

    // ── Signing in ──

    static QString login(const char* server = "ICMarketsSC-Demo") {
        return QString(R"({"login":"50194988","password":"pw","server":"%1","region":"london-server"})").arg(server);
    }

    void an_account_that_is_there_is_used_again() {
        const char* const kAccounts = R"([{"_id":"other","login":"50194988","server":"ICMarketsSC-Demo","version":5},
            {"_id":"mine-1","login":"50194988","server":"icmarketssc-demo","version":4,"state":"DEPLOYED","connectionStatus":"CONNECTED"}])";
        BrokerScript mt;
        mt.on("GET /users/current/accounts?", kAccounts);
        mt.on("GET /users/current/accounts/mine-1",
              R"({"state":"DEPLOYED","connectionStatus":"CONNECTED","region":"vint-hill"})");
        mt.on("GET /users/current/accounts/mine-1/account-information", kInfo);
        const auto got = broker_.exchange_token(" TOKEN ", {}, login());
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.access_token, "mine-1");
        QCOMPARE(got.user_id, "50194988");
        QVERIFY(mt.made("POST ").isEmpty()); // every account MetaApi runs is paid for
        QVERIFY(mt.sent.last().url.contains("mt-client-api-v1.vint-hill.agiliumtrade.ai"));
        BrokerCredentials creds;
        creds.additional_data = got.additional_data;
        QVERIFY(broker_.is_paper_environment(creds));
        QVERIFY(!broker_.is_paper_environment(account()));
        const auto extra = QJsonDocument::fromJson(got.additional_data.toUtf8()).object();
        QCOMPARE(extra.value("region").toString(), "vint-hill");
        QCOMPARE(extra.value("account_type").toString(), "demo");
        QVERIFY(!got.additional_data.contains("pw"));
    }

    void a_new_account() {
        BrokerScript mt;
        mt.on("GET /users/current/accounts?", "[]");
        mt.on("POST /users/current/accounts",
              R"({"id":1,"error":"AcceptedError","message":"Automatic broker settings detection is in progress"})",
              202);
        mt.on("POST /users/current/accounts", R"({"id":"new-1","state":"DEPLOYED"})", 201);
        mt.on("GET /users/current/accounts/new-1", R"({"state":"DEPLOYING","connectionStatus":"DISCONNECTED"})");
        mt.on("GET /users/current/accounts/new-1",
              R"({"state":"DEPLOYED","connectionStatus":"CONNECTED","region":"london"})");
        mt.on("GET /users/current/accounts/new-1/account-information",
              R"({"currency":"EUR","equity":1,"type":"ACCOUNT_TRADE_MODE_REAL"})");
        const auto got = broker_.exchange_token("TOKEN", {}, login("Some-Live"));
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.access_token, "new-1");
        const auto made = mt.made("POST /users/current/accounts");
        QCOMPARE(made.size(), 2);
        QCOMPARE(made[0].headers.value("transaction-id").size(), 32);
        QCOMPARE(made[0].headers.value("transaction-id"), made[1].headers.value("transaction-id")); // the same request
        QCOMPARE(made[0].json().value("region").toString(), "london");
        QCOMPARE(made[0].json().value("platform").toString(), "mt4");
        BrokerCredentials creds;
        creds.additional_data = got.additional_data;
        QVERIFY(!broker_.is_paper_environment(creds)); // whatever the user thinks it is
    }

    void a_new_password() {
        BrokerScript mt;
        mt.on("GET /users/current/accounts?",
              R"([{"_id":"old-1","name":"Mine","login":"50194988","server":"ICMarketsSC-Demo","version":4,
            "state":"DEPLOYED","connectionStatus":"DISCONNECTED_FROM_BROKER"}])");
        mt.on("PUT /users/current/accounts/old-1", "", 204);
        mt.on("POST /users/current/accounts/old-1/redeploy", "", 204);
        mt.on("GET /users/current/accounts/old-1",
              R"({"state":"DEPLOYED","connectionStatus":"CONNECTED","region":"london"})");
        mt.on("GET /users/current/accounts/old-1/account-information", kInfo);
        QVERIFY(broker_.exchange_token("TOKEN", {}, login()).success);
        QCOMPARE(mt.made("PUT ").first().json(),
                 (QJsonObject{{"name", "Mine"}, {"password", "pw"}, {"server", "ICMarketsSC-Demo"}}));
        QCOMPARE(mt.made("POST ").size(), 1);
    }

    void a_sign_in_that_fails_says_why() {
        {
            BrokerScript mt;
            mt.on("GET /users/current/accounts?", "[]");
            mt.on("POST /users/current/accounts",
                  R"({"id":3,"error":"ValidationError","message":"We failed to authenticate to your broker",
                "details":"E_AUTH"})",
                  400);
            QCOMPARE(broker_.exchange_token("TOKEN", {}, login()).error, "We failed to authenticate to your broker");
            QCOMPARE(mt.made("POST ").size(), 1); // each failure may be charged
        }
        {
            BrokerScript mt; // not known what is there: then nothing is created
            mt.on("GET /users/current/accounts?", "", 503);
            QVERIFY(!broker_.exchange_token("TOKEN", {}, login()).success);
            QVERIFY(mt.made("POST ").isEmpty());
        }
        BrokerScript mt;
        QVERIFY(broker_.exchange_token("", {}, login()).error.contains("token"));
        QVERIFY(broker_.exchange_token("TOKEN", {}, "{}").error.contains("login"));
        QVERIFY(mt.sent.isEmpty());
    }

    // ── The calendar of the currency market ──

    void the_day_of_the_currency_market() {
        const QTimeZone ny("America/New_York");
        const auto at = [&ny](int month, int day, int hour) {
            return QDateTime(QDate(2026, month, day), QTime(hour, 0), ny);
        };
        QCOMPARE(metatrader::day_start(at(12, 28, 9)), at(12, 27, 17));  // Monday morning: since Sunday
        QCOMPARE(metatrader::day_start(at(12, 28, 18)), at(12, 28, 17)); // Monday evening
        QCOMPARE(metatrader::day_start(at(12, 26, 12)), at(12, 24, 17)); // Saturday: Friday's
        QCOMPARE(metatrader::day_start(at(12, 27, 12)), at(12, 24, 17)); // Sunday before the opening
        QCOMPARE(metatrader::day_end(at(12, 28, 9)), at(12, 28, 17));
        QCOMPARE(metatrader::day_end(at(12, 28, 18)), at(12, 29, 17));
        QCOMPARE(metatrader::day_end(at(12, 25, 18)), at(12, 28, 17)); // Friday evening: Monday's
        QCOMPARE(metatrader::day_end(at(12, 27, 12)), at(12, 28, 17));
    }

    void the_day_of_a_symbol() {
        // A share of Sao Paulo: its days begin at midnight there, three in the morning UTC.
        const auto utc_at = [](int day, int hour) {
            return QDateTime(QDate(2026, 12, day), QTime(hour, 0), QTimeZone::utc());
        };
        metatrader::Days share;
        share.today = {utc_at(18, 3).toMSecsSinceEpoch(), 10, 12, 9, 11, 500}; // a Friday
        share.before = {utc_at(17, 3).toMSecsSinceEpoch(), 9, 11, 8, 10, 400};
        auto day = metatrader::session_at(share, utc_at(18, 20));
        QCOMPARE(day.start, utc_at(18, 3));
        QCOMPARE(day.close_before, 10.0);
        day = metatrader::session_at(share, utc_at(20, 20)); // the weekend is Friday's
        QCOMPARE(day.start, utc_at(18, 3));
        day = metatrader::session_at(share, utc_at(21, 9)); // Monday, before its first price
        QCOMPARE(day.start, utc_at(21, 3));
        QCOMPARE(day.close_before, 11.0);
        QCOMPARE(day.bar.timestamp, 0);

        BrokerQuote quote = metatrader::quote(11.5, 11.6, utc_at(21, 14), share);
        QCOMPARE(quote.close, 11.0);
        QVERIFY(std::abs(quote.change - 0.5) < 1e-9);
        QCOMPARE(quote.open, 0.0); // Friday's are not today's
        QCOMPARE(quote.volume, 0.0);
        QCOMPARE(quote.timestamp, utc_at(21, 14).toMSecsSinceEpoch());
        quote = metatrader::quote(0, 0, utc_at(20, 14), share); // closed: Friday's result
        QCOMPARE(quote.ltp, 11.0);
        QCOMPARE(quote.close, 10.0);
        QCOMPARE(quote.high, 12.0);
        QCOMPARE(quote.timestamp, utc_at(19, 3).toMSecsSinceEpoch());
    }
};

QTEST_GUILESS_MAIN(TstBrokerMetaApi)
#include "tst_broker_metaapi.moc"

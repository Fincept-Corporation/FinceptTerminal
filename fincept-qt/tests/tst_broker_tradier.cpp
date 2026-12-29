// The Tradier adapter against answers from Tradier's documentation (docs.tradier.com/brokerage-api).

#include "BrokerScript.h"
#include "trading/brokers/tradier/TradierBroker.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::trading;

namespace {

const char* const kOk = R"({"order":{"id":257459,"status":"ok","partner_id":"c4998eb7"}})";

QString utc(const QDateTime& time) {
    return time.toUTC().toString(Qt::ISODateWithMs);
}

const QTimeZone& new_york() {
    static const QTimeZone zone("America/New_York");
    return zone;
}

// The last moment of the running day of trading; the weekend is Friday's.
QDateTime in_session() {
    QDateTime now = QDateTime::currentDateTimeUtc().toTimeZone(new_york());
    while (now.date().dayOfWeek() > Qt::Friday)
        now = now.addDays(-1);
    return now;
}

BrokerCredentials account(const char* environment = "live") {
    static int number = 0;
    BrokerCredentials creds;
    creds.broker_id = "tradier";
    creds.api_key = creds.access_token = "TOKEN";
    creds.user_id = QStringLiteral("VA%1").arg(++number, 6, 10, QChar('0'));
    creds.additional_data = QStringLiteral("{\"environment\":\"%1\"}").arg(QLatin1String(environment));
    return creds;
}

UnifiedOrder ticket(const QString& symbol, OrderSide side, OrderType type, double quantity, double price = 0,
                    double stop = 0) {
    UnifiedOrder order;
    order.symbol = symbol;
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

QByteArray positions(const QList<std::tuple<const char*, double, double>>& rows) {
    QJsonArray list;
    for (const auto& [symbol, quantity, cost] : rows)
        list.append(QJsonObject{{"symbol", symbol}, {"quantity", quantity}, {"cost_basis", cost}, {"id", list.size()}});
    const QJsonValue held = list.isEmpty() ? QJsonValue("null") : QJsonValue(QJsonObject{{"position", list}});
    return QJsonDocument(QJsonObject{{"positions", held}}).toJson();
}

QByteArray orders(const QJsonArray& rows) {
    const QJsonValue book = rows.isEmpty() ? QJsonValue("null") : QJsonValue(QJsonObject{{"order", rows}});
    return QJsonDocument(QJsonObject{{"orders", book}}).toJson();
}

QJsonObject row(int id, const char* side, const char* type, const char* status, double quantity, double done = 0,
                double average = 0, const char* symbol = "AAPL") {
    return {{"id", id},
            {"side", side},
            {"type", type},
            {"status", status},
            {"quantity", quantity},
            {"exec_quantity", done},
            {"symbol", symbol},
            {"class", "equity"},
            {"avg_fill_price", average},
            {"duration", "gtc"},
            {"create_date", utc(in_session())},
            {"transaction_date", utc(in_session())}};
}

QJsonObject quote(const char* symbol, double last, double before, const QJsonObject& more = {}) {
    QJsonObject out{{"symbol", symbol}, {"exch", "Q"}, {"type", "stock"}, {"last", last}, {"prevclose", before}};
    for (auto it = more.begin(); it != more.end(); ++it)
        out[it.key()] = it.value();
    return out;
}

QByteArray quotes(const QJsonArray& rows) {
    return QJsonDocument(QJsonObject{{"quotes", QJsonObject{{"quote", rows}}}}).toJson();
}

} // namespace

class TstBrokerTradier : public QObject {
    Q_OBJECT

    TradierBroker broker_;

    static void script_account(BrokerScript& tradier) {
        tradier.on("GET /positions", positions({}));
        tradier.on("GET /orders?", orders({}));
        tradier.on("GET /markets/quotes", R"({"quotes":{"unmatched_symbols":{"symbol":"NOPE"}}})");
    }

    // The request `order` leads to while `held` is held.
    SentRequest sent_for(const UnifiedOrder& order, const QList<std::tuple<const char*, double, double>>& held = {}) {
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /positions", positions(held));
        tradier.change("GET /markets/quotes",
                       quotes({quote("SPXW261120C05000000", 3, 3, {{"type", "option"}, {"underlying", "SPX"}})}));
        tradier.on("POST /orders", kOk);
        const auto placed = broker_.place_order(account(), order);
        const auto posted = tradier.made("POST /orders");
        if (!placed.success || placed.order_id != "257459" || posted.size() != 1)
            return {{}, {}, "refused=" + QUrl::toPercentEncoding(placed.error), {}};
        return posted.first();
    }

    QString refusal(const UnifiedOrder& order, const QList<std::tuple<const char*, double, double>>& held = {}) {
        return sent_for(order, held).form("refused");
    }

  private slots:
    // ── Signing in ──

    void a_token_finds_its_own_system() {
        const char* const kProfile = R"({"profile":{"id":"id-1","account":[
            {"account_number":"6YA00001","status":"closed"},{"account_number":"6YA00002","status":"active","type":"margin"}]}})";
        BrokerCredentials creds;
        {
            BrokerScript tradier;
            tradier.on("GET https://api.tradier.com/v1/user/profile", kProfile);
            const auto got = broker_.exchange_token(" TOKEN ", {}, {});
            QVERIFY2(got.success, qPrintable(got.error));
            QCOMPARE(got.user_id, "6YA00002");
            QCOMPARE(tradier.sent.first().headers.value("Authorization"), "Bearer TOKEN");
            creds.additional_data = got.additional_data;
            QVERIFY(!broker_.is_paper_environment(creds));
        }
        {
            BrokerScript tradier; // which the ticket for signing in never asked for
            tradier.on("GET https://api.tradier.com/v1/user/profile", "Invalid Access Token", 401);
            tradier.on("GET https://sandbox.tradier.com/v1/user/profile",
                       R"({"profile":{"account":{"account_number":"VA000001","status":"active"}}})");
            const auto got = broker_.exchange_token("SANDBOX", {}, {});
            QVERIFY2(got.success, qPrintable(got.error));
            QCOMPARE(got.user_id, "VA000001");
            creds.access_token = got.access_token;
            creds.user_id = got.user_id;
            creds.additional_data = got.additional_data;
            QVERIFY(broker_.is_paper_environment(creds));
            tradier.on("GET /balances", R"({"balances":{"total_equity":1}})");
            QVERIFY(broker_.get_funds(creds).success);
            QVERIFY(tradier.sent.last().url.startsWith("https://sandbox.tradier.com/v1/accounts/VA000001/"));
        }
        BrokerScript tradier;
        tradier.on("GET /user/profile", "Invalid Access Token", 401);
        QVERIFY(broker_.exchange_token("BAD", {}, {}).error.contains("neither"));
        tradier.change("GET /user/profile", "", 503);
        tradier.sent.clear();
        QVERIFY(!broker_.exchange_token("TOKEN", {}, {}).success);
        QCOMPARE(tradier.sent.size(), 1); // no answer is no reason to try the other system
        BrokerCredentials unknown;
        QVERIFY(!broker_.is_paper_environment(unknown));
    }

    // ── Orders ──

    void what_an_order_does_to_a_position() {
        const auto side = [this](OrderSide side, double quantity, double held, const char* symbol = "AAPL") {
            const auto sent = sent_for(ticket(symbol, side, OrderType::Limit, quantity, 10), {{symbol, held, 100}});
            return sent.url.isEmpty() ? sent.form("refused") : sent.form("side");
        };
        QCOMPARE(side(OrderSide::Buy, 10, 0), "buy");
        QCOMPARE(side(OrderSide::Buy, 10, 5), "buy");
        QCOMPARE(side(OrderSide::Buy, 10, -10), "buy_to_cover");
        QVERIFY(side(OrderSide::Buy, 11, -10).contains("close it first"));
        QCOMPARE(side(OrderSide::Sell, 10, 0), "sell_short");
        QCOMPARE(side(OrderSide::Sell, 10, -5), "sell_short");
        QCOMPARE(side(OrderSide::Sell, 10, 10), "sell");
        QVERIFY(side(OrderSide::Sell, 11, 10).contains("close it first"));
        const char* const call = "SPXW261120C05000000";
        QCOMPARE(side(OrderSide::Buy, 1, 0, call), "buy_to_open");
        QCOMPARE(side(OrderSide::Buy, 1, -1, call), "buy_to_close");
        QCOMPARE(side(OrderSide::Sell, 1, 0, call), "sell_to_open");
        QCOMPARE(side(OrderSide::Sell, 1, 1, call), "sell_to_close");

        BrokerScript tradier; // without knowing, nothing goes out
        tradier.on("GET /positions", "", 503);
        const auto placed = broker_.place_order(account(), ticket("AAPL", OrderSide::Buy, OrderType::Limit, 1, 10));
        QVERIFY(placed.error.contains("could not be read"));
        QVERIFY(tradier.made("POST ").isEmpty());
    }

    void what_only_closes_opens_nothing() {
        for (const char* source : {"exit_plan:7", "algo_exit:3", "kill_switch"}) {
            auto order = ticket("AAPL", OrderSide::Sell, OrderType::Market, 10);
            order.source = source;
            QVERIFY(refusal(order).contains("no position"));
            QCOMPARE(sent_for(order, {{"AAPL", 10, 100}}).form("side"), "sell");
        }
    }

    void order_types() {
        auto sent = sent_for(ticket("NASDAQ:AAPL", OrderSide::Buy, OrderType::Market, 10));
        QCOMPARE(sent.method, "POST");
        QCOMPARE(sent.form("class"), "equity");
        QCOMPARE(sent.form("symbol"), "AAPL");
        QCOMPARE(sent.form("quantity"), "10");
        QCOMPARE(sent.form("type"), "market");
        QCOMPARE(sent.form("duration"), "day");
        QCOMPARE(sent.form("tag"), "fin7f3a9c1e4b2d9081");
        QVERIFY(!sent.body.contains("price="));
        QVERIFY(!sent.body.contains("stop="));

        auto order = ticket("BRK.B", OrderSide::Buy, OrderType::Limit, 1, 400.126);
        order.validity = "GTC";
        sent = sent_for(order);
        QCOMPARE(sent.form("symbol"), "BRK/B");
        QCOMPARE(sent.form("type"), "limit");
        QCOMPARE(sent.form("price"), "400.13");
        QCOMPARE(sent.form("duration"), "gtc");
        QCOMPARE(sent_for(ticket("PENNY", OrderSide::Buy, OrderType::Limit, 1, 0.1234)).form("price"), "0.1234");

        sent = sent_for(ticket("AAPL", OrderSide::Buy, OrderType::StopLoss, 1, 0, 210));
        QCOMPARE(sent.form("type"), "stop");
        QCOMPARE(sent.form("stop"), "210.00");
        QVERIFY(!sent.body.contains("price="));
        sent = sent_for(ticket("AAPL", OrderSide::Buy, OrderType::StopLossLimit, 1, 211, 210));
        QCOMPARE(sent.form("type"), "stop_limit");
        QCOMPARE(sent.form("stop"), "210.00");
        QCOMPARE(sent.form("price"), "211.00");
    }

    void an_option_names_what_it_is_for() {
        const auto sent = sent_for(ticket("SPXW  261120C05000000", OrderSide::Buy, OrderType::Limit, 2, 0.755));
        QCOMPARE(sent.form("class"), "option"); // it used to go out as "equity"
        QCOMPARE(sent.form("option_symbol"), "SPXW261120C05000000");
        QCOMPARE(sent.form("symbol"), "SPX"); // which its own name does not say
        QCOMPARE(sent.form("price"), "0.76");
        QVERIFY(
            refusal(ticket("AAPL261120C00100000", OrderSide::Buy, OrderType::Limit, 1, 1)).contains("does not have"));
    }

    void what_cannot_be_ordered() {
        QVERIFY(refusal(ticket("AAPL", OrderSide::Buy, OrderType::Market, 0.5)).contains("whole shares"));
        QVERIFY(refusal(ticket("AAPL", OrderSide::Buy, OrderType::Limit, 1)).contains("price"));
        auto order = ticket("AAPL", OrderSide::Buy, OrderType::Limit, 1, 10);
        for (const char* validity : {"IOC", "OPG", "CLS", "FOK"}) {
            order.validity = validity;
            QVERIFY(refusal(order).contains("DAY or GTC"));
        }
        order.validity = "GTC";
        order.order_type = OrderType::Market;
        QVERIFY(refusal(order).contains("only for the day"));
        order = ticket("AAPL", OrderSide::Sell, OrderType::Limit, 1, 10);
        order.validity = "GTC";
        QVERIFY(refusal(order).contains("short sales"));
        QCOMPARE(sent_for(order, {{"AAPL", 1, 100}}).form("side"), "sell");
        order = ticket("AAPL", OrderSide::Buy, OrderType::Limit, 1, 10);
        order.stop_loss = 9;
        QVERIFY(refusal(order).contains("after it has filled"));
    }

    void the_sessions_outside_regular_hours() {
        QCOMPARE(TradierBroker::extended_session(QTime(6, 59)), "");
        QCOMPARE(TradierBroker::extended_session(QTime(7, 0)), "pre");
        QCOMPARE(TradierBroker::extended_session(QTime(9, 24)), "");
        QCOMPARE(TradierBroker::extended_session(QTime(12, 0)), "");
        QCOMPARE(TradierBroker::extended_session(QTime(16, 0)), "post");
        QCOMPARE(TradierBroker::extended_session(QTime(19, 55)), "");
        auto order = ticket("AAPL", OrderSide::Buy, OrderType::Limit, 1, 10);
        order.amo = true;
        const QString now =
            TradierBroker::extended_session(QDateTime::currentDateTimeUtc().toTimeZone(new_york()).time());
        const auto sent = sent_for(order);
        if (now.isEmpty())
            QVERIFY(sent.form("refused").contains("only while they run"));
        else
            QCOMPARE(sent.form("duration"), now);
        order.order_type = OrderType::Market;
        QVERIFY(refusal(order).contains("only limit orders"));
        order = ticket("SPXW261120C05000000", OrderSide::Buy, OrderType::Limit, 1, 10);
        order.amo = true;
        QVERIFY(refusal(order).contains("only limit orders for shares"));
    }

    void a_refusal_in_tradiers_words() {
        const auto told = [this](const QByteArray& body, int status) {
            BrokerScript tradier;
            script_account(tradier);
            tradier.on("POST /orders", body, status);
            const auto placed = broker_.place_order(account(), ticket("AAPL", OrderSide::Buy, OrderType::Market, 1));
            return placed.success || tradier.made("POST /orders").size() != 1 ? "sent again" : placed.error;
        };
        QCOMPARE(told(R"({"errors":{"error":["Backoffice rejected override of the order.","InitialMargin"]}})", 200),
                 "Backoffice rejected override of the order.; InitialMargin");
        QCOMPARE(told(R"({"errors":{"error":"Invalid Parameter, quantity"}})", 400), "Invalid Parameter, quantity");
        QCOMPARE(told("Quota Violation: Expires 1799200800000", 400), "Tradier takes no more requests this minute.");
        QCOMPARE(told("Invalid Access Token", 401),
                 "[TOKEN_EXPIRED] Tradier does not accept the access token any more.");
        QCOMPARE(told(R"({"fault":{"faultstring":"Access denied"}})", 403), "Access denied");
    }

    void an_order_without_an_answer_is_looked_for() {
        for (const auto& [body, status] : QList<QPair<QByteArray, int>>{{"", 0}, {"", 502}, {"{}", 200}}) {
            for (const bool there : {true, false}) {
                BrokerScript tradier;
                script_account(tradier);
                tradier.on("POST /orders", body, status);
                QJsonObject other = row(5, "buy", "market", "open", 1);
                QJsonObject ours = row(77, "buy", "market", "open", 1);
                other["tag"] = "other";
                ours["tag"] = "fin7f3a9c1e4b2d9081";
                tradier.change("GET /orders?", orders(there ? QJsonArray{other, ours} : QJsonArray{other}));
                const auto placed =
                    broker_.place_order(account(), ticket("AAPL", OrderSide::Buy, OrderType::Market, 1));
                QCOMPARE(placed.success, there);
                QCOMPARE(placed.order_id, there ? "77" : "");
                QVERIFY(there || placed.error.contains("outcome unknown"));
                QCOMPARE(tradier.made("POST /orders").size(), 1);
            }
        }
    }

    void changing_an_order() {
        BrokerScript tradier;
        tradier.on("PUT /orders/257459", kOk);
        OrderChange change;
        change.now.order_id = "257459";
        change.now.symbol = "AAPL";
        change.now.order_type = order_type_str(OrderType::StopLoss);
        change.now.quantity = 10;
        change.type = OrderType::Limit; // a stop becomes the target
        change.quantity = 10;
        change.price = 210;
        const auto changed = broker_.change_order(account(), change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "257459");
        QCOMPARE(tradier.sent.last().body, QByteArray("type=limit&price=210.00"));
        change.quantity = 5;
        QVERIFY(broker_.change_order(account(), change).error.contains("quantity"));
        change.now.order_type = "DEBIT";
        QVERIFY(broker_.change_order(account(), change).error.contains("combination"));
        QCOMPARE(tradier.sent.size(), 1);
    }

    void cancelling() {
        const QJsonObject pair{
            {"id", 9},
            {"class", "oco"},
            {"leg", QJsonArray{row(10, "sell", "limit", "open", 5), row(11, "sell", "stop", "open", 5)}}};
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /orders?",
                       orders({pair, row(2, "buy", "limit", "filled", 1), row(3, "buy", "limit", "open", 1)}));
        tradier.on("DELETE /orders/9", R"({"order":{"id":9,"status":"ok"}})");
        tradier.on("DELETE /orders/3", R"({"errors":{"error":"order already in finalized state: filled"}})", 400);
        const auto all = broker_.cancel_all_orders(account());
        QCOMPARE(all.data->total_attempted, 2); // the pair goes as a whole
        QCOMPARE(all.data->canceled_order_ids, QStringList{"9"});
        QCOMPARE(all.data->failed.first().first, "3");
        QVERIFY(all.data->failed.first().second.contains("finalized"));
        BrokerScript down;
        down.on("GET /orders?", "", 503);
        QVERIFY(!broker_.cancel_all_orders(account()).success);
    }

    void the_order_book() {
        QJsonObject limit = row(1, "buy", "limit", "partially_filled", 10, 4, 128.25);
        limit["price"] = 128.5;
        limit["create_date"] = "2026-12-28T15:25:47.000Z";
        QJsonObject option = row(2, "sell_to_open", "stop_limit", "open", 1, 0, 0, "SPY");
        option["class"] = "option";
        option["option_symbol"] = "SPY260720C00274000";
        option["price"] = 1.5;
        option["stop_price"] = 1.6;
        QJsonObject refused = row(3, "sell_short", "market", "rejected", 10, 0, 0, "BRK/B");
        refused["reason_description"] = "Sell short order cannot be placed";
        const QJsonObject pair{
            {"id", 9},
            {"class", "oco"},
            {"leg", QJsonArray{row(10, "sell", "limit", "canceled", 5), row(11, "sell", "stop", "filled", 5, 5, 120)}}};
        QJsonObject combo = row(20, "buy", "debit", "open", 1, 0, 0, "SPY");
        combo["class"] = "combo";
        combo["leg"] = QJsonArray{row(21, "buy", "debit", "open", 100), row(22, "sell_to_close", "debit", "open", 1)};
        const auto creds = account();
        BrokerScript tradier;
        tradier.on("GET /orders?", orders({limit, option, refused, pair, combo}));
        const auto book = broker_.get_orders(creds);
        QVERIFY2(book.success, qPrintable(book.error));
        const auto& o = *book.data;
        QCOMPARE(tradier.sent.last().query("limit"), "1000"); // 25 is all there is otherwise
        QCOMPARE(tradier.sent.last().query("includeTags"), "true");
        QCOMPARE(o.size(), 6);
        QCOMPARE(o[0].status, "partial");
        QCOMPARE(o[0].order_id, "1");
        QCOMPARE(o[0].side, "buy");
        QCOMPARE(o[0].order_type, order_type_str(OrderType::Limit));
        QCOMPARE(o[0].price, 128.5);
        QCOMPARE(o[0].filled_qty, 4.0);
        QCOMPARE(o[0].avg_price, 128.25);
        QCOMPARE(o[0].timestamp, "2026-12-28T15:25:47.000Z");
        QCOMPARE(o[1].symbol, "SPY260720C00274000");
        QCOMPARE(o[1].status, "trigger_pending");
        QCOMPARE(o[1].side, "sell");
        QCOMPARE(o[1].stop_price, 1.6);
        QCOMPARE(o[1].trigger_price, 1.6);
        QCOMPARE(o[1].price, 1.5);
        QCOMPARE(o[2].symbol, "BRK.B");
        QCOMPARE(o[2].status, "rejected");
        QCOMPARE(o[2].message, "Sell short order cannot be placed");
        QCOMPARE(o[3].order_id, "10"); // both orders of a pair
        QCOMPARE(o[3].status, "cancelled");
        QCOMPARE(o[4].status, "filled");
        QCOMPARE(o[5].order_id, "20"); // a combination is one order
        QCOMPARE(o[5].order_type, "DEBIT");

        const auto fills = broker_.get_fills(creds); // the partly filled one is not over yet
        QCOMPARE(fills.data->size(), 1);
        QCOMPARE(fills.data->first().order_id, "11");
        QCOMPARE(fills.data->first().quantity, 5.0);
        QCOMPARE(fills.data->first().price, 120.0);
        QCOMPARE(fills.data->first().side, OrderSide::Sell);
    }

    void one_order_none_and_no_answer() {
        const auto book = [this](const QByteArray& body, int status = 200) {
            BrokerScript tradier;
            tradier.on("GET /orders?", body, status);
            return broker_.get_orders(account());
        };
        QCOMPARE(book(R"({"orders":{"order":{"id":1,"symbol":"AAPL","side":"buy","type":"market","status":"open"}}})")
                     .data->size(),
                 1);
        QVERIFY(book(R"({"orders":"null"})").success);
        QVERIFY(book(R"({"orders":"null"})").data->isEmpty());
        QVERIFY(!book("{}").success);
        QVERIFY(!book("", 500).success);
        QVERIFY(book("Invalid Access Token", 401).error.startsWith("[TOKEN_EXPIRED]"));
    }

    // ── Positions and money ──

    void what_is_held() {
        const auto creds = account();
        BrokerScript tradier;
        // 100 shares since yesterday, of which 40 were sold today; 2 calls bought today; short since
        // yesterday; and one that was bought and sold today.
        tradier.on("GET /positions",
                   positions({{"AAPL", 60, 6000}, {"AAPL261120C00250000", 2, 600}, {"TSLA", -10, -3000}}));
        QJsonObject call = row(2, "buy_to_open", "market", "filled", 2, 2, 3);
        call["option_symbol"] = "AAPL261120C00250000";
        QJsonObject old = row(5, "buy", "market", "filled", 500, 500, 1, "OLD");
        old["transaction_date"] = "2026-05-01T14:00:00.000Z";
        tradier.on("GET /orders?", orders({row(1, "sell", "market", "filled", 40, 40, 108), call,
                                           row(3, "buy", "market", "filled", 10, 10, 50, "MSFT"),
                                           row(4, "sell", "market", "filled", 10, 10, 45, "MSFT"), old}));
        tradier.on("GET /markets/quotes",
                   quotes({quote("AAPL", 110, 105),
                           quote("AAPL261120C00250000", 4, 2, {{"type", "option"}, {"contract_size", 100}}),
                           quote("TSLA", 330, 320, {{"exch", "N"}}), quote("MSFT", 46, 48)}));
        const auto book = broker_.get_positions(creds);
        QVERIFY2(book.success, qPrintable(book.error));
        QHash<QString, BrokerPosition> by;
        for (const auto& p : *book.data)
            by.insert(p.symbol, p);
        QCOMPARE(by.size(), 4);

        const BrokerPosition& apple = by["AAPL"];
        QCOMPARE(apple.quantity, 60.0);
        QCOMPARE(apple.avg_price, 100.0);
        QCOMPARE(apple.ltp, 110.0);
        QCOMPARE(apple.pnl, 600.0);
        QCOMPARE(apple.multiplier, 1.0);
        QCOMPARE(apple.exchange, "NASDAQ");
        QVERIFY(std::abs(apple.pnl_pct - 10) < 1e-9);
        QCOMPARE(*apple.day_pnl, 60.0 * 5 + 40 * 3);

        const BrokerPosition& option = by["AAPL261120C00250000"];
        QCOMPARE(option.avg_price, 3.0); // per share: 600 dollars are for two contracts of a hundred
        QCOMPARE(option.ltp, 4.0);
        QCOMPARE(option.multiplier, 100.0);
        QCOMPARE(option.pnl, 200.0);
        QCOMPARE(gain_per_point(option) * (option.ltp - option.avg_price), option.pnl);
        QVERIFY(std::abs(option.pnl_pct - 100.0 / 3) < 1e-9);
        QCOMPARE(*option.day_pnl, 200.0); // bought today: yesterday's close does not matter

        const BrokerPosition& tesla = by["TSLA"];
        QCOMPARE(tesla.quantity, -10.0);
        QCOMPARE(tesla.side, "SHORT");
        QCOMPARE(tesla.avg_price, 300.0);
        QCOMPARE(tesla.pnl, -300.0);
        QCOMPARE(*tesla.day_pnl, -100.0);
        QCOMPARE(tesla.exchange, "NYSE");

        QCOMPARE(by["MSFT"].quantity, 0.0); // closed today
        QCOMPARE(*by["MSFT"].day_pnl, -50.0);
        QCOMPARE(broker_.product_from_wire(apple.product_type), broker_.profile().product_types.first().value);

        // A share is counted once: the positions are the list that counts.
        QVERIFY(broker_.get_holdings(creds).success);
        QVERIFY(broker_.get_holdings(creds).data->isEmpty());
    }

    void without_prices_or_orders() {
        BrokerScript tradier;
        tradier.on("GET /positions", R"({"positions":{"position":{"symbol":"AAPL","quantity":60,"cost_basis":6000}}})");
        tradier.on("GET /orders?", "", 503);
        tradier.on("GET /markets/quotes", quotes({quote("AAPL", 110, 105)}));
        const auto book = broker_.get_positions(account());
        QCOMPARE(book.data->size(), 1); // a single one comes without a list
        QCOMPARE(book.data->first().pnl, 600.0);
        QVERIFY(!book.data->first().day_pnl.has_value()); // what was traded today is not known
        tradier.change("GET /positions", "", 503);
        QVERIFY(!broker_.get_positions(account()).success);
        tradier.change("GET /positions", R"({"positions":"null"})");
        QVERIFY(broker_.get_positions(account()).data->isEmpty());
    }

    void money() {
        BrokerScript tradier;
        tradier.on("GET /balances",
                   R"({"balances":{"total_equity":17798.36,"account_type":"margin","current_requirement":2557,
            "long_market_value":11434.5,"margin":{"option_buying_power":6363.86,"stock_buying_power":12727.72}}})");
        const auto margin = broker_.get_funds(account());
        QCOMPARE(margin.data->total_balance, 17798.36);
        QCOMPARE(margin.data->available_balance, 12727.72);
        QCOMPARE(margin.data->used_margin, 2557.0);
        tradier.change("GET /balances", R"({"balances":{"total_equity":5000,"account_type":"cash",
            "cash":{"cash_available":0,"unsettled_funds":1310}}})");
        QCOMPARE(broker_.get_funds(account()).data->available_balance, 0.0); // no money is no reason to look elsewhere
        tradier.change("GET /balances", "Invalid Access Token", 401);
        QCOMPARE(broker_.validate_session(account()).status, SessionCheck::Status::Expired);
        tradier.change("GET /balances", "Quota Violation: Expires 1799200800000", 400);
        QCOMPARE(broker_.validate_session(account()).status, SessionCheck::Status::Inconclusive);
    }

    void what_an_order_would_need() {
        BrokerScript tradier;
        script_account(tradier);
        tradier.on("POST /orders",
                   R"({"order":{"status":"ok","commission":0,"cost":332.79,"fees":0,"symbol":"AAPL","quantity":1,
            "side":"buy","result":true,"order_cost":332.79,"margin_change":166.395,"day_trades":0}})");
        const auto order = ticket("AAPL", OrderSide::Buy, OrderType::Market, 1);
        QCOMPARE(broker_.get_order_margins(account(), order).data->total, 166.395);
        tradier.change("POST /orders", R"({"order":{"status":"ok","cost":332.79,"result":true}})");
        QCOMPARE(broker_.get_order_margins(account(), order).data->total, 332.79);
        tradier.change("POST /orders", R"({"errors":{"error":"InitialMargin"}})");
        QCOMPARE(broker_.get_order_margins(account(), order).error, "InitialMargin");
        QCOMPARE(tradier.made("POST /orders").size(), 3);
        for (const SentRequest& s : tradier.made("POST /orders"))
            QCOMPARE(s.form("preview"), "true"); // without it these would be orders
    }

    // ── Closing ──

    static BrokerPosition held(const char* symbol, double quantity) {
        BrokerPosition position;
        position.symbol = symbol;
        position.quantity = quantity;
        position.side = quantity > 0 ? "LONG" : "SHORT";
        return position;
    }

    void closing_a_position() {
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /positions", positions({{"AAPL", 10.02, 100}, {"TSLA", -5, -100}}));
        tradier.on("POST /orders", kOk);
        auto closed = broker_.close(account(), held("AAPL", 10.02));
        QVERIFY2(closed.success, qPrintable(closed.error));
        SentRequest sent = tradier.made("POST /orders").last();
        QCOMPARE(sent.form("side"), "sell");
        QCOMPARE(sent.form("quantity"), "10");
        QCOMPARE(sent.form("type"), "market");
        QVERIFY(closed.note.contains("0.02"));
        closed = broker_.close(account(), held("TSLA", -5));
        sent = tradier.made("POST /orders").last();
        QCOMPARE(sent.form("side"), "buy_to_cover");
        QCOMPARE(sent.form("quantity"), "5");
        QVERIFY(closed.note.isEmpty());
        QVERIFY(tradier.made("DELETE ").isEmpty());
    }

    void exit_orders_go_with_the_position() {
        const QJsonObject pair{
            {"id", 9},
            {"class", "oco"},
            {"leg", QJsonArray{row(10, "sell", "limit", "open", 10), row(11, "sell", "stop", "open", 10)}}};
        const auto creds = account();
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /positions", positions({{"AAPL", 10, 100}}));
        tradier.change("GET /orders?", orders({pair, row(12, "buy", "limit", "open", 5)}));
        QVERIFY(broker_.close(creds, held("AAPL", 4)).error.contains("waiting to close")); // it would strip the rest
        QVERIFY(tradier.made("DELETE ").isEmpty());

        tradier.on("GET /orders?", orders({row(12, "buy", "limit", "open", 5)})); // after they are cancelled
        tradier.on("DELETE /orders/9", R"({"order":{"id":9,"status":"ok"}})");
        tradier.on("POST /orders", kOk);
        QVERIFY(broker_.close(account(), held("AAPL", 10)).success);
        QCOMPARE(tradier.made("DELETE ").size(), 1); // not the order that would add to it
        QCOMPARE(tradier.made("POST /orders").size(), 1);

        BrokerScript other;
        script_account(other);
        other.change("GET /positions", positions({{"AAPL", 10, 100}}));
        other.change("GET /orders?", orders({pair}));
        other.on("GET /orders?", orders({}));
        other.on("DELETE /orders/9", R"({"order":{"id":9,"status":"ok"}})");
        other.on("POST /orders", R"({"errors":{"error":"TradingDeniedForSecurity"}})");
        const auto closed = broker_.close(account(), held("AAPL", 10));
        QVERIFY(closed.error.startsWith("TradingDeniedForSecurity"));
        QVERIFY(closed.error.contains("without a stop"));
    }

    // ── Trigger orders ──

    static GttOrder exits(OrderSide side, double stop, double target, double quantity = 10) {
        GttOrder order;
        order.symbol = "AAPL";
        order.last_price = 100;
        if (stop > 0)
            order.triggers.append({stop, 0, quantity, side, OrderType::Market, ProductType::Margin});
        if (target > 0)
            order.triggers.append({target, target, quantity, side, OrderType::Limit, ProductType::Margin});
        return order;
    }

    void a_stop_and_a_target_cancel_each_other() {
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /positions", positions({{"AAPL", 10, 1000}}));
        tradier.on("POST /orders", R"({"order":{"id":9,"status":"ok"}})");
        const auto creds = account();
        auto placed = broker_.gtt_place(creds, exits(OrderSide::Sell, 90, 120));
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "9");
        const SentRequest sent = tradier.made("POST /orders").last();
        QCOMPARE(sent.form("class"), "oco");
        QCOMPARE(sent.form("duration"), "gtc");
        QCOMPARE(sent.form("type[0]"), "stop");
        QCOMPARE(sent.form("stop[0]"), "90.00");
        QCOMPARE(sent.form("type[1]"), "limit");
        QCOMPARE(sent.form("price[1]"), "120.00");
        for (const char* index : {"[0]", "[1]"}) {
            QCOMPARE(sent.form(QString("symbol") + index), "AAPL");
            QCOMPARE(sent.form(QString("side") + index), "sell");
            QCOMPARE(sent.form(QString("quantity") + index), "10");
        }
        QVERIFY(sent.form("tag").startsWith("exit-"));

        // It rests over night, and then the list of the day may not have it.
        const QJsonObject pair{
            {"id", 9},
            {"class", "oco"},
            {"leg", QJsonArray{row(10, "sell", "stop", "open", 10), row(11, "sell", "limit", "open", 10)}}};
        tradier.on("GET /orders/9?", QJsonDocument(QJsonObject{{"order", pair}}).toJson());
        auto list = broker_.gtt_list(creds);
        QVERIFY2(list.success, qPrintable(list.error));
        QCOMPARE(list.data->size(), 1);
        QCOMPARE(list.data->first().gtt_id, "9");
        QCOMPARE(list.data->first().status, "active");
        QCOMPARE(list.data->first().type, GttOrderType::OCO);
        tradier.change("GET /orders/9?", "", 503); // not known is not gone
        QVERIFY(!broker_.gtt_list(creds).success);
        tradier.change("GET /orders/9?", R"({"order":{"id":9,"class":"oco","leg":[
            {"id":10,"type":"stop","side":"sell","status":"filled","stop_price":90},{"id":11,"type":"limit","side":"sell","status":"canceled"}]}})");
        list = broker_.gtt_list(creds);
        QCOMPARE(list.data->first().status, "triggered");
        const auto asked = tradier.made("GET /orders/9?").size();
        QVERIFY(broker_.gtt_list(creds).data->isEmpty()); // it is over: nothing to ask for any more
        QCOMPARE(tradier.made("GET /orders/9?").size(), asked);
    }

    void trigger_orders_in_the_list_of_the_day() {
        QJsonObject stop = row(30, "buy_to_cover", "stop", "open", 5);
        stop["stop_price"] = 110;
        stop["tag"] = "exit-fin1";
        QJsonObject plain = row(31, "sell", "stop", "open", 5);
        plain["stop_price"] = 80;
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /orders?", orders({stop, plain}));
        const auto list = broker_.gtt_list(account());
        QCOMPARE(list.data->size(), 1); // an order of the user's own is none
        QCOMPARE(list.data->first().gtt_id, "30");
        QCOMPARE(list.data->first().type, GttOrderType::Single);
        QCOMPARE(list.data->first().triggers.first().trigger_price, 110.0);
        QCOMPARE(list.data->first().triggers.first().side, OrderSide::Buy);
    }

    void a_single_trigger() {
        BrokerScript tradier;
        script_account(tradier);
        tradier.change("GET /positions", positions({{"AAPL", -10, -1000}}));
        tradier.on("POST /orders", kOk);
        QVERIFY(broker_.gtt_place(account(), exits(OrderSide::Buy, 110, 0)).success); // above a short: its stop
        SentRequest sent = tradier.made("POST /orders").last();
        QCOMPARE(sent.form("class"), "equity");
        QCOMPARE(sent.form("side"), "buy_to_cover");
        QCOMPARE(sent.form("type"), "stop");
        QCOMPARE(sent.form("stop"), "110.00");
        QVERIFY(broker_.gtt_place(account(), exits(OrderSide::Buy, 0, 90)).success);
        sent = tradier.made("POST /orders").last();
        QCOMPARE(sent.form("type"), "limit");
        QCOMPARE(sent.form("price"), "90.00");
        GttOrder limited = exits(OrderSide::Buy, 110, 0);
        limited.triggers.first().order_type = OrderType::Limit;
        limited.triggers.first().limit_price = 111;
        QVERIFY(broker_.gtt_place(account(), limited).success);
        QCOMPARE(tradier.made("POST /orders").last().form("type"), "stop_limit");
        QCOMPARE(tradier.made("POST /orders").last().form("price"), "111.00");
        const auto count = tradier.made("POST /orders").size();
        QVERIFY(broker_.gtt_place(account(), exits(OrderSide::Buy, 110, 0, 11)).error.contains("no position"));
        QVERIFY(broker_.gtt_place(account(), exits(OrderSide::Sell, 90, 0)).error.contains("no position"));
        QCOMPARE(tradier.made("POST /orders").size(), count);
    }

    void moving_a_stop() {
        QJsonObject stop = row(10, "sell", "stop", "open", 10);
        stop["stop_price"] = 90;
        QJsonObject target = row(11, "sell", "limit", "open", 10);
        target["price"] = 120;
        const QByteArray pair =
            QJsonDocument(
                QJsonObject{{"order", QJsonObject{{"id", 9}, {"class", "oco"}, {"leg", QJsonArray{target, stop}}}}})
                .toJson();
        BrokerScript tradier;
        tradier.on("GET /orders/9?", pair);
        tradier.on("PUT /orders/10", R"({"order":{"id":10,"status":"ok"}})");
        tradier.on("PUT /orders/11", R"({"order":{"id":11,"status":"ok"}})");
        auto moved = broker_.gtt_modify(account(), "9", exits(OrderSide::Sell, 95, 125));
        QVERIFY2(moved.success, qPrintable(moved.error));
        QCOMPARE(moved.data->gtt_id, "9"); // it keeps its number
        const auto sent = tradier.made("PUT ");
        QCOMPARE(sent.size(), 2);
        QCOMPARE(sent[0].body, QByteArray("type=stop&stop=95.00")); // the stop first
        QCOMPARE(sent[1].body, QByteArray("type=limit&price=125.00"));
        QVERIFY(broker_.gtt_modify(account(), "9", exits(OrderSide::Sell, 95, 0)).error.contains("add or take away"));
        QVERIFY(broker_.gtt_modify(account(), "9", exits(OrderSide::Sell, 95, 125, 5)).error.contains("quantity"));
        tradier.change("PUT /orders/11", R"({"errors":{"error":"OrderContingentChangeNotAllowed"}})");
        moved = broker_.gtt_modify(account(), "9", exits(OrderSide::Sell, 95, 125));
        QVERIFY(moved.error.contains("the target was not"));
        tradier.on("DELETE /orders/9", R"({"order":{"id":9,"status":"ok"}})");
        QVERIFY(broker_.gtt_cancel(account(), "9").success);
    }

    // ── Market data ──

    void prices() {
        BrokerScript tradier;
        tradier.on("GET /markets/quotes", R"({"quotes":{"quote":[
            {"symbol":"AAPL","description":"Apple Inc","exch":"Q","type":"stock","last":273.47,"change":-1.78,"volume":47994892,
             "open":275,"high":275.73,"low":271.7,"close":273.47,"bid":273.53,"ask":273.59,"change_percentage":-0.65,
             "trade_date":1762982100011,"prevclose":275.25,"bidsize":100,"asksize":200},
            {"symbol":"BRK/B","exch":"N","type":"stock","last":500,"prevclose":null,"open":null}],"unmatched_symbols":{"symbol":"NOPE"}}})");
        const auto got = broker_.get_quotes(account(), {"NASDAQ:AAPL", "NOPE", "BRK.B", "AAPL"});
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(tradier.sent.size(), 1);
        QCOMPARE(tradier.sent.first().query("symbols"), "AAPL,NOPE,BRK/B");
        QCOMPARE(got.data->size(), 3);
        const BrokerQuote& apple = got.data->at(0);
        QCOMPARE(apple.symbol, "NASDAQ:AAPL"); // as asked
        QCOMPARE(apple.exchange, "NASDAQ");
        QCOMPARE(apple.ltp, 273.47);
        QCOMPARE(apple.close, 275.25); // the previous session's: "close" is today's
        QVERIFY(std::abs(apple.change + 1.78) < 1e-9);
        QCOMPARE(apple.bid, 273.53);
        QCOMPARE(apple.ask_size, 200.0);
        QCOMPARE(apple.timestamp, 1762982100011LL); // of the trade, not of the question
        QCOMPARE(got.data->at(1).symbol, "BRK.B");
        QCOMPARE(got.data->at(1).change, 0.0); // yesterday's close is not known
        tradier.change("GET /markets/quotes", "Unauthorized", 401);
        const auto refused = broker_.get_quotes(account(), {"AAPL"});
        QVERIFY(!refused.success);
        QVERIFY(!refused.error.contains("TOKEN_EXPIRED")); // market data may be a matter of its own
    }

    static QByteArray minutes(const QDateTime& start, int count, int step) {
        QJsonArray rows;
        for (int i = 0; i < count; ++i) {
            const QDateTime time = start.addSecs(60 * step * i);
            rows.append(QJsonObject{{"timestamp", time.toSecsSinceEpoch()},
                                    {"open", 100 + i},
                                    {"high", 101 + i},
                                    {"low", 99 + i},
                                    {"close", 100.5 + i},
                                    {"volume", 10}});
        }
        return QJsonDocument(QJsonObject{{"series", QJsonObject{{"data", rows}}}}).toJson();
    }

    void bars_of_minutes() {
        const QDateTime opening(QDate(2026, 12, 2), QTime(9, 30), new_york());
        BrokerScript tradier;
        tradier.on("GET /markets/timesales", minutes(opening, 26, 15));
        auto got = broker_.get_history(account(), "AAPL", "15m", "2026-12-01", "2026-12-02");
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.data->size(), 26);
        QCOMPARE(got.data->first().timestamp, 1796221800000LL); // half past nine in New York
        const SentRequest& sent = tradier.sent.first();
        QCOMPARE(sent.query("interval"), "15min");
        QCOMPARE(sent.query("start"), "2026-12-01 09:30");
        QCOMPARE(sent.query("end"), "2026-12-02 16:00");
        QCOMPARE(sent.query("session_filter"), "open");

        got = broker_.get_history(account(), "AAPL", "60", "2026-12-01", "2026-12-02"); // which it has not itself
        QCOMPARE(got.data->size(), 7);
        const BrokerCandle& first = got.data->first();
        QCOMPARE(first.timestamp, opening.toMSecsSinceEpoch());
        QCOMPARE(first.open, 100.0);
        QCOMPARE(first.high, 104.0);
        QCOMPARE(first.low, 99.0);
        QCOMPARE(first.close, 103.5);
        QCOMPARE(first.volume, 40.0);
        QCOMPARE(got.data->last().timestamp, opening.addSecs(6 * 3600).toMSecsSinceEpoch());
        QCOMPARE(broker_.get_history(account(), "AAPL", "4h", "2026-12-01", "2026-12-02").data->size(), 2);
        QCOMPARE(tradier.sent.last().query("interval"), "15min");
        QVERIFY(broker_.get_history(account(), "AAPL", "10", "2026-12-01", "2026-12-02").success);
        QCOMPARE(tradier.sent.last().query("interval"), "5min");
        QVERIFY(broker_.get_history(account(), "AAPL", "3m", "2026-12-01", "2026-12-02").success);
        QCOMPARE(tradier.sent.last().query("interval"), "1min");
        for (const char* other : {"tick", "", "2D", "12h"})
            QVERIFY(
                broker_.get_history(account(), "AAPL", other, "2026-12-01", "2026-12-02").error.contains("no bars"));
    }

    void minutes_of_many_weeks() {
        const QDateTime late(QDate(2026, 12, 2), QTime(9, 30), new_york());
        BrokerScript tradier;
        tradier.on("GET /markets/timesales", minutes(late, 3, 1));
        tradier.on("GET /markets/timesales", minutes(late.addDays(-20), 2, 1));
        tradier.on("GET /markets/timesales", R"({"series":null})"); // older than what Tradier keeps
        const auto got = broker_.get_history(account(), "AAPL", "1", "2026-06-01", "2026-12-02");
        QCOMPARE(got.data->size(), 5);
        QCOMPARE(got.data->first().timestamp, late.addDays(-20).toMSecsSinceEpoch());
        QCOMPARE(got.data->last().timestamp, late.addSecs(120).toMSecsSinceEpoch());
        QCOMPARE(tradier.sent.size(), 3);
        QCOMPARE(tradier.sent[0].query("start"), "2026-11-13 09:30");
        QCOMPARE(tradier.sent[1].query("end"), "2026-11-12 16:00");
        BrokerScript broken; // a piece that could not be read is no shorter history
        broken.on("GET /markets/timesales", minutes(late, 3, 1));
        broken.on("GET /markets/timesales", "", 503);
        QVERIFY(!broker_.get_history(account(), "AAPL", "1", "2026-06-01", "2026-12-02").success);
    }

    void bars_of_days() {
        const QDateTime today = in_session();
        const QDate day = today.date();
        const QDate before = day.addDays(day.dayOfWeek() == Qt::Monday ? -3 : -1);
        const auto midnight = [](const QDate& d) { return QDateTime(d, QTime(0, 0), new_york()).toMSecsSinceEpoch(); };
        const QByteArray history =
            QByteArray(R"({"history":{"day":[{"date":"2020-01-02","open":76.84,"high":77.15,"low":76.19,"close":77.05,
            "volume":53852941},{"date":"BEFORE","open":76.17,"high":76.62,"low":75.56,"close":76.08,"volume":55385580}]}})")
                .replace("BEFORE", before.toString(Qt::ISODate).toLatin1());
        BrokerScript tradier;
        tradier.on("GET /markets/history", history);
        tradier.on("GET /markets/quotes", quotes({quote("AAPL", 80, 76.08,
                                                        {{"open", 77},
                                                         {"high", 81},
                                                         {"low", 75},
                                                         {"volume", 5},
                                                         {"close", QJsonValue::Null},
                                                         {"trade_date", today.toMSecsSinceEpoch()}})}));
        const QString end = QDate::currentDate().addDays(1).toString(Qt::ISODate);
        auto got = broker_.get_history(account(), "AAPL", "D", "2020-01-01", end);
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.data->size(), 3);
        QCOMPARE(got.data->at(0).timestamp, midnight(QDate(2020, 1, 2)));
        QCOMPARE(got.data->at(1).close, 76.08);
        QCOMPARE(got.data->at(2).timestamp, midnight(day)); // the running day is not in the history yet
        QCOMPARE(got.data->at(2).open, 77.0);
        QCOMPARE(got.data->at(2).close, 80.0);
        QCOMPARE(tradier.made("GET /markets/history").last().query("interval"), "daily");

        got = broker_.get_history(account(), "AAPL", "W", "2020-01-02", end);
        QCOMPARE(tradier.made("GET /markets/history").last().query("start"), "2019-12-30"); // the whole week
        QCOMPARE(got.data->first().timestamp, midnight(QDate(2019, 12, 30)));
        QCOMPARE(got.data->last().close, 80.0);
        got = broker_.get_history(account(), "AAPL", "M", "2020-01-15", end);
        QCOMPARE(got.data->first().timestamp, midnight(QDate(2020, 1, 1)));
        got = broker_.get_history(account(), "AAPL", "D", "2020-01-01", "2020-01-31"); // a past stretch stays one
        QVERIFY(got.data->last().timestamp < midnight(day));
    }

    void the_strikes_around_the_price() {
        QJsonArray options;
        for (const double strike : {190.0, 200.0, 210.0, 220.0, 230.0}) {
            for (const char* type : {"call", "put"})
                options.append(QJsonObject{{"symbol", QString("AAPL_%1_%2").arg(type).arg(strike)},
                                           {"strike", strike},
                                           {"option_type", type},
                                           {"last", 5},
                                           {"prevclose", 4},
                                           {"close", QJsonValue::Null},
                                           {"open_interest", 8249},
                                           {"bid", 4.9},
                                           {"ask", 5.1}});
        }
        BrokerScript tradier;
        tradier.on("GET /markets/options/chains",
                   QJsonDocument(QJsonObject{{"options", QJsonObject{{"option", options}}}}).toJson());
        tradier.on("GET /markets/quotes", quotes({quote("AAPL", 211, 210)}));
        auto chain = broker_.get_option_chain(account(), "AAPL", "NASDAQ", "2026-12-18", 3);
        QVERIFY2(chain.success, qPrintable(chain.error));
        QCOMPARE(chain.data->size(), 3);
        QCOMPARE(chain.data->at(0).strike_price, 200.0); // around 211, not in the middle of the list
        QCOMPARE(chain.data->at(2).strike_price, 220.0);
        const OptionChainEntry& middle = chain.data->at(1);
        QCOMPARE(middle.ce_symbol, "AAPL_call_210");
        QCOMPARE(middle.pe_symbol, "AAPL_put_210");
        QCOMPARE(middle.ce_quote.oi, 8249);
        QCOMPARE(middle.ce_quote.close, 4.0);
        QCOMPARE(tradier.sent.first().query("expiration"), "2026-12-18");
        QCOMPARE(broker_.get_option_chain(account(), "AAPL", "NASDAQ", "2026-12-18").data->size(), 5);
        tradier.change("GET /markets/options/chains", R"({"options":null})"); // which Tradier does not call an error
        QVERIFY(broker_.get_option_chain(account(), "AAPL", "NASDAQ", "2026-12-19").error.contains("no options"));
    }

    void the_calendar_and_the_clock() {
        BrokerScript tradier;
        tradier.on("GET /markets/calendar", R"({"calendar":{"month":2,"year":2027,"days":{"day":[
            {"date":"2027-02-01","status":"open","premarket":{"start":"04:00","end":"09:30"},"open":{"start":"09:30","end":"16:00"},
             "postmarket":{"start":"16:00","end":"20:00"}},
            {"date":"2027-02-06","status":"closed","description":"Market is closed"},
            {"date":"2027-02-20","status":"open","open":{"start":"09:30","end":"13:00"}}]}}})");
        const auto days = broker_.get_calendar(account(), "2027-01-20", "2027-02-10");
        QCOMPARE(tradier.sent.size(), 2); // a month at a time
        QCOMPARE(days.data->size(), 2);   // the script answers the same for both
        QCOMPARE(days.data->first().date, "2027-02-01");
        QCOMPARE(days.data->first().open, "09:30");
        QCOMPARE(days.data->first().close, "16:00");
        QCOMPARE(days.data->first().session_open, "04:00");
        QCOMPARE(days.data->first().session_close, "20:00");
        tradier.on("GET /markets/clock",
                   R"({"clock":{"date":"2026-01-21","description":"Market is open from 09:30 to 16:00",
            "state":"open","timestamp":1769019628,"next_state":"postmarket","next_change":"16:00"}})");
        const auto clock = broker_.get_clock(account());
        QVERIFY(clock.data->is_open);
        QCOMPARE(clock.data->next_close, "2026-01-21T21:00:00Z");
        QCOMPARE(clock.data->next_open, "");
        QCOMPARE(clock.data->timestamp, "2026-01-21T18:20:28Z");
    }

    void what_the_ticket_may_offer() {
        const BrokerProfile profile = broker_.profile();
        QCOMPARE(profile.validities, (QStringList{"DAY", "GTC"}));
        QVERIFY(profile.after_market_orders);
        QVERIFY(profile.trigger_orders && profile.trigger_orders_oco);
        QVERIFY(!profile.supports_bracket_sl_tp); // place_order() refuses them, see order types
        QCOMPARE(profile.product_types.size(), 1);
        QVERIFY(profile.credential_fields.first().secret);
        for (const char* wire : {"", "day", "gtc", "margin"})
            QCOMPARE(broker_.product_from_wire(wire), profile.product_types.first().value);
    }
};

QTEST_GUILESS_MAIN(TstBrokerTradier)
#include "tst_broker_tradier.moc"

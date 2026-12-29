// The Zerodha adapter and its sign-in, against the sample answers Zerodha publishes
// (https://github.com/zerodha/kiteconnect-mocks).

#include "BrokerTestKit.h"
#include "ScriptedBrokerServer.h"
#include "trading/brokers/BrokerTokenUtil.h"
#include "trading/brokers/zerodha/ZerodhaAutoLogin.h"
#include "trading/brokers/zerodha/ZerodhaBroker.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QTest>

using namespace fincept::trading;

namespace {

constexpr const char* kKiteReference = "fin7f3a9c1e4b2d90817";

QByteArray kite_data(const QJsonValue& data) {
    return QJsonDocument(QJsonObject{{"status", "success"}, {"data", data}}).toJson();
}

QByteArray kite_refusal(const char* type, const char* message) {
    return QJsonDocument(
               QJsonObject{{"status", "error"}, {"message", message}, {"error_type", type}, {"data", QJsonValue()}})
        .toJson();
}

QJsonObject kite_with(QJsonObject row, const QJsonObject& more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        row.insert(it.key(), it.value());
    return row;
}

QJsonObject kite_order(const QJsonObject& more) {
    return kite_with(
        {
            {"order_id", "300000000000000"},
            {"exchange_order_id", "400000000000000"},
            {"parent_order_id", QJsonValue()},
            {"status", "OPEN"},
            {"status_message", QJsonValue()},
            {"order_timestamp", "2026-06-17 10:07:55"},
            {"variety", "regular"},
            {"exchange", "NSE"},
            {"tradingsymbol", "IOC"},
            {"instrument_token", 415745},
            {"order_type", "LIMIT"},
            {"transaction_type", "BUY"},
            {"validity", "DAY"},
            {"product", "CNC"},
            {"quantity", 10},
            {"disclosed_quantity", 0},
            {"price", 109.4},
            {"trigger_price", 0},
            {"average_price", 0},
            {"filled_quantity", 0},
            {"pending_quantity", 10},
            {"tag", QJsonValue()},
        },
        more);
}

QJsonObject kite_listed_gtt(const QJsonObject& more) {
    const auto leg = [](double price) {
        return QJsonObject{{"exchange", "NSE"},     {"tradingsymbol", "IOC"},     {"product", "CNC"},
                           {"order_type", "LIMIT"}, {"transaction_type", "SELL"}, {"quantity", 10},
                           {"price", price},        {"result", QJsonValue()}};
    };
    const QJsonObject condition{{"exchange", "NSE"},
                                {"last_price", 109.35},
                                {"tradingsymbol", "IOC"},
                                {"trigger_values", QJsonArray{102.0, 118.5}},
                                {"instrument_token", 415745}};
    return kite_with({{"id", 346576505},
                      {"type", "two-leg"},
                      {"created_at", "2026-06-17 15:13:22"},
                      {"updated_at", "2026-06-17 15:15:08"},
                      {"expires_at", "2027-06-17 00:00:00"},
                      {"status", "active"},
                      {"condition", condition},
                      {"orders", QJsonArray{leg(101.5), leg(118.5)}}},
                     more);
}

qint64 kite_test_ms(const QString& time) {
    return QDateTime::fromString(time + "+05:30", Qt::ISODate).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerZerodha : public QObject {
    Q_OBJECT

    BrokerCredentials creds_{
        .broker_id = "zerodha", .api_key = "KEY", .api_secret = "SECRET", .access_token = "TOKEN", .user_id = "XX0000"};

    // Prices are rationed per API key: a test that asks more than once uses another key each time.
    BrokerCredentials another_key() {
        static int count = 0;
        BrokerCredentials creds = creds_;
        creds.api_key = QString("KEY%1").arg(++count);
        return creds;
    }

    static void list_instruments() {
        add_listing("IOC", "NSE", "IOC", "NSE", 415745);
        add_listing("M&M", "NSE", "M&M", "NSE", 519937).tick_size = 0.1;
        add_listing("SBIN", "BSE", "SBIN", "BSE", 128028676);
        add_listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 256265, InstrumentType::INDEX);
        add_listing("NIFTY29DEC2626000CE", "NFO", "NIFTY26DEC26000CE", "NFO", 11226882, InstrumentType::CE);
        add_listing("GOLDGUINEA31DEC26FUT", "MCX", "GOLDGUINEA26DECFUT", "MCX", 53505799, InstrumentType::FUT)
            .tick_size = 1;
        add_listing("USDINR29JAN27FUT", "CDS", "USDINR27JANFUT", "CDS", 412675, InstrumentType::FUT).tick_size = 0.0025;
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
        o.client_order_id = kKiteReference;
        return o;
    }

    static GttOrder guard(double stop, double target) {
        GttOrder o;
        o.symbol = "IOC";
        o.exchange = "NSE";
        o.last_price = 109.35;
        for (const double trigger : {stop, target}) {
            if (trigger > 0)
                o.triggers.append(
                    {.trigger_price = trigger, .limit_price = trigger, .quantity = 10, .side = OrderSide::Sell});
        }
        o.type = o.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
        return o;
    }

  private slots:
    void signs_in_with_a_request_token() {
        FakeBrokerServer server;
        server.answer(
            "/session/token",
            kite_data(QJsonObject{
                {"user_id", "XX0000"}, {"email", "x@example.org"}, {"access_token", "NEW"}, {"public_token", "P"}}));
        ZerodhaBroker broker;
        auto session =
            broker.exchange_token("KEY", "SECRET", "https://127.0.0.1:5010/?request_token=abc123&action=login");
        QVERIFY2(session.success, qPrintable(session.error));
        QCOMPARE(session.access_token, "NEW");
        QCOMPARE(session.user_id, "XX0000");
        QCOMPARE(token_expires_at_of(session.additional_data), next_ist_flush_epoch(6, 0));
        QVERIFY(!session.additional_data.contains("example"));
        const SentRequest sent = server.sent.first();
        QCOMPARE(sent.url, "https://api.kite.trade/session/token");
        QCOMPARE(sent.form("api_key"), "KEY");
        QCOMPARE(sent.form("request_token"), "abc123");
        QCOMPARE(sent.form("checksum"),
                 QCryptographicHash::hash("KEYabc123SECRET", QCryptographicHash::Sha256).toHex());
        QVERIFY(!sent.headers.contains("Authorization"));

        server.answer("/session/token", kite_refusal("TokenException", "Token is invalid or has expired."), 403);
        session = broker.exchange_token("KEY", "SECRET", "abc123");
        QVERIFY(session.error.contains("works once"));
        QVERIFY(!session.error.contains("TOKEN_EXPIRED")); // nobody is signed in yet
        QVERIFY(broker.exchange_token("KEY", "SECRET", " ").error.contains("connect/login?v=3&api_key=KEY"));
        QVERIFY(broker.exchange_token("KEY", "", "abc").error.contains("API secret"));
        QVERIFY(broker.refresh_session(creds_).error.contains("TOTP"));
    }

    void signs_in_without_the_user() {
        QVector<QPair<QUrl, QByteArray>> opened;
        QHash<QString, zerodha::KitePage> pages; // by path
        const auto page = [&pages](const char* path, int status, const QByteArray& body, const char* moved_to = "") {
            pages.insert(QLatin1String(path), {status, body, QUrl(QLatin1String(moved_to)), {}});
        };
        const zerodha::KiteBrowser browser = [&](const QUrl& url, const QByteArray& form) {
            opened.append({url, form});
            return pages.value(url.path(), {404, {}, {}, {}});
        };
        page("/api/login", 200, kite_data(QJsonObject{{"user_id", "XX0000"}, {"request_id", "REQUEST"}}));
        page("/api/twofa", 200, kite_data(QJsonObject{{"profile", QJsonObject()}}));
        page("/connect/login", 302, "", "/connect/finish?api_key=KEY&sess_id=S1");
        page("/connect/finish", 302, "", "http://127.0.0.1:5010/?action=login&status=success&request_token=abc123");
        QStringList stages;
        const auto progress = [&stages](const QString& stage) { stages.append(stage); };
        auto result = zerodha::kite_sign_in("XX0000", "pass&word", "KEY", "JBSWY3DPEHPK3PXP", progress, browser);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.request_token, "abc123");
        QCOMPARE(stages.size(), 3);
        QCOMPARE(opened.size(), 4); // not the address at the end, where nobody listens
        QCOMPARE(opened[0].second, "user_id=XX0000&password=pass%26word");
        QVERIFY(opened[1].second.contains("request_id=REQUEST&twofa_value="));
        QVERIFY(opened[2].first.query().contains("skip_session=true"));
        QVERIFY(opened[3].first.toString().endsWith("/connect/finish?api_key=KEY&sess_id=S1"));

        page("/connect/finish", 200, "<html>Allow this app?</html>");
        result = zerodha::kite_sign_in("XX0000", "p", "KEY", "JBSWY3DPEHPK3PXP", {}, browser);
        QVERIFY(result.error.contains("allow the app"));
        page("/api/twofa", 403, kite_refusal("TwoFAException", "Invalid TOTP."));
        result = zerodha::kite_sign_in("XX0000", "p", "KEY", "JBSWY3DPEHPK3PXP", {}, browser);
        QCOMPARE(result.error, "Invalid TOTP. Check the clock of this computer.");
        page("/api/login", 403, kite_refusal("UserException", "Invalid username or password."));
        result = zerodha::kite_sign_in("XX0000", "p", "KEY", "JBSWY3DPEHPK3PXP", {}, browser);
        QCOMPARE(result.error, "Invalid username or password.");
        opened.clear();
        QVERIFY(zerodha::kite_sign_in("XX0000", "p", "KEY", "12!", {}, browser).error.contains("TOTP secret"));
        QVERIFY(opened.isEmpty());
    }

    void sends_orders_as_kite_names_them() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", kite_data(QJsonObject{{"order_id", "151220000000000"}}));
        ZerodhaBroker broker;
        const auto refusal = [&](const UnifiedOrder& o) { return broker.place_order(creds_, o).error; };
        const auto sent = [&](const UnifiedOrder& o) {
            const auto answer = broker.place_order(creds_, o);
            return answer.success ? QUrlQuery(QString::fromUtf8(server.sent.last().body)) : QUrlQuery();
        };
        UnifiedOrder o = order("M&M", "NSE", OrderType::Limit, 3650.5);
        o.product_type = ProductType::Delivery;
        QCOMPARE(broker.place_order(creds_, o).order_id, "151220000000000");
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().url, "https://api.kite.trade/orders/regular");
        QCOMPARE(server.sent.last().headers.value("Authorization"), "token KEY:TOKEN");
        QMap<QString, QString> fields;
        const auto items = sent(o).queryItems(QUrl::FullyDecoded);
        for (const auto& [name, value] : items)
            fields.insert(name, value);
        const QMap<QString, QString> wanted{
            {"exchange", "NSE"}, {"tradingsymbol", "M&M"}, {"transaction_type", "BUY"}, {"order_type", "LIMIT"},
            {"quantity", "10"},  {"price", "3650.50"},     {"trigger_price", "0"},      {"product", "CNC"},
            {"validity", "DAY"}, {"tag", kKiteReference},
        };
        QCOMPARE(fields, wanted);

        // An order at the market needs its protection, one with a limit must not name any.
        o = order("IOC", "NSE", OrderType::Market);
        QCOMPARE(sent(o).queryItemValue("order_type"), "MARKET");
        QCOMPARE(sent(o).queryItemValue("market_protection"), "-1");
        QCOMPARE(sent(o).queryItemValue("product"), "MIS");
        o = order("IOC", "NSE", OrderType::StopLoss, 0, 105.35);
        QCOMPARE(sent(o).queryItemValue("order_type"), "SL-M");
        QCOMPARE(sent(o).queryItemValue("market_protection"), "-1");
        QCOMPARE(sent(o).queryItemValue("trigger_price"), "105.35");
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::StopLossLimit, 99.5, 100.25);
        o.side = OrderSide::Sell;
        o.product_type = ProductType::Margin;
        const QUrlQuery stop_limit = sent(o);
        QCOMPARE(stop_limit.queryItemValue("tradingsymbol"), "NIFTY26DEC26000CE");
        QCOMPARE(stop_limit.queryItemValue("order_type"), "SL");
        QCOMPARE(stop_limit.queryItemValue("transaction_type"), "SELL");
        QCOMPARE(stop_limit.queryItemValue("price"), "99.50");
        QCOMPARE(stop_limit.queryItemValue("trigger_price"), "100.25");
        QCOMPARE(stop_limit.queryItemValue("product"), "NRML");
        QVERIFY(!stop_limit.hasQueryItem("market_protection"));
        QCOMPARE(sent(order("USDINR29JAN27FUT", "CDS", OrderType::Limit, 91.2575)).queryItemValue("price"), "91.2575");
        o = order("IOC", "NSE", OrderType::Limit, 109);
        o.product_type = ProductType::MTF;
        QCOMPARE(sent(o).queryItemValue("product"), "MTF");

        // The stop-loss of a cover order goes with it.
        o.product_type = ProductType::CoverOrder;
        const qsizetype before = server.sent.size();
        QVERIFY(refusal(o).contains("stop-loss"));
        QCOMPARE(server.sent.size(), before);
        o.stop_loss = 105;
        QCOMPARE(sent(o).queryItemValue("trigger_price"), "105.00");
        QCOMPARE(sent(o).queryItemValue("product"), "MIS");
        QVERIFY(server.sent.last().url.endsWith("/orders/co"));
        QVERIFY(entry_sl_tp_honoured(broker.profile(), ProductType::CoverOrder, true, false));
        QVERIFY(!entry_sl_tp_honoured(broker.profile(), ProductType::Intraday, true, false));

        // What it does not take is refused before anything is sent.
        const qsizetype sent_so_far = server.sent.size();
        QVERIFY(refusal(order("NOSUCH", "NSE", OrderType::Limit, 1)).contains("NOSUCH on NSE"));
        QVERIFY(refusal(order("NIFTY", "NSE_INDEX", OrderType::Limit, 1)).contains("index"));
        o = order("IOC", "NSE", OrderType::Limit, 109);
        o.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(o).contains("bracket"));
        o.product_type = ProductType::Margin;
        QVERIFY(refusal(o).contains("CNC"));
        o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 99.5);
        o.product_type = ProductType::Delivery;
        QVERIFY(refusal(o).contains("NRML"));
        QCOMPARE(server.sent.size(), sent_so_far);
    }

    void offers_the_validities_it_sends() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/orders", kite_data(QJsonObject{{"order_id", "151220000000000"}}));
        ZerodhaBroker broker;
        UnifiedOrder o = order("IOC", "NSE", OrderType::Limit, 109);
        const QStringList offered = broker.profile().validities;
        QCOMPARE(offered, (QStringList{"DAY", "IOC"}));
        for (const QString& validity : offered) {
            o.validity = validity;
            QVERIFY(broker.place_order(creds_, o).success);
            QCOMPARE(server.sent.last().form("validity"), validity);
        }
        QVERIFY(broker.profile().after_market_orders);
        o.amo = true;
        QVERIFY(broker.place_order(creds_, o).success);
        QVERIFY(server.sent.last().url.endsWith("/orders/amo"));
        const qsizetype before = server.sent.size();
        o.validity = "GTC";
        QVERIFY(broker.place_order(creds_, o).error.contains("GTC"));
        QCOMPARE(server.sent.size(), before);
    }

    void tells_a_refusal_from_an_ended_session() {
        FakeBrokerServer server;
        list_instruments();
        ZerodhaBroker broker;
        const UnifiedOrder o = order("IOC", "NSE", OrderType::Limit, 109);
        const auto error_of = [&](const QByteArray& body, int status) {
            server.answer("/orders/regular", body, status);
            return broker.place_order(creds_, o).error;
        };
        QCOMPARE(error_of(kite_refusal("MarginException", "Insufficient funds. Required margin is 95417.84."), 400),
                 "Insufficient funds. Required margin is 95417.84.");
        QCOMPARE(error_of(kite_refusal("PermissionException", "Insufficient permission for that call."), 403),
                 "Insufficient permission for that call.");
        QVERIFY(error_of(kite_refusal("TokenException", "Incorrect `api_key` or `access_token`."), 403)
                    .startsWith("[TOKEN_EXPIRED] "));
        QCOMPARE(error_of("<html>Forbidden</html>", 403), "HTTP 403");
        server.answer("/user/margins", kite_refusal("TokenException", "Incorrect `api_key` or `access_token`."), 403);
        QCOMPARE(broker.validate_session(creds_).status, SessionCheck::Status::Expired);
    }

    void finds_an_order_whose_answer_got_lost() {
        QJsonArray listed;
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            return r.method == "GET" ? ScriptedAnswer(kite_data(listed))
                                     : ScriptedAnswer(kite_refusal("NetworkException", "Gateway timed out"), 504);
        });
        list_instruments();
        ZerodhaBroker broker;
        const UnifiedOrder o = order("IOC", "NSE", OrderType::Limit, 109);
        QCOMPARE(broker.place_order(creds_, o).error, "HTTP 504: Gateway timed out");
        listed = {kite_order({}), kite_order({{"order_id", "301"}, {"tag", kKiteReference}})};
        const auto placed = broker.place_order(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.order_id, "301");
        QCOMPARE(server.count("/orders/regular"), 2); // once each
    }

    void changes_and_cancels_orders() {
        QJsonArray listed{kite_order({}),
                          kite_order({{"order_id", "2"},
                                      {"variety", "amo"},
                                      {"order_type", "SL"},
                                      {"price", 101.5},
                                      {"trigger_price", 102},
                                      {"status", "TRIGGER PENDING"},
                                      {"transaction_type", "SELL"}}),
                          kite_order({{"order_id", "3"},
                                      {"variety", "co"},
                                      {"parent_order_id", "1"},
                                      {"product", "CO"},
                                      {"order_type", "SL-M"},
                                      {"trigger_price", 105},
                                      {"status", "TRIGGER PENDING"}})};
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            if (r.method == "GET")
                return ScriptedAnswer(kite_data(listed));
            return ScriptedAnswer(kite_data(QJsonObject{{"order_id", r.url.section('/', -1).section('?', 0, 0)}}));
        });
        list_instruments();
        ZerodhaBroker broker;
        const auto orders = broker.get_orders(creds_);
        QVERIFY2(orders.success, qPrintable(orders.error));

        OrderChange change;
        change.now = orders.data->at(0);
        change.type = OrderType::Limit;
        change.quantity = 12;
        change.price = 109.35;
        auto changed = broker.change_order(creds_, change);
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.order_id, "300000000000000");
        QCOMPARE(server.sent.last().method, "PUT");
        QVERIFY(server.sent.last().url.endsWith("/orders/regular/300000000000000"));
        QCOMPARE(server.sent.last().form("quantity"), "12");
        QCOMPARE(server.sent.last().form("price"), "109.35");
        QVERIFY(!server.sent.last().body.contains("market_protection"));

        // The stop of a position becomes its target; an order for tomorrow stays one.
        change.now = orders.data->at(1);
        change.quantity = 10;
        change.price = 118.5;
        changed = broker.change_order(creds_, change);
        QVERIFY(changed.success);
        QVERIFY(server.sent.last().url.endsWith("/orders/amo/2"));
        QCOMPARE(server.sent.last().form("order_type"), "LIMIT");
        QCOMPARE(server.sent.last().form("trigger_price"), "0");
        change.type = OrderType::Market;
        QVERIFY(broker.change_order(creds_, change).success);
        QCOMPARE(server.sent.last().form("market_protection"), "-1");

        QVERIFY(broker.cancel_order(creds_, "2").success);
        QCOMPARE(server.sent.last().method, "DELETE");
        QVERIFY(server.sent.last().url.endsWith("/orders/amo/2"));
        for (const char* unknown : {"9", ""}) { // most orders have no tag: nor must an empty number find them
            QVERIFY(!broker.cancel_order(creds_, unknown).success);
            QCOMPARE(server.sent.last().method, "GET");
        }

        // To cancel the stop of a cover order is to close the position.
        QVERIFY(broker.cancel_order(creds_, "3").error.contains("cover order"));
        QCOMPARE(server.sent.last().method, "GET");
        BrokerPosition position;
        position.symbol = "IOC";
        position.exchange = "NSE";
        position.product_type = "CO";
        position.quantity = 10;
        const auto closed = broker.close(creds_, position);
        QVERIFY2(closed.success, qPrintable(closed.error));
        QVERIFY(server.sent.last().url.endsWith("/orders/co/3?parent_order_id=1"));
        position.symbol = "SBIN";
        QVERIFY(broker.close(creds_, position).error.contains("no open stop-loss"));
        position.symbol = "IOC";
        position.product_type = "MIS";
        QVERIFY(broker.close(creds_, position).success);
        QCOMPARE(server.sent.last().method, "POST");
        QCOMPARE(server.sent.last().form("transaction_type"), "SELL");
    }

    void reads_the_order_book() {
        FakeBrokerServer server;
        list_instruments();
        const auto in_state = [](const char* state, const QJsonObject& more = {}) {
            return kite_with(kite_order({{"status", state}}), more);
        };
        server.answer("/orders",
                      kite_data(QJsonArray{
                          in_state("OPEN"), in_state("COMPLETE", {{"filled_quantity", 10}, {"average_price", 109.35}}),
                          in_state("OPEN", {{"filled_quantity", 4}, {"average_price", 109.4}}),
                          in_state("TRIGGER PENDING", {{"exchange", "NFO"},
                                                       {"tradingsymbol", "NIFTY26DEC26000CE"},
                                                       {"instrument_token", 11226882},
                                                       {"transaction_type", "SELL"},
                                                       {"order_type", "SL"},
                                                       {"price", 99.5},
                                                       {"trigger_price", 100.25},
                                                       {"product", "NRML"}}),
                          in_state("REJECTED", {{"status_message", "Insufficient funds."}, {"order_type", "SL-M"}}),
                          in_state("CANCELLED"), in_state("CANCELLED AMO"), in_state("AMO REQ RECEIVED"),
                          in_state("PUT ORDER REQ RECEIVED"), in_state("MODIFY PENDING")}));
        ZerodhaBroker broker;
        const auto answer = broker.get_orders(creds_);
        QVERIFY2(answer.success, qPrintable(answer.error));
        const QVector<BrokerOrderInfo> orders = *answer.data;
        QCOMPARE(orders.size(), 10);
        QCOMPARE(orders[0].order_id, "300000000000000");
        QCOMPARE(orders[0].exchange_order_id, "400000000000000");
        QCOMPARE(orders[0].symbol, "IOC");
        QCOMPARE(orders[0].exchange, "NSE");
        QCOMPARE(orders[0].side, "buy");
        QCOMPARE(orders[0].order_type, "limit");
        QCOMPARE(orders[0].product_type, "CNC");
        QCOMPARE(orders[0].status, "open");
        QCOMPARE(orders[0].timestamp, "2026-06-17T10:07:55+05:30");
        QCOMPARE(orders[1].status, "filled");
        QCOMPARE(orders[1].avg_price, 109.35);
        QCOMPARE(orders[2].status, "partial");
        QCOMPARE(orders[2].filled_qty, 4.0);
        QCOMPARE(orders[3].status, "trigger_pending");
        QCOMPARE(orders[3].symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(orders[3].exchange, "NFO");
        QCOMPARE(orders[3].order_type, "stop_loss_limit");
        QCOMPARE(orders[3].price, 99.5);
        QCOMPARE(orders[3].trigger_price, 100.25);
        QCOMPARE(orders[3].stop_price, 100.25);
        QCOMPARE(orders[4].status, "rejected");
        QCOMPARE(orders[4].message, "Insufficient funds.");
        QCOMPARE(orders[4].order_type, "stop_loss");
        QCOMPARE(orders[5].status, "cancelled");
        QCOMPARE(orders[6].status, "cancelled");
        QCOMPARE(orders[7].status, "pending");
        QCOMPARE(orders[8].status, "pending");
        QCOMPARE(orders[9].status, "open");
        server.answer("/orders", kite_data(QJsonArray()));
        QVERIFY(broker.get_orders(creds_).data->isEmpty());
        server.answer("/orders", kite_refusal("GeneralException", "Something went wrong"), 500);
        QVERIFY(!broker.get_orders(creds_).success);
    }

    void reads_the_trade_book() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/trades", R"({"status":"success","data":[{"trade_id":"40000000","order_id":"500000000000000",
            "exchange":"CDS","tradingsymbol":"USDINR27JANFUT","instrument_token":412675,"product":"NRML",
            "average_price":72.755,"quantity":1,"exchange_order_id":"600000000000000","transaction_type":"SELL",
            "fill_timestamp":"2026-05-31 11:18:27","order_timestamp":"11:18:27",
            "exchange_timestamp":"2026-05-31 11:18:27"}]})");
        ZerodhaBroker broker;
        const auto fills = broker.get_fills(creds_);
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 1);
        const BrokerFill fill = fills.data->first();
        QCOMPARE(fill.fill_id, "40000000");
        QCOMPARE(fill.order_id, "500000000000000");
        QCOMPARE(fill.symbol, "USDINR29JAN27FUT");
        QCOMPARE(fill.exchange, "CDS");
        QCOMPARE(fill.product_type, "NRML");
        QCOMPARE(fill.side, OrderSide::Sell);
        QCOMPARE(fill.quantity, 1.0);
        QCOMPARE(fill.price, 72.755);
        QCOMPARE(fill.timestamp, "2026-05-31T11:18:27+05:30");
    }

    void reads_positions() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject open{{"tradingsymbol", "NIFTY26DEC26000CE"},
                               {"exchange", "NFO"},
                               {"instrument_token", 11226882},
                               {"product", "NRML"},
                               {"quantity", -65},
                               {"overnight_quantity", -65},
                               {"multiplier", 1},
                               {"average_price", 120},
                               {"close_price", 110},
                               {"last_price", 100},
                               {"pnl", 1300},
                               {"m2m", 650}};
        const QJsonObject closed{{"tradingsymbol", "GOLDGUINEA26DECFUT"},
                                 {"exchange", "MCX"},
                                 {"instrument_token", 53505799},
                                 {"product", "NRML"},
                                 {"quantity", 0},
                                 {"multiplier", 1000},
                                 {"average_price", 0},
                                 {"last_price", 23355},
                                 {"pnl", 801},
                                 {"m2m", 276}};
        const QJsonObject nothing{{"tradingsymbol", "IOC"}, {"exchange", "NSE"}, {"product", "MIS"}, {"quantity", 0}};
        const QJsonArray net{open, closed, nothing};
        server.answer("/portfolio/positions", kite_data(QJsonObject{{"net", net}, {"day", QJsonArray{open}}}));
        ZerodhaBroker broker;
        const auto positions = broker.get_positions(creds_);
        QVERIFY2(positions.success, qPrintable(positions.error));
        QCOMPARE(positions.data->size(), 2);
        const BrokerPosition first = positions.data->at(0);
        QCOMPARE(first.symbol, "NIFTY29DEC2626000CE");
        QCOMPARE(first.exchange, "NFO");
        QCOMPARE(first.product_type, "NRML");
        QCOMPARE(first.quantity, -65.0);
        QCOMPARE(first.side, "SHORT");
        QCOMPARE(first.avg_price, 120.0);
        QCOMPARE(first.pnl, 1300.0);
        QCOMPARE(first.day_pnl.value(), 650.0);
        QVERIFY(first.pnl_pct > 0);
        QCOMPARE(first.multiplier, 1.0);
        const BrokerPosition second = positions.data->at(1);
        QCOMPARE(second.symbol, "GOLDGUINEA31DEC26FUT");
        QCOMPARE(second.quantity, 0.0);
        QCOMPARE(second.pnl, 801.0);
        QCOMPARE(second.day_pnl.value(), 276.0);
        QCOMPARE(second.multiplier, 1000.0);
        QCOMPARE(broker.product_from_wire("CO"), ProductType::CoverOrder);
        server.answer("/portfolio/positions", "", 502);
        QVERIFY(!broker.get_positions(creds_).success);
    }

    void reads_holdings_and_funds() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject pledged{
            {"tradingsymbol", "SBIN"}, {"exchange", "BSE"},         {"instrument_token", 128028676},
            {"quantity", 6},           {"used_quantity", 4}, // sold today, and a position of -4
            {"t1_quantity", 4},        {"collateral_quantity", 16}, {"average_price", 801.5},
            {"last_price", 762.45},    {"close_price", 766.4},      {"mtf", QJsonObject{{"quantity", 0}}}};
        const QJsonObject on_margin{
            {"tradingsymbol", "IOC"},
            {"exchange", "NSE"},
            {"instrument_token", 415745},
            {"quantity", 1},
            {"average_price", 161},
            {"last_price", 352.95},
            {"mtf", QJsonObject{{"quantity", 990}, {"used_quantity", 10}, {"average_price", 100}}}};
        server.answer("/portfolio/holdings", kite_data(QJsonArray{pledged, on_margin}));
        ZerodhaBroker broker;
        const auto holdings = broker.get_holdings(creds_);
        QVERIFY2(holdings.success, qPrintable(holdings.error));
        QCOMPARE(holdings.data->size(), 2);
        const BrokerHolding first = holdings.data->at(0);
        QCOMPARE(first.symbol, "SBIN");
        QCOMPARE(first.exchange, "BSE");
        QCOMPARE(first.quantity, 30.0);
        QVERIFY(qAbs(first.pnl - 30 * (762.45 - 801.5)) < 1e-9);
        QCOMPARE(first.prev_close, 766.4);
        const BrokerHolding second = holdings.data->at(1);
        QCOMPARE(second.quantity, 1001.0);
        QCOMPARE(second.invested_value, 100161.0);
        QVERIFY(qAbs(second.pnl - (1001 * 352.95 - 100161)) < 1e-6);

        server.answer("/user/margins", R"({"status":"success","data":{
            "equity":{"enabled":true,"net":99725.05,"available":{"cash":245431.6,"collateral":5000},
                      "utilised":{"debits":145706.55}},
            "commodity":{"enabled":true,"net":100661.7,"available":{"cash":100661.7,"collateral":0},
                         "utilised":{"debits":0}}}})");
        const auto funds = broker.get_funds(creds_);
        QVERIFY2(funds.success, qPrintable(funds.error));
        QCOMPARE(funds.data->available_balance, 99725.05 + 100661.7);
        QCOMPARE(funds.data->used_margin, 145706.55);
        QCOMPARE(funds.data->collateral, 5000.0);
    }

    void reads_quotes_and_depth() {
        FakeBrokerServer server;
        list_instruments();
        const QByteArray quotes_answer = R"({"status":"success","data":{
            "NSE:M&M":{"instrument_token":519937,"timestamp":"2026-06-08 15:45:56","last_trade_time":"2026-06-08 15:29:52",
              "last_price":1412.9,"volume":7360198,"oi":0,"oi_day_high":0,"net_change":0,
              "ohlc":{"open":1396,"high":1421.7,"low":1395.5,"close":1389.6},
              "depth":{"buy":[{"price":0,"quantity":0,"orders":0}],"sell":[{"price":1412.9,"quantity":5191,"orders":13},
                       {"price":0,"quantity":0,"orders":0}]}},
            "NSE:NIFTY 50":{"instrument_token":256265,"timestamp":"2026-06-08 15:45:56","last_price":26010.5,
              "ohlc":{"open":25900,"high":26050,"low":25880,"close":25950}},
            "NFO:NIFTY26DEC26000CE":{"instrument_token":11226882,"last_price":0,"oi":65000}}})";
        server.answer("/quote?i=", quotes_answer);
        ZerodhaBroker broker;
        const auto quotes =
            broker.get_quotes(another_key(), {"M&M", "NSE_INDEX:NIFTY", "NFO:NIFTY29DEC2626000CE", "NOSUCH"});
        QVERIFY2(quotes.success, qPrintable(quotes.error));
        QCOMPARE(server.sent.last().url,
                 "https://api.kite.trade/quote?i=NSE:M%26M&i=NSE:NIFTY%2050&i=NFO:NIFTY26DEC26000CE");
        QCOMPARE(quotes.data->size(), 2);
        const BrokerQuote share = quotes.data->at(0);
        QCOMPARE(share.symbol, "M&M");
        QCOMPARE(share.exchange, "NSE");
        QCOMPARE(share.ltp, 1412.9);
        QCOMPARE(share.close, 1389.6);
        QVERIFY(qAbs(share.change - 23.3) < 1e-9); // its own "net_change" is 0
        QCOMPARE(share.ask, 1412.9);
        QCOMPARE(share.ask_size, 5191.0);
        QCOMPARE(share.oi_change_pct, 0.0); // it does not tell
        QCOMPARE(share.timestamp, kite_test_ms("2026-06-08T15:29:52"));
        QCOMPARE(quotes.data->at(1).symbol, "NSE_INDEX:NIFTY");
        QCOMPARE(quotes.data->at(1).timestamp, kite_test_ms("2026-06-08T15:45:56"));

        const auto depth = broker.get_market_depth(another_key(), "M&M", "NSE");
        QVERIFY2(depth.success, qPrintable(depth.error));
        QCOMPARE(depth.data->symbol, "M&M");
        QVERIFY(depth.data->bids.isEmpty());
        QCOMPARE(depth.data->asks.size(), 1);
        QCOMPARE(depth.data->asks.first().orders, 13);
        QCOMPARE(depth.data->ltp, 1412.9);
        QVERIFY(broker.get_market_depth(creds_, "NIFTY", "NSE_INDEX").error.contains("index"));
    }

    void asks_for_many_quotes_in_turn() {
        int failing = 0; // the question that fails, counted from 1
        int asked = 0;
        ScriptedBrokerServer server([&](const SentRequest& r) {
            if (++asked == failing)
                return ScriptedAnswer(kite_refusal("DataException", "Bad data"), 502);
            QJsonObject given;
            const auto keys = QUrlQuery(QUrl(r.url)).allQueryItemValues("i", QUrl::FullyDecoded);
            for (const QString& key : keys)
                given.insert(key, QJsonObject{{"last_price", 100}});
            return ScriptedAnswer(kite_data(given));
        });
        QVector<QString> many;
        for (int i = 0; i < 510; ++i) {
            many.append(QString("SHARE%1").arg(i));
            add_listing(many.last(), "NSE", many.last(), "NSE", 5000 + i);
        }
        ZerodhaBroker broker;
        QElapsedTimer clock;
        clock.start();
        auto quotes = broker.get_quotes(another_key(), many);
        QCOMPARE(quotes.data->size(), 510);
        QCOMPARE(server.sent.size(), 2);
        QCOMPARE(server.sent[0].url.count("i="), 500);
        QVERIFY(clock.elapsed() >= 1000); // one question a second is allowed
        // What came back is worth having although a part of it did not.
        asked = 0;
        failing = 1;
        quotes = broker.get_quotes(another_key(), many);
        QVERIFY(quotes.success);
        QCOMPARE(quotes.data->size(), 10);
    }

    void says_when_the_subscription_is_missing() {
        bool signed_in = true;
        const char* type = "PermissionException";
        ScriptedBrokerServer server([&](const SentRequest& r) {
            if (r.url.endsWith("/user/profile") && signed_in)
                return ScriptedAnswer(kite_data(QJsonObject{{"user_id", "XX0000"}}));
            return ScriptedAnswer(kite_refusal(type, "Insufficient permission for that call."), 403);
        });
        list_instruments();
        ZerodhaBroker broker;
        for (const char* one : {"PermissionException", "TokenException"}) {
            type = one;
            const QString why = broker.get_quotes(another_key(), {"IOC"}).error;
            QVERIFY(why.contains("no active Kite Connect subscription"));
            QVERIFY(!why.contains("TOKEN_EXPIRED"));
        }
        QVERIFY(broker.get_market_depth(another_key(), "IOC", "NSE").error.contains("subscription"));
        QVERIFY(
            broker.get_history(another_key(), "IOC", "D", "2026-06-01", "2026-06-08").error.contains("subscription"));
        signed_in = false;
        QVERIFY(broker.get_quotes(another_key(), {"IOC"}).error.startsWith("[TOKEN_EXPIRED]"));
    }

    void builds_an_option_chain() {
        FakeBrokerServer server;
        ZerodhaBroker broker;
        QVERIFY(broker.get_option_chain(creds_, "NIFTY", "NFO", "29-DEC-26").error.contains("no options of NIFTY"));
        QVERIFY(server.sent.isEmpty());
        add_listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE", 256265, InstrumentType::INDEX);
        QJsonObject given{{"NSE:NIFTY 50", QJsonObject{{"last_price", 24520}}}};
        const auto contract = [&given](const QString& ours, const QString& theirs, InstrumentType type, double strike,
                                       double price) {
            Instrument& listed = add_listing(ours, "NFO", theirs, "NFO", 1000 + given.size(), type);
            listed.name = "NIFTY";
            listed.expiry = "29-DEC-26";
            listed.strike = strike;
            given.insert("NFO:" + theirs, QJsonObject{{"last_price", price}, {"oi", 5000}});
        };
        for (const int strike : {23000, 23500, 24000, 24500, 25000}) {
            const QString number = QString::number(strike);
            contract("NIFTY29DEC26" + number + "CE", "NIFTY26DEC" + number + "CE", InstrumentType::CE, strike, 170);
            contract("NIFTY29DEC26" + number + "PE", "NIFTY26DEC" + number + "PE", InstrumentType::PE, strike, 88);
        }
        contract("NIFTY29DEC26FUT", "NIFTY26DECFUT", InstrumentType::FUT, 0, 23010);
        server.answer("/quote", kite_data(given));
        auto chain = broker.get_option_chain(another_key(), "NIFTY", "NFO", "29-DEC-26", 3);
        QVERIFY2(chain.success, qPrintable(chain.error));
        QCOMPARE(chain.data->size(), 3);
        QCOMPARE(chain.data->at(0).strike_price, 24000.0);
        QCOMPARE(chain.data->at(2).strike_price, 25000.0);
        QCOMPARE(chain.data->at(1).ce_symbol, "NIFTY29DEC2624500CE");
        QCOMPARE(chain.data->at(1).ce_quote.ltp, 170.0);
        QCOMPARE(chain.data->at(1).ce_quote.oi, 5000);
        QCOMPARE(chain.data->at(1).pe_quote.ltp, 88.0);
        given.remove("NSE:NIFTY 50"); // then the future says where the market is
        server.answer("/quote", kite_data(given));
        chain = broker.get_option_chain(another_key(), "NIFTY", "NFO", "29-DEC-26", 3);
        QCOMPARE(chain.data->at(0).strike_price, 23000.0);
        QCOMPARE(broker.get_option_chain(another_key(), "NIFTY", "NFO", "29-DEC-26").data->size(), 5);
    }

    void reads_history() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/historical/", R"({"status":"success","data":{"candles":[
            ["2026-12-24T10:15:00+0530",12001,12003,11998.25,12002,105750,13667775],
            ["2026-12-24T09:15:00+0530",12009.9,12019.35,12001.25,12001.5,163275,13667000]]}})");
        ZerodhaBroker broker;
        auto bars = broker.get_history(another_key(), "NIFTY", "60", "2026-12-24", "2026-12-24");
        QVERIFY2(bars.success, qPrintable(bars.error));
        QCOMPARE(server.sent.last().url, "https://api.kite.trade/instruments/historical/256265/60minute?"
                                         "from=2026-12-24%2000:00:00&to=2026-12-24%2023:59:59&oi=1");
        QCOMPARE(bars.data->size(), 2);
        QCOMPARE(bars.data->first().timestamp, kite_test_ms("2026-12-24T09:15:00"));
        QCOMPARE(bars.data->first().oi, 13667000.0);
        bars = broker.get_history(another_key(), "NFO:NIFTY29DEC2626000CE", "2h", "2026-12-24", "2026-12-24");
        QVERIFY(server.sent.last().url.contains("/11226882/60minute?")); // two hours are two of them
        QCOMPARE(bars.data->size(), 1);
        QCOMPARE(bars.data->first().close, 12002.0);
        QVERIFY(broker.get_history(another_key(), "IOC", "1m", "2026-12-24", "2026-12-24").success);
        QVERIFY(server.sent.last().url.contains("/415745/minute?"));
        server.sent.clear();
        QVERIFY(broker.get_history(another_key(), "IOC", "1D", "2010-01-01", "2026-12-24").success);
        QCOMPARE(server.sent.size(), 4); // 2000 days at a time
        QVERIFY(server.sent.first().url.contains("/415745/day?"));
        QVERIFY(broker.get_history(creds_, "NOSUCH", "D", "2026-12-01", "2026-12-24").error.contains("NOSUCH"));
    }

    void asks_for_margins() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/margins/orders", R"({"status":"success","data":[{"type":"equity","tradingsymbol":"IOC",
            "exchange":"NSE","span":0,"exposure":0,"var":1498,"pnl":{"realised":0,"unrealised":0},"leverage":5,
            "total":1498}]})");
        ZerodhaBroker broker;
        const auto margin = broker.get_order_margins(creds_, order("IOC", "NSE", OrderType::Limit, 109));
        QVERIFY2(margin.success, qPrintable(margin.error));
        QCOMPARE(margin.data->total, 1498.0);
        QCOMPARE(margin.data->leverage, 5.0);
        QCOMPARE(margin.data->side, "BUY");
        const QJsonArray sent = QJsonDocument::fromJson(server.sent.last().body).array(); // the list itself
        const QJsonObject wanted{{"exchange", "NSE"},    {"tradingsymbol", "IOC"}, {"transaction_type", "BUY"},
                                 {"variety", "regular"}, {"product", "MIS"},       {"order_type", "LIMIT"},
                                 {"quantity", 10},       {"price", 109},           {"trigger_price", 0}};
        QCOMPARE(sent.at(0).toObject(), wanted);
        UnifiedOrder cover = order("IOC", "NSE", OrderType::Limit, 109);
        cover.product_type = ProductType::CoverOrder;
        cover.stop_loss = 107;
        QVERIFY(broker.get_order_margins(creds_, cover).success);
        const QJsonObject asked = QJsonDocument::fromJson(server.sent.last().body).array().at(0).toObject();
        QCOMPARE(asked.value("variety").toString(), "co");
        QCOMPARE(asked.value("trigger_price").toDouble(), 107.0);

        server.answer("/margins/basket", R"({"status":"success","data":{"initial":{"total":96504.975},
            "final":{"total":34786.725},"orders":[{"tradingsymbol":"NIFTY26DEC26000CE","total":95983.725},
            {"tradingsymbol":"NIFTY26DEC26000CE","total":521.25}]}})");
        UnifiedOrder o = order("NIFTY29DEC2626000CE", "NFO", OrderType::Limit, 99.5);
        o.product_type = ProductType::Margin;
        const auto basket = broker.get_basket_margins(creds_, {o, o});
        QVERIFY2(basket.success, qPrintable(basket.error));
        QCOMPARE(basket.data->initial_margin, 96504.975);
        QCOMPARE(basket.data->final_margin, 34786.725);
        QCOMPARE(basket.data->orders.size(), 2);
        QCOMPARE(basket.data->orders.first().symbol, "NIFTY29DEC2626000CE");
    }

    void places_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        server.answer("/gtt/triggers", kite_data(QJsonObject{{"trigger_id", 346576505}}));
        ZerodhaBroker broker;
        QVERIFY(broker.profile().trigger_orders && broker.profile().trigger_orders_oco);
        QVERIFY(!broker.profile().trigger_orders_intraday);
        GttOrder o = guard(102, 118.5);
        o.triggers[0].limit_price = 101.5;
        const auto placed = broker.gtt_place(creds_, o);
        QVERIFY2(placed.success, qPrintable(placed.error));
        QCOMPARE(placed.gtt_id, "346576505");
        QCOMPARE(server.sent.last().form("type"), "two-leg");
        const auto field = [&server](const char* name) {
            return QJsonDocument::fromJson(server.sent.last().form(name).toUtf8());
        };
        const QJsonObject condition{{"exchange", "NSE"},
                                    {"tradingsymbol", "IOC"},
                                    {"trigger_values", QJsonArray{102, 118.5}},
                                    {"last_price", 109.35}};
        QCOMPARE(field("condition").object(), condition);
        const QJsonObject stop{{"exchange", "NSE"}, {"tradingsymbol", "IOC"}, {"transaction_type", "SELL"},
                               {"quantity", 10},    {"order_type", "LIMIT"},  {"product", "CNC"},
                               {"price", 101.5}};
        QCOMPARE(field("orders").array().at(0).toObject(), stop);
        QCOMPARE(field("orders").array().at(1).toObject().value("price").toDouble(), 118.5);

        // The stop of a short position is the upper one: Kite wants them in order, whatever they are.
        o = guard(118.5, 102);
        for (GttTrigger& leg : o.triggers)
            leg.side = OrderSide::Buy;
        QVERIFY(broker.gtt_place(creds_, o).success);
        QCOMPARE(field("condition").object().value("trigger_values").toArray(), (QJsonArray{102, 118.5}));
        QCOMPARE(field("orders").array().at(1).toObject().value("price").toDouble(), 118.5);

        // Without a limit it gets one, from its own trigger: the last price is somewhere else.
        o = guard(102, 0);
        o.triggers[0].limit_price = 0;
        QVERIFY(broker.gtt_place(creds_, o).success);
        QCOMPARE(server.sent.last().form("type"), "single");
        QCOMPARE(field("orders").array().at(0).toObject().value("price").toDouble(), 100.95);

        const qsizetype before = server.sent.size();
        QVERIFY(broker.gtt_place(creds_, guard(112, 118.5)).error.contains("either side"));
        o = guard(102, 0);
        o.triggers[0].product = ProductType::Intraday;
        QVERIFY(broker.gtt_place(creds_, o).error.contains("CNC"));
        QCOMPARE(server.sent.size(), before);
    }

    void lists_changes_and_cancels_trigger_orders() {
        FakeBrokerServer server;
        list_instruments();
        const QJsonObject deleted{{"id", 7}, {"status", "deleted"}};
        const QJsonObject fired{{"id", 8}, {"status", "triggered"}};
        const QJsonObject done{{"id", 9}, {"status", "expired"}};
        server.answer("/gtt/triggers", kite_data(QJsonArray{kite_listed_gtt({}), kite_listed_gtt(deleted),
                                                            kite_listed_gtt(fired), kite_listed_gtt(done)}));
        server.answer("/gtt/triggers/346576505", kite_data(QJsonObject{{"trigger_id", 346576505}}));
        ZerodhaBroker broker;
        const auto listed = broker.gtt_list(creds_);
        QVERIFY2(listed.success, qPrintable(listed.error));
        QCOMPARE(listed.data->size(), 4);
        const GttOrder first = listed.data->first();
        QCOMPARE(first.gtt_id, "346576505"); // as gtt_place() gave it
        QCOMPARE(first.symbol, "IOC");
        QCOMPARE(first.type, GttOrderType::OCO);
        QCOMPARE(first.status, "active");
        QCOMPARE(first.created_at, "2026-06-17T15:13:22+05:30");
        QCOMPARE(first.triggers.at(0).trigger_price, 102.0);
        QCOMPARE(first.triggers.at(0).limit_price, 101.5);
        QCOMPARE(first.triggers.at(1).trigger_price, 118.5);
        QCOMPARE(first.triggers.at(1).side, OrderSide::Sell);
        QCOMPARE(first.triggers.at(1).product, ProductType::Delivery);
        QCOMPARE(listed.data->at(1).status, "cancelled");
        QCOMPARE(listed.data->at(2).status, "triggered");
        QCOMPARE(listed.data->at(3).status, "expired");

        const auto changed = broker.gtt_modify(creds_, first.gtt_id, guard(104, 118.5));
        QVERIFY2(changed.success, qPrintable(changed.error));
        QCOMPARE(changed.data->gtt_id, "346576505");
        QCOMPARE(changed.data->triggers.first().trigger_price, 104.0);
        QCOMPARE(server.sent.last().method, "PUT");
        QVERIFY(server.sent.last().form("condition").contains("[104,118.5]"));
        QVERIFY(broker.gtt_cancel(creds_, first.gtt_id).success);
        QCOMPARE(server.sent.last().method, "DELETE");
        server.answer("/gtt/triggers/", kite_refusal("InputException", "Trigger is not active"), 400);
        QCOMPARE(broker.gtt_cancel(creds_, "7").error, "Trigger is not active");
    }

    void finds_a_trigger_order_whose_answer_got_lost() {
        QJsonArray listed;
        ScriptedBrokerServer server([&listed](const SentRequest& r) {
            return r.method == "GET" ? ScriptedAnswer(kite_data(listed)) : ScriptedAnswer("", 504);
        });
        list_instruments();
        ZerodhaBroker broker;
        listed = {kite_listed_gtt({})}; // the same terms, but an old one
        QCOMPARE(broker.gtt_place(creds_, guard(102, 118.5)).error, "HTTP 504");
        const QString now = QDateTime::currentDateTimeUtc().toTimeZone(ist_zone()).toString("yyyy-MM-dd HH:mm:ss");
        listed.append(kite_listed_gtt({{"id", 5}, {"created_at", now}}));
        QCOMPARE(broker.gtt_place(creds_, guard(102, 118.5)).gtt_id, "5");
        QCOMPARE(broker.gtt_place(creds_, guard(103, 118.5)).error, "HTTP 504");
    }
};

QTEST_GUILESS_MAIN(TstBrokerZerodha)
#include "tst_broker_zerodha.moc"

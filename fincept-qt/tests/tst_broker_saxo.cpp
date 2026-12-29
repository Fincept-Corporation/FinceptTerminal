// The Saxo adapter against answers from Saxo's reference documentation (www.developer.saxo).

#include "BrokerScript.h"
#include "trading/brokers/saxo/SaxoBankBroker.h"

#include <QDateTime>
#include <QJsonArray>
#include <QTest>
#include <QTimeZone>

#include <cmath>

using namespace fincept::trading;

namespace {

const char* const kExchanges = R"({"Data":[{"CountryCode":"ES","Currency":"EUR","ExchangeId":"SIBE","IsoMic":"XMAD",
    "Mic":"XMCE"},{"ExchangeId":"SSE","IsoMic":"XSTO","Mic":"XOME"},{"ExchangeId":"NASDAQ","IsoMic":"XNAS","Mic":"XNAS"}]})";
const char* const kNothing = R"({"Data":[]})";
const char* const kPlaced = R"({"OrderId":"74993782"})";
// The details of Coca-Cola, and of a currency pair with a tenth of a pip and steps of half a pip.
const char* const kShareRules = R"({"AssetType":"Stock","CurrencyCode":"USD","Format":{"Decimals":2},
    "SupportedOrderTypes":["Limit","Market","StopIfTraded","TrailingStopIfTraded","StopLimit"],
    "SupportedOrderTypeSettings":[{"DurationTypes":["DayOrder","GoodTillDate","GoodTillCancel"],"OrderType":"Limit"},
     {"DurationTypes":["DayOrder","GoodTillCancel"],"OrderType":"StopIfTraded"}],
    "TickSizeScheme":{"DefaultTickSize":0.01,"Elements":[{"HighPrice":0.9999,"TickSize":0.0001}]},"Uic":307})";
const char* const kPairRules = R"({"AssetType":"FxSpot","CurrencyCode":"USD",
    "Format":{"Decimals":4,"Format":"AllowDecimalPips","OrderDecimals":4},
    "SupportedOrderTypes":["Market","Limit","Stop","TrailingStop","StopLimit"],"TickSize":5E-05,"Uic":21})";

// A session of its own for every test: the adapter spaces the orders of one out.
BrokerCredentials session(const QString& environment = "live") {
    static int number = 0;
    BrokerCredentials creds;
    creds.broker_id = "saxobank";
    creds.api_key = "APP";
    creds.api_secret = "SECRET";
    creds.access_token = "TOKEN" + QString::number(++number);
    creds.refresh_token = "REFRESH";
    creds.user_id = "192134INET";
    creds.additional_data =
        QString(R"({"environment":"%1","account_key":"HOME=","redirect_uri":"http://localhost"})").arg(environment);
    return creds;
}

QJsonObject listing(qint64 uic, const QString& symbol, const QString& type = "Stock", const QString& exchange_id = {},
                    const QString& currency = "USD", qint64 primary = 0) {
    return {{"Identifier", uic},          {"Symbol", symbol},         {"AssetType", type},
            {"ExchangeId", exchange_id},  {"CurrencyCode", currency}, {"PrimaryListing", primary > 0 ? primary : uic},
            {"SummaryType", "Instrument"}};
}

QByteArray data(const QJsonArray& rows) {
    return QJsonDocument(QJsonObject{{"Data", rows}}).toJson();
}

UnifiedOrder ticket(const QString& token, OrderType type, double quantity, double price = 0, double stop = 0) {
    UnifiedOrder order;
    order.symbol = "KO";
    order.exchange = "NYSE";
    order.instrument_token = token;
    order.order_type = type;
    order.quantity = quantity;
    order.price = price;
    order.stop_price = stop;
    order.client_order_id = "finabc";
    return order;
}

QString utc(const QDateTime& time) {
    return time.toUTC().toString(Qt::ISODateWithMs);
}

qint64 ms(const char* time) {
    return QDateTime::fromString(QString::fromLatin1(time), Qt::ISODate).toMSecsSinceEpoch();
}

} // namespace

class TstBrokerSaxo : public QObject {
    Q_OBJECT

    SaxoBankBroker broker_;

    static void script_rules(BrokerScript& saxo) {
        saxo.on("GET /ref/v1/instruments/details/307/Stock", kShareRules);
        saxo.on("GET /ref/v1/instruments/details/21/FxSpot", kPairRules);
        saxo.on("GET /ref/v1/instruments/details/", R"({"ErrorCode":"InvalidRequest","Message":"No such instrument"})",
                404);
    }

    // The order as Saxo gets it.
    QJsonObject sent_form(const UnifiedOrder& order) {
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("GET /port/v1/positions/me", kNothing);
        saxo.on("POST /trade/v2/orders", kPlaced);
        const auto placed = broker_.place_order(session(), order);
        const auto posted = saxo.made("POST /trade/v2/orders");
        if (!placed.success || placed.order_id != "74993782" || posted.size() != 1)
            return {{"refused", placed.error}};
        return posted.first().json();
    }

    QString refusal(const UnifiedOrder& order) {
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("GET /port/v1/positions/me", kNothing);
        const auto placed = broker_.place_order(session(), order);
        return placed.success || !saxo.made("POST /").isEmpty() ? QString() : placed.error;
    }

    // Which instrument a name is taken for: "307:Stock", or Saxo's reason.
    QString token_of(const QString& name, const QJsonArray& rows) {
        BrokerScript saxo;
        saxo.on("GET /ref/v1/exchanges", kExchanges);
        saxo.on("GET /ref/v1/instruments", data(rows));
        saxo.on("GET /trade/v1/infoprices/list", kNothing);
        const auto quotes = broker_.get_quotes(session(), {name});
        const auto asked = saxo.made("GET /trade/v1/infoprices/list");
        return asked.isEmpty() ? quotes.error : asked.first().query("Uics") + ':' + asked.first().query("AssetType");
    }

  private slots:
    // ── Names ──

    void a_name_is_looked_up() {
        BrokerScript saxo;
        saxo.on("GET /ref/v1/exchanges", kExchanges);
        saxo.on("GET /ref/v1/instruments", data({listing(307, "KO:xnys", "Stock", "NYSE")}));
        saxo.on("GET /trade/v1/infoprices/list", kNothing);
        const auto creds = session();
        QVERIFY(broker_.get_quotes(creds, {"NYSE:KO"}).success);
        QVERIFY(broker_.get_quotes(creds, {"NYSE:KO"}).success);
        const auto searches = saxo.made("GET /ref/v1/instruments");
        QCOMPARE(searches.size(), 1); // once
        QCOMPARE(searches.first().query("Keywords"), "KO");
        QVERIFY(searches.first().query("AssetTypes").contains("CfdOnIndex"));
        QCOMPARE(searches.first().headers.value("Authorization"), "Bearer " + creds.access_token);
        QVERIFY(searches.first().url.startsWith("https://gateway.saxobank.com/openapi/"));
    }

    void the_exchange_decides_between_two_listings() {
        const QJsonArray vodafone{listing(899, "VOD:xlon", "Stock", "LSE_SETS", "GBP"),
                                  listing(1450, "VOD:xnas", "Stock", "NASDAQ", "USD", 899),
                                  listing(4711, "VODA:xjse", "Stock", "JSE", "ZAR")};
        QCOMPARE(token_of("LSE:VOD", vodafone), "899:Stock");
        QCOMPARE(token_of("NASDAQ:VOD", vodafone), "1450:Stock");
        QCOMPARE(token_of("NYSE:VOD", vodafone), "1450:Stock"); // American tickers are unique in America
        QCOMPARE(token_of("VOD", vodafone), "1450:Stock");      // a bare ticker is the American one, as elsewhere
        QCOMPARE(token_of("VOD.L", vodafone), "899:Stock");
        QCOMPARE(token_of("LSE_SETS:VOD", vodafone), "899:Stock"); // Saxo's name of the exchange
        QCOMPARE(token_of("VOD:xlon", vodafone), "899:Stock");     // Saxo's name of the share
        QCOMPARE(token_of("XETRA:VOD", vodafone), "Saxo has VOD on LSE, NASDAQ, not on XETRA.");
        QCOMPARE(token_of("LSE:VODX", vodafone), "Saxo does not have VODX.");
    }

    void names_that_saxo_writes_differently() {
        QCOMPARE(token_of("NYSE:BRK.B", {listing(5, "BRKa:xnys"), listing(6, "BRKb:xnys")}), "6:Stock");
        QCOMPARE(token_of("BRK-B", {listing(5, "BRKa:xnys"), listing(6, "BRKb:xnys")}), "6:Stock");
        QCOMPARE(token_of("STOCKHOLM:VOLV-B", {listing(7, "VOLVb:xome", "Stock", "SSE", "SEK")}), "7:Stock");
        QCOMPARE(token_of("BME:SAN", {listing(8, "SAN:xmce", "Stock", "SIBE", "EUR"),
                                      listing(9, "SAN:xpar", "Stock", "PAR", "EUR")}),
                 "8:Stock");
        QCOMPARE(token_of("EURONEXT:ASML", {listing(1636, "ASML:xams", "Stock", "AMS", "EUR"),
                                            listing(1637, "ASML:xnas", "Stock", "NASDAQ", "USD")}),
                 "1636:Stock");
        QCOMPARE(token_of("HKEX:700", {listing(10, "00700:xhkg", "Stock", "HKEX", "HKD")}), "10:Stock");
        QCOMPARE(token_of("NASDAQ:EURUSD", {listing(21, "EURUSD", "FxSpot", "SBFX")}), "21:FxSpot");
        QCOMPARE(token_of("CFD:US500", {listing(4913, "US500.I", "CfdOnIndex")}), "4913:CfdOnIndex");
        QCOMPARE(token_of("FOREX:XAUUSD:8176:FxSpot", {}), "8176:FxSpot"); // typed with its number
    }

    void in_doubt_the_exchange_has_to_be_given() {
        const QJsonArray two{listing(11, "ABC:xpar", "Stock", "PAR", "EUR"),
                             listing(12, "ABC:xetr", "Stock", "FSE", "EUR")};
        QCOMPARE(token_of("ABC", two), "Saxo has several ABC (EURONEXT, XETRA): choose the exchange.");
        // One company on two exchanges: its home.
        const QJsonArray home{listing(13, "ABD:xpar", "Stock", "PAR", "EUR"),
                              listing(14, "ABD:xetr", "Stock", "FSE", "EUR", 13)};
        QCOMPARE(token_of("ABD", home), "13:Stock");
    }

    void a_search_that_fails_is_not_an_unknown_name() {
        BrokerScript saxo;
        saxo.on("GET /ref/v1/instruments", "", 503);
        saxo.on("GET /ref/v1/instruments", data({listing(15, "LATE:xnys")}));
        saxo.on("GET /trade/v1/infoprices/list", kNothing);
        QVERIFY(!broker_.get_quotes(session(), {"NYSE:LATE", "NYSE:LATER"}).success);
        QCOMPARE(saxo.made("GET /ref/v1/instruments").size(), 1); // the next one would fare no better
        QVERIFY(broker_.get_quotes(session(), {"NYSE:LATE"}).success);
    }

    // ── Session ──

    void signing_in_with_the_address_of_the_browser() {
        BrokerScript saxo;
        saxo.on("POST https://live.logonvalidation.net/token",
                R"({"access_token":"eyJ.a.b","expires_in":1200,"token_type":"Bearer","refresh_token":"5e7fa3d2",
                    "refresh_token_expires_in":2400})",
                201);
        saxo.on("GET /port/v1/clients/me", R"({"ClientId":"654321","ClientKey":"V-B8j","DefaultAccountId":"192134INET",
            "DefaultAccountKey":"uke8gbCUrk6l7TnS5fnIdQ==","DefaultCurrency":"EUR"})");
        const auto got = broker_.exchange_token(
            " APP ", "SECRET", "http://localhost/mytestapp?code=09cc-bf1c&state=y90dsygas98dygoidsahf8sa");
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.access_token, "eyJ.a.b");
        QCOMPARE(got.refresh_token, "5e7fa3d2");
        QCOMPARE(got.user_id, "192134INET");
        const auto settings = QJsonDocument::fromJson(got.additional_data.toUtf8()).object();
        QCOMPARE(settings.value("environment").toString(), "live");
        QCOMPARE(settings.value("account_key").toString(), "uke8gbCUrk6l7TnS5fnIdQ==");
        QVERIFY(std::abs(settings.value("token_expires_at").toDouble() - QDateTime::currentSecsSinceEpoch() - 1200) <
                5);
        const auto asked = saxo.made("POST https://live.logonvalidation.net/token").first();
        QCOMPARE(asked.form("grant_type"), "authorization_code");
        QCOMPARE(asked.form("code"), "09cc-bf1c");
        QCOMPARE(asked.form("redirect_uri"), "http://localhost/mytestapp");
        QCOMPARE(asked.form("client_id"), "APP");
    }

    void the_simulation_is_recognised_by_its_keys() {
        BrokerScript saxo;
        saxo.on("POST https://live.logonvalidation.net/token", R"({"error":"invalid_client"})", 401);
        saxo.on("POST https://sim.logonvalidation.net/token",
                R"({"access_token":"SIM","expires_in":1200,"refresh_token":"R"})");
        saxo.on("GET https://gateway.saxobank.com/sim/openapi/port/v1/clients/me",
                R"({"DefaultAccountId":"DEMO","DefaultAccountKey":"KEY="})");
        // A browser adds the slash.
        const auto got = broker_.exchange_token("APP", "SECRET", "http://localhost/?code=abc");
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(saxo.made("POST /token").size(), 2);
        QCOMPARE(saxo.made("POST https://sim").first().form("redirect_uri"), "http://localhost");
        BrokerCredentials creds;
        creds.access_token = got.access_token;
        creds.additional_data = got.additional_data;
        QVERIFY(broker_.is_paper_environment(creds));
        QVERIFY(!broker_.is_paper_environment(session()));
        saxo.on("GET /port/v1/balances/me", R"({"TotalValue":1})");
        QVERIFY(broker_.get_funds(creds).success);
        QVERIFY(saxo.sent.last().url.startsWith("https://gateway.saxobank.com/sim/openapi/"));
    }

    void a_token_for_a_day_works_in_the_simulation() {
        BrokerScript saxo;
        saxo.on("GET https://gateway.saxobank.com/sim/openapi/port/v1/clients/me",
                R"({"DefaultAccountId":"DEMO","DefaultAccountKey":"KEY="})");
        const auto token = [](qint64 ends) {
            const QByteArray claims = QJsonDocument(QJsonObject{{"exp", ends}}).toJson(QJsonDocument::Compact);
            return "eyJhbGc." + claims.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) +
                   ".sig";
        };
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const auto got = broker_.exchange_token("", "", token(now + 7200));
        QVERIFY2(got.success, qPrintable(got.error));
        QVERIFY(got.refresh_token.isEmpty());
        const auto settings = QJsonDocument::fromJson(got.additional_data.toUtf8()).object();
        QCOMPARE(settings.value("environment").toString(), "sim");
        QVERIFY(std::abs(settings.value("token_expires_at").toDouble() - now - 7200) < 5);
        QVERIFY(broker_.exchange_token("", "", token(now - 60)).error.contains("expired"));
    }

    void a_sign_in_that_fails_says_why() {
        {
            BrokerScript saxo;
            saxo.on("POST https://live.logonvalidation.net/token",
                    R"({"error":"invalid_grant","error_description":"The authorization code has expired"})", 400);
            saxo.on("POST https://sim.logonvalidation.net/token", R"({"error":"invalid_client"})", 401);
            const auto got = broker_.exchange_token("APP", "SECRET", "09cc-bf1c");
            QVERIFY(!got.success);
            QVERIFY(got.error.contains("The authorization code has expired"));
        }
        BrokerScript saxo;
        QVERIFY(broker_.exchange_token("APP", "SECRET", " ").error.contains("logonvalidation.net/authorize"));
        QVERIFY(saxo.sent.isEmpty());
        QVERIFY(broker_.exchange_token("APP", "SECRET", "http://localhost/?error=access_denied")
                    .error.contains("no sign-in code"));
        saxo.on("POST https://live.logonvalidation.net/token", R"({"access_token":"A"})");
        saxo.on("GET /port/v1/clients/me", "", 503);
        QVERIFY(!broker_.exchange_token("APP", "SECRET", "code").success); // orders would have no account to go to
    }

    void renewing_the_session() {
        BrokerScript saxo;
        saxo.on("POST https://live.logonvalidation.net/token",
                R"({"access_token":"NEW","expires_in":1200,"refresh_token":"NEXT"})");
        const auto got = broker_.refresh_session(session());
        QVERIFY(got.success);
        QCOMPARE(got.access_token, "NEW");
        QCOMPARE(got.refresh_token, "NEXT");
        QCOMPARE(QJsonDocument::fromJson(got.additional_data.toUtf8()).object().value("account_key").toString(),
                 "HOME=");
        QCOMPARE(saxo.sent.first().form("grant_type"), "refresh_token");
        QCOMPARE(saxo.sent.first().form("refresh_token"), "REFRESH");
        QCOMPARE(saxo.sent.first().form("redirect_uri"), "http://localhost");

        BrokerCredentials day_token = session("sim");
        day_token.refresh_token.clear();
        QVERIFY(!broker_.refresh_session(day_token).success);
        QCOMPARE(saxo.sent.size(), 1);
    }

    void only_a_dead_session_signs_the_user_out() {
        BrokerScript saxo;
        saxo.on("GET /port/v1/balances/me", "", 401);
        saxo.on("GET /port/v1/balances/me", "<html><body><h1>Access Denied</h1></body></html>", 403);
        saxo.on("GET /port/v1/balances/me", R"({"ErrorCode":"RateLimitExceeded","Message":"Too many requests"})", 429);
        saxo.on("GET /port/v1/balances/me", R"({"unexpected":true})");
        QCOMPARE(broker_.validate_session(session()).status, SessionCheck::Status::Expired);
        const auto blocked = broker_.validate_session(session());
        QCOMPARE(blocked.status, SessionCheck::Status::Inconclusive);
        QVERIFY(blocked.detail.contains("internet address"));
        QCOMPARE(broker_.get_funds(session()).error, "Too many requests");
        QVERIFY(!broker_.get_funds(session()).success);
    }

    // ── Orders ──

    void a_market_order() {
        const QJsonObject form = sent_form(ticket("307:Stock", OrderType::Market, 50));
        QCOMPARE(form.value("Uic").toInt(), 307);
        QCOMPARE(form.value("AssetType").toString(), "Stock");
        QCOMPARE(form.value("AccountKey").toString(), "HOME=");
        QCOMPARE(form.value("BuySell").toString(), "Buy");
        QCOMPARE(form.value("Amount").toDouble(), 50.0);
        QCOMPARE(form.value("OrderType").toString(), "Market");
        QCOMPARE(form.value("OrderDuration").toObject().value("DurationType").toString(), "DayOrder");
        QCOMPARE(form.value("ManualOrder").toBool(), true);
        QCOMPARE(form.value("ExternalReference").toString(), "finabc");
        QVERIFY(!form.contains("OrderPrice"));
        QVERIFY(!form.contains("Orders"));
    }

    void prices_go_where_they_belong() {
        auto order = ticket("307:Stock", OrderType::Limit, 50, 60.128);
        order.side = OrderSide::Sell;
        QJsonObject form = sent_form(order);
        QCOMPARE(form.value("BuySell").toString(), "Sell");
        QCOMPARE(form.value("OrderPrice").toDouble(), 60.13); // in steps of a cent
        QCOMPARE(sent_form(ticket("307:Stock", OrderType::Limit, 50, 0.51234)).value("OrderPrice").toDouble(), 0.5123);

        form = sent_form(ticket("307:Stock", OrderType::StopLoss, 50, 0, 65));
        QCOMPARE(form.value("OrderType").toString(), "StopIfTraded");
        QCOMPARE(form.value("OrderPrice").toDouble(), 65.0); // the trigger, which used to be 0
        QVERIFY(!form.contains("StopLimitPrice"));

        form = sent_form(ticket("307:Stock", OrderType::StopLossLimit, 50, 66, 65));
        QCOMPARE(form.value("OrderType").toString(), "StopLimit");
        QCOMPARE(form.value("OrderPrice").toDouble(), 66.0);     // "a limit order will be placed with the OrderPrice
        QCOMPARE(form.value("StopLimitPrice").toDouble(), 65.0); //  if the StopLimitPrice is met"

        form = sent_form(ticket("21:FxSpot", OrderType::StopLoss, 10000, 0, 1.062873));
        QCOMPARE(form.value("OrderType").toString(), "Stop");
        QCOMPARE(form.value("OrderPrice").toDouble(), 1.06285); // the example in Saxo's article
    }

    void how_long_an_order_works() {
        const auto duration = [this](OrderType type, const QString& validity) {
            auto order = ticket("307:Stock", type, 1, type == OrderType::Market ? 0 : 60);
            order.validity = validity;
            order.product_type = ProductType::Delivery;
            const auto form = sent_form(order);
            return form.value("OrderDuration").toObject().value("DurationType").toString() +
                   form.value("refused").toString();
        };
        QCOMPARE(broker_.profile().validities, (QStringList{"DAY", "GTC", "IOC", "OPG", "CLS"}));
        QCOMPARE(duration(OrderType::Limit, "DAY"), "DayOrder");
        QCOMPARE(duration(OrderType::Limit, ""), "DayOrder");
        QCOMPARE(duration(OrderType::Limit, "GTC"), "GoodTillCancel");
        QCOMPARE(duration(OrderType::Market, "GTC"), "DayOrder");
        QCOMPARE(duration(OrderType::Market, "IOC"), "ImmediateOrCancel");
        QCOMPARE(duration(OrderType::Market, "OPG"), "AtTheOpening");
        QCOMPARE(duration(OrderType::Market, "CLS"), "AtTheClose");
        // Not one of those this share has.
        QCOMPARE(duration(OrderType::Limit, "IOC"), "Saxo takes no order of this kind for KO with the validity IOC.");
        QVERIFY(duration(OrderType::Limit, "GTX").contains("GTX"));
    }

    void before_and_after_regular_hours() {
        QVERIFY(broker_.profile().after_market_orders);
        auto order = ticket("307:Stock", OrderType::Limit, 1, 60);
        order.amo = true;
        const auto form = sent_form(order);
        QCOMPARE(form.value("ExecuteAtTradingSession").toString(), "All");
        QCOMPARE(form.value("OrderDuration").toObject().value("DurationType").toString(), "DayOrder");
        for (const OrderType type : {OrderType::Market, OrderType::StopLoss, OrderType::StopLossLimit}) {
            order = ticket("307:Stock", type, 1, 60, 61);
            order.amo = true;
            QVERIFY(refusal(order).contains("only limit orders"));
        }
        {
            order = ticket("307:Stock", OrderType::Limit, 1, 60);
            order.amo = true;
            order.stop_loss = 55;
            BrokerScript saxo;
            script_rules(saxo);
            saxo.on("POST /trade/v2/orders", kPlaced);
            QVERIFY(broker_.place_order(session(), order).note.contains("regular hours only"));
            const auto leg = saxo.made("POST /").first().json().value("Orders").toArray().first().toObject();
            QVERIFY(!leg.contains("ExecuteAtTradingSession")); // refused for a stop
        }
        {
            BrokerScript saxo;
            saxo.on("GET /ref/v1/instruments/details/308/Stock",
                    R"({"IsExtendedTradingHoursEnabled":false,"TickSize":0.01})");
            order.instrument_token = "308:Stock";
            QVERIFY(broker_.place_order(session(), order).error.contains("outside regular hours"));
            QVERIFY(saxo.made("POST /").isEmpty());
        }
        auto pair = ticket("21:FxSpot", OrderType::Market, 10000); // open all night
        pair.amo = true;
        QVERIFY(!sent_form(pair).contains("ExecuteAtTradingSession"));
    }

    void the_product_is_that_of_the_position() {
        // Else a position could not be matched with the orders and plans behind it.
        auto order = ticket("21:FxSpot", OrderType::Market, 10000);
        for (const char* token : {"21:FxSpot", "4913:CfdOnIndex", "500:ContractFutures", "9001:StockOption"}) {
            order.instrument_token = token;
            order.product_type = ProductType::Delivery;
            QVERIFY(refusal(order).contains("on margin"));
        }
        order.instrument_token = "21:FxSpot";
        order.product_type = ProductType::Margin;
        QCOMPARE(sent_form(order).value("AssetType").toString(), "FxSpot");
        order.product_type = ProductType::Intraday; // nobody has named one
        QCOMPARE(sent_form(order).value("AssetType").toString(), "FxSpot");
        for (const char* type : {"Stock", "Etf", "Fund", "Bond", "MutualFund", "WarrantSpread"})
            QCOMPARE(broker_.product_from_wire(type), ProductType::Delivery);
        for (const char* type :
             {"CfdOnStock", "FxSpot", "FxVanillaOption", "ContractFutures", "FuturesStrategy", "StockOption"})
            QCOMPARE(broker_.product_from_wire(type), ProductType::Margin);
    }

    void orders_that_cannot_be() {
        QCOMPARE(refusal(ticket("307:Stock", OrderType::Limit, 5)), "The order needs a limit price.");
        QCOMPARE(refusal(ticket("307:Stock", OrderType::StopLoss, 5)), "The order needs a trigger price.");
        QCOMPARE(refusal(ticket("307:Stock", OrderType::Market, 0)), "The order needs a quantity.");
        auto order = ticket("307:Stock", OrderType::Market, 5);
        order.product_type = ProductType::BracketOrder;
        QVERIFY(refusal(order).contains("needs a stop-loss"));
    }

    void a_person_or_a_program() {
        auto order = ticket("307:Stock", OrderType::Market, 5);
        order.source = "ticket";
        QCOMPARE(sent_form(order).value("ManualOrder").toBool(), true);
        for (const char* source : {"algo:7", "exit_plan:3", "workflow_exit:2", "agent:claude_code"}) {
            order.source = source;
            const auto form = sent_form(order);
            QVERIFY(form.contains("ManualOrder"));
            QCOMPARE(form.value("ManualOrder").toBool(), false);
        }
    }

    void shares_as_a_cfd() {
        auto order = ticket("307:Stock", OrderType::Market, 5);
        order.product_type = ProductType::Margin;
        {
            BrokerScript saxo;
            saxo.on("GET /ref/v1/instruments/details/307/CfdOnStock",
                    R"({"SupportedOrderTypes":["Market","Limit","Stop"]})");
            saxo.on("POST /trade/v2/orders", kPlaced);
            QVERIFY(broker_.place_order(session(), order).success);
            QCOMPARE(saxo.made("POST /trade/v2/orders").first().json().value("AssetType").toString(), "CfdOnStock");
        }
        order.instrument_token = "399:Stock";
        QCOMPARE(refusal(order), "Saxo has no CFD on KO.");
        // What is one already, and what is always on margin, stays as it is.
        order.instrument_token = "307:CfdOnStock";
        QCOMPARE(sent_form(order).value("AssetType").toString(), "CfdOnStock");
        order.instrument_token = "21:FxSpot";
        QCOMPARE(sent_form(order).value("AssetType").toString(), "FxSpot");
    }

    void options_open_or_close() {
        const char* const kHeld =
            R"({"Data":[{"PositionBase":{"AccountKey":"HOME=","Amount":-3,"AssetType":"StockOption",
            "Uic":9001}},{"PositionBase":{"AccountKey":"OTHER=","Amount":8,"AssetType":"StockOption","Uic":9001}}]})";
        const auto effect = [&](OrderSide side, double contracts) {
            BrokerScript saxo;
            saxo.on("GET /port/v1/positions/me", kHeld);
            saxo.on("POST /trade/v2/orders", kPlaced);
            auto order = ticket("9001:StockOption", OrderType::Market, contracts);
            order.side = side;
            const auto placed = broker_.place_order(session(), order);
            return placed.success ? saxo.made("POST /").first().json().value("ToOpenClose").toString() : placed.error;
        };
        QCOMPARE(effect(OrderSide::Buy, 3), "ToClose");
        QCOMPARE(effect(OrderSide::Sell, 3), "ToOpen");
        QVERIFY(effect(OrderSide::Buy, 4).contains("close 3 contracts"));
        BrokerScript saxo; // not known: then nothing is guessed
        saxo.on("GET /port/v1/positions/me", "", 503);
        QVERIFY(!broker_.place_order(session(), ticket("9001:StockOption", OrderType::Market, 1)).success);
        QVERIFY(saxo.made("POST /").isEmpty());
    }

    void a_stop_and_a_target_go_with_the_entry() {
        auto order = ticket("307:Stock", OrderType::Limit, 1000, 155);
        order.stop_loss = 150;
        order.take_profit = 165;
        const QJsonObject form = sent_form(order);
        QCOMPARE(form.value("OrderPrice").toDouble(), 155.0);
        const QJsonArray legs = form.value("Orders").toArray();
        QCOMPARE(legs.size(), 2);
        const QJsonObject target = legs[0].toObject();
        QCOMPARE(target.value("OrderType").toString(), "Limit");
        QCOMPARE(target.value("OrderPrice").toDouble(), 165.0);
        QCOMPARE(target.value("BuySell").toString(), "Sell");
        QCOMPARE(target.value("Amount").toDouble(), 1000.0);
        QCOMPARE(target.value("OrderDuration").toObject().value("DurationType").toString(), "GoodTillCancel");
        const QJsonObject stop = legs[1].toObject();
        QCOMPARE(stop.value("OrderType").toString(), "StopIfTraded");
        QCOMPARE(stop.value("OrderPrice").toDouble(), 150.0);

        order.stop_loss = 156;
        QVERIFY(refusal(order).contains("must be below its price"));
        order.stop_loss = 150;
        order.take_profit = 154;
        QVERIFY(refusal(order).contains("must be above its price"));
        order.side = OrderSide::Sell; // the other way round
        order.stop_loss = 160;
        order.take_profit = 150;
        QCOMPARE(sent_form(order).value("Orders").toArray().size(), 2);
        order.instrument_token = "500:ContractFutures";
        QVERIFY(refusal(order).contains("futures"));
    }

    void an_entry_without_its_stop_is_taken_back() {
        auto order = ticket("307:Stock", OrderType::Limit, 10, 155);
        order.stop_loss = 1;
        order.take_profit = 165;
        const char* const kHalf = R"({"OrderId":"74994594","Orders":[{"OrderId":"74994595"},{"ErrorInfo":{
            "ErrorCode":"TooFarFromEntryOrder","Message":"Order price is too far from the entry order"}}]})";
        {
            BrokerScript saxo;
            script_rules(saxo);
            saxo.on("POST /trade/v2/orders", kHalf, 400);
            saxo.on("DELETE /trade/v2/orders/74994594?AccountKey=HOME%3D", R"({"Orders":[{"OrderId":"74994594"}]})");
            const auto placed = broker_.place_order(session(), order);
            QVERIFY(!placed.success);
            QVERIFY(placed.error.contains("too far from the entry order"));
            QCOMPARE(saxo.made("DELETE /trade/v2/orders").size(), 1);
        }
        BrokerScript saxo; // too late: it has filled
        script_rules(saxo);
        saxo.on("POST /trade/v2/orders", kHalf, 400);
        saxo.on("DELETE /trade/v2/orders/",
                R"({"ErrorInfo":{"ErrorCode":"TooLateToCancelOrder","Message":"Too late"}})", 400);
        const auto placed = broker_.place_order(session(), order);
        QVERIFY(placed.success);
        QCOMPARE(placed.order_id, "74994594");
        QVERIFY(placed.note.contains("protect the position"));
    }

    void a_refusal_in_saxos_words() {
        const auto told = [this](const QByteArray& body, int status) {
            BrokerScript saxo;
            saxo.on("POST /trade/v2/orders", body, status);
            const auto placed = broker_.place_order(session(), ticket("307:Stock", OrderType::Market, 1));
            return placed.success ? "placed " + placed.order_id + placed.note : placed.error;
        };
        QCOMPARE(
            told(R"({"ErrorInfo":{"ErrorCode":"OrderValueToSmall","Message":"Order value must be above the minimum"}})",
                 400),
            "Order value must be above the minimum");
        QCOMPARE(
            told(R"({"Message":"The request is invalid.","ModelState":{"Amount":["Amount must be same for all orders"]},
                          "ErrorCode":"InvalidModelState"})",
                 400),
            "The request is invalid. Amount: Amount must be same for all orders");
        QCOMPARE(told(R"({"ErrorInfo":{"ErrorCode":"NotOwned"}})", 200), "NotOwned"); // a refusal can come with 200
        QVERIFY(told("", 401).startsWith("[TOKEN_EXPIRED]"));
        QCOMPARE(told(R"({"OrderId":49036233})", 200), "placed 49036233"); // a number as well as text
        const QString waiting = told(R"({"ErrorInfo":{"ErrorCode":"TradeNotCompleted",
            "Message":"Your trade request could not be completed at this time"},"OrderId":"55024416"})",
                                     202);
        QVERIFY(waiting.startsWith("placed 55024416"));
        QVERIFY(waiting.contains("not confirmed"));
    }

    void a_notice_to_accept_first() {
        BrokerScript saxo;
        saxo.on("POST /trade/v2/orders",
                R"({"ErrorInfo":{"ErrorCode":"PreTradeDisclaimersExists","Message":"Disclaimers",
            "PreTradeDisclaimers":{"DisclaimerContext":"bbe4","DisclaimerTokens":["token1234","token4567"]}}})",
                400);
        saxo.on("GET /dm/v2/disclaimers", R"({"Data":[{"DisclaimerToken":"token1234","IsBlocking":false,
            "Title":"Malaysian Ringgit declaration"},{"DisclaimerToken":"token4567","Title":"Sample Disclaimer"}]})");
        const auto placed = broker_.place_order(session(), ticket("307:Stock", OrderType::Market, 1));
        QVERIFY(!placed.success);
        QVERIFY(placed.error.contains("Malaysian Ringgit declaration; Sample Disclaimer"));
        QVERIFY(placed.error.contains("SaxoTraderGO"));
        QCOMPARE(saxo.made("GET /dm/v2/disclaimers").first().query("DisclaimerTokens"), "token1234,token4567");
    }

    void an_order_without_an_answer_is_looked_for() {
        const char* const kOpen = R"({"Data":[{"OrderId":"1","ExternalReference":"another"},
            {"OrderId":"77","ExternalReference":"finabc","Status":"Working"}]})";
        for (const int status : {0, 409, 503}) {
            BrokerScript saxo;
            saxo.on("POST /trade/v2/orders", "", status);
            saxo.on("GET /port/v1/orders/me", kOpen);
            const auto placed = broker_.place_order(session(), ticket("307:Stock", OrderType::Market, 1));
            QVERIFY(placed.success);
            QCOMPARE(placed.order_id, "77");
            QCOMPARE(saxo.made("POST /trade/v2/orders").size(), 1); // never sent twice
            QCOMPARE(saxo.made("POST /trade/v2/orders").first().headers.value("x-request-id"), "finabc");
        }
        {
            BrokerScript saxo; // filled at once: only the log knows it
            saxo.on("POST /trade/v2/orders", "", 0);
            saxo.on("GET /port/v1/orders/me", kNothing);
            saxo.on("GET /cs/v1/audit/orderactivities", R"({"Data":[{"OrderId":"78","ExternalReference":"finabc",
                "Status":"FinalFill","SubStatus":"Confirmed"}]})");
            QCOMPARE(broker_.place_order(session(), ticket("307:Stock", OrderType::Market, 1)).order_id, "78");
        }
        BrokerScript saxo;
        saxo.on("POST /trade/v2/orders", "", 0);
        saxo.on("GET /port/v1/orders/me", kNothing);
        saxo.on("GET /cs/v1/audit/orderactivities", kNothing);
        const auto placed = broker_.place_order(session(), ticket("307:Stock", OrderType::Market, 1));
        QVERIFY(!placed.success);
        QVERIFY(placed.error.contains("outcome unknown"));
    }

    void orders_of_one_session_are_spaced_out() {
        BrokerScript saxo;
        saxo.on("POST /trade/v2/orders", kPlaced);
        const auto creds = session();
        QElapsedTimer clock;
        clock.start();
        QVERIFY(broker_.place_order(creds, ticket("307:Stock", OrderType::Market, 1)).success);
        QVERIFY(clock.elapsed() < 500);
        QVERIFY(broker_.place_order(creds, ticket("307:Stock", OrderType::Market, 1)).success);
        QVERIFY(clock.elapsed() >= 1000); // Saxo takes one a second
    }

    void changing_an_order() {
        const char* const kOpen = R"({"Data":[
            {"OrderId":"49318458","AccountKey":"OTHER=","Amount":250000,"AssetType":"FxSpot","BuySell":"Buy",
             "Duration":{"DurationType":"GoodTillCancel"},"OpenOrderType":"Limit","OrderRelation":"StandAlone","Price":1.05,
             "Status":"Working","Uic":21},
            {"OrderId":"48986367","AccountKey":"HOME=","Amount":50,"AssetType":"Stock","BuySell":"Buy",
             "Duration":{"DurationType":"DayOrder"},"OpenOrderType":"Limit","OrderRelation":"IfDoneMaster","Price":40,"Uic":307,
             "RelatedOpenOrders":[{"Amount":50,"OpenOrderType":"StopIfTraded","OrderId":"48986369","OrderPrice":39,
              "Duration":{"DurationType":"GoodTillCancel"}},{"Amount":50,"OpenOrderType":"Limit","OrderId":"48986368",
              "OrderPrice":41}]},
            {"OrderId":"3","AssetType":"Stock","OpenOrderType":"StopIfTraded","Price":39,"Amount":50,"Uic":307},
            {"OrderId":"4","AssetType":"Stock","OpenOrderType":"TrailingStopIfTraded","Uic":307}]})";
        const auto change = [&](const QString& id, OrderType type, double quantity, double price, double stop,
                                const QByteArray& answer, int status, QJsonObject* form) {
            BrokerScript saxo;
            script_rules(saxo);
            saxo.on("GET /port/v1/orders/me", kOpen);
            saxo.on("PATCH /trade/v2/orders", answer, status);
            OrderChange wanted;
            wanted.now.order_id = id;
            wanted.type = type;
            wanted.quantity = quantity;
            wanted.price = price;
            wanted.stop_price = stop;
            const auto changed = broker_.change_order(session(), wanted);
            if (form && !saxo.made("PATCH /").isEmpty())
                *form = saxo.made("PATCH /").first().json();
            return changed.success ? changed.order_id : changed.error;
        };
        QJsonObject form;
        QCOMPARE(change("49318458", OrderType::Limit, 250000, 1.062873, 0, R"({"OrderId":"49318458"})", 200, &form),
                 "49318458");
        QCOMPARE(form.value("AccountKey").toString(), "OTHER="); // the account the order is in
        QCOMPARE(form.value("AssetType").toString(), "FxSpot");
        QCOMPARE(form.value("OrderPrice").toDouble(), 1.06285);
        QCOMPARE(form.value("OrderDuration").toObject().value("DurationType").toString(), "GoodTillCancel");
        QVERIFY(!form.contains("Orders"));

        // Its exits have to be for as many.
        change("48986367", OrderType::Limit, 30, 40, 0, R"({"OrderId":"48986367"})", 200, &form);
        QCOMPARE(form.value("Amount").toDouble(), 30.0);
        const QJsonArray legs = form.value("Orders").toArray();
        QCOMPARE(legs.size(), 2);
        QCOMPARE(legs[0].toObject().value("Amount").toDouble(), 30.0);
        QCOMPARE(legs[0].toObject().value("OrderType").toString(), "StopIfTraded");
        QCOMPARE(legs[0].toObject().value("OrderPrice").toDouble(), 39.0);
        QVERIFY(!legs[0].toObject().contains("OpenOrderType"));

        // A stop becomes the target.
        change("3", OrderType::Limit, 50, 45, 0, R"({"OrderId":"3"})", 200, &form);
        QCOMPARE(form.value("OrderType").toString(), "Limit");
        QCOMPARE(form.value("OrderPrice").toDouble(), 45.0);
        QCOMPARE(change("3", OrderType::Limit, 50, 45, 0,
                        R"({"ErrorInfo":{"ErrorCode":"IllegalOrderTypeChange","Message":"Illegal order type change"}})",
                        200, nullptr),
                 "Illegal order type change");
        QVERIFY(change("4", OrderType::Limit, 50, 45, 0, "", 200, nullptr).contains("TrailingStopIfTraded"));
        QVERIFY(change("999", OrderType::Limit, 1, 1, 0, "", 200, nullptr).contains("not open"));
    }

    void cancelling_an_order() {
        {
            BrokerScript saxo;
            saxo.on("DELETE /trade/v2/orders/49039256?AccountKey=HOME%3D", R"({"Orders":[{"OrderId":"49039256"}]})");
            QVERIFY(broker_.cancel_order(session(), "49039256").success);
            QCOMPARE(saxo.sent.size(), 1);
        }
        {
            BrokerScript saxo; // it is in another account of the user
            saxo.on("DELETE ?AccountKey=HOME", R"({"ErrorInfo":{"ErrorCode":"OrderNotFound","Message":"Not found"}})",
                    400);
            saxo.on("DELETE ?AccountKey=OTHER", R"({"Orders":[{"OrderId":"5"}]})");
            saxo.on("GET /port/v1/orders/me", R"({"Data":[{"OrderId":"5","AccountKey":"OTHER="}]})");
            QVERIFY(broker_.cancel_order(session(), "5").success);
        }
        BrokerScript saxo; // refused, with 200
        saxo.on(
            "DELETE /trade/v2/orders/",
            R"({"Orders":[{"ErrorInfo":{"ErrorCode":"TooLateToCancelOrder","Message":"Too late to cancel order"}}]})");
        saxo.on("GET /port/v1/orders/me", kNothing);
        QCOMPARE(broker_.cancel_order(session(), "5").error, "Too late to cancel order");
    }

    void cancelling_everything() {
        const QByteArray before = R"({"Data":[
            {"OrderId":"1","AccountKey":"HOME=","OrderRelation":"IfDoneMaster"},
            {"OrderId":"2","AccountKey":"HOME=","OrderRelation":"IfDoneSlaveOco"},
            {"OrderId":"3","AccountKey":"HOME=","OrderRelation":"IfDoneSlaveOco"},
            {"OrderId":"4","AccountKey":"HOME=","OrderRelation":"StandAlone"},
            {"OrderId":"5","AccountKey":"OTHER=","OrderRelation":"StandAlone"}]})";
        const QByteArray left = R"({"Data":[{"OrderId":"4","AccountKey":"HOME=","OrderRelation":"StandAlone"}]})";
        BrokerScript saxo;
        saxo.on("GET /port/v1/orders/me", before);
        saxo.on("GET /port/v1/orders/me", left);
        saxo.on("DELETE /trade/v2/orders/",
                R"({"ErrorInfo":{"ErrorCode":"TooLateToCancelOrder","Message":"Too late"}})", 400);
        const auto all = broker_.cancel_all_orders(session());
        QVERIFY(all.success);
        QCOMPARE(saxo.made("DELETE /trade/v2/orders/1,4?AccountKey=HOME").size(), 1); // exits go with their entry
        QCOMPARE(saxo.made("DELETE /trade/v2/orders/5?AccountKey=OTHER").size(), 1);
        QCOMPARE(all.data->total_attempted, 5);
        QCOMPARE(all.data->canceled_order_ids, (QStringList{"1", "2", "3", "5"}));
        QCOMPARE(all.data->failed.size(), 1);
        QCOMPARE(all.data->failed.first().first, "4");
        QCOMPARE(all.data->failed.first().second, "Too late");

        BrokerScript none;
        none.on("GET /port/v1/orders/me", kNothing);
        const auto nothing = broker_.cancel_all_orders(session());
        QVERIFY(nothing.success);
        QCOMPARE(nothing.data->total_attempted, 0);
        BrokerScript down;
        down.on("GET /port/v1/orders/me", "", 503);
        QVERIFY(!broker_.cancel_all_orders(session()).success);
    }

    // ── The order book ──

    void open_orders_and_what_happened_today() {
        BrokerScript saxo;
        saxo.on("GET /port/v1/orders/me", R"({"Data":[
            {"OrderId":"1","AccountKey":"HOME=","Amount":250000,"FilledAmount":100000,"AssetType":"FxSpot","BuySell":"Buy",
             "DisplayAndFormat":{"Symbol":"EURUSD","Currency":"USD"},"OpenOrderType":"Limit","OrderTime":"2026-04-12T07:56:00.123456Z",
             "Price":1.05,"Status":"Working","Uic":21},
            {"OrderId":"2","Amount":50,"AssetType":"Stock","BuySell":"Sell","DisplayAndFormat":{"Symbol":"KO:xnys","Currency":"USD"},
             "OpenOrderType":"StopIfTraded","Price":39,"Status":"Working","Uic":307},
            {"OrderId":"3","Amount":50,"AssetType":"Stock","BuySell":"Sell","DisplayAndFormat":{"Symbol":"KO:xnys","Currency":"USD"},
             "OpenOrderType":"StopLimit","Price":38,"StopLimitPrice":39,"Status":"NotWorking","Uic":307},
            {"OrderId":"4","Amount":7,"AssetType":"Stock","BuySell":"Buy","DisplayAndFormat":{"Symbol":"BRKb:xnys","Currency":"USD"},
             "OpenOrderType":"Limit","Price":400,"Status":"Working","Uic":6}]})");
        saxo.on("GET /cs/v1/audit/orderactivities", R"({"Data":[
            {"OrderId":"1","Status":"Fill","SubStatus":"Confirmed","AveragePrice":1.0499,"FilledAmount":100000,"Amount":250000},
            {"OrderId":"4","Status":"FinalFill","SubStatus":"Confirmed","Amount":7,"FilledAmount":7,"AveragePrice":399.5,
             "AssetType":"Stock","BuySell":"Buy","DisplayAndFormat":{"Symbol":"BRKb:xnys"},"OrderType":"Limit","Price":400},
            {"OrderId":"5","Status":"Cancelled","SubStatus":"Confirmed","Amount":3,"BuySell":"Buy","OrderType":"Limit","Price":9},
            {"OrderId":"6","Status":"Placed","SubStatus":"Rejected","Amount":3,"BuySell":"Buy","OrderType":"Market","Price":9},
            {"OrderId":"7","Status":"Expired","SubStatus":"Confirmed","Amount":3,"OrderType":"Limit"}]})");
        const auto book = broker_.get_orders(session());
        QVERIFY2(book.success, qPrintable(book.error));
        QCOMPARE(saxo.made("GET /port/v1/orders/me").first().query("Status"), "All");
        QCOMPARE(saxo.made("GET /cs/v1/audit").first().query("EntryType"), "Last");
        QCOMPARE(saxo.made("GET /cs/v1/audit").first().query("FromDateTime"),
                 QDateTime::currentDateTimeUtc().date().toString(Qt::ISODate) + "T00:00:00Z");
        QCOMPARE(book.data->size(), 7);
        const BrokerOrderInfo& part = book.data->at(0);
        QCOMPARE(part.status, "partial");
        QCOMPARE(part.symbol, "EURUSD");
        QCOMPARE(part.exchange, "FOREX");
        QCOMPARE(part.side, "buy");
        QCOMPARE(part.order_type, order_type_str(OrderType::Limit));
        QCOMPARE(part.product_type, "FxSpot");
        QCOMPARE(part.filled_qty, 100000.0);
        QCOMPARE(part.avg_price, 1.0499);
        QCOMPARE(part.price, 1.05);
        QCOMPARE(part.timestamp, "2026-04-12T07:56:00.123Z");
        const BrokerOrderInfo& stop = book.data->at(1);
        QCOMPARE(stop.status, "trigger_pending");
        QCOMPARE(stop.order_type, order_type_str(OrderType::StopLoss));
        QCOMPARE(stop.price, 0.0);
        QCOMPARE(stop.stop_price, 39.0);
        QCOMPARE(stop.trigger_price, 39.0);
        QCOMPARE(stop.exchange, "NYSE");
        const BrokerOrderInfo& waiting = book.data->at(2);
        QCOMPARE(waiting.status, "pending");
        QCOMPARE(waiting.price, 38.0);
        QCOMPARE(waiting.stop_price, 39.0);
        QVERIFY(!waiting.message.isEmpty());
        QCOMPARE(book.data->at(3).status, "filled"); // the list of open orders is behind
        QCOMPARE(book.data->at(3).symbol, "BRK.B");
        QCOMPARE(book.data->at(3).avg_price, 399.5);
        QCOMPARE(book.data->at(4).status, "cancelled");
        QCOMPARE(book.data->at(5).status, "rejected");
        QVERIFY(!book.data->at(5).message.isEmpty());
        QCOMPARE(book.data->at(5).price, 0.0);
        QCOMPARE(book.data->at(6).status, "expired");
    }

    void a_book_that_cannot_be_read_is_not_empty() {
        {
            BrokerScript saxo;
            saxo.on("GET /port/v1/orders/me", kNothing);
            saxo.on("GET /cs/v1/audit/orderactivities", kNothing);
            const auto book = broker_.get_orders(session());
            QVERIFY(book.success);
            QVERIFY(book.data->isEmpty());
        }
        {
            BrokerScript saxo; // an app without the right to read the log
            saxo.on("GET /port/v1/orders/me",
                    R"({"Data":[{"OrderId":"1","Status":"Working","OpenOrderType":"Limit"}]})");
            saxo.on("GET /cs/v1/audit/orderactivities", "", 403);
            QCOMPARE(broker_.get_orders(session()).data->size(), 1);
        }
        BrokerScript saxo;
        saxo.on("GET /port/v1/orders/me", kNothing);
        saxo.on("GET /cs/v1/audit/orderactivities", "", 503);
        QVERIFY(!broker_.get_orders(session()).success);
        saxo.on("GET /port/v1/positions/me", R"({"surprise":1})");
        QVERIFY(!broker_.get_positions(session()).success);
        QVERIFY(!broker_.get_fills(session()).success);
    }

    void todays_executions_page_by_page() {
        const QByteArray first = R"({"Data":[
            {"LogId":"34139674","OrderId":"1000001","ActivityTime":"2026-05-15T15:14:44.588000Z","Amount":500,"FillAmount":200,
             "FilledAmount":200,"ExecutionPrice":99.8,"AveragePrice":99.8,"BuySell":"Sell","AssetType":"Stock",
             "DisplayAndFormat":{"Symbol":"GEN:xcse","Currency":"DKK"},"Status":"Fill","SubStatus":"Confirmed"}],"__next":"NEXT"})";
        BrokerScript saxo;
        saxo.on(
            "GET /cs/v1/audit/orderactivities",
            QByteArray(first).replace(
                "NEXT", "https://elsewhere.example/openapi/cs/v1/audit/orderactivities?$top=500&$skiptoken=34139674"));
        saxo.on("GET /cs/v1/audit/orderactivities", R"({"Data":[
            {"LogId":"34139675","OrderId":"1000001","ActivityTime":"2026-05-15T15:14:45Z","FillAmount":300,"FilledAmount":500,
             "ExecutionPrice":99.9,"BuySell":"Sell","AssetType":"Stock","DisplayAndFormat":{"Symbol":"GEN:xcse","Currency":"DKK"},
             "Status":"FinalFill","SubStatus":"Confirmed"}]})");
        const auto fills = broker_.get_fills(session());
        QVERIFY2(fills.success, qPrintable(fills.error));
        QCOMPARE(fills.data->size(), 2);
        QCOMPARE(fills.data->at(0).fill_id, "34139674");
        QCOMPARE(fills.data->at(0).order_id, "1000001");
        QCOMPARE(fills.data->at(0).symbol, "GEN");
        QCOMPARE(fills.data->at(0).exchange, "COPENHAGEN");
        QCOMPARE(fills.data->at(0).side, OrderSide::Sell);
        QCOMPARE(fills.data->at(0).quantity, 200.0);
        QCOMPARE(fills.data->at(0).price, 99.8);
        QCOMPARE(fills.data->at(0).timestamp, "2026-05-15T15:14:44.588Z");
        QCOMPARE(fills.data->at(1).quantity, 300.0);
        const auto pages = saxo.made("GET /cs/v1/audit/orderactivities");
        QCOMPARE(pages.size(), 2);
        QCOMPARE(pages[1].query("$skiptoken"), "34139674");
        QCOMPARE(pages[1].query("EntryType"), "All"); // the rest of the question stays
        QCOMPARE(pages[1].query("Status"), "Fill,FinalFill");
        QVERIFY(pages[1].url.startsWith("https://gateway.saxobank.com/openapi/cs/v1/audit/orderactivities?"));
    }

    // ── Portfolio ──

    void positions_are_added_up() {
        const QString now = utc(QDateTime::currentDateTimeUtc().addSecs(-60));
        const QString before = utc(QDateTime::currentDateTimeUtc().addDays(-10));
        const auto row = [](qint64 uic, const QString& type, const QString& symbol, const QString& currency,
                            double amount, double open, double price, double pnl, double pnl_base,
                            const QString& opened, const QString& account = "HOME=") {
            return QJsonObject{{"PositionBase", QJsonObject{{"AccountId", account.chopped(1)},
                                                            {"AccountKey", account},
                                                            {"Amount", amount},
                                                            {"AssetType", type},
                                                            {"ExecutionTimeOpen", opened},
                                                            {"OpenPrice", open},
                                                            {"Uic", uic},
                                                            {"Status", "Open"}}},
                               {"PositionView", QJsonObject{{"CurrentPrice", price},
                                                            {"ProfitLossOnTrade", pnl},
                                                            {"ProfitLossOnTradeInBaseCurrency", pnl_base}}},
                               {"DisplayAndFormat", QJsonObject{{"Symbol", symbol}, {"Currency", currency}}}};
        };
        BrokerScript saxo;
        saxo.on("GET /port/v1/positions/me",
                data({row(307, "Stock", "KO:xnys", "USD", 100, 50, 60, 1000, 900, before),
                      row(307, "Stock", "KO:xnys", "USD", -40, 58, 60, -80, -72, now), // sold today
                      row(21, "FxSpot", "EURUSD", "USD", -100000, 1.10, 1.09, 1000, 917.43, before),
                      row(899, "Stock", "VOD:xlon", "GBX", 1000, 70, 75, 5000, 58, now),
                      row(4001, "Etf", "CSPX:xlon", "USD", 10, 500, 510, 100, 91.7, now, "OTHER="),
                      row(307, "CfdOnStock", "KO:xnys", "USD", -5, 61, 60, 5, 4.6, now),
                      row(6, "Stock", "BRKb:xnys", "USD", 10, 400, 410, 100, 90, now),
                      row(6, "Stock", "BRKb:xnys", "USD", -10, 409, 410, -10, -9, now),
                      row(5005, "StockOption", "AAPL/21F26C140:xcbf", "USD", -2, 3, 4, -200, -180, now)}));
        saxo.on("GET /port/v1/closedpositions/me", kNothing);
        saxo.on("GET AssetType=Stock", R"({"Data":[{"Uic":307,"PriceInfoDetails":{"LastClose":59}}]})");
        saxo.on("GET AssetType=FxSpot", R"({"Data":[{"Uic":21,"PriceInfoDetails":{"LastClose":1.08}}]})");
        const auto book = broker_.get_positions(session());
        QVERIFY2(book.success, qPrintable(book.error));
        QHash<QString, BrokerPosition> by;
        for (const auto& p : *book.data)
            by.insert(p.instrument_token, p);
        QCOMPARE(by.size(), 7);

        const BrokerPosition& call = by["5005:StockOption"];
        QCOMPARE(call.quantity, -2.0);
        QCOMPARE(call.avg_price, 3.0); // per share, as the price is
        QCOMPARE(call.ltp, 4.0);
        QVERIFY(std::abs(gain_per_point(call) * (call.ltp - call.avg_price) - call.pnl) < 1e-9);

        const BrokerPosition& coke = by["307:Stock"];
        QCOMPARE(coke.multiplier, 1.0);
        QCOMPARE(coke.symbol, "KO");
        QCOMPARE(coke.exchange, "NYSE");
        QCOMPARE(coke.quantity, 60.0);
        QCOMPARE(coke.avg_price, 50.0);
        QCOMPARE(coke.ltp, 60.0);
        QCOMPARE(coke.pnl, 920.0); // 600 on the 60 that are left, 320 on the 40 that were sold
        QCOMPARE(coke.pnl_pct, 20.0);
        // (60 - 59) on the hundred since yesterday, and -80 of today's sale: = 60 x 1 + 40 x (58 - 59)
        QVERIFY(coke.day_pnl.has_value());
        QCOMPARE(*coke.day_pnl, 20.0);
        QCOMPARE(broker_.product_from_wire(coke.product_type), ProductType::Delivery);

        const BrokerPosition& euro = by["21:FxSpot"];
        QCOMPARE(euro.quantity, -100000.0);
        QCOMPARE(euro.side, "SHORT");
        QCOMPARE(euro.exchange, "FOREX");
        QCOMPARE(euro.pnl, 917.43); // in the account's currency: there is no exchange to tell another
        QVERIFY(euro.pnl_pct > 0);
        QVERIFY(std::abs(euro.multiplier - 0.91743) < 1e-9); // what a dollar is worth in it
        QVERIFY(std::abs(*euro.day_pnl + 917.43) < 0.01);    // it went from 1.08 to 1.09 against the position

        QCOMPARE(by["899:Stock"].exchange, "LSE");
        QCOMPARE(by["899:Stock"].avg_price, 70.0); // the price stays in pence,
        QCOMPARE(by["899:Stock"].pnl, 50.0);       // the result is in pounds
        QCOMPARE(*by["899:Stock"].day_pnl, 50.0);
        QCOMPARE(by["899:Stock"].multiplier, 0.01);

        const BrokerPosition& fund = by["4001:Etf:OTHER="]; // held in another account
        QCOMPARE(fund.exchange, "LSE_USD");
        QCOMPARE(fund.pnl, 91.7);

        const BrokerPosition& cfd = by["307:CfdOnStock"];
        QCOMPARE(cfd.quantity, -5.0);
        QCOMPARE(cfd.pnl, 5.0);
        QCOMPARE(broker_.product_from_wire(cfd.product_type), ProductType::Margin);

        QCOMPARE(by["6:Stock"].symbol, "BRK.B"); // closed today: its result still counts
        QCOMPARE(by["6:Stock"].quantity, 0.0);
        QCOMPARE(by["6:Stock"].pnl, 90.0);
        QCOMPARE(*by["6:Stock"].day_pnl, 90.0);

        QVERIFY(broker_.get_holdings(session()).success);
        QVERIFY(broker_.get_holdings(session()).data->isEmpty());
    }

    void what_real_time_netting_has_closed() {
        const QString before = utc(QDateTime::currentDateTimeUtc().addDays(-20));
        const QByteArray closed =
            QString(
                R"({"Data":[{"ClosedPosition":{"AccountId":"HOME","Amount":300000,"AssetType":"FxSpot","BuyOrSell":"Buy",
                "ClosedProfitLoss":9597,"ClosedProfitLossInBaseCurrency":9000,"ClosingPrice":1.09139,"ExecutionTimeClose":"%1",
                "ExecutionTimeOpen":"%2","OpenPrice":1.0594,"Uic":22},"DisplayAndFormat":{"Symbol":"GBPAUD","Currency":"AUD"}}]})")
                .arg(utc(QDateTime::currentDateTimeUtc()), before)
                .toUtf8();
        {
            BrokerScript saxo;
            saxo.on("GET /port/v1/positions/me", kNothing);
            saxo.on("GET /port/v1/closedpositions/me", closed);
            saxo.on("GET /trade/v1/infoprices/list",
                    R"({"Data":[{"Uic":22,"PriceInfoDetails":{"LastClose":1.0594}}]})");
            const auto book = broker_.get_positions(session());
            QCOMPARE(book.data->size(), 1);
            QCOMPARE(book.data->first().quantity, 0.0);
            QCOMPARE(book.data->first().pnl, 9000.0);
            QVERIFY(std::abs(*book.data->first().day_pnl - 9000.0) < 0.01);
        }
        BrokerScript saxo; // today's result cannot be told without that list
        saxo.on(
            "GET /port/v1/positions/me",
            R"({"Data":[{"PositionBase":{"AccountId":"HOME","AccountKey":"HOME=","Amount":1,"AssetType":"Stock","OpenPrice":9,
                    "Uic":31},"PositionView":{"CurrentPrice":10,"ProfitLossOnTrade":1},"DisplayAndFormat":{"Symbol":"AB:xnys"}}]})");
        saxo.on("GET /port/v1/closedpositions/me", "", 503);
        saxo.on("GET /trade/v1/infoprices/list", R"({"Data":[{"Uic":31,"PriceInfoDetails":{"LastClose":9.5}}]})");
        const auto book = broker_.get_positions(session());
        QCOMPARE(book.data->size(), 1);
        QVERIFY(!book.data->first().day_pnl.has_value());
    }

    void money() {
        BrokerScript saxo;
        saxo.on("GET /port/v1/balances/me",
                R"({"CashAvailableForTrading":100573853.73,"CashBalance":100573853.73,"Currency":"EUR",
            "MarginAvailableForTrading":99839075.64,"MarginUsedByCurrentPositions":-326828.87,"OtherCollateral":103798.26,
            "TotalValue":100634324.36})");
        const auto funds = broker_.get_funds(session());
        QCOMPARE(funds.data->total_balance, 100634324.36);
        QCOMPARE(funds.data->available_balance, 100573853.73);
        QCOMPARE(funds.data->used_margin, 326828.87);
        QCOMPARE(funds.data->raw_data.value("Currency").toString(), "EUR");
    }

    void what_an_order_needs() {
        const char* const kCheck = R"({"EstimatedCashRequired":1500,"EstimatedCashRequiredCurrency":"EUR",
            "InstrumentToAccountConversionRate":0.5,"MarginImpactBuySell":{"InitialMarginBuy":300,"InitialMarginSell":310},
            "PreCheckResult":"Ok"})";
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("POST /trade/v2/orders/precheck", kCheck);
        auto order = ticket("307:Stock", OrderType::Limit, 10, 60);
        order.stop_loss = 50;
        const auto share = broker_.get_order_margins(session(), order);
        QVERIFY2(share.success, qPrintable(share.error));
        QCOMPARE(share.data->total, 1500.0);
        const QJsonObject form = saxo.made("POST /").first().json();
        QVERIFY(!form.contains("ManualOrder")); // no field of the check
        QVERIFY(!form.value("Orders").toArray().first().toObject().contains("ManualOrder"));
        QCOMPARE(form.value("FieldGroups").toArray().size(), 2);

        auto pair = ticket("21:FxSpot", OrderType::Limit, 10000, 1.2);
        pair.side = OrderSide::Sell;
        const auto margin = broker_.get_order_margins(session(), pair);
        QCOMPARE(margin.data->total, 310.0);
        QCOMPARE(margin.data->leverage, 10000 * 1.2 * 0.5 / 310.0);

        BrokerScript refused;
        script_rules(refused);
        refused.on("POST /trade/v2/orders/precheck", R"({"ErrorInfo":{"ErrorCode":"InsufficientCash",
            "Message":"Insufficient cash for trade"},"PreCheckResult":"Error"})");
        QCOMPARE(broker_.get_order_margins(session(), order).error, "Insufficient cash for trade");
    }

    void closing_a_position_takes_its_exits_with_it() {
        BrokerPosition position;
        position.symbol = "KO";
        position.exchange = "NYSE";
        position.quantity = -5;
        position.product_type = "CfdOnStock";
        position.instrument_token = "307:CfdOnStock";
        const char* const kWorking = R"({"Data":[
            {"OrderId":"stop","Uic":307,"AssetType":"CfdOnStock","AccountKey":"HOME=","BuySell":"Buy","OpenOrderType":"Stop","Status":"Working"},
            {"OrderId":"waits","Uic":307,"AssetType":"CfdOnStock","AccountKey":"HOME=","BuySell":"Buy","OpenOrderType":"Limit","Status":"NotWorking"},
            {"OrderId":"adds","Uic":307,"AssetType":"CfdOnStock","AccountKey":"HOME=","BuySell":"Sell","OpenOrderType":"Limit","Status":"Working"},
            {"OrderId":"share","Uic":307,"AssetType":"Stock","AccountKey":"HOME=","BuySell":"Buy","OpenOrderType":"Limit","Status":"Working"},
            {"OrderId":"other","Uic":307,"AssetType":"CfdOnStock","AccountKey":"OTHER=","BuySell":"Buy","OpenOrderType":"Stop","Status":"Working"}]})";
        {
            BrokerScript saxo;
            saxo.on("POST /trade/v2/orders", kPlaced);
            saxo.on("GET /port/v1/orders/me", kWorking);
            saxo.on("GET /port/v1/orders/me", kNothing);
            saxo.on("DELETE /trade/v2/orders/", R"({"Orders":[{"OrderId":"stop"}]})");
            const auto closed = broker_.close(session(), position);
            QVERIFY2(closed.success, qPrintable(closed.error));
            QVERIFY(closed.note.isEmpty());
            const QJsonObject form = saxo.made("POST /").first().json();
            QCOMPARE(form.value("BuySell").toString(), "Buy");
            QCOMPARE(form.value("Amount").toDouble(), 5.0);
            QCOMPARE(form.value("AssetType").toString(), "CfdOnStock");
            const auto gone = saxo.made("DELETE /trade/v2/orders/");
            QCOMPARE(gone.size(), 1);
            QVERIFY(gone.first().url.contains("/stop?"));
        }
        {
            BrokerScript saxo; // the position in the other account is closed there
            saxo.on("POST /trade/v2/orders", kPlaced);
            saxo.on("GET /port/v1/orders/me", kNothing);
            auto there = position;
            there.instrument_token = "307:CfdOnStock:OTHER=";
            QVERIFY(broker_.close(session(), there).success);
            QCOMPARE(saxo.made("POST /").first().json().value("AccountKey").toString(), "OTHER=");
        }
        const QByteArray in_the_way =
            R"({"ErrorInfo":{"ErrorCode":"SellOrdersAlreadyExistForOwnedContracts","Message":"Sell orders already exist"}})";
        {
            BrokerScript saxo; // refused because of them
            saxo.on("POST /trade/v2/orders", in_the_way, 400);
            saxo.on("POST /trade/v2/orders", kPlaced);
            saxo.on("GET /port/v1/orders/me", kWorking);
            saxo.on("DELETE /trade/v2/orders/", R"({"Orders":[{"OrderId":"stop"}]})");
            QVERIFY(broker_.close(session(), position).success);
            QCOMPARE(saxo.made("POST /").size(), 2);
        }
        {
            BrokerScript saxo; // and still refused: the user has to know that the stop is gone
            saxo.on("POST /trade/v2/orders", in_the_way, 400);
            saxo.on("GET /port/v1/orders/me", kWorking);
            saxo.on("DELETE /trade/v2/orders/", R"({"Orders":[{"OrderId":"stop"}]})");
            QVERIFY(broker_.close(session(), position).error.contains("without a stop"));
        }
        BrokerScript saxo; // nothing is taken back while the outcome is open
        saxo.on("POST /trade/v2/orders", "", 0);
        saxo.on("GET /port/v1/orders/me", kWorking);
        saxo.on("GET /cs/v1/audit/orderactivities", kNothing);
        QVERIFY(broker_.close(session(), position).error.contains("outcome unknown"));
        QVERIFY(saxo.made("DELETE /").isEmpty());
    }

    // ── Trigger orders ──

    void a_stop_and_a_target_cancel_each_other() {
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("GET /port/v1/positions/me", R"({"Data":[{"PositionBase":{"AccountKey":"OTHER=","Amount":10000,
            "AssetType":"FxSpot","Uic":21}}]})");
        saxo.on("GET /ref/v1/instruments", data({listing(21, "EURUSD", "FxSpot", "SBFX")}));
        saxo.on("POST /trade/v2/orders", R"({"Orders":[{"OrderId":"67762872"},{"OrderId":"67762873"}]})");
        GttOrder order;
        order.symbol = "EURUSD";
        order.exchange = "FOREX";
        order.type = GttOrderType::OCO;
        GttTrigger stop;
        stop.side = OrderSide::Sell;
        stop.trigger_price = 1.03;
        stop.quantity = 10000;
        stop.order_type = OrderType::Market;
        GttTrigger target = stop;
        target.trigger_price = 1.13;
        target.limit_price = 1.12; // would fill too early
        target.order_type = OrderType::Limit;
        order.triggers = {stop, target};
        const auto placed = broker_.gtt_place(session(), order);
        QVERIFY2(placed.success, qPrintable(placed.error));
        const QJsonObject form = saxo.made("POST /").first().json();
        QVERIFY(!form.contains("Uic"));
        const QJsonArray legs = form.value("Orders").toArray();
        QCOMPARE(legs.size(), 2);
        QCOMPARE(legs[0].toObject().value("OrderType").toString(), "Stop");
        QCOMPARE(legs[0].toObject().value("OrderPrice").toDouble(), 1.03);
        QCOMPARE(legs[1].toObject().value("OrderType").toString(), "Limit");
        QCOMPARE(legs[1].toObject().value("OrderPrice").toDouble(), 1.13);
        QCOMPARE(legs[1].toObject().value("AccountKey").toString(), "OTHER="); // where the position is
        QCOMPARE(legs[1].toObject().value("OrderDuration").toObject().value("DurationType").toString(),
                 "GoodTillCancel");
        QCOMPARE(legs[0].toObject().value("ExternalReference").toString(), placed.gtt_id);
        QCOMPARE(legs[1].toObject().value("ExternalReference").toString(), placed.gtt_id);

        order.triggers[1].quantity = 5000;
        QVERIFY(broker_.gtt_place(session(), order).error.contains("same quantity"));
    }

    void half_of_a_pair_is_taken_back() {
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("GET /port/v1/positions/me", kNothing);
        saxo.on("POST /trade/v2/orders",
                R"({"Orders":[{"OrderId":"67762872"},{"ErrorInfo":{"ErrorCode":"OnWrongSideOfMarket",
            "Message":"Order price is on wrong side of market"}}]})",
                400);
        saxo.on("DELETE /trade/v2/orders/67762872", R"({"Orders":[{"OrderId":"67762872"}]})");
        GttOrder order;
        order.symbol = "FOREX:EURUSD:21:FxSpot";
        order.triggers = {GttTrigger{1.03, 0, 10, OrderSide::Sell, OrderType::Market, ProductType::Margin},
                          GttTrigger{1.13, 0, 10, OrderSide::Sell, OrderType::Limit, ProductType::Margin}};
        const auto placed = broker_.gtt_place(session(), order);
        QVERIFY(!placed.success);
        QVERIFY(placed.error.contains("wrong side of market"));
        QCOMPARE(saxo.made("DELETE /").size(), 1);
    }

    void one_trigger() {
        const auto type_of = [this](OrderSide side, double trigger, double limit) {
            BrokerScript saxo;
            script_rules(saxo);
            saxo.on("GET /port/v1/positions/me", kNothing);
            saxo.on("POST /trade/v2/orders", kPlaced);
            GttOrder order;
            order.symbol = "NYSE:KO:307";
            order.last_price = 60;
            order.triggers = {GttTrigger{trigger, limit, 10, side, OrderType::Limit, ProductType::Delivery}};
            const auto placed = broker_.gtt_place(session(), order);
            const auto form = saxo.made("POST /").value(0).json();
            return placed.success ? QStringLiteral("%1 %2 %3")
                                        .arg(form.value("OrderType").toString())
                                        .arg(form.value("OrderPrice").toDouble())
                                        .arg(form.value("StopLimitPrice").toDouble())
                                  : placed.error;
        };
        QCOMPARE(type_of(OrderSide::Sell, 55, 0), "StopIfTraded 55 0");
        QCOMPARE(type_of(OrderSide::Sell, 55, 54), "StopLimit 54 55");
        QCOMPARE(type_of(OrderSide::Sell, 65, 64), "Limit 65 0");
        QCOMPARE(type_of(OrderSide::Buy, 65, 0), "StopIfTraded 65 0");
        QCOMPARE(type_of(OrderSide::Buy, 55, 0), "Limit 55 0");
    }

    void trigger_orders_are_found_again() {
        const char* const kOpen = R"({"Data":[
            {"OrderId":"1","ExternalReference":"fingttAAA","AccountKey":"HOME=","Uic":21,"AssetType":"FxSpot","BuySell":"Sell",
             "DisplayAndFormat":{"Symbol":"EURUSD"},"OpenOrderType":"Stop","Price":1.03,"Amount":10,"Status":"Working"},
            {"OrderId":"2","ExternalReference":"fingttAAA","AccountKey":"HOME=","Uic":21,"AssetType":"FxSpot","BuySell":"Sell",
             "DisplayAndFormat":{"Symbol":"EURUSD"},"OpenOrderType":"Limit","Price":1.13,"Amount":10,"Status":"Working"},
            {"OrderId":"3","ExternalReference":"finother","OpenOrderType":"Limit","Status":"Working"}]})";
        const char* const kLog = R"({"Data":[
            {"OrderId":"8","ExternalReference":"fingttBBB","BuySell":"Sell","OrderType":"Limit","Price":9,"Status":"Cancelled",
             "SubStatus":"Confirmed"},
            {"OrderId":"9","ExternalReference":"fingttBBB","BuySell":"Sell","OrderType":"StopIfTraded","Price":7,
             "Status":"FinalFill","SubStatus":"Confirmed"}]})";
        {
            BrokerScript saxo;
            saxo.on("GET /port/v1/orders/me", kOpen);
            saxo.on("GET /cs/v1/audit/orderactivities", kLog);
            const auto all = broker_.gtt_list(session());
            QCOMPARE(all.data->size(), 2);
            const GttOrder& pair = all.data->at(0);
            QCOMPARE(pair.gtt_id, "fingttAAA");
            QCOMPARE(pair.symbol, "EURUSD");
            QCOMPARE(pair.type, GttOrderType::OCO);
            QCOMPARE(pair.status, "active");
            QCOMPARE(pair.triggers.at(0).trigger_price, 1.03);
            QCOMPARE(pair.triggers.at(1).limit_price, 1.13);
            QCOMPARE(all.data->at(1).status, "triggered"); // its stop has filled, the target went with it

            QVERIFY(broker_.gtt_cancel(session(), "fingttBBB").error.contains("triggered already"));
            QVERIFY(broker_.gtt_get(session(), "fingttCCC").error.contains("any more"));
            QVERIFY(broker_.gtt_cancel(session(), "fingttCCC").success); // there is none: that is what was wanted
        }
        BrokerScript saxo; // the second went with the first, which Saxo reports as an error
        saxo.on("GET /port/v1/orders/me", kOpen);
        saxo.on("GET /port/v1/orders/me", kNothing);
        saxo.on("GET /cs/v1/audit/orderactivities", kNothing);
        saxo.on("DELETE /trade/v2/orders/1,2?", R"({"ErrorInfo":{"ErrorCode":"OrderNotFound","Message":"Not found"}})",
                400);
        QVERIFY(broker_.gtt_cancel(session(), "fingttAAA").success);
    }

    void changing_a_trigger_order() {
        BrokerScript saxo;
        script_rules(saxo);
        saxo.on("GET /port/v1/orders/me", R"({"Data":[
            {"OrderId":"1","ExternalReference":"fingttDDD","AccountKey":"HOME=","Uic":21,"AssetType":"FxSpot","BuySell":"Sell",
             "OpenOrderType":"Stop","Price":1.03,"Amount":10,"Status":"Working"},
            {"OrderId":"2","ExternalReference":"fingttDDD","AccountKey":"HOME=","Uic":21,"AssetType":"FxSpot","BuySell":"Sell",
             "OpenOrderType":"Limit","Price":1.13,"Amount":10,"Status":"Working"}]})");
        saxo.on("GET /cs/v1/audit/orderactivities", kNothing);
        saxo.on("PATCH /trade/v2/orders", R"({"OrderId":"1"})");
        GttOrder updated;
        updated.triggers = {GttTrigger{1.15, 0, 10, OrderSide::Sell, OrderType::Limit, ProductType::Margin},
                            GttTrigger{1.04, 0, 10, OrderSide::Sell, OrderType::Market, ProductType::Margin}};
        const auto changed = broker_.gtt_modify(session(), "fingttDDD", updated);
        QVERIFY2(changed.success, qPrintable(changed.error));
        const auto patches = saxo.made("PATCH /");
        QCOMPARE(patches.size(), 2);
        QCOMPARE(patches[0].json().value("OrderId").toString(), "1");
        QCOMPARE(patches[0].json().value("OrderPrice").toDouble(), 1.04);
        QCOMPARE(patches[1].json().value("OrderPrice").toDouble(), 1.15);
        updated.triggers.removeLast();
        QVERIFY(!broker_.gtt_modify(session(), "fingttDDD", updated).success);
    }

    // ── Prices ──

    void quotes() {
        BrokerScript saxo;
        saxo.on("GET /ref/v1/instruments", kNothing);
        saxo.on("GET Uics=307", R"({"Data":[{"Uic":307,"AssetType":"Stock","LastUpdated":"2026-12-28T15:00:00.123456Z",
            "PriceInfo":{"High":61.5,"Low":59.8,"NetChange":0.4,"PercentChange":0.67},
            "PriceInfoDetails":{"LastClose":60,"LastTraded":60.45,"Open":60.1,"Volume":1234567},
            "Quote":{"Ask":60.5,"AskSize":300,"Bid":60.4,"BidSize":200,"DelayedByMinutes":15,"Mid":60.45,"MarketState":"Open"}}]})");
        saxo.on("GET AssetType=FxSpot",
                R"({"Data":[{"Uic":21,"AssetType":"FxSpot","PriceInfo":{"High":1.09117,"Low":1.08853},
            "PriceInfoDetails":{"LastClose":1.08,"LastTraded":0,"Open":0,"Volume":0},
            "Quote":{"Ask":1.0899,"Bid":1.0897,"DelayedByMinutes":0,"Mid":1.0898}}]})");
        const auto got =
            broker_.get_quotes(session(), {"NYSE:KO:307", "KO:KO:307", "FOREX:EURUSD:21:FxSpot", "NYSE:NOPE"});
        QVERIFY2(got.success, qPrintable(got.error));
        QCOMPARE(got.data->size(), 3); // the unknown one is left out
        const BrokerQuote& pair = got.data->at(0);
        QCOMPARE(pair.symbol, "FOREX:EURUSD:21:FxSpot");
        QCOMPARE(pair.ltp, 1.0898);
        QVERIFY(std::abs(pair.change - 0.0098) < 1e-9);
        QVERIFY(std::abs(pair.timestamp - QDateTime::currentMSecsSinceEpoch()) < 5000);
        const BrokerQuote& share = got.data->at(1);
        QCOMPARE(share.symbol, "NYSE:KO:307"); // exactly as asked
        QCOMPARE(got.data->at(2).symbol, "KO:KO:307");
        QCOMPARE(share.ltp, 60.45);
        QCOMPARE(share.close, 60.0);
        QVERIFY(std::abs(share.change - 0.45) < 1e-9);
        QVERIFY(std::abs(share.change_pct - 0.75) < 1e-9);
        QCOMPARE(share.open, 60.1);
        QCOMPARE(share.high, 61.5);
        QCOMPARE(share.volume, 1234567.0);
        QCOMPARE(share.bid, 60.4);
        QCOMPARE(share.ask_size, 300.0);
        QCOMPARE(saxo.made("GET Uics=307").size(), 1);
    }

    void before_the_market_opens() {
        BrokerScript saxo;
        saxo.on("GET /trade/v1/infoprices/list", R"({"Data":[{"Uic":211,"InstrumentPriceDetails":{"IsMarketOpen":false,
            "ExtendedTradingHoursPriceData":{"Ask":150.12,"Bid":150.05,"LastTradedPrice":150.1,"NetChange":0.85}},
            "PriceInfoDetails":{"LastClose":149.25,"LastTraded":149.25},"Quote":{"MarketState":"PreMarket"}}]})");
        const auto got = broker_.get_quotes(session(), {"NASDAQ:AAPL:211"});
        QCOMPARE(got.data->first().ltp, 150.1);
        QCOMPARE(got.data->first().bid, 150.05);
        QVERIFY(std::abs(got.data->first().change - 0.85) < 1e-9);
    }

    void prices_the_app_may_not_see() {
        BrokerScript saxo;
        saxo.on("GET /trade/v1/infoprices/list",
                R"({"Data":[{"Uic":211,"Quote":{"PriceTypeAsk":"NoAccess","PriceTypeBid":"NoAccess"}}]})");
        const auto got = broker_.get_quotes(session(), {"NASDAQ:AAPL:211"});
        QVERIFY(!got.success);
        QVERIFY(got.error.contains("Open API Access"));
    }

    void the_order_book_of_an_instrument() {
        BrokerScript saxo;
        saxo.on("GET /trade/v1/infoprices/list",
                R"({"Data":[{"Uic":22,"MarketDepth":{"Ask":[1.76671,1.76676],"AskOrders":[2,1],
            "AskSize":[4000000,7000000],"Bid":[1.76591],"BidSize":[4000000],"NoOfBids":1,"NoOfOffers":2}}]})");
        const auto depth = broker_.get_market_depth(session(), "FOREX:GBPAUD:22:FxSpot", "FOREX");
        QCOMPARE(depth.data->asks.size(), 2);
        QCOMPARE(depth.data->asks[1].price, 1.76676);
        QCOMPARE(depth.data->asks[0].quantity, 4000000);
        QCOMPARE(depth.data->asks[0].orders, 2);
        QVERIFY(!depth.data->top_of_book_only);

        BrokerScript best;
        best.on("GET /trade/v1/infoprices/list",
                R"({"Data":[{"Uic":307,"Quote":{"Ask":60.5,"AskSize":300,"Bid":60.4,"BidSize":200}}]})");
        const auto top = broker_.get_market_depth(session(), "NYSE:KO:307", "NYSE");
        QCOMPARE(top.data->bids.first().price, 60.4);
        QVERIFY(top.data->top_of_book_only);

        BrokerScript none;
        none.on("GET /trade/v1/infoprices/list", R"({"Data":[{"Uic":307,"Quote":{}}]})");
        QVERIFY(!broker_.get_market_depth(session(), "NYSE:KO:307", "NYSE").success);
    }

    void history_data() {
        QTest::addColumn<QString>("resolution");
        QTest::addColumn<QString>("horizon");
        for (const auto& [asked, minutes] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"1", "1"},    {"1m", "1"},   {"3", "3"},     {"5", "5"},     {"10", "10"},   {"15m", "15"},
                 {"30", "30"},  {"60", "60"},  {"1h", "60"},   {"120", "120"}, {"2h", "120"},  {"240", "240"},
                 {"4h", "240"}, {"D", "1440"}, {"1D", "1440"}, {"W", "10080"}, {"M", "43200"}, {"1M", "43200"},
                 {"7", ""},     {"2D", ""},    {"", ""},       {"tick", ""}})
            QTest::newRow(*asked ? asked : "empty") << QString(asked) << QString(minutes);
    }
    void history() {
        QFETCH(QString, resolution);
        QFETCH(QString, horizon);
        BrokerScript saxo;
        saxo.on("GET /chart/v3/charts",
                R"({"Data":[{"Close":10.5,"High":11,"Low":9,"Open":10,"Time":"2026-12-21T00:00:00.000000Z",
            "Volume":7}]})");
        const auto got = broker_.get_history(session(), "NYSE:KO:307", resolution, "2026-12-01", "2026-12-22");
        QCOMPARE(got.success, !horizon.isEmpty());
        if (horizon.isEmpty()) {
            QVERIFY(saxo.sent.isEmpty()); // never bars of another length
            return;
        }
        const auto asked = saxo.made("GET /chart/v3/charts");
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().query("Horizon"), horizon);
        QCOMPARE(asked.first().query("Uic"), "307");
        QCOMPARE(asked.first().query("AssetType"), "Stock");
        QCOMPARE(asked.first().query("Mode"), "UpTo");
        QCOMPARE(asked.first().query("Time"), "2026-12-22T23:59:59Z");
        QCOMPARE(got.data->size(), 1);
        QCOMPARE(got.data->first().timestamp, ms("2026-12-21T00:00:00Z"));
        QCOMPARE(got.data->first().open, 10.0);
        QCOMPARE(got.data->first().close, 10.5);
        QCOMPARE(got.data->first().volume, 7.0);
    }

    void a_long_history_comes_in_pieces() {
        const QDateTime last(QDate(2026, 12, 21), QTime(0, 0), QTimeZone::utc());
        const auto page = [](const QDateTime& newest, int count) {
            QJsonArray rows;
            for (int i = count - 1; i >= 0; --i)
                rows.append(QJsonObject{{"Time", utc(newest.addDays(-i))},
                                        {"OpenBid", 1.0},
                                        {"OpenAsk", 1.2},
                                        {"HighBid", 2.0},
                                        {"HighAsk", 2.2},
                                        {"LowBid", 0.5},
                                        {"LowAsk", 0.7},
                                        {"CloseBid", 1.5},
                                        {"CloseAsk", 1.7}});
            return data(rows);
        };
        BrokerScript saxo;
        saxo.on("GET /chart/v3/charts", page(last, 1200));
        saxo.on("GET /chart/v3/charts", page(last.addDays(-1200), 300));
        const QString from = last.date().addDays(-1300).toString(Qt::ISODate);
        const auto got = broker_.get_history(session(), "FOREX:EURUSD:21:FxSpot", "D", from, "2026-12-21");
        QVERIFY(got.success);
        QCOMPARE(saxo.made("GET /chart/v3/charts").size(), 2);
        QCOMPARE(got.data->size(), 1301); // nothing twice, nothing from before the start
        QCOMPARE(got.data->first().timestamp, last.addDays(-1300).toMSecsSinceEpoch());
        QCOMPARE(got.data->last().timestamp, last.toMSecsSinceEpoch());
        QVERIFY(std::abs(got.data->first().open - 1.1) < 1e-9); // between bid and ask
        QVERIFY(std::abs(got.data->first().close - 1.6) < 1e-9);

        BrokerScript broken; // a piece that is missing is an error, not a shorter history
        broken.on("GET /chart/v3/charts", page(last, 1200));
        broken.on("GET /chart/v3/charts", "", 503);
        QVERIFY(!broker_.get_history(session(), "FOREX:EURUSD:21:FxSpot", "D", from, "2026-12-21").success);
    }
};

QTEST_GUILESS_MAIN(TstBrokerSaxo)
#include "tst_broker_saxo.moc"

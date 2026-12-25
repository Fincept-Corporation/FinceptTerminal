// Offline unit tests for broker adapters using BrokerHttp::set_request_handler().

#include "trading/brokers/BrokerHttp.h"
#include "trading/brokers/alpaca/AlpacaBroker.h"
#include "trading/brokers/angelone/AngelOneBroker.h"
#include "trading/brokers/dhan/DhanBroker.h"
#include "trading/brokers/fyers/FyersBroker.h"
#include "trading/brokers/ibkr/IBKRBroker.h"
#include "trading/brokers/kotak/KotakBroker.h"
#include "trading/brokers/tradier/TradierBroker.h"
#include "trading/brokers/upstox/UpstoxBroker.h"
#include "trading/brokers/zerodha/ZerodhaBroker.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using fincept::trading::AlpacaBroker;
using fincept::trading::AngelOneBroker;
using fincept::trading::BrokerCredentials;
using fincept::trading::BrokerHttp;
using fincept::trading::BrokerHttpResponse;
using fincept::trading::DhanBroker;
using fincept::trading::FyersBroker;
using fincept::trading::IBKRBroker;
using fincept::trading::KotakBroker;
using fincept::trading::OrderSide;
using fincept::trading::OrderType;
using fincept::trading::ProductType;
using fincept::trading::TradierBroker;
using fincept::trading::UnifiedOrder;
using fincept::trading::UpstoxBroker;
using fincept::trading::ZerodhaBroker;

#include "core/crypto/Totp.h"
#include "trading/brokers/zerodha/ZerodhaAutoLogin.h"
#include "trading/instruments/InstrumentService.h"

namespace fincept::crypto {
TotpCode generate_totp(const QString&, qint64, Base32Mode, int, int) {
    return {};
}
} // namespace fincept::crypto

namespace fincept::trading::zerodha {
AutoLoginResult run_auto_login(const QString&, const QString&, const QString&, const QString&, const QString&,
                               const std::function<void(const QString&)>&) {
    return {};
}
} // namespace fincept::trading::zerodha

namespace fincept::trading {
InstrumentService& InstrumentService::instance() {
    static InstrumentService s;
    return s;
}
bool InstrumentService::is_loaded(const QString&) const {
    return false;
}
std::optional<Instrument> InstrumentService::find(const QString&, const QString&, const QString&) const {
    return std::nullopt;
}
std::optional<qint64> InstrumentService::instrument_token(const QString&, const QString&, const QString&) const {
    return std::nullopt;
}
std::optional<QString> InstrumentService::to_brsymbol(const QString& sym, const QString&, const QString&) const {
    return sym;
}
} // namespace fincept::trading

namespace {

UnifiedOrder make_order(const QString& sym, const QString& exch, OrderSide side = OrderSide::Buy,
                        OrderType type = OrderType::Limit, double qty = 5.0, double price = 100.0) {
    UnifiedOrder o;
    o.symbol = sym;
    o.exchange = exch;
    o.side = side;
    o.order_type = type;
    o.product_type = ProductType::Intraday;
    o.quantity = qty;
    o.price = price;
    o.validity = QStringLiteral("DAY");
    return o;
}

BrokerCredentials make_creds(const QString& broker_id) {
    BrokerCredentials c;
    c.broker_id = broker_id;
    c.api_key = QStringLiteral("test_key");
    c.access_token = QStringLiteral("test_token");
    return c;
}

struct MockGuard {
    ~MockGuard() { BrokerHttp::instance().clear_request_handler(); }
};

} // namespace

class TestBrokerAdapters : public QObject {
    Q_OBJECT

  private slots:
    void test_zerodha_place_order_and_bracket_refusal() {
        MockGuard guard;
        ZerodhaBroker broker;
        const auto creds = make_creds(QStringLiteral("zerodha"));

        // Bracket orders must be refused without hitting HTTP.
        bool http_called = false;
        BrokerHttp::instance().set_request_handler([&](const QString&, const QString&, const QByteArray&,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            http_called = true;
            return {};
        });
        auto bo = make_order(QStringLiteral("RELIANCE"), QStringLiteral("NSE"));
        bo.product_type = ProductType::BracketOrder;
        const auto bo_resp = broker.place_order(creds, bo);
        QVERIFY(!bo_resp.success);
        QVERIFY(!http_called);

        // Regular LIMIT order.
        QString seen_method;
        QByteArray seen_body;
        BrokerHttp::instance().set_request_handler([&](const QString& method, const QString&, const QByteArray& body,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            seen_method = method;
            seen_body = body;
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{
                {QStringLiteral("status"), QStringLiteral("success")},
                {QStringLiteral("data"), QJsonObject{{QStringLiteral("order_id"), QStringLiteral("Z123")}}}};
            return r;
        });
        const auto resp = broker.place_order(creds, make_order(QStringLiteral("INFY"), QStringLiteral("NSE")));
        QVERIFY(resp.success);
        QCOMPARE(resp.order_id, QStringLiteral("Z123"));
        QCOMPARE(seen_method, QStringLiteral("POST"));
        QVERIFY(seen_body.contains("tradingsymbol=INFY"));
    }

    void test_fyers_place_order() {
        MockGuard guard;
        FyersBroker broker;
        const auto creds = make_creds(QStringLiteral("fyers"));

        QString seen_method_1;
        QJsonObject sent;
        BrokerHttp::instance().set_request_handler([&](const QString& method, const QString&, const QByteArray& body,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            seen_method_1 = method;
            sent = QJsonDocument::fromJson(body).object();
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{{QStringLiteral("s"), QStringLiteral("ok")},
                                 {QStringLiteral("id"), QStringLiteral("F456")}};
            return r;
        });
        const auto resp = broker.place_order(creds, make_order(QStringLiteral("NSE:TCS-EQ"), QStringLiteral("NSE")));
        QVERIFY(resp.success);
        QCOMPARE(seen_method_1, QStringLiteral("POST"));
        QCOMPARE(resp.order_id, QStringLiteral("F456"));
        QCOMPARE(sent.value(QStringLiteral("qty")).toInt(), 5);
        QCOMPARE(sent.value(QStringLiteral("limitPrice")).toDouble(), 100.0);
    }

    void test_alpaca_place_order_and_error() {
        MockGuard guard;
        AlpacaBroker broker;
        const auto creds = make_creds(QStringLiteral("alpaca"));

        QString seen_method_2;
        QJsonObject sent;
        BrokerHttp::instance().set_request_handler([&](const QString& method, const QString&, const QByteArray& body,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            seen_method_2 = method;
            sent = QJsonDocument::fromJson(body).object();
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{{QStringLiteral("id"), QStringLiteral("A789")},
                                 {QStringLiteral("status"), QStringLiteral("new")}};
            return r;
        });
        const auto resp = broker.place_order(creds, make_order(QStringLiteral("AAPL"), QStringLiteral("NASDAQ")));
        QVERIFY(resp.success);
        QCOMPARE(seen_method_2, QStringLiteral("POST"));
        QCOMPARE(resp.order_id, QStringLiteral("A789"));
        QCOMPARE(sent.value(QStringLiteral("symbol")).toString(), QStringLiteral("AAPL"));
        QCOMPARE(sent.value(QStringLiteral("time_in_force")).toString(), QStringLiteral("gtc"));

        // HTTP rejection path.
        BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&, const QString&,
                                                      const QMap<QString, QString>&) -> BrokerHttpResponse {
            BrokerHttpResponse r;
            r.success = false;
            r.status_code = 422;
            r.error = QStringLiteral("insufficient buying power");
            return r;
        });
        const auto err_resp = broker.place_order(creds, make_order(QStringLiteral("AAPL"), QStringLiteral("NASDAQ")));
        QVERIFY(!err_resp.success);
        QVERIFY(err_resp.error.contains(QStringLiteral("insufficient"), Qt::CaseInsensitive));
    }

    void test_upstox_and_dhan_smoke() {
        MockGuard guard;
        BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&, const QString&,
                                                      const QMap<QString, QString>&) -> BrokerHttpResponse {
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{
                {QStringLiteral("status"), QStringLiteral("success")},
                {QStringLiteral("orderId"), QStringLiteral("D101")},
                {QStringLiteral("data"), QJsonObject{{QStringLiteral("order_id"), QStringLiteral("U202")}}}};
            return r;
        });

        UpstoxBroker upstox;
        const auto u_resp =
            upstox.place_order(make_creds(QStringLiteral("upstox")),
                               make_order(QStringLiteral("NSE_EQ|INE002A01018"), QStringLiteral("NSE")));
        QVERIFY(u_resp.success || !u_resp.error.isEmpty());

        DhanBroker dhan;
        const auto d_resp = dhan.place_order(make_creds(QStringLiteral("dhan")),
                                             make_order(QStringLiteral("1333"), QStringLiteral("NSE")));
        QVERIFY(d_resp.success || !d_resp.error.isEmpty());
    }

    void test_angelone_place_order_and_refusal() {
        MockGuard guard;
        AngelOneBroker broker;
        const auto creds = make_creds(QStringLiteral("angelone"));

        // Bracket/Cover orders must be refused without hitting HTTP.
        bool http_called = false;
        BrokerHttp::instance().set_request_handler([&](const QString&, const QString&, const QByteArray&,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            http_called = true;
            return {};
        });
        auto bo = make_order(QStringLiteral("SBIN-EQ"), QStringLiteral("NSE"));
        bo.product_type = ProductType::BracketOrder;
        const auto bo_resp = broker.place_order(creds, bo);
        QVERIFY(!bo_resp.success);
        QVERIFY(!http_called);

        // Regular LIMIT order.
        QString seen_method;
        QJsonObject sent;
        BrokerHttp::instance().set_request_handler([&](const QString& method, const QString&, const QByteArray& body,
                                                       const QString&,
                                                       const QMap<QString, QString>&) -> BrokerHttpResponse {
            seen_method = method;
            sent = QJsonDocument::fromJson(body).object();
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{
                {QStringLiteral("status"), true},
                {QStringLiteral("data"), QJsonObject{{QStringLiteral("orderid"), QStringLiteral("AO999")}}}};
            return r;
        });
        const auto resp = broker.place_order(creds, make_order(QStringLiteral("SBIN-EQ"), QStringLiteral("NSE")));
        QVERIFY(resp.success);
        QCOMPARE(seen_method, QStringLiteral("POST"));
        QCOMPARE(resp.order_id, QStringLiteral("AO999"));
        QCOMPARE(sent.value(QStringLiteral("tradingsymbol")).toString(), QStringLiteral("SBIN-EQ"));
        QCOMPARE(sent.value(QStringLiteral("quantity")).toString(), QStringLiteral("5"));

        // Broker-level rejection (status: false).
        BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&, const QString&,
                                                      const QMap<QString, QString>&) -> BrokerHttpResponse {
            BrokerHttpResponse r;
            r.success = true;
            r.status_code = 200;
            r.json = QJsonObject{{QStringLiteral("status"), false},
                                 {QStringLiteral("message"), QStringLiteral("Insufficient Funds")}};
            return r;
        });
        const auto err_resp = broker.place_order(creds, make_order(QStringLiteral("SBIN-EQ"), QStringLiteral("NSE")));
        QVERIFY(!err_resp.success);
        QVERIFY(err_resp.error.contains(QStringLiteral("Insufficient"), Qt::CaseInsensitive));
    }

    void test_option_chains_five_brokers() {
        MockGuard guard;

        // 1. Tradier
        {
            TradierBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{
                    {QStringLiteral("options"),
                     QJsonObject{
                         {QStringLiteral("option"),
                          QJsonArray{QJsonObject{{QStringLiteral("symbol"), QStringLiteral("AAPL260116C00200000")},
                                                 {QStringLiteral("strike"), 200.0},
                                                 {QStringLiteral("option_type"), QStringLiteral("call")},
                                                 {QStringLiteral("last"), 5.5},
                                                 {QStringLiteral("open_interest"), 1200}},
                                     QJsonObject{{QStringLiteral("symbol"), QStringLiteral("AAPL260116P00200000")},
                                                 {QStringLiteral("strike"), 200.0},
                                                 {QStringLiteral("option_type"), QStringLiteral("put")},
                                                 {QStringLiteral("last"), 4.2},
                                                 {QStringLiteral("open_interest"), 900}}}}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("tradier")), QStringLiteral("AAPL"),
                                               QStringLiteral("NASDAQ"), QStringLiteral("2026-01-16"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 1);
            QCOMPARE(res.data->first().strike_price, 200.0);
            QCOMPARE(res.data->first().ce_quote.ltp, 5.5);
            QCOMPARE(res.data->first().pe_quote.ltp, 4.2);
        }

        // 2. Upstox
        {
            UpstoxBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{
                    {QStringLiteral("status"), QStringLiteral("success")},
                    {QStringLiteral("data"),
                     QJsonArray{QJsonObject{
                         {QStringLiteral("strike_price"), 24000.0},
                         {QStringLiteral("call_options"),
                          QJsonObject{{QStringLiteral("instrument_key"), QStringLiteral("NSE_FO|1")},
                                      {QStringLiteral("market_data"), QJsonObject{{QStringLiteral("ltp"), 150.0}}}}},
                         {QStringLiteral("put_options"),
                          QJsonObject{
                              {QStringLiteral("instrument_key"), QStringLiteral("NSE_FO|2")},
                              {QStringLiteral("market_data"), QJsonObject{{QStringLiteral("ltp"), 110.0}}}}}}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("upstox")), QStringLiteral("Nifty 50"),
                                               QStringLiteral("NSE_INDEX"), QStringLiteral("2026-01-29"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 1);
            QCOMPARE(res.data->first().ce_quote.ltp, 150.0);
            QCOMPARE(res.data->first().pe_quote.ltp, 110.0);
        }

        // 3. Fyers
        {
            FyersBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{
                    {QStringLiteral("s"), QStringLiteral("ok")},
                    {QStringLiteral("data"),
                     QJsonObject{{QStringLiteral("optionsChain"),
                                  QJsonArray{QJsonObject{{QStringLiteral("symbol"), QStringLiteral("NSE:NIFTY24000CE")},
                                                         {QStringLiteral("strike_price"), 24000.0},
                                                         {QStringLiteral("option_type"), QStringLiteral("CE")},
                                                         {QStringLiteral("ltp"), 145.0}}}}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("fyers")), QStringLiteral("NIFTY50"),
                                               QStringLiteral("NSE"), QString());
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 1);
            QCOMPARE(res.data->first().ce_quote.ltp, 145.0);
        }

        // 4. Dhan
        {
            DhanBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{
                    {QStringLiteral("data"),
                     QJsonObject{{QStringLiteral("oc"),
                                  QJsonObject{{QStringLiteral("24000.000000"),
                                               QJsonObject{{QStringLiteral("ce"),
                                                            QJsonObject{{QStringLiteral("last_price"), 160.0}}},
                                                           {QStringLiteral("pe"),
                                                            QJsonObject{{QStringLiteral("last_price"), 95.0}}}}}}}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("dhan")), QStringLiteral("13"),
                                               QStringLiteral("IDX_I"), QStringLiteral("2026-01-29"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 1);
            QCOMPARE(res.data->first().ce_quote.ltp, 160.0);
            QCOMPARE(res.data->first().pe_quote.ltp, 95.0);
        }

        // 5. Zerodha
        {
            ZerodhaBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{
                    {QStringLiteral("status"), QStringLiteral("success")},
                    {QStringLiteral("data"),
                     QJsonObject{{QStringLiteral("NFO:NIFTY26JAN24000CE"),
                                  QJsonObject{{QStringLiteral("last_price"), 170.0}, {QStringLiteral("oi"), 5000}}},
                                 {QStringLiteral("NFO:NIFTY26JAN24000PE"),
                                  QJsonObject{{QStringLiteral("last_price"), 88.0}, {QStringLiteral("oi"), 4500}}}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("zerodha")), QStringLiteral("NIFTY"),
                                               QStringLiteral("NFO"), QStringLiteral("26JAN"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 1);
            QCOMPARE(res.data->first().strike_price, 24000.0);
            QCOMPARE(res.data->first().ce_quote.ltp, 170.0);
            QCOMPARE(res.data->first().pe_quote.ltp, 88.0);
        }
    }

    void test_market_depth_kotak_and_ibkr() {
        MockGuard guard;

        // 1. Kotak Neo 5-level depth
        {
            KotakBroker broker;
            auto creds = make_creds(QStringLiteral("kotak"));
            creds.access_token = QStringLiteral("tok:::sid:::https://gw.kotak.test:::acc");
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.raw_body = QStringLiteral(
                    R"([{"ltp":"2500.5","last_volume":"12000","depth":{"buy":[{"price":"2500.0","quantity":"100","orders":"4"}],"sell":[{"price":"2501.0","quantity":"80","orders":"3"}]}}])");
                return r;
            });
            auto res = broker.get_market_depth(creds, QStringLiteral("RELIANCE"), QStringLiteral("NSE"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->ltp, 2500.5);
            QCOMPARE(res.data->bids.size(), 1);
            QCOMPARE(res.data->bids.first().price, 2500.0);
            QCOMPARE(res.data->asks.first().quantity, 80);
        }

        // 2. IBKR snapshot depth
        {
            IBKRBroker broker;
            auto creds = make_creds(QStringLiteral("ibkr"));
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.raw_body = QStringLiteral(
                    R"([{"conid":265598,"31":"195.25","84":"195.20","88":"300","86":"195.30","85":"250","87":"500000"}])");
                return r;
            });
            auto res = broker.get_market_depth(creds, QStringLiteral("NASDAQ:AAPL:265598"), QStringLiteral("NASDAQ"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->ltp, 195.25);
            QCOMPARE(res.data->bids.size(), 1);
            QCOMPARE(res.data->bids.first().price, 195.20);
            QCOMPARE(res.data->asks.first().price, 195.30);
        }
    }
};

QTEST_GUILESS_MAIN(TestBrokerAdapters)
#include "tst_broker_adapters.moc"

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

namespace {
QVector<fincept::trading::Instrument> g_test_option_instruments;
} // namespace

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
QVector<Instrument> InstrumentService::find_options_for_underlying(const QString& broker_id, const QString& underlying,
                                                                   const QString& expiry,
                                                                   const QString& exchange) const {
    QVector<Instrument> out;
    for (const auto& inst : g_test_option_instruments) {
        if ((broker_id.isEmpty() || inst.broker_id == broker_id) && inst.name == underlying && inst.expiry == expiry &&
            inst.exchange == exchange)
            out.append(inst);
    }
    return out;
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

    void test_market_depth_kotak_ibkr_and_unsupported() {
        MockGuard guard;

        // 1. Kotak Neo multi-level depth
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
                    R"([{"ltp":"2500.5","last_volume":"12000","depth":{"buy":[{"price":"2500.0","quantity":"100","orders":"4"},{"price":"2499.5","quantity":"200","orders":"6"}],"sell":[{"price":"2501.0","quantity":"80","orders":"3"},{"price":"2501.5","quantity":"150","orders":"5"}]}}])");
                return r;
            });
            auto res = broker.get_market_depth(creds, QStringLiteral("RELIANCE"), QStringLiteral("NSE"));
            QVERIFY(res.success && res.data.has_value());
            QVERIFY(!res.data->top_of_book_only);
            QCOMPARE(res.data->ltp, 2500.5);
            QCOMPARE(res.data->bids.size(), 2);
            QCOMPARE(res.data->asks.size(), 2);
            QCOMPARE(res.data->bids.first().price, 2500.0);
            QCOMPARE(res.data->asks.first().quantity, 80);
        }

        // 2. IBKR snapshot (top-of-book only, not full Level 2)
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
            QVERIFY(res.data->top_of_book_only);
            QCOMPARE(res.data->ltp, 195.25);
            QCOMPARE(res.data->bids.size(), 1);
            QCOMPARE(res.data->bids.first().price, 195.20);
            QCOMPARE(res.data->bids.first().orders, 0);
            QCOMPARE(res.data->asks.first().price, 195.30);
            QCOMPARE(res.data->asks.first().orders, 0);
        }

        // 3. Unsupported broker keeps returning "not supported" without hitting HTTP
        {
            AlpacaBroker broker;
            const auto creds = make_creds(QStringLiteral("alpaca"));
            bool http_called = false;
            BrokerHttp::instance().set_request_handler([&](const QString&, const QString&, const QByteArray&,
                                                           const QString&,
                                                           const QMap<QString, QString>&) -> BrokerHttpResponse {
                http_called = true;
                return {};
            });
            auto res = broker.get_market_depth(creds, QStringLiteral("AAPL"), QStringLiteral("NASDAQ"));
            QVERIFY(!res.success);
            QVERIFY(!res.data.has_value());
            QVERIFY(!http_called);
            QVERIFY(res.error.contains(QStringLiteral("not supported"), Qt::CaseInsensitive));
        }
    }

    void test_option_chains_atm_and_zerodha_exact_symbols() {
        MockGuard guard;
        struct InstGuard {
            ~InstGuard() { g_test_option_instruments.clear(); }
        } inst_guard;

        // 1. Tradier — strike_count=3 centered on spot 211 (not midpoint 200)
        {
            TradierBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString& url, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                if (url.contains(QStringLiteral("/markets/quotes"))) {
                    r.raw_body = QStringLiteral(R"({"quotes":{"quote":{"symbol":"AAPL","last":211.0}}})");
                    r.json = QJsonDocument::fromJson(r.raw_body.toUtf8()).object();
                    return r;
                }
                QJsonArray arr;
                for (double k : {180.0, 190.0, 200.0, 210.0, 220.0}) {
                    arr.append(QJsonObject{{QStringLiteral("symbol"), QString("AAPL_C_%1").arg(k)},
                                           {QStringLiteral("strike"), k},
                                           {QStringLiteral("option_type"), QStringLiteral("call")},
                                           {QStringLiteral("last"), 5.0}});
                    arr.append(QJsonObject{{QStringLiteral("symbol"), QString("AAPL_P_%1").arg(k)},
                                           {QStringLiteral("strike"), k},
                                           {QStringLiteral("option_type"), QStringLiteral("put")},
                                           {QStringLiteral("last"), 4.0}});
                }
                r.json = QJsonObject{{QStringLiteral("options"), QJsonObject{{QStringLiteral("option"), arr}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("tradier")), QStringLiteral("AAPL"),
                                               QStringLiteral("NASDAQ"), QStringLiteral("2026-01-16"), 3);
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 3);
            QCOMPARE(res.data->at(0).strike_price, 200.0);
            QCOMPARE(res.data->at(1).strike_price, 210.0);
            QCOMPARE(res.data->at(2).strike_price, 220.0);
        }

        // 2. Upstox — uses underlying_spot_price (24510 -> [24000, 24500, 25000])
        {
            UpstoxBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                QJsonArray arr;
                for (double k : {23000.0, 23500.0, 24000.0, 24500.0, 25000.0}) {
                    arr.append(QJsonObject{
                        {QStringLiteral("strike_price"), k},
                        {QStringLiteral("underlying_spot_price"), 24510.0},
                        {QStringLiteral("call_options"),
                         QJsonObject{{QStringLiteral("instrument_key"), QString("NSE_FO|C%1").arg(k)},
                                     {QStringLiteral("market_data"), QJsonObject{{QStringLiteral("ltp"), 150.0}}}}},
                        {QStringLiteral("put_options"),
                         QJsonObject{{QStringLiteral("instrument_key"), QString("NSE_FO|P%1").arg(k)},
                                     {QStringLiteral("market_data"), QJsonObject{{QStringLiteral("ltp"), 110.0}}}}}});
                }
                r.json = QJsonObject{{QStringLiteral("status"), QStringLiteral("success")}, {QStringLiteral("data"), arr}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("upstox")), QStringLiteral("Nifty 50"),
                                               QStringLiteral("NSE_INDEX"), QStringLiteral("2026-01-29"), 3);
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 3);
            QCOMPARE(res.data->at(0).strike_price, 24000.0);
            QCOMPARE(res.data->at(1).strike_price, 24500.0);
            QCOMPARE(res.data->at(2).strike_price, 25000.0);
        }

        // 3. Fyers — smoke check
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

        // 4. Dhan — uses data.last_price (23490 -> [23000, 23500, 24000])
        {
            DhanBroker broker;
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                QJsonObject oc;
                for (double k : {23000.0, 23500.0, 24000.0, 24500.0, 25000.0}) {
                    oc.insert(QString::number(k, 'f', 6),
                              QJsonObject{{QStringLiteral("ce"), QJsonObject{{QStringLiteral("last_price"), 160.0}}},
                                          {QStringLiteral("pe"), QJsonObject{{QStringLiteral("last_price"), 95.0}}}});
                }
                r.json = QJsonObject{{QStringLiteral("data"),
                                      QJsonObject{{QStringLiteral("last_price"), 23490.0},
                                                  {QStringLiteral("oc"), oc}}}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("dhan")), QStringLiteral("13"),
                                               QStringLiteral("IDX_I"), QStringLiteral("2026-01-29"), 3);
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(res.data->size(), 3);
            QCOMPARE(res.data->at(0).strike_price, 23000.0);
            QCOMPARE(res.data->at(1).strike_price, 23500.0);
            QCOMPARE(res.data->at(2).strike_price, 24000.0);
        }

        // 5a. Zerodha — fails cleanly without HTTP when no contracts resolve
        {
            ZerodhaBroker broker;
            g_test_option_instruments.clear();
            bool http_called = false;
            BrokerHttp::instance().set_request_handler([&](const QString&, const QString&, const QByteArray&,
                                                           const QString&,
                                                           const QMap<QString, QString>&) -> BrokerHttpResponse {
                http_called = true;
                return {};
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("zerodha")), QStringLiteral("NIFTY"),
                                               QStringLiteral("NFO"), QStringLiteral("29-JAN-26"));
            QVERIFY(!res.success);
            QVERIFY(!res.data.has_value());
            QVERIFY(!http_called);
        }

        // 5b. Zerodha — exact contract keys + FUT spot centering (24520 -> [24000, 24500, 25000])
        {
            ZerodhaBroker broker;
            g_test_option_instruments.clear();
            for (double k : {23000.0, 23500.0, 24000.0, 24500.0, 25000.0}) {
                fincept::trading::Instrument ce;
                ce.broker_id = QStringLiteral("zerodha");
                ce.name = QStringLiteral("NIFTY");
                ce.exchange = QStringLiteral("NFO");
                ce.brexchange = QStringLiteral("NFO");
                ce.expiry = QStringLiteral("29-JAN-26");
                ce.strike = k;
                ce.instrument_type = fincept::trading::InstrumentType::CE;
                ce.symbol = QString("NIFTY26JAN%1CE").arg(static_cast<int>(k));
                ce.brsymbol = ce.symbol;
                g_test_option_instruments.append(ce);

                fincept::trading::Instrument pe = ce;
                pe.instrument_type = fincept::trading::InstrumentType::PE;
                pe.symbol = QString("NIFTY26JAN%1PE").arg(static_cast<int>(k));
                pe.brsymbol = pe.symbol;
                g_test_option_instruments.append(pe);
            }
            fincept::trading::Instrument fut;
            fut.broker_id = QStringLiteral("zerodha");
            fut.name = QStringLiteral("NIFTY");
            fut.exchange = QStringLiteral("NFO");
            fut.brexchange = QStringLiteral("NFO");
            fut.expiry = QStringLiteral("29-JAN-26");
            fut.instrument_type = fincept::trading::InstrumentType::FUT;
            fut.symbol = QStringLiteral("NIFTY26JANFUT");
            fut.brsymbol = fut.symbol;
            g_test_option_instruments.append(fut);

            QString seen_url;
            BrokerHttp::instance().set_request_handler([&](const QString&, const QString& url, const QByteArray&,
                                                           const QString&,
                                                           const QMap<QString, QString>&) -> BrokerHttpResponse {
                seen_url = url;
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                QJsonObject data;
                for (double k : {23000.0, 23500.0, 24000.0, 24500.0, 25000.0}) {
                    data.insert(QString("NFO:NIFTY26JAN%1CE").arg(static_cast<int>(k)),
                                QJsonObject{{QStringLiteral("last_price"), 170.0}, {QStringLiteral("oi"), 5000}});
                    data.insert(QString("NFO:NIFTY26JAN%1PE").arg(static_cast<int>(k)),
                                QJsonObject{{QStringLiteral("last_price"), 88.0}, {QStringLiteral("oi"), 4500}});
                }
                data.insert(QStringLiteral("NFO:NIFTY26JANFUT"), QJsonObject{{QStringLiteral("last_price"), 24520.0}});
                r.json = QJsonObject{{QStringLiteral("status"), QStringLiteral("success")}, {QStringLiteral("data"), data}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("zerodha")), QStringLiteral("NIFTY"),
                                               QStringLiteral("NFO"), QStringLiteral("29-JAN-26"), 3);
            QVERIFY(res.success && res.data.has_value());
            QVERIFY(seen_url.contains(QStringLiteral("i=NFO:NIFTY26JAN24000CE")));
            QVERIFY(seen_url.contains(QStringLiteral("i=NFO:NIFTY26JANFUT")));
            QCOMPARE(res.data->size(), 3);
            QCOMPARE(res.data->at(0).strike_price, 24000.0);
            QCOMPARE(res.data->at(1).strike_price, 24500.0);
            QCOMPARE(res.data->at(2).strike_price, 25000.0);

            // 5c. Zerodha — HTTP 200 with empty data returns success=false
            BrokerHttp::instance().set_request_handler([](const QString&, const QString&, const QByteArray&,
                                                          const QString&,
                                                          const QMap<QString, QString>&) -> BrokerHttpResponse {
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                r.json = QJsonObject{{QStringLiteral("status"), QStringLiteral("success")},
                                     {QStringLiteral("data"), QJsonObject{}}};
                return r;
            });
            auto empty_res = broker.get_option_chain(make_creds(QStringLiteral("zerodha")), QStringLiteral("NIFTY"),
                                                     QStringLiteral("NFO"), QStringLiteral("29-JAN-26"));
            QVERIFY(!empty_res.success);
            QVERIFY(!empty_res.data.has_value());
        }

        // 5d. Zerodha — batches >500 instruments per /quote request
        {
            ZerodhaBroker broker;
            g_test_option_instruments.clear();
            for (int i = 0; i < 260; ++i) {
                const double k = 15000.0 + i * 50.0;
                fincept::trading::Instrument ce;
                ce.broker_id = QStringLiteral("zerodha");
                ce.name = QStringLiteral("NIFTY");
                ce.exchange = QStringLiteral("NFO");
                ce.brexchange = QStringLiteral("NFO");
                ce.expiry = QStringLiteral("29-JAN-26");
                ce.strike = k;
                ce.instrument_type = fincept::trading::InstrumentType::CE;
                ce.symbol = QString("NIFTY26JAN%1CE").arg(static_cast<int>(k));
                ce.brsymbol = ce.symbol;
                g_test_option_instruments.append(ce);

                fincept::trading::Instrument pe = ce;
                pe.instrument_type = fincept::trading::InstrumentType::PE;
                pe.symbol = QString("NIFTY26JAN%1PE").arg(static_cast<int>(k));
                pe.brsymbol = pe.symbol;
                g_test_option_instruments.append(pe);
            }
            int call_count = 0;
            int max_batch = 0;
            BrokerHttp::instance().set_request_handler([&](const QString&, const QString& url, const QByteArray&,
                                                           const QString&,
                                                           const QMap<QString, QString>&) -> BrokerHttpResponse {
                ++call_count;
                const int n = static_cast<int>(url.count(QStringLiteral("i=")));
                if (n > max_batch)
                    max_batch = n;
                BrokerHttpResponse r;
                r.success = true;
                r.status_code = 200;
                QJsonObject data;
                if (call_count == 1)
                    data.insert(QStringLiteral("NFO:NIFTY26JAN15000CE"),
                                QJsonObject{{QStringLiteral("last_price"), 500.0}});
                r.json = QJsonObject{{QStringLiteral("status"), QStringLiteral("success")},
                                     {QStringLiteral("data"), data}};
                return r;
            });
            auto res = broker.get_option_chain(make_creds(QStringLiteral("zerodha")), QStringLiteral("NIFTY"),
                                               QStringLiteral("NFO"), QStringLiteral("29-JAN-26"));
            QVERIFY(res.success && res.data.has_value());
            QCOMPARE(call_count, 2);
            QCOMPARE(max_batch, 500);
        }
    }
};

QTEST_GUILESS_MAIN(TestBrokerAdapters)
#include "tst_broker_adapters.moc"

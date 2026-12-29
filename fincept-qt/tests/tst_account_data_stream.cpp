// AccountDataStream over a fake broker: every price arrives under the name it was asked for, from
// the live feed or a poll, and never from another exchange; what fails says why.
// tests/stream_stubs stands in for the account manager, the broker registry and the instrument lists.

#include "trading/AccountDataStream.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/HistoricalDataService.h"
#include "trading/instruments/InstrumentService.h"
#include "trading/websocket/BrokerFeedFactory.h"
#include "trading/websocket/BrokerWebSocketBase.h"

#include <QMutex>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThreadPool>

using namespace fincept::trading;

namespace {

class FakeBroker : public IBroker {
  public:
    BrokerId id() const override { return {}; }
    const char* name() const override { return "Fake"; }
    const char* base_url() const override { return ""; }
    BrokerProfile profile() const override {
        BrokerProfile p;
        p.display_name = QStringLiteral("FakeBroker");
        return p;
    }
    TokenExchangeResponse exchange_token(const QString&, const QString&, const QString&) override { return {}; }
    OrderPlaceResponse place_order(const BrokerCredentials&, const UnifiedOrder&) override { return {}; }
    ApiResponse<QJsonObject> modify_order(const BrokerCredentials&, const QString&, const QJsonObject&) override {
        return {};
    }
    ApiResponse<QJsonObject> cancel_order(const BrokerCredentials&, const QString&) override { return {}; }
    ApiResponse<QJsonObject> get_trade_book(const BrokerCredentials&) override { return {}; }
    ApiResponse<QVector<BrokerCandle>> get_history(const BrokerCredentials&, const QString&, const QString&,
                                                   const QString&, const QString&) override {
        return {};
    }
    ApiResponse<QVector<BrokerOrderInfo>> get_orders(const BrokerCredentials&) override {
        order_calls.fetchAndAddRelaxed(1);
        if (hold_orders)
            gate.acquire();
        return {true, QVector<BrokerOrderInfo>{}, {}};
    }
    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials&) override {
        return {true, positions, {}};
    }
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials&) override {
        return {false, std::nullopt, "holdings are down"};
    }
    ApiResponse<BrokerFunds> get_funds(const BrokerCredentials&) override { return {true, BrokerFunds{}, {}}; }
    ApiResponse<QVector<BrokerQuote>> get_quotes(const BrokerCredentials&, const QVector<QString>& symbols) override {
        QMutexLocker lock(&mutex);
        asked.append(QStringList(symbols.begin(), symbols.end()));
        if (hold_quotes) {
            lock.unlock();
            gate.acquire();
            lock.relock();
        }
        if (!error.isEmpty())
            return {false, std::nullopt, error};
        QVector<BrokerQuote> out;
        for (const QString& s : symbols) {
            if (const auto q = quotes.constFind(s); q != quotes.cend())
                out.append(*q);
        }
        return {true, out, {}};
    }
    ApiResponse<MarketDepth> get_market_depth(const BrokerCredentials&, const QString& symbol,
                                              const QString& exchange) override {
        QMutexLocker lock(&mutex);
        depth_asked.append(exchange + QLatin1Char(':') + symbol);
        if (depth.bids.isEmpty())
            return {false, std::nullopt, "Market depth not supported for this broker"};
        return {true, depth, {}};
    }

    void put(const QString& name, double ltp, double close = 0, qint64 timestamp = 0, double bid = 0, double ask = 0) {
        BrokerQuote q;
        q.symbol = name;
        q.exchange = name.section(QLatin1Char(':'), 0, 0);
        q.ltp = ltp;
        q.close = close;
        q.timestamp = timestamp;
        q.bid = bid;
        q.ask = ask;
        q.bid_size = bid > 0 ? 7 : 0;
        quotes.insert(name, q);
    }
    QList<QStringList> all_asked() {
        QMutexLocker lock(&mutex);
        return asked;
    }

    QMutex mutex;
    QSemaphore gate;
    QHash<QString, BrokerQuote> quotes;
    QVector<BrokerPosition> positions;
    MarketDepth depth;
    QString error;
    bool hold_quotes = false;
    bool hold_orders = false;
    QAtomicInt order_calls;
    QList<QStringList> asked;
    QStringList depth_asked;

  protected:
    QMap<QString, QString> auth_headers(const BrokerCredentials&) const override { return {}; }
};

class FakeFeed : public BrokerWebSocketBase {
  public:
    using BrokerWebSocketBase::BrokerWebSocketBase;
    void open() override {}
    void close() override { up = false; }
    bool is_connected() const override { return up; }
    void go_up() {
        up = true;
        resubscribe_all();
        emit connected();
    }
    void go_down() {
        up = false;
        emit disconnected();
    }
    void tick(const QString& exchange, const QString& symbol, double ltp, double close = 0) {
        BrokerQuote q;
        q.exchange = exchange;
        q.symbol = symbol;
        q.ltp = ltp;
        q.close = close;
        emit tick_received(q);
    }
    bool up = false;
    QStringList streamed;

  protected:
    QString feed_key(const Instrument& inst) const override { return inst.canonical_topic_id(); }
    void send_feed_request(const QStringList& keys, bool subscribe) override {
        for (const QString& key : keys) {
            streamed.removeAll(key);
            if (subscribe)
                streamed.append(key);
        }
    }
};

bool g_with_feed = false;
FakeFeed* g_feed = nullptr;

} // namespace

namespace fincept::trading {
BrokerWebSocketBase* make_broker_feed(const QString&, const BrokerCredentials&, QObject* parent, bool*) {
    g_feed = g_with_feed ? new FakeFeed(parent) : nullptr;
    return g_feed;
}
} // namespace fincept::trading

class TstAccountDataStream : public QObject {
    Q_OBJECT

    std::unique_ptr<FakeBroker> broker_;

    static Instrument row(const QString& exchange, const QString& symbol, const QString& brsymbol,
                          const QString& brexchange) {
        Instrument i;
        i.exchange = exchange;
        i.symbol = symbol;
        i.brsymbol = brsymbol;
        i.brexchange = brexchange;
        return i;
    }

    // The prices that arrived, newest last, as "symbol=ltp".
    static QStringList prices(const QSignalSpy& spy) {
        QStringList out;
        for (const auto& args : spy)
            out.append(args.at(1).toString() + QLatin1Char('=') + QString::number(args.at(2).value<BrokerQuote>().ltp));
        return out;
    }

    std::unique_ptr<AccountDataStream> stream() {
        auto s = std::make_unique<AccountDataStream>(QStringLiteral("acct"));
        s->start();
        return s;
    }

  private slots:
    void init() {
        broker_ = std::make_unique<FakeBroker>();
        BrokerRegistry::instance().broker = broker_.get();
        auto& accounts = AccountManager::instance();
        accounts.creds.api_key = QStringLiteral("key");
        accounts.state = ConnectionState::Connecting;
        accounts.problem.clear();
        auto& names = InstrumentService::instance();
        names.with_list = names.loaded = true;
        names.rows = {row("NSE", "RELIANCE", "RELIANCE-EQ", "nse_cm"), row("BSE", "RELIANCE", "RELIANCE", "bse_cm"),
                      row("NSE", "TCS", "TCS-EQ", "nse_cm"),
                      // No trading hours are known for this exchange, so it never closes: what is asked
                      // again every few seconds must not depend on the time of day the test runs.
                      row("NONSTOP", "COIN", "COIN", "nonstop"),
                      row("NFO", "NIFTY28MAR2422000CE", "NIFTY24MAR22000CE", "nse_fo")};
        g_with_feed = false;
        g_feed = nullptr;
    }
    void cleanup() {
        broker_->gate.release(100);
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
    }

    void every_consumer_gets_its_own_spelling() {
        broker_->put("NSE:RELIANCE", 2900.5, 2880);
        broker_->put("NSE:RELIANCE-EQ", 2900.5, 2880);
        broker_->put("NFO:NIFTY28MAR2422000CE", 125);
        auto s = stream();
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        s->subscribe_symbols("a", {"RELIANCE", "NSE:RELIANCE-EQ"});
        s->subscribe_symbols("b", {"NIFTY24MAR22000CE", "RELIANCE"}); // the broker's own name
        QTRY_COMPARE(spy.size(), 3);
        QStringList got = prices(spy);
        got.sort();
        QCOMPARE(got, QStringList({"NIFTY24MAR22000CE=125", "NSE:RELIANCE-EQ=2900.5", "RELIANCE=2900.5"}));
        for (const auto& args : spy)
            QCOMPARE(args.at(2).value<BrokerQuote>().symbol, args.at(1).toString());
        QCOMPARE(broker_->all_asked().size(), 1); // one request for all of them
        QCOMPARE(s->cached_quote("NSE:RELIANCE").ltp, 2900.5); // never asked under this name
        QCOMPARE(AccountManager::instance().state, ConnectionState::Connected);
    }

    void the_exchange_of_a_bare_name() {
        broker_->put("BSE:RELIANCE", 2901);
        broker_->put("NSE:RELIANCE", 2900);
        BrokerPosition held;
        held.symbol = "RELIANCE";
        held.exchange = "BSE";
        {
            auto s = stream(); // the consumer says it
            QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
            s->subscribe_symbols("a", {"RELIANCE"}, {{"RELIANCE", "BSE"}});
            QTRY_COMPARE(prices(spy), QStringList{"RELIANCE=2901"});
        }
        {
            broker_->positions = {held}; // the account's position says it
            auto s = stream();
            QSignalSpy positions(s.get(), &AccountDataStream::positions_updated);
            QTRY_COMPARE(positions.size(), 1);
            QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
            s->subscribe_symbols("a", {"RELIANCE"});
            QTRY_COMPARE(prices(spy), QStringList{"RELIANCE=2901"});
            // … unless the screen shows the other one, or the name itself says so.
            s->set_selected_symbol("NSE:RELIANCE", "BSE");
            QTRY_COMPARE(prices(spy).last(), QString("NSE:RELIANCE=2900"));
        }
    }

    void nothing_is_asked_before_the_names_are_known() {
        auto& names = InstrumentService::instance();
        names.loaded = false;
        broker_->put("NSE:TCS", 4000);
        auto s = stream();
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        QSignalSpy failed(s.get(), &AccountDataStream::quote_failed);
        s->subscribe_symbols("a", {"TCS", "NOSUCH"});
        QTest::qWait(200);
        QVERIFY(broker_->all_asked().isEmpty());
        QVERIFY(failed.isEmpty());

        names.loaded = true;
        emit names.cache_ready("fake");
        QTRY_COMPARE(prices(spy), QStringList{"TCS=4000"});
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.at(0).at(1).toString(), QString("NOSUCH"));
        QVERIFY(failed.at(0).at(2).toString().contains("FakeBroker"));
        QCOMPARE(broker_->all_asked(), QList<QStringList>{{"NSE:TCS"}});

        emit names.refresh_failed("fake", "no list today");
        QCOMPARE(AccountManager::instance().problem, QString("no list today"));
    }

    void what_a_quote_looks_like() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        broker_->put("NSE:RELIANCE", 2900, 2880, now / 1000 - 60); // seconds
        broker_->put("NSE:TCS", 4000);                             // no previous close, no time
        broker_->quotes["NSE:TCS"].change = 4000;                  // what some brokers make of that
        broker_->put("BSE:RELIANCE", 0, 2880);                     // no price at all
        auto s = stream();
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        QSignalSpy failed(s.get(), &AccountDataStream::quote_failed);
        s->subscribe_symbols("a", {"RELIANCE", "TCS", "BSE:RELIANCE"});
        QTRY_COMPARE(spy.size(), 2);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.at(0).at(1).toString(), QString("BSE:RELIANCE"));
        const BrokerQuote reliance = s->cached_quote("RELIANCE");
        QCOMPARE(reliance.change, 20.0);
        QVERIFY(qAbs(reliance.change_pct - 100.0 * 20 / 2880) < 1e-9);
        QVERIFY(qAbs(reliance.timestamp - (now - 60'000)) < 2'000);
        const BrokerQuote tcs = s->cached_quote("TCS");
        QCOMPARE(tcs.change, 0.0);
        QVERIFY(tcs.timestamp >= now);
    }

    void live_prices_reach_their_own_listing_only() {
        g_with_feed = true;
        auto s = stream();
        QVERIFY(!s->live_feed_connected());
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        QSignalSpy live(s.get(), &AccountDataStream::live_feed_changed);
        s->subscribe_symbols("a", {"RELIANCE", "BSE:RELIANCE"});
        g_feed->go_up();
        QVERIFY(s->live_feed_connected());
        QCOMPARE(live.size(), 1);
        QTRY_COMPARE(g_feed->streamed.size(), 2);
        spy.clear();
        g_feed->tick("NSE", "RELIANCE", 2900);
        g_feed->tick("BSE", "RELIANCE", 2901);
        g_feed->tick("NSE", "TCS", 4000); // unsubscribed a moment ago, say
        QCOMPARE(prices(spy), QStringList({"RELIANCE=2900", "BSE:RELIANCE=2901"}));

        s->unsubscribe_consumer("a");
        QTRY_VERIFY(g_feed->streamed.isEmpty());

        g_feed->go_down();
        QVERIFY(!s->live_feed_connected());
        QVERIFY(!s->live_feed_problem().isEmpty());
        QCOMPARE(live.size(), 2);
    }

    void a_late_poll_does_not_undo_a_live_price() {
        g_with_feed = true;
        broker_->put("NSE:TCS", 3990, 3900);
        broker_->hold_quotes = true;
        auto s = stream();
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        s->subscribe_symbols("a", {"TCS"});
        g_feed->go_up();
        QTRY_COMPARE(broker_->all_asked().size(), 1);
        QTest::qWait(5);
        g_feed->tick("NSE", "TCS", 4000); // newer than the answer still under way
        QCOMPARE(s->cached_quote("TCS").change, 0.0);
        broker_->hold_quotes = false;
        broker_->gate.release();
        QTRY_VERIFY(s->cached_quote("TCS").close > 0);
        QCOMPARE(s->cached_quote("TCS").ltp, 4000.0);
        QCOMPARE(s->cached_quote("TCS").change, 100.0); // the poll knew the previous close
        g_feed->tick("NSE", "TCS", 4010);
        QCOMPARE(s->cached_quote("TCS").change, 110.0); // … and it stays known
    }

    void a_hidden_screen_is_not_polled_an_algo_is() {
        broker_->put("NONSTOP:COIN", 4000);
        broker_->put("NSE:RELIANCE", 2900);
        auto s = stream();
        s->pause();
        s->set_selected_symbol("RELIANCE", "NSE");
        s->subscribe_symbols(AccountDataStream::kScreenConsumer, {"RELIANCE", "NIFTY28MAR2422000CE"});
        s->set_active_feed("algo:1", {"COIN"});
        QTRY_COMPARE(broker_->all_asked(), QList<QStringList>{{"NONSTOP:COIN"}});
        QTRY_COMPARE_WITH_TIMEOUT(broker_->all_asked().size(), 2, 10'000); // three seconds old: asked again
        QCOMPARE(broker_->all_asked().last(), QStringList{"NONSTOP:COIN"});
        s->resume();
        QTRY_VERIFY(broker_->all_asked().last().contains("NSE:RELIANCE"));
    }

    void refused_quotes_are_the_accounts_problem_until_they_come() {
        broker_->error = "no market-data plan";
        auto s = stream();
        s->set_active_feed("algo:1", {"COIN"});
        QTRY_VERIFY(!broker_->all_asked().isEmpty());
        QVERIFY(AccountManager::instance().problem.isEmpty()); // once is not a problem
        QTRY_COMPARE_WITH_TIMEOUT(AccountManager::instance().problem, QString("no market-data plan"), 40'000);
        QVERIFY(broker_->all_asked().size() >= 3);
    }

    void an_expired_login_is_reported_once() {
        broker_->error = "[TOKEN_EXPIRED] sign in again";
        auto s = stream();
        QSignalSpy expired(s.get(), &AccountDataStream::token_expired);
        s->set_active_feed("algo:1", {"TCS"});
        QTRY_COMPARE(expired.size(), 1);
        QCOMPARE(AccountManager::instance().state, ConnectionState::TokenExpired);
        QTest::qWait(3'300);
        QCOMPARE(expired.size(), 1);
        QCOMPARE(broker_->all_asked().size(), 1); // nothing is asked with it any more
    }

    void a_refresh_during_a_refresh_is_not_lost() {
        broker_->hold_orders = true;
        auto s = stream();
        QTRY_COMPARE(broker_->order_calls.loadRelaxed(), 1);
        QSignalSpy orders(s.get(), &AccountDataStream::orders_updated);
        QVERIFY(s->refresh_channel("orders")); // an order went out meanwhile
        QVERIFY(s->refresh_channel("orders"));
        broker_->hold_orders = false;
        broker_->gate.release();
        QTRY_COMPARE(orders.size(), 2);
        QTest::qWait(50);
        QCOMPARE(broker_->order_calls.loadRelaxed(), 2);
        QVERIFY(!s->refresh_channel("nonsense"));
    }

    void a_failed_channel_says_why() {
        AccountManager::instance().creds.api_key.clear();
        auto s = stream();
        QVERIFY(!s->refresh_channel("holdings")); // not signed in
        AccountManager::instance().creds.api_key = "key";
        QSignalSpy failed(s.get(), &AccountDataStream::channel_failed);
        QVERIFY(s->refresh_channel("holdings"));
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.at(0).at(1).toString(), QString("holdings"));
        QCOMPARE(failed.at(0).at(2).toString(), QString("holdings are down"));
    }

    void the_order_book_is_never_made_up() {
        // This broker has no order book: the best bid of its quote is all there is.
        broker_->put("NSE:TCS", 4000, 0, 0, 3999.5, 0);
        auto s = stream();
        QSignalSpy book(s.get(), &AccountDataStream::orderbook_for_symbol);
        QSignalSpy failed(s.get(), &AccountDataStream::orderbook_failed);
        s->fetch_orderbook("TCS");
        QTRY_COMPARE(book.size(), 1);
        using Side = QVector<QPair<double, double>>;
        QCOMPARE(book.at(0).at(2).value<Side>(), Side({{3999.5, 7.0}}));
        QVERIFY(book.at(0).at(3).value<Side>().isEmpty());
        QCOMPARE(book.at(0).at(4).toDouble(), 0.0); // no spread without two sides

        broker_->put("NSE:TCS", 4000);
        s->fetch_orderbook("TCS");
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed.at(0).at(2).toString().contains("TCS"));

        broker_->depth.bids = {{3999, 10, 2}, {3998, 20, 0}};
        broker_->depth.asks = {{4001, 5, 1}};
        book.clear();
        s->fetch_orderbook("TCS");
        QTRY_COMPARE(book.size(), 1);
        QCOMPARE(broker_->depth_asked.last(), QString("NSE:TCS"));
        QCOMPARE(book.at(0).at(4).toDouble(), 2.0);
        QCOMPARE(book.at(0).at(6).value<QVector<int>>(), QVector<int>({2, 0}));
    }

    void the_live_book_is_the_selected_listings() {
        g_with_feed = true;
        auto s = stream();
        s->set_selected_symbol("RELIANCE", "NSE");
        s->subscribe_symbols("a", {"BSE:RELIANCE"});
        g_feed->go_up();
        QTRY_COMPARE(g_feed->streamed.size(), 2);
        QSignalSpy book(s.get(), &AccountDataStream::orderbook_for_symbol);
        MarketDepth depth;
        depth.symbol = "RELIANCE";
        depth.bids = {{2900, 1, 1}};
        depth.exchange = "BSE";
        emit g_feed->depth_received(depth);
        QVERIFY(book.isEmpty());
        depth.exchange = "NSE";
        emit g_feed->depth_received(depth);
        QCOMPARE(book.size(), 1);
        QCOMPARE(book.at(0).at(1).toString(), QString("RELIANCE"));
    }

    void a_new_login_keeps_the_subscriptions() {
        broker_->put("BSE:RELIANCE", 2901);
        auto before = stream();
        before->subscribe_symbols("a", {"RELIANCE"}, {{"RELIANCE", "BSE"}});
        before->fetch_candles("TCS", "1d");
        before->stop();
        auto after = stream();
        QSignalSpy spy(after.get(), &AccountDataStream::quote_updated);
        after->adopt_subscriptions(*before);
        QTRY_COMPARE(prices(spy), QStringList{"RELIANCE=2901"});
        QCOMPARE(HistoricalDataService::instance().asked, QStringList({"TCS", "TCS"})); // nobody waits for ever
    }

    void brokers_without_a_list_are_asked_by_ticker() {
        InstrumentService::instance().with_list = false;
        InstrumentService::instance().loaded = false;
        broker_->put("AAPL", 250, 240);
        auto s = stream();
        QSignalSpy spy(s.get(), &AccountDataStream::quote_updated);
        s->subscribe_symbols("a", {"AAPL"});
        QTRY_COMPARE(prices(spy), QStringList{"AAPL=250"});
    }
};

QTEST_GUILESS_MAIN(TstAccountDataStream)
#include "tst_account_data_stream.moc"

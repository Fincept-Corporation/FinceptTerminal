// src/services/markets/MarketFallback — the search for a price where Yahoo Finance has none, over the
// real hub, with a stand-in for the network, the user's keys and the brokers.

#include "datahub/DataHub.h"
#include "services/markets/MarketFallback.h"
#include "trading/TradingTypes.h"

#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>

#include <memory>

using namespace fincept::services;
using fincept::datahub::DataHub;
using fincept::trading::BrokerQuote;
using provider_quotes::Answer;
using provider_quotes::Outcome;

namespace {

const QString kAapl = QStringLiteral("AAPL");
const QString kTcs = QStringLiteral("TCS.NS");
const QString kFeed = QStringLiteral("broker:zerodha:a1:quote:NSE:TCS");

QDateTime utc(int d, int h, int min) {
    return QDateTime(QDate(2026, 12, d), QTime(h, min), QTimeZone::UTC);
}

Answer json(const QByteArray& body) {
    Answer a;
    a.status = 200;
    a.body = body;
    return a;
}
Answer refusal(int status) {
    Answer a;
    a.status = status;
    a.error = QStringLiteral("no");
    return a;
}

} // namespace

class TstMarketFallback : public QObject {
    Q_OBJECT

  private slots:
    void init();
    void cleanup();

    void the_sources_are_asked_in_order_until_one_has_a_price();
    void only_what_is_switched_on_and_has_a_key_is_asked();
    void two_searches_for_one_symbol_are_one();
    void a_refused_key_is_not_tried_until_it_is_changed();
    void an_unknown_symbol_is_not_asked_for_again_for_hours();
    void a_used_up_allowance_gets_a_longer_rest_each_time();
    void a_provider_that_keeps_failing_gets_a_rest();
    void three_requests_at_once_and_none_is_lost();
    void a_late_answer_does_not_count();
    void a_search_ends_in_time();
    void an_older_price_is_not_better();
    void a_closed_market_is_confirmed();
    void a_plan_without_quotes_has_the_last_close();
    void a_late_no_is_not_held_against_the_symbol();
    void a_broker_is_followed_until_it_is_released();
    void a_silent_broker_is_not_followed();
    void a_broker_price_of_something_else_is_refused();
    void a_chart_comes_from_the_first_that_has_it();
    void small_charts_leave_the_allowance_alone();

  private:
    struct Request {
        QString url;
        QByteArray header;
        std::function<void(const Answer&)> done;
    };

    /// A quote in Finnhub's words, made at the time it is asked.
    Answer finnhub(double price) const {
        return json("{\"c\":" + QByteArray::number(price) + ",\"pc\":" + QByteArray::number(price) +
                    ",\"t\":" + QByteArray::number(now_.toSecsSinceEpoch()) + "}");
    }
    Answer twelve(double price) const {
        return json("{\"currency\":\"USD\",\"close\":\"" + QByteArray::number(price) +
                    "\",\"last_quote_at\":" + QByteArray::number(now_.toSecsSinceEpoch()) + "}");
    }
    /// Look for `symbols` and note what comes back.
    void find(const QStringList& symbols) {
        fallback_->find_quotes(symbols, [this](const QString& symbol, const QuoteData* q) {
            answers_.append({symbol, q ? *q : QuoteData{}});
        });
    }
    /// The next request, waited for.
    Request request() {
        if (!QTest::qWaitFor([this]() { return !requests_.isEmpty(); }, 3000)) {
            QTest::qFail("nobody was asked", __FILE__, __LINE__);
            return {{}, {}, [](const Answer&) {}};
        }
        return requests_.takeFirst();
    }
    MarketFallback::SourceState state(MarketSource id) const {
        for (const auto& s : fallback_->states()) {
            if (s.id == id)
                return s;
        }
        return {};
    }
    void feed(double price, qint64 at_ms, double close = 0) {
        BrokerQuote q;
        q.symbol = QStringLiteral("NSE:TCS");
        q.ltp = price;
        q.close = close;
        q.timestamp = at_ms;
        DataHub::instance().publish(kFeed, QVariant::fromValue(q));
    }

    std::unique_ptr<MarketFallback> fallback_;
    QString setting_;
    QHash<int, QString> keys_;
    QHash<QString, QuoteData> known_;
    QDateTime now_;
    bool broker_there_ = false;
    QList<Request> requests_;
    QList<QPair<QString, QuoteData>> answers_;
};

void TstMarketFallback::init() {
    now_ = utc(21, 15, 0); // a Monday; New York trades
    setting_ = QStringLiteral("broker,finnhub,twelve_data,-tiingo,-massive");
    keys_ = {{int(MarketSource::Finnhub), QStringLiteral("fk")}, {int(MarketSource::TwelveData), QStringLiteral("tk")}};
    known_.clear();
    broker_there_ = false;
    MarketFallback::Environment env;
    env.setting = [this]() { return setting_; };
    env.key = [this](MarketSource s) { return keys_.value(int(s)); };
    env.get = [this](const QString& url, const QPair<QByteArray, QByteArray>& header,
                     std::function<void(const Answer&)> done) {
        requests_.append({url, header.second, std::move(done)});
    };
    env.brokers = [this](const QString& symbol) {
        QVector<MarketFallback::BrokerFeed> out;
        if (broker_there_ && symbol == kTcs)
            out.append({kFeed, QStringLiteral("Zerodha"), QStringLiteral("INR")});
        return out;
    };
    env.known = [this](const QString& symbol) { return known_.value(symbol); };
    env.now = [this]() { return now_; };
    fallback_ = std::make_unique<MarketFallback>(std::move(env));
    MarketFallback::Timing quick;
    quick.broker_ms = 200;
    quick.request_ms = 400;
    quick.search_ms = 5000;
    quick.live_every_ms = 150;
    fallback_->set_timing(quick);
}

void TstMarketFallback::cleanup() {
    fallback_.reset();
    requests_.clear();
    answers_.clear();
    DataHub::instance().retire_topic(kFeed); // or the next test gets its last price
}

void TstMarketFallback::the_sources_are_asked_in_order_until_one_has_a_price() {
    find({kAapl});
    QVERIFY(answers_.isEmpty() && requests_.isEmpty()); // never before find_quotes() returns
    const Request first = request();
    QVERIFY(first.url.startsWith(QLatin1String("https://finnhub.io/")));
    QCOMPARE(first.header, QByteArray("fk"));
    first.done(json(R"({"c":0,"pc":0,"t":0})")); // does not know it
    const Request second = request();
    QVERIFY(second.url.startsWith(QLatin1String("https://api.twelvedata.com/")));
    second.done(twelve(150));
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 150.0);
    QCOMPARE(answers_[0].second.source, QStringLiteral("Twelve Data"));
    QCOMPARE(answers_[0].second.market_state, QStringLiteral("REGULAR"));

    find({QStringLiteral("^GSPC")}); // nobody can quote that here
    QTRY_COMPARE(answers_.size(), 2);
    QCOMPARE(answers_[1].second.price, 0.0);
    QVERIFY(requests_.isEmpty());
}

void TstMarketFallback::only_what_is_switched_on_and_has_a_key_is_asked() {
    keys_.remove(int(MarketSource::Finnhub));
    keys_.insert(int(MarketSource::Tiingo), QStringLiteral("not used"));
    find({kAapl});
    QVERIFY(request().url.contains(QLatin1String("twelvedata")));
    QVERIFY(!state(MarketSource::Tiingo).on);
    QVERIFY(state(MarketSource::Tiingo).ready);
    QVERIFY(!state(MarketSource::Finnhub).ready);

    // A key that no server would take is not sent.
    init();
    keys_.insert(int(MarketSource::Finnhub), QStringLiteral("a\nb"));
    find({kAapl});
    QVERIFY(request().url.contains(QLatin1String("twelvedata")));
    QCOMPARE(state(MarketSource::Finnhub).outcome, Outcome::KeyRefused);
}

void TstMarketFallback::two_searches_for_one_symbol_are_one() {
    find({kAapl});
    find({kAapl});
    request().done(finnhub(150));
    QCOMPARE(answers_.size(), 2);
    QTest::qWait(50);
    QVERIFY(requests_.isEmpty());
}

void TstMarketFallback::a_refused_key_is_not_tried_until_it_is_changed() {
    setting_ = QStringLiteral("finnhub,-twelve_data,-tiingo,-massive,-broker");
    QSignalSpy changed(fallback_.get(), &MarketFallback::states_changed);
    find({kAapl});
    request().done(refusal(401));
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(state(MarketSource::Finnhub).outcome, Outcome::KeyRefused);
    QVERIFY(!changed.isEmpty());
    find({kAapl, QStringLiteral("MSFT")});
    QTRY_COMPARE(answers_.size(), 3);
    QVERIFY(requests_.isEmpty());

    keys_[int(MarketSource::Finnhub)] = QStringLiteral("another");
    find({kAapl});
    const Request r = request();
    QCOMPARE(r.header, QByteArray("another"));
    r.done(finnhub(150));
    QCOMPARE(answers_.last().second.price, 150.0);
    QCOMPARE(state(MarketSource::Finnhub).outcome, Outcome::Found);
}

void TstMarketFallback::an_unknown_symbol_is_not_asked_for_again_for_hours() {
    setting_ = QStringLiteral("finnhub,-twelve_data,-tiingo,-massive");
    find({kAapl});
    request().done(refusal(404));
    now_ = now_.addSecs(3600);
    find({kAapl});
    QTRY_COMPARE(answers_.size(), 2);
    QVERIFY(requests_.isEmpty());
    QCOMPARE(state(MarketSource::Finnhub).outcome, Outcome::Found); // the provider is all right
    now_ = now_.addSecs(6 * 3600);
    find({kAapl});
    request().done(finnhub(150));
    QCOMPARE(answers_.last().second.price, 150.0);
}

void TstMarketFallback::a_used_up_allowance_gets_a_longer_rest_each_time() {
    find({kAapl});
    request().done(refusal(429));
    request().done(twelve(150)); // the next source has it
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(state(MarketSource::Finnhub).outcome, Outcome::Busy);
    QCOMPARE(state(MarketSource::Finnhub).rests_until, now_.addSecs(60));

    now_ = now_.addSecs(59);
    find({kAapl});
    QVERIFY(request().url.contains(QLatin1String("twelvedata"))); // still resting
    now_ = now_.addSecs(2);
    find({QStringLiteral("MSFT")});
    Answer later = refusal(429);
    request().done(later);
    QCOMPARE(state(MarketSource::Finnhub).rests_until, now_.addSecs(120));
    request().done(twelve(150));

    now_ = now_.addSecs(121);
    later.retry_after_s = 1800; // the server knows better
    find({QStringLiteral("NVDA")});
    request().done(later);
    QCOMPARE(state(MarketSource::Finnhub).rests_until, now_.addSecs(1800));
}

void TstMarketFallback::a_provider_that_keeps_failing_gets_a_rest() {
    setting_ = QStringLiteral("finnhub,-twelve_data,-tiingo,-massive");
    for (const char* s : {"A", "B", "C"}) {
        find({QString::fromLatin1(s)});
        request().done(refusal(502));
    }
    QCOMPARE(state(MarketSource::Finnhub).rests_until, now_.addSecs(60));
    find({kAapl});
    QTRY_COMPARE(answers_.size(), 4);
    QVERIFY(requests_.isEmpty());
}

void TstMarketFallback::three_requests_at_once_and_none_is_lost() {
    QStringList many;
    for (char c = 'A'; c <= 'J'; ++c)
        many << QString(QLatin1Char(c));
    find(many);
    int answered = 0;
    while (answered < many.size()) {
        QTRY_VERIFY(!requests_.isEmpty());
        QTest::qWait(5);
        QVERIFY(requests_.size() <= 3);
        requests_.takeFirst().done(finnhub(100 + answered));
        ++answered;
    }
    QCOMPARE(answers_.size(), many.size());
    for (const auto& a : std::as_const(answers_))
        QVERIFY(a.second.price >= 100);
}

void TstMarketFallback::a_late_answer_does_not_count() {
    find({kAapl});
    const Request slow = request();
    const Request next = request(); // after the time-out
    QVERIFY(next.url.contains(QLatin1String("twelvedata")));
    slow.done(finnhub(140));
    QVERIFY(answers_.isEmpty());
    next.done(twelve(150));
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 150.0);
    next.done(twelve(151)); // twice is once
    QCOMPARE(answers_.size(), 1);
}

void TstMarketFallback::a_search_ends_in_time() {
    MarketFallback::Timing t;
    t.request_ms = 60'000;
    t.search_ms = 200;
    fallback_->set_timing(t);
    find({kAapl});
    const Request r = request();
    QTRY_COMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 0.0);
    r.done(finnhub(150));
    QCOMPARE(answers_.size(), 1);
}

void TstMarketFallback::an_older_price_is_not_better() {
    QuoteData have;
    have.symbol = kAapl;
    have.price = 151;
    have.previous_close = 150;
    have.currency = QStringLiteral("USD");
    have.market_time = now_.addSecs(-60).toSecsSinceEpoch();
    have.stale = true;
    known_.insert(kAapl, have);
    find({kAapl});
    const Request first = request();
    first.done(json("{\"c\":149,\"pc\":150,\"t\":" + QByteArray::number(now_.addSecs(-900).toSecsSinceEpoch()) + "}"));
    request().done(twelve(152)); // the next one is ahead
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 152.0);
    QCOMPARE(answers_[0].second.source, QStringLiteral("Twelve Data"));
}

void TstMarketFallback::a_closed_market_is_confirmed() {
    now_ = utc(20, 12, 0); // Sunday
    QuoteData have;
    have.symbol = kAapl;
    have.name = QStringLiteral("Apple");
    have.price = 151;
    have.previous_close = 150;
    have.market_time = utc(18, 21, 0).toSecsSinceEpoch();
    have.stale = true;
    known_.insert(kAapl, have);
    find({kAapl});
    request().done(json("{\"c\":151,\"pc\":150,\"t\":" + QByteArray::number(have.market_time) + "}"));
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 151.0);
    QVERIFY(!answers_[0].second.stale);           // nothing has traded since
    QVERIFY(answers_[0].second.source.isEmpty()); // it is Yahoo's price still
    QCOMPARE(answers_[0].second.fetched_at, now_.toSecsSinceEpoch());
}

void TstMarketFallback::a_plan_without_quotes_has_the_last_close() {
    setting_ = QStringLiteral("massive,-finnhub,-twelve_data,-tiingo,-broker");
    keys_.insert(int(MarketSource::Massive), QStringLiteral("mk"));
    find({kAapl});
    const Request snapshot = request();
    QVERIFY(snapshot.url.contains(QLatin1String("/snapshot/")));
    snapshot.done(refusal(403));
    const Request close = request();
    QVERIFY(close.url.endsWith(QLatin1String("/prev")));
    close.done(
        json("{\"results\":[{\"c\":148,\"t\":" + QByteArray::number(utc(18, 21, 0).toMSecsSinceEpoch()) + "}]}"));
    QCOMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 148.0);
    QVERIFY(answers_[0].second.stale); // New York has been open for half an hour
    QCOMPARE(state(MarketSource::Massive).outcome, Outcome::Found);
    find({QStringLiteral("MSFT")});
    QVERIFY(request().url.endsWith(QLatin1String("/prev"))); // remembered
}

void TstMarketFallback::a_late_no_is_not_held_against_the_symbol() {
    MarketFallback::Timing t;
    t.request_ms = 60'000;
    t.search_ms = 200;
    fallback_->set_timing(t);
    setting_ = QStringLiteral("massive,-finnhub,-twelve_data,-tiingo,-broker");
    keys_.insert(int(MarketSource::Massive), QStringLiteral("mk"));
    find({kAapl});
    const Request snapshot = request();
    QTRY_COMPARE(answers_.size(), 1); // nobody waits any more
    snapshot.done(refusal(403));
    find({kAapl});
    QVERIFY(request().url.endsWith(QLatin1String("/prev")));
}

void TstMarketFallback::a_broker_is_followed_until_it_is_released() {
    now_ = utc(21, 6, 0); // Mumbai trades
    broker_there_ = true;
    QSignalSpy live(fallback_.get(), &MarketFallback::live_quote);
    find({kTcs});
    QTRY_VERIFY(DataHub::instance().has_subscribers(kFeed));
    feed(3500, now_.toMSecsSinceEpoch(), 3400);
    QCOMPARE(answers_.size(), 1);
    const QuoteData q = answers_[0].second;
    QCOMPARE(q.symbol, kTcs);
    QCOMPARE(q.source, QStringLiteral("Zerodha"));
    QCOMPARE(q.currency, QStringLiteral("INR"));
    QCOMPARE(q.change, 100.0);
    QCOMPARE(q.exchange_delay_min, 0);
    known_.insert(kTcs, q);

    // Ticks come faster than anybody can read.
    for (int i = 1; i <= 20; ++i)
        feed(3500 + i, now_.addSecs(i).toMSecsSinceEpoch(), 3400);
    now_ = now_.addSecs(20);
    QTRY_VERIFY(!live.isEmpty());
    QVERIFY2(live.size() <= 2, qPrintable(QString::number(live.size())));
    QCOMPARE(live.last().first().value<QuoteData>().price, 3520.0); // the last one is not dropped
    known_.insert(kTcs, live.last().first().value<QuoteData>());

    QCOMPARE(fallback_->fed_by_broker(), QStringList{kTcs});
    find({kTcs}); // asked again while it is fed: what it said last
    QTRY_COMPARE(answers_.size(), 2);
    QCOMPARE(answers_[1].second.price, 3520.0);

    fallback_->release(kTcs);
    QVERIFY(!DataHub::instance().has_subscribers(kFeed));
    const auto told = live.size();
    feed(3600, now_.addSecs(30).toMSecsSinceEpoch(), 3400);
    QTest::qWait(200);
    QCOMPARE(live.size(), told);
}

void TstMarketFallback::a_silent_broker_is_not_followed() {
    now_ = utc(21, 6, 0);
    broker_there_ = true;
    // What the hub still has from earlier is no sign of life.
    MarketFallback::Timing t;
    t.broker_ms = 200;
    t.replay_ms = 20;
    fallback_->set_timing(t);
    feed(3500, now_.toMSecsSinceEpoch(), 3400);
    QTest::qWait(60);
    find({kTcs});
    QTRY_COMPARE(answers_.size(), 1); // nobody else can quote an Indian share here
    QCOMPARE(answers_[0].second.price, 0.0);
    QVERIFY(fallback_->fed_by_broker().isEmpty());
    QVERIFY(!DataHub::instance().has_subscribers(kFeed));
}

void TstMarketFallback::a_broker_price_of_something_else_is_refused() {
    now_ = utc(21, 6, 0);
    broker_there_ = true;
    QuoteData have;
    have.symbol = kTcs;
    have.price = 3500;
    have.previous_close = 3400;
    have.currency = QStringLiteral("INR");
    have.market_time = now_.addSecs(-3600).toSecsSinceEpoch();
    known_.insert(kTcs, have);
    find({kTcs});
    QTRY_VERIFY(DataHub::instance().has_subscribers(kFeed));
    feed(12, now_.toMSecsSinceEpoch(), 11);
    QTRY_COMPARE(answers_.size(), 1);
    QCOMPARE(answers_[0].second.price, 0.0);
    QVERIFY(!DataHub::instance().has_subscribers(kFeed));
}

void TstMarketFallback::a_chart_comes_from_the_first_that_has_it() {
    setting_ = QStringLiteral("tiingo,twelve_data,-finnhub");
    keys_.insert(int(MarketSource::Tiingo), QStringLiteral("ti"));
    QVector<HistoryPoint> bars;
    QString from;
    int called = 0;
    fallback_->find_bars({kAapl, QStringLiteral("1mo"), QStringLiteral("1d")}, false,
                         [&](const QVector<HistoryPoint>& b, const QString& source) {
                             bars = b;
                             from = source;
                             ++called;
                         });
    request().done(json("[]")); // Tiingo has none
    const Request all = request();
    const Request splits = request();
    QVERIFY(all.url.contains(QLatin1String("adjust=all")) && splits.url.contains(QLatin1String("adjust=splits")));
    const QByteArray body = R"({"meta":{"currency":"USD"},"values":[{"datetime":"2026-12-18","close":"150"}]})";
    splits.done(json(body));
    QTest::qWait(50);
    QCOMPARE(called, 0); // one of two
    all.done(json(body));
    QTRY_COMPARE(called, 1);
    QCOMPARE(bars.size(), 1);
    QCOMPARE(from, QStringLiteral("Twelve Data"));

    // A history that does not fit the price on screen is of something else.
    QuoteData have;
    have.symbol = kAapl;
    have.price = 15;
    have.previous_close = 15;
    known_.insert(kAapl, have);
    fallback_->find_bars({kAapl, QStringLiteral("1mo"), QStringLiteral("1h")}, false,
                         [&](const QVector<HistoryPoint>& b, const QString&) {
                             bars = b;
                             ++called;
                         });
    request().done(json(R"({"meta":{"currency":"USD"},"values":[{"datetime":"2026-12-18 10:00:00","close":"150"}]})"));
    QTRY_COMPARE(called, 2);
    QVERIFY(bars.isEmpty());
}

void TstMarketFallback::small_charts_leave_the_allowance_alone() {
    setting_ = QStringLiteral("twelve_data,-finnhub,-tiingo,-massive");
    int none = 0;
    for (const char* s : {"A", "B", "C", "D", "E", "F", "G", "H"})
        fallback_->find_bars({QString::fromLatin1(s), QStringLiteral("5d"), QStringLiteral("1h")}, true,
                             [&](const QVector<HistoryPoint>& b, const QString&) { none += b.isEmpty() ? 1 : 0; });
    const int allowance = market_source_info(MarketSource::TwelveData).per_minute;
    QTRY_VERIFY(none > 0);
    QTest::qWait(50);
    QCOMPARE(none, 8 - (allowance - 4)); // four stay for prices
    requests_.clear();
    find({kAapl});
    QTRY_VERIFY(std::any_of(requests_.cbegin(), requests_.cend(),
                            [](const Request& r) { return r.url.contains(QLatin1String("/quote")); }));
}

QTEST_GUILESS_MAIN(TstMarketFallback)
#include "tst_market_fallback.moc"

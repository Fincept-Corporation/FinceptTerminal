// Prices from somebody else than Yahoo Finance: who is asked for what (MarketSources.h,
// ProviderQuotes), what the answers mean, and when one of them may stand in for Yahoo's
// (QuoteFallbackRules.h). The answers have the shape the providers document.

#include "services/markets/MarketSources.h"
#include "services/markets/ProviderQuotes.h"
#include "services/markets/QuoteFallbackRules.h"

#include <QTest>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>

using namespace fincept::services;
namespace pq = fincept::services::provider_quotes;
namespace rules = fincept::services::fallback_rules;
using pq::Outcome;

namespace {

constexpr MarketSource kFinnhub = MarketSource::Finnhub;
constexpr MarketSource kTwelve = MarketSource::TwelveData;
constexpr MarketSource kTiingo = MarketSource::Tiingo;
constexpr MarketSource kMassive = MarketSource::Massive;

QDateTime utc(int y, int m, int d, int h, int min) {
    return QDateTime(QDate(y, m, d), QTime(h, min), QTimeZone::UTC);
}
qint64 secs(int y, int m, int d, int h, int min) {
    return utc(y, m, d, h, min).toSecsSinceEpoch();
}

pq::Answer body(const char* json, int status = 200) {
    pq::Answer a;
    a.status = status;
    a.body = json;
    return a;
}
pq::Answer refusal(int status, const char* words = "") {
    pq::Answer a;
    a.status = status;
    a.error = QString::fromLatin1(words);
    return a;
}

pq::QuoteReply quote(MarketSource source, const pq::Answer& a, const QString& symbol = QStringLiteral("AAPL"),
                     bool last_close = false) {
    return pq::read_quote(source, a, symbol, pq::listing(source, symbol), last_close);
}

QuoteData known(double price, qint64 market_time, const char* currency = "USD") {
    QuoteData q;
    q.symbol = QStringLiteral("AAPL");
    q.price = price;
    q.previous_close = price;
    q.currency = QString::fromLatin1(currency);
    q.market_time = market_time;
    return q;
}

bool near_to(double a, double b) {
    return std::abs(a - b) < 1e-9 * std::max(1.0, std::abs(b));
}

} // namespace

class TstProviderQuotes : public QObject {
    Q_OBJECT

  private slots:
    // Sources
    void every_source_is_listed_once_in_the_users_order();
    void an_allowance_is_not_exceeded();
    void a_price_names_its_source();

    // Who is asked for what
    void a_listing_is_named_the_providers_way_or_not_at_all_data();
    void a_listing_is_named_the_providers_way_or_not_at_all();
    void the_key_is_in_the_header_and_never_in_the_address();

    // Quotes
    void finnhub();
    void twelve_data_quotes();
    void twelve_data_reports_errors_as_success();
    void tiingo();
    void massive_snapshot();
    void massive_last_close();
    void refusals_are_told_apart();

    // Histories
    void tiingo_days_are_adjusted_and_as_traded();
    void tiingo_days_make_weeks_and_months();
    void twelve_data_needs_both_series();
    void twelve_data_bars_within_a_day();
    void a_period_is_sessions_or_calendar();

    // May it stand in?
    void another_currency_is_refused();
    void a_split_is_refused_and_a_crash_is_not();
    void only_a_newer_price_is_taken();
    void what_yahoo_knew_is_kept();
    void an_old_close_is_marked();
    void a_time_outside_the_session_is_the_close();
    void a_closed_market_can_be_confirmed();
};

// ── Sources ──────────────────────────────────────────────────────────────────

void TstProviderQuotes::every_source_is_listed_once_in_the_users_order() {
    const auto usual = market_source_choices({});
    QCOMPARE(usual.size(), qsizetype(std::size(kMarketSources)));
    QCOMPARE(usual.first().id, MarketSource::Broker);
    for (const auto& c : usual)
        QVERIFY(c.on);

    const auto mine = market_source_choices(QStringLiteral(" Tiingo, -finnhub,tiingo, somebody ,broker"));
    QCOMPARE(mine.size(), usual.size());
    QCOMPARE(mine[0], (MarketSourceChoice{kTiingo, true}));
    QCOMPARE(mine[1], (MarketSourceChoice{kFinnhub, false}));
    QCOMPARE(mine[2], (MarketSourceChoice{MarketSource::Broker, true}));
    QCOMPARE(mine[3], (MarketSourceChoice{kTwelve, true})); // the others follow
    QCOMPARE(market_source_choices(market_source_setting(mine)), mine);
}

void TstProviderQuotes::an_allowance_is_not_exceeded() {
    RequestBudget minute(MarketSourceInfo{kTwelve, "", "", nullptr, 3, 0, 5, true});
    qint64 now = 1'000'000'000;
    QCOMPARE(minute.room(now, 10), 3);
    QVERIFY(minute.take(now));
    QVERIFY(minute.take(now + 10'000));
    QVERIFY(minute.take(now + 20'000));
    QVERIFY(!minute.take(now + 59'000));
    QCOMPARE(minute.blocked_until(now + 59'000), now + 60'000);
    QVERIFY(minute.take(now + 60'000)); // the first one is a minute old
    QVERIFY(!minute.take(now + 60'000));
    QVERIFY(minute.take(now + 70'000));
    QVERIFY(!minute.take(now + 1'000'000)); // five a day
    QVERIFY(minute.take(now + 86'400'000));

    RequestBudget none(MarketSourceInfo{kFinnhub, "", "", nullptr, 0, 0, 0, false});
    QCOMPARE(none.room(now, 1000), 1000);
    none.pause_until(now + 5'000);
    QCOMPARE(none.room(now, 1), 0);
    QVERIFY(none.take(now + 5'000));
}

void TstProviderQuotes::a_price_names_its_source() {
    QuoteData q;
    QCOMPARE(quote_source_text(q), QStringLiteral("Yahoo Finance"));
    q.exchange_delay_min = 15;
    QCOMPARE(quote_source_text(q), QStringLiteral("Yahoo Finance, delayed by 15 min"));
    q.source = QStringLiteral("Zerodha");
    q.exchange_delay_min = 0;
    QCOMPARE(quote_source_text(q), QStringLiteral("Zerodha, real time"));
}

// ── Who is asked for what ────────────────────────────────────────────────────

void TstProviderQuotes::a_listing_is_named_the_providers_way_or_not_at_all_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<QString>("finnhub");
    QTest::addColumn<QString>("twelve");
    QTest::addColumn<QString>("tiingo");
    QTest::addColumn<QString>("currency"); // at Twelve Data
    const auto row = [](const char* symbol, const char* finnhub, const char* twelve, const char* tiingo,
                        const char* currency) {
        QTest::newRow(symbol) << QString::fromLatin1(symbol) << QString::fromLatin1(finnhub)
                              << QString::fromLatin1(twelve) << QString::fromLatin1(tiingo)
                              << QString::fromLatin1(currency);
    };
    row("AAPL", "AAPL", "AAPL", "AAPL", "USD");
    row("BRK-B", "BRK.B", "BRK.B", "BRK-B", "USD");
    row("BAC-PL", "", "", "", ""); // a preferred share: everybody spells it differently
    row("XYZ-WT", "", "", "", "");
    row("TCS.NS", "", "", "", ""); // TCS is another company in New York
    row("VOD.L", "", "", "", "");
    row("^GSPC", "", "", "", "");
    row("ES=F", "", "", "", "");
    row("EURUSD=X", "", "EUR/USD", "", "USD");
    row("JPY=X", "", "USD/JPY", "", "JPY"); // yen per dollar
    row("BTC-USD", "", "BTC/USD", "", "USD");
    row("UNI7083-USD", "", "", "", "");
    row("PEPE-USD", "", "", "", ""); // could be any of several
    row("", "", "", "", "");
}

void TstProviderQuotes::a_listing_is_named_the_providers_way_or_not_at_all() {
    QFETCH(QString, symbol);
    QFETCH(QString, finnhub);
    QFETCH(QString, twelve);
    QFETCH(QString, tiingo);
    QFETCH(QString, currency);
    QCOMPARE(pq::listing(kFinnhub, symbol).symbol, finnhub);
    QCOMPARE(pq::listing(kMassive, symbol).symbol, finnhub);
    QCOMPARE(pq::listing(kTwelve, symbol).symbol, twelve);
    QCOMPARE(pq::listing(kTwelve, symbol).currency, currency);
    QCOMPARE(pq::listing(kTiingo, symbol).symbol, tiingo);
    QVERIFY(pq::listing(MarketSource::Broker, symbol).isEmpty());
}

void TstProviderQuotes::the_key_is_in_the_header_and_never_in_the_address() {
    const QString key = QStringLiteral(" s3cret ");
    QCOMPARE(pq::auth_header(kFinnhub, key).first, QByteArray("X-Finnhub-Token"));
    QCOMPARE(pq::auth_header(kFinnhub, key).second, QByteArray("s3cret"));
    QCOMPARE(pq::auth_header(kTwelve, key).second, QByteArray("apikey s3cret"));
    QCOMPARE(pq::auth_header(kTiingo, key).second, QByteArray("Token s3cret"));
    QCOMPARE(pq::auth_header(kMassive, key).second, QByteArray("Bearer s3cret"));
    // Two lines would be two headers.
    QVERIFY(pq::auth_header(kTiingo, QStringLiteral("a\r\nX-Other: b")).first.isEmpty());
    QVERIFY(pq::auth_header(kTiingo, QString()).first.isEmpty());

    const QDateTime now = utc(2026, 12, 21, 15, 0);
    for (const MarketSource s : {kFinnhub, kTwelve, kTiingo, kMassive}) {
        const auto l = pq::listing(s, QStringLiteral("BRK-B"));
        QStringList urls{pq::quote_url(s, l), pq::quote_url(s, l, true)};
        urls << pq::bars_urls(s, l, {QStringLiteral("BRK-B"), QStringLiteral("1y"), QStringLiteral("1d")}, now);
        for (const QString& u : urls) {
            const QUrl url(u);
            QCOMPARE(url.scheme(), QStringLiteral("https"));
            QVERIFY2(url.isValid() && u.contains(QLatin1String("BRK")), qPrintable(u));
            const QUrlQuery q(url);
            for (const char* name : {"apikey", "apiKey", "token"})
                QVERIFY(!q.hasQueryItem(QString::fromLatin1(name)));
        }
    }
    const QUrlQuery pair(QUrl(pq::quote_url(kTwelve, pq::listing(kTwelve, QStringLiteral("EURUSD=X")))));
    QCOMPARE(pair.queryItemValue(QStringLiteral("symbol"), QUrl::FullyDecoded), QStringLiteral("EUR/USD"));
    QVERIFY(!pair.hasQueryItem(QStringLiteral("country")));
}

// ── Quotes ───────────────────────────────────────────────────────────────────

void TstProviderQuotes::finnhub() {
    const auto r = quote(kFinnhub, body(R"({"c":261.74,"d":2.29,"dp":0.8826,"h":263.31,"l":260.68,"o":261.07,)"
                                        R"("pc":259.45,"t":1582641000})"));
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.quote.symbol, QStringLiteral("AAPL"));
    QCOMPARE(r.quote.price, 261.74);
    QCOMPARE(r.quote.previous_close, 259.45);
    QCOMPARE(r.quote.high, 263.31);
    QCOMPARE(r.quote.market_time, 1582641000);
    QCOMPARE(r.quote.currency, QStringLiteral("USD"));
    QCOMPARE(r.quote.source, QStringLiteral("Finnhub"));
    QCOMPARE(r.quote.exchange_delay_min, 0);
    QCOMPARE(r.quote.volume, 0.0); // it does not say
    QVERIFY(!r.end_of_day);
    // What it answers for a symbol it does not know.
    QCOMPARE(quote(kFinnhub, body(R"({"c":0,"d":null,"dp":null,"h":0,"l":0,"o":0,"pc":0,"t":0})")).outcome,
             Outcome::Nothing);
}

void TstProviderQuotes::twelve_data_quotes() {
    const char* const answer = R"({"symbol":"AAPL","name":"Apple Inc","exchange":"NASDAQ","mic_code":"XNAS",
        "currency":"USD","datetime":"2026-12-21","timestamp":1797863400,"last_quote_at":1797866400,
        "open":"148.44","high":"148.97","low":"147.22","close":"148.85","volume":"67903927",
        "previous_close":"149.10","change":"-0.25","percent_change":"-0.17","is_market_open":true,
        "fifty_two_week":{"low":"103.10","high":"157.26"}})";
    const auto r = quote(kTwelve, body(answer));
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.quote.price, 148.85);
    QCOMPARE(r.quote.previous_close, 149.10);
    QCOMPARE(r.quote.market_time, 1797866400); // of the price, not of the day's bar
    QCOMPARE(r.quote.name, QStringLiteral("Apple Inc"));
    QCOMPARE(r.quote.fifty_two_week_high, 157.26);

    // The same ticker somewhere else in the world.
    QCOMPARE(quote(kTwelve, body(R"({"symbol":"AAPL","currency":"GBp","close":"14885","last_quote_at":1797866400})"))
                 .outcome,
             Outcome::Nothing);
    // A pair names no currency.
    const auto pair = quote(kTwelve,
                            body(R"({"symbol":"USD/JPY","close":"156.2","previous_close":"155.9",)"
                                 R"("last_quote_at":1797866400})"),
                            QStringLiteral("JPY=X"));
    QCOMPARE(pair.outcome, Outcome::Found);
    QCOMPARE(pair.quote.currency, QStringLiteral("JPY"));
    // Without the time of the price it could be any price.
    QCOMPARE(
        quote(kTwelve, body(R"({"symbol":"AAPL","currency":"USD","close":"148.85","timestamp":1797863400})")).outcome,
        Outcome::Nothing);
}

void TstProviderQuotes::twelve_data_reports_errors_as_success() {
    const auto said = [](int code) {
        const QByteArray json = R"({"code":)" + QByteArray::number(code) + R"(,"message":"words","status":"error"})";
        return quote(kTwelve, body(json.constData()));
    };
    QCOMPARE(said(404).outcome, Outcome::Nothing);
    QCOMPARE(said(401).outcome, Outcome::KeyRefused);
    QCOMPARE(said(403).outcome, Outcome::NotInPlan);
    QCOMPARE(said(429).outcome, Outcome::Busy);
    QCOMPARE(said(500).outcome, Outcome::Failed);
    QCOMPARE(said(200).outcome, Outcome::Failed);
    QCOMPARE(said(429).problem, QStringLiteral("words"));
}

void TstProviderQuotes::tiingo() {
    const auto r = quote(kTiingo, body(R"([{"ticker":"AAPL","timestamp":"2026-12-21T20:59:59.123456789+00:00",)"
                                       R"("lastSaleTimestamp":null,"last":null,"tngoLast":165.25,"prevClose":154.68,)"
                                       R"("open":163.25,"high":166.15,"low":160.23,"mid":null,"volume":1234567}])"));
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.quote.price, 165.25);
    QCOMPARE(r.quote.previous_close, 154.68);
    QCOMPARE(r.quote.market_time, secs(2026, 12, 21, 20, 59) + 59);
    QCOMPARE(r.quote.volume, 0.0); // one exchange's is not the market's
    QCOMPARE(quote(kTiingo, body("[]")).outcome, Outcome::Nothing);
    QCOMPARE(quote(kTiingo, refusal(403, "Invalid token.")).outcome, Outcome::KeyRefused);
}

void TstProviderQuotes::massive_snapshot() {
    const auto r = quote(kMassive, body(R"({"status":"OK","ticker":{"ticker":"AAPL","todaysChange":0.98,
        "updated":1797866400000000000,"day":{"o":119.62,"h":120.53,"l":118.81,"c":120.4229,"v":28727868},
        "lastTrade":{"p":120.47,"s":236,"t":1797866399000000000},"min":{"c":120.4201,"t":1797866340000},
        "prevDay":{"c":119.49}}})"));
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.quote.price, 120.47);
    QCOMPARE(r.quote.market_time, 1797866399);
    QCOMPARE(r.quote.previous_close, 119.49);
    QCOMPARE(r.quote.volume, 28727868.0);
    QCOMPARE(r.quote.exchange_delay_min, -1); // the plan decides

    // A plan without trades has the last minute, a quarter of an hour late.
    const auto delayed = quote(kMassive, body(R"({"status":"DELAYED","ticker":{"updated":1797866400000000000,
        "day":{"c":120.4229},"min":{"c":120.4201,"t":1797865440000},"prevDay":{"c":119.49}}})"));
    QCOMPARE(delayed.quote.price, 120.4201);
    QCOMPARE(delayed.quote.market_time, 1797865440);
    QCOMPARE(delayed.quote.exchange_delay_min, 15);

    // Before the open the day is empty.
    QCOMPARE(quote(kMassive, body(R"({"status":"OK","ticker":{"updated":0,"day":{"c":0},"min":{"c":0,"t":0},)"
                                  R"("prevDay":{"c":119.49}}})"))
                 .outcome,
             Outcome::Nothing);
}

void TstProviderQuotes::massive_last_close() {
    // `t` as documented for a day: any time of it in New York.
    const QByteArray json = R"({"ticker":"AAPL","resultsCount":1,"adjusted":true,"status":"OK","results":[
        {"T":"AAPL","o":115.55,"h":117.59,"l":114.13,"c":115.97,"v":131704427,"t":)" +
                            QByteArray::number(secs(2026, 12, 18, 5, 0) * 1000) + "}]}";
    const auto r = quote(kMassive, body(json.constData()), QStringLiteral("AAPL"), true);
    QCOMPARE(r.outcome, Outcome::Found);
    QVERIFY(r.end_of_day);
    QCOMPARE(r.quote.price, 115.97);
    QCOMPARE(r.quote.market_time, secs(2026, 12, 18, 21, 0)); // the close, not midnight
    QVERIFY(std::isnan(r.quote.previous_close));
    QCOMPARE(quote(kMassive, body(R"({"resultsCount":0,"status":"OK"})"), QStringLiteral("AAPL"), true).outcome,
             Outcome::Nothing);
}

void TstProviderQuotes::refusals_are_told_apart() {
    QCOMPARE(quote(kFinnhub, refusal(401)).outcome, Outcome::KeyRefused);
    QCOMPARE(quote(kFinnhub, refusal(403)).outcome, Outcome::NotInPlan);
    QCOMPARE(quote(kFinnhub, refusal(404)).outcome, Outcome::Nothing);
    QCOMPARE(quote(kFinnhub, refusal(429)).outcome, Outcome::Busy);
    QCOMPARE(quote(kFinnhub, refusal(502)).outcome, Outcome::Failed);
    QCOMPARE(quote(kFinnhub, refusal(0, "no network")).outcome, Outcome::Failed);
    QCOMPARE(quote(kFinnhub, refusal(0, "no network")).problem, QStringLiteral("no network"));
    QCOMPARE(quote(kFinnhub, body("<html>Please log in to this network</html>")).outcome, Outcome::Failed);
}

// ── Histories ────────────────────────────────────────────────────────────────

void TstProviderQuotes::tiingo_days_are_adjusted_and_as_traded() {
    const pq::BarsQuery query{QStringLiteral("AAPL"), QStringLiteral("1mo"), QStringLiteral("1d")};
    const auto l = pq::listing(kTiingo, query.symbol);
    const QDateTime now = utc(2026, 12, 21, 15, 0);
    const QStringList urls = pq::bars_urls(kTiingo, l, query, now);
    QCOMPARE(urls, QStringList{QStringLiteral("https://api.tiingo.com/tiingo/daily/AAPL/prices?startDate=2026-11-21")});
    // 14 Dec: four new shares for one. 16 Dec: a dividend of 1, so everything before is worth 0.99 of it.
    const auto r = pq::read_bars(kTiingo, {body(R"([
        {"date":"2026-12-11T00:00:00.000Z","close":400,"adjClose":99,"adjOpen":98,"adjHigh":100,"adjLow":97,"adjVolume":4000,"divCash":0,"splitFactor":1},
        {"date":"2026-12-14T00:00:00.000Z","close":101,"adjClose":99.99,"adjOpen":99,"adjHigh":101,"adjLow":98,"adjVolume":900,"divCash":0,"splitFactor":4},
        {"date":"2026-12-15T00:00:00.000Z","close":100,"adjClose":99,"adjOpen":99,"adjHigh":100,"adjLow":98,"adjVolume":800,"divCash":0,"splitFactor":1},
        {"date":"2026-12-16T00:00:00.000Z","close":102,"adjClose":102,"adjOpen":100,"adjHigh":103,"adjLow":99,"adjVolume":700,"divCash":1,"splitFactor":1}
        ])")},
                                 l, query, now);
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.bars.size(), 4);
    QCOMPARE(r.bars[0].timestamp, secs(2026, 12, 11, 5, 0)); // midnight in New York, like Yahoo's
    QCOMPARE(r.bars[0].close, 99.0);
    QCOMPARE(r.bars[0].price_close, 100.0); // 400 before the split
    QCOMPARE(r.bars[0].as_traded().high, 100.0 / 99.0 * 100.0);
    QVERIFY(near_to(r.bars[1].price_close, 101.0));
    QCOMPARE(r.bars[2].price_close, 100.0);
    QCOMPARE(r.bars[3].price_close, 0.0); // the same: nothing was paid since
    QCOMPARE(r.bars[3].volume, qint64(700));
}

void TstProviderQuotes::tiingo_days_make_weeks_and_months() {
    const auto l = pq::listing(kTiingo, QStringLiteral("AAPL"));
    const auto days = body(R"([
        {"date":"2026-12-04T00:00:00.000Z","close":10,"adjClose":9,"adjOpen":8,"adjHigh":11,"adjLow":7,"adjVolume":1,"splitFactor":1},
        {"date":"2026-12-01T00:00:00.000Z","close":9,"adjClose":8,"adjOpen":7,"adjHigh":9,"adjLow":6,"adjVolume":2,"splitFactor":1},
        {"date":"2026-12-07T00:00:00.000Z","close":12,"adjClose":12,"adjOpen":10,"adjHigh":13,"adjLow":9,"adjVolume":4,"splitFactor":1}])");
    const QDateTime now = utc(2026, 12, 21, 15, 0);
    const auto weeks = pq::read_bars(kTiingo, {days}, l, {l.symbol, QStringLiteral("max"), QStringLiteral("1wk")}, now);
    QCOMPARE(weeks.bars.size(), 2);
    QCOMPARE(weeks.bars[0].timestamp, secs(2026, 11, 30, 5, 0)); // its Monday
    QCOMPARE(weeks.bars[0].open, 7.0);
    QCOMPARE(weeks.bars[0].high, 11.0);
    QCOMPARE(weeks.bars[0].low, 6.0);
    QCOMPARE(weeks.bars[0].close, 9.0);
    QCOMPARE(weeks.bars[0].price_close, 10.0);
    QCOMPARE(weeks.bars[0].volume, qint64(3));
    const auto months =
        pq::read_bars(kTiingo, {days}, l, {l.symbol, QStringLiteral("max"), QStringLiteral("1mo")}, now);
    QCOMPARE(months.bars.size(), 1);
    QCOMPARE(months.bars[0].close, 12.0);
    QVERIFY(pq::bars_urls(kTiingo, l, {l.symbol, QStringLiteral("1d"), QStringLiteral("5m")}, now).isEmpty());
    QVERIFY(pq::bars_urls(kTiingo, l, {l.symbol, QStringLiteral("max"), QStringLiteral("1d")}, now)
                .first()
                .endsWith(QLatin1String("1970-01-01")));
}

void TstProviderQuotes::twelve_data_needs_both_series() {
    const pq::BarsQuery query{QStringLiteral("AAPL"), QStringLiteral("1mo"), QStringLiteral("1d")};
    const auto l = pq::listing(kTwelve, query.symbol);
    const QDateTime now = utc(2026, 12, 21, 15, 0);
    const QStringList urls = pq::bars_urls(kTwelve, l, query, now);
    QCOMPARE(urls.size(), 2);
    QCOMPARE(QUrlQuery(QUrl(urls[0])).queryItemValue(QStringLiteral("adjust")), QStringLiteral("all"));
    QCOMPARE(QUrlQuery(QUrl(urls[1])).queryItemValue(QStringLiteral("adjust")), QStringLiteral("splits"));

    const auto all =
        body(R"({"meta":{"symbol":"AAPL","currency":"USD","exchange_timezone":"America/New_York"},"values":[
        {"datetime":"2026-12-16","open":"100","high":"103","low":"99","close":"102","volume":"700"},
        {"datetime":"2026-12-15","open":"99","high":"100","low":"98","close":"99","volume":"800"},
        {"datetime":"2026-10-01","open":"1","high":"1","low":"1","close":"1","volume":"1"}],"status":"ok"})");
    const auto splits =
        body(R"({"meta":{"symbol":"AAPL","currency":"USD","exchange_timezone":"America/New_York"},"values":[
        {"datetime":"2026-12-16","close":"102"},{"datetime":"2026-12-15","close":"100"}],"status":"ok"})");
    const auto r = pq::read_bars(kTwelve, {all, splits}, l, query, now);
    QCOMPARE(r.outcome, Outcome::Found);
    QCOMPARE(r.bars.size(), 2); // oldest first, and not from before the period
    QCOMPARE(r.bars[0].timestamp, secs(2026, 12, 15, 5, 0));
    QCOMPARE(r.bars[0].close, 99.0);
    QCOMPARE(r.bars[0].price_close, 100.0);
    QCOMPARE(r.bars[1].price_close, 0.0);

    // One of the two alone would not say which prices these are.
    QCOMPARE(pq::read_bars(kTwelve, {all, refusal(429)}, l, query, now).outcome, Outcome::Busy);
    QVERIFY(pq::read_bars(kTwelve, {all, refusal(429)}, l, query, now).bars.isEmpty());
    const auto pence =
        body(R"({"meta":{"symbol":"AAPL","currency":"GBp"},"values":[{"datetime":"2026-12-16","close":"5"}]})");
    QCOMPARE(pq::read_bars(kTwelve, {pence, pence}, l, query, now).outcome, Outcome::Nothing);
}

void TstProviderQuotes::twelve_data_bars_within_a_day() {
    const pq::BarsQuery query{QStringLiteral("AAPL"), QStringLiteral("1d"), QStringLiteral("5m")};
    const auto l = pq::listing(kTwelve, query.symbol);
    const QDateTime sunday = utc(2026, 12, 20, 12, 0);
    const QStringList urls = pq::bars_urls(kTwelve, l, query, sunday);
    QCOMPARE(urls.size(), 1);
    const QUrlQuery q{QUrl(urls.first())};
    QCOMPARE(q.queryItemValue(QStringLiteral("start_date")), QStringLiteral("2026-12-18")); // Friday
    QCOMPARE(q.queryItemValue(QStringLiteral("interval")), QStringLiteral("5min"));
    const auto r =
        pq::read_bars(kTwelve, {body(R"({"meta":{"currency":"USD","exchange_timezone":"America/New_York"},"values":[
            {"datetime":"2026-12-18 15:55:00","open":"1","high":"2","low":"1","close":"2","volume":"5"},
            {"datetime":"2026-12-18 09:30:00","open":"1","high":"1","low":"1","close":"1","volume":"5"}]})")},
                      l, query, sunday);
    QCOMPARE(r.bars.size(), 2);
    QCOMPARE(r.bars[0].timestamp, secs(2026, 12, 18, 14, 30));
    QCOMPARE(r.bars[1].timestamp, secs(2026, 12, 18, 20, 55));
}

void TstProviderQuotes::a_period_is_sessions_or_calendar() {
    const auto l = pq::listing(kTwelve, QStringLiteral("AAPL"));
    const auto from = [&l](const char* period, const QDateTime& now) {
        const QStringList urls =
            pq::bars_urls(kTwelve, l, {QStringLiteral("AAPL"), QString::fromLatin1(period), QStringLiteral("1h")}, now);
        return urls.isEmpty() ? QStringLiteral("none")
                              : QUrlQuery(QUrl(urls.first())).queryItemValue(QStringLiteral("start_date"));
    };
    const QDateTime monday = utc(2026, 12, 21, 15, 0); // after the open
    const QDateTime early = utc(2026, 12, 21, 13, 0);  // before it
    QCOMPARE(from("1d", monday), QStringLiteral("2026-12-21"));
    QCOMPARE(from("1d", early), QStringLiteral("2026-12-18"));
    QCOMPARE(from("5d", monday), QStringLiteral("2026-12-15"));
    QCOMPARE(from("1y", monday), QStringLiteral("2025-12-21"));
    QCOMPARE(from("ytd", monday), QStringLiteral("2026-01-01"));
    QCOMPARE(from("max", monday), QString());
    QCOMPARE(from("soon", monday), QStringLiteral("none"));
}

// ── May it stand in? ─────────────────────────────────────────────────────────

void TstProviderQuotes::another_currency_is_refused() {
    QCOMPARE(rules::judge(known(100, 1000, "GBp"), known(1.01, 2000, "GBP")), rules::Verdict::OtherCurrency);
    QCOMPARE(rules::judge(known(100, 1000), known(101, 2000)), rules::Verdict::Take);
    QCOMPARE(rules::judge(known(100, 1000, ""), known(101, 2000)), rules::Verdict::Take);
    QCOMPARE(rules::judge({}, known(101, 2000)), rules::Verdict::Take); // nothing is known yet
    QCOMPARE(rules::judge(known(100, 1000), known(0, 2000)), rules::Verdict::NoPrice);
    QCOMPARE(rules::judge(known(100, 1000), known(std::nan(""), 2000)), rules::Verdict::NoPrice);
}

void TstProviderQuotes::a_split_is_refused_and_a_crash_is_not() {
    QuoteData offer = known(10.1, 2000);
    offer.previous_close = 10.0; // ten for one since the price that is known
    QCOMPARE(rules::judge(known(100, 1000), offer), rules::Verdict::OtherInstrument);
    offer.previous_close = 98.0; // fell by 90 % today
    QCOMPARE(rules::judge(known(100, 1000), offer), rules::Verdict::Take);
    offer = known(1000, 2000);
    offer.previous_close = kMarketDataAbsent;
    QCOMPARE(rules::judge(known(100, 1000), offer), rules::Verdict::OtherInstrument);
}

void TstProviderQuotes::only_a_newer_price_is_taken() {
    QCOMPARE(rules::judge(known(100, 2000), known(101, 1999)), rules::Verdict::NotNewer);
    QCOMPARE(rules::judge(known(100, 2000), known(101, 2000)), rules::Verdict::NotNewer);
    QCOMPARE(rules::judge(known(100, 0), known(101, 2000)), rules::Verdict::Take);
}

void TstProviderQuotes::what_yahoo_knew_is_kept() {
    QuoteData have = known(100, secs(2026, 12, 21, 15, 0));
    have.name = QStringLiteral("Apple Inc.");
    have.exchange = QStringLiteral("NMS");
    have.price_digits = 2;
    have.average_volume = 5e7;
    have.fifty_two_week_high = 120;
    have.fifty_two_week_low = 80;
    have.market_date = QStringLiteral("2026-12-21");
    have.previous_close = 98;
    have.volume = 123;
    have.stale = true;
    QuoteData offer = known(121, secs(2026, 12, 21, 16, 0));
    offer.previous_close = kMarketDataAbsent;
    offer.high = 122;
    offer.low = 97;
    offer.source = QStringLiteral("Finnhub");
    const QDateTime now = utc(2026, 12, 21, 16, 1);
    const QuoteData q = rules::completed(have, offer, now);
    QCOMPARE(q.name, QStringLiteral("Apple Inc."));
    QCOMPARE(q.exchange, QStringLiteral("NMS"));
    QCOMPARE(q.price_digits, 2);
    QCOMPARE(q.previous_close, 98.0); // of the same session
    QCOMPARE(q.change, 23.0);
    QCOMPARE(q.fifty_two_week_high, 122.0);
    QCOMPARE(q.fifty_two_week_low, 80.0);
    QCOMPARE(q.volume, 0.0); // not the earlier one, as if it were now's
    QCOMPARE(q.market_state, QStringLiteral("REGULAR"));
    QCOMPARE(q.market_date, QStringLiteral("2026-12-21"));
    QCOMPARE(q.fetched_at, now.toSecsSinceEpoch());
    QVERIFY(!q.stale);

    // Another day's close would give a false change.
    have.market_date = QStringLiteral("2026-12-18");
    const QuoteData other = rules::completed(have, offer, now);
    QVERIFY(std::isnan(other.change) && std::isnan(other.change_pct));
}

void TstProviderQuotes::an_old_close_is_marked() {
    const QuoteData friday = known(100, secs(2026, 12, 18, 21, 0));
    QVERIFY(!rules::completed({}, friday, utc(2026, 12, 20, 12, 0), true).stale); // on Sunday it is the price
    QVERIFY(!rules::completed({}, friday, utc(2026, 12, 21, 14, 0), true).stale); // and before the open
    QVERIFY(rules::completed({}, friday, utc(2026, 12, 21, 14, 31), true).stale);
    // A share that has not traded today yet still costs what it cost last.
    QVERIFY(!rules::completed({}, friday, utc(2026, 12, 21, 14, 31), false).stale);
    QCOMPARE(rules::completed({}, friday, utc(2026, 12, 21, 14, 31), true).market_date, QStringLiteral("2026-12-18"));
}

void TstProviderQuotes::a_time_outside_the_session_is_the_close() {
    const auto* nse = fincept::core::market::venue_by_code(QStringLiteral("NSE"));
    QVERIFY(nse);
    const qint64 friday_close = secs(2026, 12, 18, 10, 0);
    QCOMPARE(rules::trade_time(*nse, secs(2026, 12, 18, 6, 0)), secs(2026, 12, 18, 6, 0));
    QCOMPARE(rules::trade_time(*nse, secs(2026, 12, 20, 6, 0)), friday_close);  // Sunday
    QCOMPARE(rules::trade_time(*nse, secs(2026, 12, 21, 3, 40)), friday_close); // before Monday's open
}

void TstProviderQuotes::a_closed_market_can_be_confirmed() {
    const QuoteData have = known(100, secs(2026, 12, 18, 21, 0));
    const QuoteData same = known(100, secs(2026, 12, 18, 20, 59));
    QVERIFY(rules::confirms(have, same, utc(2026, 12, 20, 12, 0)));
    QVERIFY(!rules::confirms(have, same, utc(2026, 12, 21, 15, 0))); // it trades
    QVERIFY(!rules::confirms(have, known(100, secs(2026, 12, 17, 21, 0)), utc(2026, 12, 20, 12, 0)));
    // On Monday evening Friday's price is old, whatever the other source has.
    QVERIFY(!rules::confirms(have, same, utc(2026, 12, 21, 23, 0)));
}

QTEST_APPLESS_MAIN(TstProviderQuotes)
#include "tst_provider_quotes.moc"

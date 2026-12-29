// Unit tests for src/services/portfolio/PortfolioBrokerQuotes.h: which holding a broker's quote
// belongs to, in the forms the adapters answer with.

#include "services/portfolio/PortfolioBrokerQuotes.h"

#include <QtTest>

#include <cmath>

using namespace fincept::portfolio;

namespace {

PortfolioAsset tbq_asset(const char* symbol, const char* ticker, const char* exchange) {
    PortfolioAsset a;
    a.symbol = QString::fromLatin1(symbol);
    a.broker_symbol = QString::fromLatin1(ticker);
    a.exchange = QString::fromLatin1(exchange);
    return a;
}

QString tbq_match(const QVector<PortfolioAsset>& held, const char* symbol, const char* exchange = "") {
    return quoted_holdings(held, QString::fromLatin1(symbol), QString::fromLatin1(exchange)).join(QLatin1Char(','));
}

} // namespace

class TstPortfolioBrokerQuotes : public QObject {
    Q_OBJECT

  private slots:
    void every_answer_form_finds_the_holding();
    void two_listings_of_one_company();
    void tickers_that_only_look_like_a_series();
    void what_is_not_held();
    void change_of_the_day();
    void listing_to_stream();
    void live_change_of_the_day();
};

void TstPortfolioBrokerQuotes::every_answer_form_finds_the_holding() {
    const QVector<PortfolioAsset> held = {tbq_asset("RELIANCE.NS", "RELIANCE-EQ", "NSE"),
                                          tbq_asset("TCS.BO", "TCS", "BSE"), tbq_asset("AAPL", "AAPL", "US")};
    for (const char* form :
         {"NSE:RELIANCE-EQ", "NSE:RELIANCE", "NSE:RELIANCE-EQ:2885", "RELIANCE-EQ", "RELIANCE", " reliance "})
        QCOMPARE(tbq_match(held, form), QStringLiteral("RELIANCE.NS"));
    QCOMPARE(tbq_match(held, "RELIANCE", "NSE"), QStringLiteral("RELIANCE.NS"));
    QCOMPARE(tbq_match(held, "RELIANCE", "NSE_EQ"), QStringLiteral("RELIANCE.NS"));
    QCOMPARE(tbq_match(held, "TCS"), QStringLiteral("TCS.BO"));
    QCOMPARE(tbq_match(held, "AAPL"), QStringLiteral("AAPL"));
}

void TstPortfolioBrokerQuotes::two_listings_of_one_company() {
    const QVector<PortfolioAsset> held = {tbq_asset("RELIANCE.NS", "RELIANCE-EQ", "NSE"),
                                          tbq_asset("RELIANCE.BO", "RELIANCE", "BSE")};
    // The bare name may be either's: some adapters cut the series off.
    QCOMPARE(tbq_match(held, "RELIANCE"), QString());
    QCOMPARE(tbq_match(held, "RELIANCE-EQ"), QStringLiteral("RELIANCE.NS"));
    QCOMPARE(tbq_match(held, "BSE:RELIANCE"), QStringLiteral("RELIANCE.BO"));
    QCOMPARE(tbq_match(held, "NSE:RELIANCE"), QStringLiteral("RELIANCE.NS"));
    QCOMPARE(tbq_match(held, "RELIANCE", "BSE"), QStringLiteral("RELIANCE.BO"));
    // The same ticker on both, told apart by the exchange only.
    const QVector<PortfolioAsset> same = {tbq_asset("INFY.NS", "INFY", "NSE"), tbq_asset("INFY.BO", "INFY", "BSE")};
    QCOMPARE(tbq_match(same, "INFY"), QString());
    QCOMPARE(tbq_match(same, "INFY", "NSE"), QStringLiteral("INFY.NS"));
}

void TstPortfolioBrokerQuotes::tickers_that_only_look_like_a_series() {
    QCOMPARE(tbq_match({tbq_asset("BAJAJ-AUTO.NS", "BAJAJ-AUTO-EQ", "NSE")}, "BAJAJ-AUTO"),
             QStringLiteral("BAJAJ-AUTO.NS"));
    QCOMPARE(tbq_match({tbq_asset("BAJAJ-AUTO.BO", "BAJAJ-AUTO", "BSE")}, "BAJAJ"), QString());
    QCOMPARE(tbq_match({tbq_asset("BRK-B", "BRK-B", "US")}, "BRK-B"), QStringLiteral("BRK-B"));
    QCOMPARE(tbq_match({tbq_asset("BRK-B", "BRK-B", "US")}, "BRK"), QString());
    // A preferred share beside the common one.
    const QVector<PortfolioAsset> bank = {tbq_asset("BAC", "BAC", "US"), tbq_asset("BAC-PL", "BAC-PL", "US")};
    QCOMPARE(tbq_match(bank, "BAC-PL"), QStringLiteral("BAC-PL"));
    QCOMPARE(tbq_match(bank, "BAC"), QString());
    QCOMPARE(tbq_match(bank, "US:BAC"), QStringLiteral("BAC"));
}

void TstPortfolioBrokerQuotes::what_is_not_held() {
    const QVector<PortfolioAsset> held = {tbq_asset("RELIANCE.NS", "RELIANCE-EQ", "NSE"), tbq_asset("GOLD", "", "")};
    QCOMPARE(tbq_match(held, "BSE:RELIANCE"), QString()); // the other listing has another price
    QCOMPARE(tbq_match(held, "RELIANCE", "BSE"), QString());
    QCOMPARE(tbq_match(held, "GOLD"), QString()); // no broker listing is stored for it
    QCOMPARE(tbq_match(held, ""), QString());
    QCOMPARE(tbq_match(held, "NSE:"), QString());
}

void TstPortfolioBrokerQuotes::change_of_the_day() {
    fincept::trading::BrokerQuote q;
    q.ltp = 102;
    q.change = 3;
    q.change_pct = 3.03;
    QCOMPARE(broker_quote_data(q, QStringLiteral("X")).change, 3.0);
    q.change = q.change_pct = 0;
    QVERIFY(std::isnan(broker_quote_data(q, QStringLiteral("X")).change)); // nothing to measure it from
    q.close = 100;
    QCOMPARE(broker_quote_data(q, QStringLiteral("X")).change, 2.0);
    QCOMPARE(broker_quote_data(q, QStringLiteral("X")).change_pct, 2.0);
    q.close = 102;
    QCOMPARE(broker_quote_data(q, QStringLiteral("X")).change, 0.0);
}

void TstPortfolioBrokerQuotes::listing_to_stream() {
    QCOMPARE(broker_listing(QStringLiteral("RELIANCE.NS")), QStringLiteral("NSE:RELIANCE"));
    QCOMPARE(broker_listing(QStringLiteral("RELIANCE.BO")), QStringLiteral("BSE:RELIANCE"));
    QCOMPARE(broker_listing(QStringLiteral("M&M.ns")), QStringLiteral("NSE:M&M"));
    QCOMPARE(broker_listing(QStringLiteral("AAPL")), QString());
    QCOMPARE(broker_listing(QStringLiteral("VOD.L")), QString());
    QCOMPARE(broker_listing(QStringLiteral(".NS")), QString());
}

void TstPortfolioBrokerQuotes::live_change_of_the_day() {
    fincept::trading::BrokerQuote q;
    q.ltp = 102;
    q.close = 100;
    q.change = 2;
    q.change_pct = 2;
    // 28 Dec 2026, 09:20 in India is still the 27th's evening in New York and 03:50 UTC.
    q.timestamp = QDateTime(QDate(2026, 12, 28), QTime(3, 50), QTimeZone::utc()).toMSecsSinceEpoch();
    QCOMPARE(live_change_pct(q, 50, QStringLiteral("2026-12-28")), 2.0); // the broker's own close counts
    q.close = q.change = q.change_pct = 0;
    QCOMPARE(live_change_pct(q, 100, QStringLiteral("2026-12-28")), 2.0);
    QVERIFY(std::isnan(live_change_pct(q, 100, QStringLiteral("2026-12-24")))); // Thursday's quote, Monday's price
    QVERIFY(std::isnan(live_change_pct(q, 100, QString())));
    QVERIFY(std::isnan(live_change_pct(q, kAbsent, QStringLiteral("2026-12-28"))));
    q.timestamp = QDateTime(QDate(2026, 12, 27), QTime(19, 0), QTimeZone::utc()).toMSecsSinceEpoch(); // 00:30 there
    QCOMPARE(live_change_pct(q, 100, QStringLiteral("2026-12-28")), 2.0);
    q.timestamp = 0;
    QVERIFY(std::isnan(live_change_pct(q, 100, QStringLiteral("2026-12-28"))));
}

QTEST_GUILESS_MAIN(TstPortfolioBrokerQuotes)
#include "tst_portfolio_broker_quotes.moc"

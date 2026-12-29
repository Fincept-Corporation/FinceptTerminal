// Which listing a symbol means: its Yahoo ticker, the exchange whose hours it keeps, and what a broker
// is asked for (algo_engine/AlgoMarket). A wrong answer is another company's prices: HAL is
// Halliburton in New York and Hindustan Aeronautics in Mumbai, GOLD on MCX is a metal.

#include "algo_engine/AlgoMarket.h"

#include <QTest>

using namespace fincept::algo;

namespace {

const QStringList kIndianBroker{"NSE", "BSE", "NFO", "BFO", "MCX", "CDS"};
const QStringList kUsBroker{"NYSE", "NASDAQ", "AMEX", "ARCA", "BATS", "CRYPTO"};
const QStringList kSaxo{"NASDAQ", "NYSE", "ARCA", "AMEX", "LSE", "XETRA", "EURONEXT"};

} // namespace

class TstAlgoSymbols : public QObject {
    Q_OBJECT
  private slots:
    void yahoo_ticker_data();
    void yahoo_ticker();
    void broker_listing_data();
    void broker_listing();
    void the_symbols_own_exchange_decides_the_hours();
};

void TstAlgoSymbols::yahoo_ticker_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<QString>("exchange");
    QTest::addColumn<QString>("ticker");

    QTest::newRow("bare is a US listing") << "HAL" << "" << "HAL";
    QTest::newRow("ending of the exchange") << "HAL" << "NSE" << "HAL.NS";
    QTest::newRow("BSE") << "reliance" << "bse" << "RELIANCE.BO";
    QTest::newRow("its own ending wins") << "RELIANCE.NS" << "BSE" << "RELIANCE.NS";
    QTest::newRow("its own exchange wins") << "BSE:TCS" << "NSE" << "TCS.BO";
    QTest::newRow("series") << "NSE:RELIANCE-EQ" << "" << "RELIANCE.NS";
    QTest::newRow("a broker's number") << "NASDAQ:AAPL:265598" << "" << "AAPL";
    QTest::newRow("hyphen in the name") << "BAJAJ-AUTO" << "NSE" << "BAJAJ-AUTO.NS";
    QTest::newRow("index") << "NIFTY" << "NSE" << "^NSEI";
    QTest::newRow("Yahoo's index") << "^NSEI" << "NSE" << "^NSEI";
    QTest::newRow("share class") << "BRK.B" << "NYSE" << "BRK-B";
    QTest::newRow("Hong Kong digits") << "700" << "HKEX" << "0700.HK";
    QTest::newRow("currency pair") << "EURUSD" << "FOREX" << "EURUSD=X";
    QTest::newRow("coin") << "BTC/USD" << "CRYPTO" << "BTC-USD";
    // No prices there: the bare names are Gold.com in New York, or nobody.
    QTest::newRow("commodity on MCX") << "GOLD" << "MCX" << "";
    QTest::newRow("commodity on NCDEX") << "CASTOR" << "NCDEX" << "";
    QTest::newRow("option contract") << "NIFTY28DEC2625000CE" << "NFO" << "";
    QTest::newRow("contract with the cash exchange") << "NIFTY28DEC2625000CE" << "NSE" << "";
    QTest::newRow("spot gold is not the future") << "XAUUSD" << "FOREX" << "";
    QTest::newRow("unknown exchange") << "ABC" << "NOWHERE" << "";
}

void TstAlgoSymbols::yahoo_ticker() {
    QFETCH(QString, symbol);
    QFETCH(QString, exchange);
    QTEST(yahoo_symbol_for(symbol, exchange), "ticker");
}

void TstAlgoSymbols::broker_listing_data() {
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<QString>("exchange");
    QTest::addColumn<QStringList>("traded");
    QTest::addColumn<QString>("asked"); // empty = not listed at this broker

    QTest::newRow("NSE by Yahoo name") << "HAL.NS" << "" << kIndianBroker << "NSE:HAL";
    QTest::newRow("BSE by Yahoo name") << "HAL.BO" << "" << kIndianBroker << "BSE:HAL";
    QTest::newRow("bare is a US share") << "HAL" << "" << kIndianBroker << "";
    QTest::newRow("bare with its exchange") << "HAL" << "NSE" << kIndianBroker << "NSE:HAL";
    QTest::newRow("its own exchange wins") << "BSE:TCS" << "NSE" << kIndianBroker << "BSE:TCS";
    QTest::newRow("series kept") << "NSE:RELIANCE-EQ" << "" << kIndianBroker << "NSE:RELIANCE-EQ";
    QTest::newRow("a broker's number") << "NSE:RELIANCE:2885" << "" << kIndianBroker << "NSE:RELIANCE";
    QTest::newRow("the ending is a cash listing") << "RELIANCE.NS" << "NFO" << kIndianBroker << "NSE:RELIANCE";
    QTest::newRow("option contract") << "NIFTY28DEC2625000CE" << "NFO" << kIndianBroker << "NFO:NIFTY28DEC2625000CE";
    QTest::newRow("commodity") << "GOLD" << "MCX" << kIndianBroker << "MCX:GOLD";
    QTest::newRow("segment the broker lacks") << "GOLD" << "MCX" << QStringList{"NSE", "BSE"} << "";
    QTest::newRow("exchange nobody models") << "CASTOR" << "NCDEX" << QStringList{"NSE", "NCDEX"} << "NCDEX:CASTOR";
    QTest::newRow("London at an Indian broker") << "VOD.L" << "NSE" << kIndianBroker << "";

    QTest::newRow("US share") << "AAPL" << "" << kUsBroker << "AAPL";
    QTest::newRow("US share, any US exchange") << "AAPL" << "NYSE" << kUsBroker << "AAPL";
    QTest::newRow("share class") << "BRK.B" << "" << kUsBroker << "BRK.B";
    QTest::newRow("not New York's VOD") << "VOD.L" << "NYSE" << kUsBroker << "";
    QTest::newRow("Indian share at a US broker") << "HAL.NS" << "" << kUsBroker << "";
    QTest::newRow("coin") << "BTC-USD" << "NYSE" << kUsBroker << "CRYPTO:BTC-USD";
    QTest::newRow("coin without a crypto desk") << "BTC-USD" << "NYSE" << QStringList{"NYSE", "NASDAQ"} << "";

    QTest::newRow("London") << "VOD.L" << "" << kSaxo << "LSE:VOD";
    QTest::newRow("Euronext Paris") << "MC.PA" << "" << kSaxo << "PARIS:MC";
    QTest::newRow("Tokyo at Saxo's list") << "7203.T" << "" << kSaxo << "";
    QTest::newRow("currency pair") << "EURUSD" << "FOREX" << QStringList{"FOREX"} << "FOREX:EURUSD";

    QTest::newRow("Yahoo's index") << "^NSEI" << "NSE" << kIndianBroker << "";
    QTest::newRow("Yahoo's currency pair") << "EURUSD=X" << "FOREX" << QStringList{"FOREX"} << "";
    QTest::newRow("empty") << "" << "NSE" << kIndianBroker << "";
    QTest::newRow("no broker") << "AAPL" << "NASDAQ" << QStringList{} << "";
}

void TstAlgoSymbols::broker_listing() {
    QFETCH(QString, symbol);
    QFETCH(QString, exchange);
    QFETCH(QStringList, traded);
    QFETCH(QString, asked);
    const auto listing = broker_symbol_for(symbol, exchange, traded);
    QCOMPARE(listing.has_value(), !asked.isEmpty());
    if (listing)
        QCOMPARE(listing->asked(), asked);
}

void TstAlgoSymbols::the_symbols_own_exchange_decides_the_hours() {
    QCOMPARE(venue_id_of(algo_venue("BSE:TCS", "NSE")), QStringLiteral("BSE"));
    QCOMPARE(venue_id_of(algo_venue("TCS.NS", "BSE")), QStringLiteral("NSE"));
    QCOMPARE(venue_id_of(algo_venue("NIFTY", "NFO")), QStringLiteral("NFO")); // it closes later than the shares
    QCOMPARE(venue_id_of(algo_venue("AAPL")), QStringLiteral("NYSE"));
    QCOMPARE(venue_id_of(algo_venue("", "XETRA")), QStringLiteral("XETRA"));
    QVERIFY(!algo_venue("CASTOR", "NCDEX"));
    // A perpetual's name has a colon of its own.
    QCOMPARE(venue_id_of(algo_venue("BTC/USDC:USDC", "CRYPTO")), QStringLiteral("CRYPTO"));
}

QTEST_APPLESS_MAIN(TstAlgoSymbols)
#include "tst_algo_symbols.moc"

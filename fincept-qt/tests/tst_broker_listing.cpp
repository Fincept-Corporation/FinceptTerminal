// Which listing a symbol string means (InstrumentResolve.h), whether a stored instrument list is
// still today's (InstrumentListAge.h), and the time a quote carries (QuoteTime.h).

#include "trading/QuoteTime.h"
#include "trading/instruments/InstrumentListAge.h"
#include "trading/instruments/InstrumentResolve.h"

#include <QTest>

#include <vector>

using namespace fincept::trading;

namespace {

Instrument listing(const char* symbol, const char* exchange, const char* brsymbol, const char* brexchange) {
    Instrument i;
    i.symbol = QString::fromLatin1(symbol);
    i.exchange = QString::fromLatin1(exchange);
    i.brsymbol = QString::fromLatin1(brsymbol);
    i.brexchange = QString::fromLatin1(brexchange);
    return i;
}

QDateTime utc(int day, int hour, int minute = 0) { // 28 December 2026 is a Monday
    return QDateTime(QDate(2026, 12, day), QTime(hour, minute), QTimeZone::UTC);
}

} // namespace

class TestBrokerListing : public QObject {
    Q_OBJECT

    std::vector<Instrument> rows_;
    InstrumentsByName by_symbol_, by_brsymbol_;

    // "EXCHANGE:SYMBOL" of what `text` means, or "-".
    QString meant(const char* text, const char* hint = "") const {
        const Instrument* i = resolve_listing(by_symbol_, by_brsymbol_,
                                              parse_instrument_query(QString::fromLatin1(text), QString::fromLatin1(hint)));
        return i ? i->canonical_topic_id() : QStringLiteral("-");
    }

  private slots:
    void initTestCase() {
        rows_ = {listing("RELIANCE", "NSE", "RELIANCE-EQ", "NSE"),
                 listing("RELIANCE", "BSE", "RELIANCE", "BSE"),
                 listing("AANCHALISP", "BSE", "AANCHALISP", "BSE"),
                 listing("NIFTY", "NSE_INDEX", "NIFTY 50", "NSE"),
                 listing("NIFTY29DEC2625000CE", "NFO", "NIFTY26DEC25000CE", "nse_fo"),
                 listing("GOLD05FEB27FUT", "MCX", "GOLD27FEBFUT", "MCX"),
                 listing("GOLD05FEB27FUT", "NCO", "GOLD27FEBFUT", "NCO")};
        for (const Instrument& i : rows_) {
            by_symbol_.insert({i.symbol, i.exchange}, &i);
            by_brsymbol_.insert({i.brsymbol.toUpper(), i.brexchange.toUpper()}, &i);
        }
        by_brsymbol_.insert({QStringLiteral("NIFTY"), QStringLiteral("NFO")}, nullptr); // shared by many contracts
    }

    void every_spelling_finds_its_listing() {
        QCOMPARE(meant("RELIANCE"), QStringLiteral("NSE:RELIANCE")); // NSE before BSE
        QCOMPARE(meant("reliance", "bse"), QStringLiteral("BSE:RELIANCE"));
        QCOMPARE(meant("BSE:RELIANCE", "NSE"), QStringLiteral("BSE:RELIANCE")); // the string wins over the hint
        QCOMPARE(meant("RELIANCE-EQ"), QStringLiteral("NSE:RELIANCE"));
        QCOMPARE(meant("NSE:RELIANCE:2885"), QStringLiteral("NSE:RELIANCE"));
        QCOMPARE(meant("AANCHALISP"), QStringLiteral("BSE:AANCHALISP"));
        for (const char* text : {"NIFTY29DEC2625000CE", "NIFTY26DEC25000CE", "NFO:NIFTY26DEC25000CE",
                                 "NSE:NIFTY26DEC25000CE", "NSE_FO:NIFTY26DEC25000CE", "nse_fo:nifty29dec2625000ce"})
            QCOMPARE(meant(text), QStringLiteral("NFO:NIFTY29DEC2625000CE"));
        QCOMPARE(meant("NSE_INDEX:NIFTY"), QStringLiteral("NSE_INDEX:NIFTY"));
        QCOMPARE(meant("NIFTY 50", "NSE"), QStringLiteral("NSE_INDEX:NIFTY"));
        QCOMPARE(meant("GOLD05FEB27FUT"), QStringLiteral("MCX:GOLD05FEB27FUT"));
        QCOMPARE(meant("NCO:GOLD05FEB27FUT"), QStringLiteral("NCO:GOLD05FEB27FUT"));
    }

    void another_exchange_is_no_answer() {
        QCOMPARE(meant("NSE:AANCHALISP"), QStringLiteral("-"));
        QCOMPARE(meant("MCX:RELIANCE"), QStringLiteral("-"));
        QCOMPARE(meant("NFO:NIFTY"), QStringLiteral("-")); // a name many contracts share
        QCOMPARE(meant(""), QStringLiteral("-"));
        QCOMPARE(meant("NSE:"), QStringLiteral("-"));
    }

    void a_list_lasts_until_the_next_trading_morning() {
        // Lists come out at 08:30 in India, 03:00 UTC.
        QVERIFY(instrument_list_outdated({}, utc(28, 5)));
        QVERIFY(instrument_list_outdated(utc(28, 2, 59), utc(28, 3, 0)));
        QVERIFY(!instrument_list_outdated(utc(28, 3, 1), utc(28, 20)));
        QVERIFY(!instrument_list_outdated(utc(28, 3, 1), utc(29, 2, 59)));
        QVERIFY(instrument_list_outdated(utc(28, 3, 1), utc(29, 3, 0)));
        // Friday's list is good all weekend, up to Monday morning.
        QVERIFY(!instrument_list_outdated(utc(25, 10), utc(27, 23)));
        QVERIFY(!instrument_list_outdated(utc(25, 10), utc(28, 2)));
        QVERIFY(instrument_list_outdated(utc(25, 10), utc(28, 3)));
    }

    void quote_times() {
        const qint64 now = utc(28, 5).toMSecsSinceEpoch();
        const qint64 trade = now - 60'000;
        QCOMPARE(normalize_quote_timestamp_ms(trade, now), trade);
        QCOMPARE(normalize_quote_timestamp_ms(trade / 1000, now), trade / 1000 * 1000);
        QCOMPARE(normalize_quote_timestamp_ms(trade * 1000, now), trade);
        QCOMPARE(normalize_quote_timestamp_ms(trade * 1'000'000, now), trade);
        QCOMPARE(normalize_quote_timestamp_ms(0, now), now);
        QCOMPARE(normalize_quote_timestamp_ms(-5, now), now);
        QCOMPARE(normalize_quote_timestamp_ms(now + 3'600'000, now), now); // an hour ahead: not a time in UTC
        QCOMPARE(normalize_quote_timestamp_ms(315'532'800, now), now);      // 1980
    }
};

QTEST_APPLESS_MAIN(TestBrokerListing)
#include "tst_broker_listing.moc"

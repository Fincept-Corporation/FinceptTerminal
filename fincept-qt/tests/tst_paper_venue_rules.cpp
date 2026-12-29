// trading/PaperVenueRules: what an exchange refuses, and what a trade costs, in the built-in paper account.
#include "trading/PaperVenueRules.h"

#include <QtTest>

using namespace fincept::trading;
namespace mk = fincept::core::market;

namespace {
// Tuesday 13 October 2026, 11:00 in Shanghai, Jakarta 10:00, Hanoi 10:00.
const QDateTime kNow(QDate(2026, 10, 13), QTime(3, 0), QTimeZone::UTC);

paper_venue::OrderToCheck order(const char* symbol, bool buy, double quantity, std::optional<double> limit = {}) {
    paper_venue::OrderToCheck o;
    o.symbol = QString::fromLatin1(symbol);
    o.buy = buy;
    o.quantity = quantity;
    o.limit = limit;
    o.last_price = limit.value_or(10);
    return o;
}

PtTrade trade(const char* symbol, const char* side, double quantity, const QDateTime& at) {
    PtTrade t;
    t.symbol = QString::fromLatin1(symbol);
    t.side = QString::fromLatin1(side);
    t.quantity = quantity;
    t.timestamp = at.toString(Qt::ISODate);
    return t;
}
} // namespace

class TstPaperVenueRules : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        // As main.cpp does it: the quote says "share"; Hong Kong's list gives the lot.
        paper_venue::set_listing_source([](const QString& symbol, const QString& exchange) {
            mk::Listing l;
            l.symbol = symbol;
            l.exchange = exchange;
            l.kind = mk::Listing::Kind::Share;
            if (symbol == QLatin1String("0005.HK"))
                l.lot = 400;
            return l;
        });
    }
    void cleanupTestCase() { paper_venue::set_listing_source({}); }

    void lots() {
        QVERIFY(!paper_venue::refusal(order("BBCA.JK", true, 150, 8000), kNow).isEmpty());
        QVERIFY(paper_venue::refusal(order("BBCA.JK", true, 200, 8000), kNow).isEmpty());
        QVERIFY(!paper_venue::refusal(order("600519.SS", true, 50, 1500), kNow).isEmpty());
        // A position is closed as a whole, whatever its size.
        auto rest = order("BBCA.JK", false, 150);
        rest.held = rest.sellable = 150;
        rest.closing = true;
        QVERIFY(paper_venue::refusal(rest, kNow).isEmpty());
    }

    void price_steps() {
        const QString why = paper_venue::refusal(order("BBCA.JK", true, 100, 8012), kNow);
        QVERIFY2(why.contains(QLatin1String("25")), qPrintable(why));
        QVERIFY(paper_venue::refusal(order("BBCA.JK", true, 100, 8025), kNow).isEmpty());
        auto stop = order("BBCA.JK", false, 100);
        stop.held = stop.sellable = 100;
        stop.stop = 7990;
        QVERIFY(!paper_venue::refusal(stop, kNow).isEmpty());
    }

    void bought_too_recently() {
        const QVector<PtTrade> trades{trade("600519.SS", "buy", 100, kNow.addSecs(-3600)),
                                      trade("600519.SS", "buy", 200, kNow.addDays(-7)),
                                      trade("000858.SZ", "buy", 900, kNow.addSecs(-3600))};
        QCOMPARE(paper_venue::sellable_now(QStringLiteral("600519.SS"), {}, 300, trades, kNow), 200.0);
        QCOMPARE(paper_venue::sellable_now(QStringLiteral("600519.SS"), {}, 300, trades, kNow.addDays(1)), 300.0);
        QCOMPARE(paper_venue::sellable_now(QStringLiteral("BBCA.JK"), {}, 300, trades, kNow), 300.0);

        auto sale = order("600519.SS", false, 300, 1500);
        sale.held = 300;
        sale.sellable = 200;
        QVERIFY(!paper_venue::refusal(sale, kNow).isEmpty());
        sale.quantity = 200;
        QVERIFY(paper_venue::refusal(sale, kNow).isEmpty());

        auto day_trade = order("600519.SS", true, 100, 1500);
        day_trade.intraday = true;
        QVERIFY(!paper_venue::refusal(day_trade, kNow).isEmpty());
        auto jakarta = order("BBCA.JK", true, 100, 8000);
        jakarta.intraday = true;
        QVERIFY(paper_venue::refusal(jakarta, kNow).isEmpty());
    }

    void short_sales() {
        QVERIFY(!paper_venue::refusal(order("VNM.VN", false, 100, 60000), kNow).isEmpty());
        QVERIFY(paper_venue::refusal(order("SAP.DE", false, 1, 200), kNow).isEmpty());
    }

    void day_limits() {
        const QString s = QStringLiteral("600519.SS");
        QVERIFY(!paper_venue::limit_refusal(s, {}, 1700, 1500, 1490, 1510, kNow).isEmpty());
        QVERIFY(paper_venue::limit_refusal(s, {}, 1600, 1500, 1490, 1510, kNow).isEmpty());
        QVERIFY(paper_venue::limit_refusal(s, {}, 1700, 0, 0, 0, kNow).isEmpty()); // no reference
        QVERIFY(paper_venue::limit_refusal(QStringLiteral("SAP.DE"), {}, 900, 200, 0, 0, kNow).isEmpty());
    }

    void costs() {
        paper_venue::Fill f;
        f.symbol = QStringLiteral("VOD.L");
        f.quantity = 1000;
        f.price = 100; // pence: 1,000 pounds
        const auto buy = paper_venue::costs(f, {}, kNow);
        QVERIFY(buy);
        QCOMPARE(buy->tax, 5.0); // stamp duty 0.5 % of 1,000 pounds
        f.buy = false;
        QCOMPARE(paper_venue::costs(f, {}, kNow)->tax, 0.0);

        // Taiwan taxes a sale less when the shares were bought on the same day.
        paper_venue::Fill tw;
        tw.symbol = QStringLiteral("2330.TW");
        tw.buy = false;
        tw.quantity = 1000;
        tw.price = 1000;
        const double full = paper_venue::costs(tw, {}, kNow)->tax;
        const double day = paper_venue::costs(tw, {trade("2330.TW", "buy", 1000, kNow.addSecs(-600))}, kNow)->tax;
        QCOMPARE(day * 2, full);
    }

    void a_shares_own_lot() {
        QCOMPARE(mk::board_lot(paper_venue::listing_of(QStringLiteral("0005.HK"), {}), 100)->step, 400.0);
        QVERIFY(paper_venue::refusal(order("0005.HK", true, 800, 100), kNow).isEmpty());
        QVERIFY(paper_venue::refusal(order("0005.HK", true, 100, 100), kNow).isEmpty()); // odd lots do trade there
        QVERIFY(paper_venue::refusal(order("0700.HK", true, 7, 300), kNow).isEmpty());   // lot not known: passes
    }

    void india_and_the_us_stay_as_they_were() {
        for (const char* s : {"RELIANCE.NS", "500325.BO", "AAPL", "SPY"}) {
            auto o = order(s, false, 7, 1234.567);
            o.intraday = true;
            QVERIFY2(paper_venue::refusal(o, kNow).isEmpty(), s);
            paper_venue::Fill f;
            f.symbol = QString::fromLatin1(s);
            f.quantity = 7;
            f.price = 1234.567;
            QVERIFY2(!paper_venue::costs(f, {}, kNow), s);
            QCOMPARE(paper_venue::sellable_now(f.symbol, {}, 7, {trade(s, "buy", 7, kNow)}, kNow), 7.0);
        }
    }
};

QTEST_GUILESS_MAIN(TstPaperVenueRules)
#include "tst_paper_venue_rules.moc"

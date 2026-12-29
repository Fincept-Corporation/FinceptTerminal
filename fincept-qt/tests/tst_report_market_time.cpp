// Unit tests for src/services/report_builder/ReportMarketTime.h: which day a price bar in a
// report is, when its price is from, and whether a price block is out of date.
//
// The calendar: Friday 2026-12-18 and Monday 2026-12-21 are ordinary trading days in New York
// (09:30-16:00 = 14:30-21:00 UTC), London (08:00-16:30 UTC) and Tokyo (00:00-06:30 UTC).
// Thursday 2026-12-24 closes early in New York (13:00 = 18:00 UTC); Friday the 25th is Christmas.

#include "services/report_builder/ReportMarketTime.h"

#include <QTest>

using namespace fincept;
using namespace fincept::services;

namespace {

QDateTime mt_utc(int y, int m, int d, int hh = 0, int mm = 0, int ss = 0) {
    return QDateTime(QDate(y, m, d), QTime(hh, mm, ss), QTimeZone::UTC);
}

report::Binding mt_binding(const char* source) {
    report::Binding b;
    b.source = QString::fromLatin1(source);
    return b;
}

} // namespace

class TestReportMarketTime : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void bar_days();
    void price_time_of_a_bar();
    void closed_markets_do_not_age();
    void other_blocks_go_by_age();
};

void TestReportMarketTime::initTestCase() {
    // A user in New York: the zone in which a London month used to start a day early.
    qputenv("TZ", "America/New_York");
    core::market::reset_holiday_overrides();
}

void TestReportMarketTime::bar_days() {
    using report_time::bar_date;
    // Midnight at the exchange, in UTC: London in winter 00:00 and summer 23:00 the day before,
    // New York 05:00, Mumbai 18:30 the day before, Tokyo 15:00 the day before.
    QCOMPARE(bar_date(mt_utc(2026, 11, 1, 0).toSecsSinceEpoch()), QDate(2026, 11, 1));
    QCOMPARE(bar_date(mt_utc(2026, 6, 30, 23).toSecsSinceEpoch()), QDate(2026, 7, 1));
    QCOMPARE(bar_date(mt_utc(2026, 12, 18, 5).toSecsSinceEpoch()), QDate(2026, 12, 18));
    QCOMPARE(bar_date(mt_utc(2026, 12, 17, 18, 30).toSecsSinceEpoch()), QDate(2026, 12, 18));
    QCOMPARE(bar_date(mt_utc(2026, 12, 17, 15).toSecsSinceEpoch()), QDate(2026, 12, 18));

    const qint64 london_november = mt_utc(2026, 11, 1, 0).toSecsSinceEpoch();
    QCOMPARE(report_time::bar_label(london_november, "1mo", "5y"), QStringLiteral("Nov 26"));
    QCOMPARE(report_time::bar_label(london_november, "1d", "6mo"), QStringLiteral("1 Nov"));
    QCOMPARE(report_time::bar_iso(london_november, "1d"), QStringLiteral("2026-11-01"));
    // The same trading day in Tokyo and New York is one point of a chart.
    QCOMPARE(report_time::bar_key(mt_utc(2026, 12, 17, 15).toSecsSinceEpoch(), "1d"),
             report_time::bar_key(mt_utc(2026, 12, 18, 5).toSecsSinceEpoch(), "1d"));
    // Intraday bars are instants and keep their minute.
    const qint64 t = mt_utc(2026, 12, 18, 15, 5).toSecsSinceEpoch();
    QCOMPARE(report_time::bar_key(t, "5m"), QString::number(t));
    QCOMPARE(report_time::bar_iso(t, "5m"),
             QDateTime::fromSecsSinceEpoch(t).toString(QStringLiteral("yyyy-MM-ddTHH:mm")));
}

void TestReportMarketTime::price_time_of_a_bar() {
    using report_time::bar_price_time;
    const QDateTime sunday = mt_utc(2026, 12, 20, 12);
    const qint64 ny_friday = mt_utc(2026, 12, 18, 5).toSecsSinceEpoch();
    QCOMPARE(bar_price_time("AAPL", ny_friday, "1d", sunday).toUTC(), mt_utc(2026, 12, 18, 21));
    // While that session runs the bar is still moving.
    QCOMPARE(bar_price_time("AAPL", ny_friday, "1d", mt_utc(2026, 12, 18, 17)).toUTC(), mt_utc(2026, 12, 18, 17));
    QCOMPARE(bar_price_time("VOD.L", mt_utc(2026, 12, 18).toSecsSinceEpoch(), "1d", sunday).toUTC(),
             mt_utc(2026, 12, 18, 16, 30));
    // A week and a month stamped at their start end with the last session so far.
    QCOMPARE(bar_price_time("AAPL", mt_utc(2026, 12, 14, 5).toSecsSinceEpoch(), "1wk", sunday).toUTC(),
             mt_utc(2026, 12, 18, 21));
    QCOMPARE(bar_price_time("AAPL", mt_utc(2026, 12, 1, 5).toSecsSinceEpoch(), "1mo", sunday).toUTC(),
             mt_utc(2026, 12, 18, 21));
    // A month that is over ends with its own last session: Monday 30 November.
    QCOMPARE(bar_price_time("AAPL", mt_utc(2026, 11, 1, 4).toSecsSinceEpoch(), "1mo", sunday).toUTC(),
             mt_utc(2026, 11, 30, 21));
    // Christmas Eve closes at 13:00 in New York.
    QCOMPARE(bar_price_time("AAPL", mt_utc(2026, 12, 24, 5).toSecsSinceEpoch(), "1d", mt_utc(2026, 12, 27)).toUTC(),
             mt_utc(2026, 12, 24, 18));
    // Intraday: the bar's own time. No calendar: the day, in the reader's own time zone.
    QCOMPARE(bar_price_time("AAPL", 1700000000, "5m", sunday), QDateTime::fromSecsSinceEpoch(1700000000));
    QCOMPARE(bar_price_time("^NOSUCHINDEX", ny_friday, "1d", sunday), QDateTime(QDate(2026, 12, 18), QTime(0, 0)));
}

void TestReportMarketTime::closed_markets_do_not_age() {
    using report_time::price_block_out_of_date;
    const auto quote = mt_binding(report::source::kQuote);
    // Apple's last trade on Friday, two seconds before the close.
    const QDateTime last = mt_utc(2026, 12, 18, 20, 59, 58);
    QVERIFY(!price_block_out_of_date(quote, {"AAPL"}, last, mt_utc(2026, 12, 18, 23)));
    QVERIFY(!price_block_out_of_date(quote, {"AAPL"}, last, mt_utc(2026, 12, 20, 12)));
    QVERIFY(!price_block_out_of_date(quote, {"AAPL"}, last, mt_utc(2026, 12, 21, 14, 29)));
    QVERIFY(price_block_out_of_date(quote, {"AAPL"}, last, mt_utc(2026, 12, 21, 14, 31)));
    // Taken in the middle of a session: the market has moved on.
    QVERIFY(price_block_out_of_date(quote, {"AAPL"}, mt_utc(2026, 12, 18, 15), mt_utc(2026, 12, 18, 16)));
    // Over Christmas.
    QVERIFY(!price_block_out_of_date(quote, {"AAPL"}, mt_utc(2026, 12, 24, 17, 59), mt_utc(2026, 12, 27, 12)));
    // Tokyo opens on Monday while it is still Sunday evening in New York.
    const QDateTime tokyo = mt_utc(2026, 12, 18, 6, 30);
    QVERIFY(!price_block_out_of_date(quote, {"7203.T"}, tokyo, mt_utc(2026, 12, 20, 23, 50)));
    QVERIFY(price_block_out_of_date(quote, {"7203.T"}, tokyo, mt_utc(2026, 12, 21, 0, 10)));
    // One market of several is enough, and crypto never closes.
    const auto list = mt_binding(report::source::kQuotes);
    QVERIFY(price_block_out_of_date(list, {"AAPL", "7203.T"}, last, mt_utc(2026, 12, 21, 0, 10)));
    QVERIFY(price_block_out_of_date(quote, {"BTC-USD"}, last, mt_utc(2026, 12, 20, 12)));
    // A daily chart up to Friday's close is complete until Monday's session.
    const auto chart = mt_binding(report::source::kHistory);
    QVERIFY(!price_block_out_of_date(chart, {"AAPL"}, mt_utc(2026, 12, 18, 21), mt_utc(2026, 12, 21, 12)));
    QVERIFY(price_block_out_of_date(chart, {"AAPL"}, mt_utc(2026, 12, 18, 21), mt_utc(2026, 12, 21, 21, 30)));
    // Months old is old, whatever the calendar says.
    QVERIFY(price_block_out_of_date(quote, {"AAPL"}, mt_utc(2026, 9, 1), mt_utc(2026, 12, 20, 12)));
}

void TestReportMarketTime::other_blocks_go_by_age() {
    using report_time::price_block_out_of_date;
    const QDateTime friday = mt_utc(2026, 12, 18, 21), sunday = mt_utc(2026, 12, 20, 12);
    QVERIFY(price_block_out_of_date(mt_binding(report::source::kNews), {"AAPL"}, friday, sunday));
    QVERIFY(price_block_out_of_date(mt_binding(report::source::kPortfolio), {}, friday, sunday));
    QVERIFY(price_block_out_of_date(mt_binding(report::source::kQuote), {}, friday, sunday));
    QVERIFY(
        price_block_out_of_date(mt_binding(report::source::kQuote), {"AAPL"}, QDateTime(), sunday)); // never fetched
    QVERIFY(price_block_out_of_date(mt_binding(report::source::kQuote), {"^NOSUCHINDEX"}, friday, sunday));
}

QTEST_GUILESS_MAIN(TestReportMarketTime)
#include "tst_report_market_time.moc"

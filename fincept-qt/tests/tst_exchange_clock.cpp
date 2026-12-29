// Unit tests for src/services/workflow/ExchangeClock.h: open or closed as the workflow nodes read
// it, on every exchange they offer — local hours, daylight saving, lunch breaks, holidays — and
// the next minute a schedule falls inside a session.

#include "core/market/MarketSessions.h"
#include "services/workflow/ExchangeClock.h"

#include <QTest>
#include <QTimeZone>

using namespace fincept::workflow;

class TstExchangeClock : public QObject {
    Q_OBJECT
  private slots:
    void every_option_has_a_calendar();
    void states_data();
    void states();
    void unknown_exchange_is_closed();
    void next_open_minute();
};

void TstExchangeClock::every_option_has_a_calendar() {
    const QStringList all = exchange_clock::options();
    QCOMPARE(QSet<QString>(all.begin(), all.end()).size(), all.size());
    for (const QString& code : all) {
        const auto r = exchange_clock::read(code, QDateTime(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::utc()));
        QVERIFY2(r.known, qPrintable(code));
        QVERIFY2(QTimeZone(r.time_zone.toLatin1()).isValid(), qPrintable(code));
        QVERIFY2(r.holidays_checked, qPrintable(code + QStringLiteral(" has no holidays for 2026")));
    }
}

void TstExchangeClock::states_data() {
    QTest::addColumn<QString>("exchange");
    QTest::addColumn<QDateTime>("local");
    QTest::addColumn<QString>("state");
    const auto at = [](int y, int mo, int d, int h, int mi) { return QDateTime(QDate(y, mo, d), QTime(h, mi)); };
    QTest::newRow("New York, January morning") << "NYSE" << at(2026, 1, 14, 9, 30) << "regular";
    QTest::newRow("New York, July morning") << "NYSE" << at(2026, 7, 14, 9, 30) << "regular";
    QTest::newRow("New York, before the open") << "NYSE" << at(2026, 7, 14, 9, 29) << "pre_market";
    QTest::newRow("New York, closing minute") << "NASDAQ" << at(2026, 7, 14, 16, 0) << "closed";
    QTest::newRow("New York, Christmas") << "NYSE" << at(2026, 12, 25, 11, 0) << "closed";
    QTest::newRow("Mumbai, open") << "NSE" << at(2026, 7, 14, 9, 15) << "regular";
    QTest::newRow("Mumbai, pre-open") << "NSE" << at(2026, 7, 14, 9, 5) << "pre_market";
    QTest::newRow("Mumbai, closed") << "NSE" << at(2026, 7, 14, 15, 30) << "closed";
    QTest::newRow("Mumbai, Republic Day") << "BSE" << at(2026, 1, 26, 11, 0) << "closed";
    QTest::newRow("London, open") << "LSE" << at(2026, 7, 14, 8, 0) << "regular";
    QTest::newRow("Tokyo, lunch") << "TSE" << at(2026, 7, 14, 12, 0) << "lunch_break";
    QTest::newRow("Jakarta, morning") << "IDX" << at(2026, 7, 14, 10, 0) << "regular";
    QTest::newRow("Jakarta, lunch") << "IDX" << at(2026, 7, 14, 12, 30) << "lunch_break";
    QTest::newRow("Jakarta, Independence Day") << "IDX" << at(2026, 8, 17, 10, 0) << "closed";
    QTest::newRow("Shanghai, National Day") << "SSE" << at(2026, 10, 1, 10, 0) << "closed";
    QTest::newRow("Sao Paulo, open") << "B3" << at(2026, 7, 14, 11, 0) << "regular";
    QTest::newRow("Hong Kong, lunch") << "HKEX" << at(2026, 7, 14, 12, 30) << "lunch_break";
    QTest::newRow("Sunday") << "XETRA" << at(2026, 7, 12, 11, 0) << "closed";
}

void TstExchangeClock::states() {
    QFETCH(QString, exchange);
    QFETCH(QDateTime, local);
    QFETCH(QString, state);
    const auto* venue = fincept::core::market::venue_by_code(exchange);
    QVERIFY(venue);
    const QDateTime utc = QDateTime(local.date(), local.time(), fincept::core::market::venue_timezone(*venue)).toUTC();
    const auto r = exchange_clock::read(exchange, utc);
    QCOMPARE(r.state, state);
    QCOMPARE(r.local_time, local.toString(QStringLiteral("yyyy-MM-dd HH:mm")));
}

void TstExchangeClock::unknown_exchange_is_closed() {
    const auto r = exchange_clock::read(QStringLiteral("NOWHERE"), QDateTime::currentDateTimeUtc());
    QVERIFY(!r.known);
    QVERIFY(r.state != QLatin1String("regular") && r.state != QLatin1String("pre_market"));
    QVERIFY(!exchange_clock::next_open_minute(QStringLiteral("NOWHERE"), QDateTime::currentDateTimeUtc(), false, 8,
                                              [](const QDateTime&) { return true; })
                 .isValid());
}

void TstExchangeClock::next_open_minute() {
    const auto quarter = [](const QDateTime& t) { return t.time().minute() % 15 == 0; };
    const QTimeZone jakarta("Asia/Jakarta");
    // Friday 14 August 2026 after the close: Monday 17 August is Independence Day, so Tuesday 09:00.
    const QDateTime from = QDateTime(QDate(2026, 8, 14), QTime(17, 0), jakarta).toUTC();
    const QDateTime next = exchange_clock::next_open_minute(QStringLiteral("IDX"), from, false, 8, quarter);
    QCOMPARE(next.toString(QStringLiteral("yyyy-MM-dd HH:mm")), QStringLiteral("2026-08-18 09:00"));
    // In the lunch break: the afternoon session.
    const QDateTime noon = QDateTime(QDate(2026, 8, 18), QTime(12, 10), jakarta).toUTC();
    QCOMPARE(exchange_clock::next_open_minute(QStringLiteral("IDX"), noon, false, 8, quarter).time(), QTime(13, 30));
    // Never due: no time at all.
    QVERIFY(!exchange_clock::next_open_minute(QStringLiteral("IDX"), noon, false, 8, [](const QDateTime&) { return false; })
                 .isValid());
}

QTEST_GUILESS_MAIN(TstExchangeClock)
#include "tst_exchange_clock.moc"

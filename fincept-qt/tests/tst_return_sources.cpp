// ReturnSources: returns count from the right close, the parts add up to the price, and earnings that
// do not fit (a gap, a loss, a split, another currency) give a reason instead of a figure.
// Expected figures are worked out in Python: growth × ln(ratio) ÷ ln(total ratio).

#include "services/equity/ReturnSources.h"

#include <QDateTime>
#include <QTimeZone>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <utility>

using namespace fincept::services::equity;
using Split = ReturnWindow::Split;
using Kind = ReturnFact::Kind;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

QDate day(const char* iso) {
    return QDate::fromString(QString::fromLatin1(iso), Qt::ISODate);
}

Candle bar(const QDate& d, double close, double adjusted) {
    Candle c;
    c.timestamp = QDateTime(d, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
    c.open = c.high = c.low = c.close = close;
    c.adj_close = adjusted;
    return c;
}

/// Weekday closes from 2015-01-02 to 2025-12-19: 100 until the end of 2022-12-19, 145 at the end.
QVector<Candle> prices(double adjusted_then = 93.5483870968) { // 145 ÷ 1.55
    QVector<Candle> out;
    for (QDate d = day("2015-01-02"); d <= day("2025-12-19"); d = d.addDays(1)) {
        if (d.dayOfWeek() > 5)
            continue;
        const bool early = d <= day("2022-12-19");
        out.append(bar(d, early ? 100 : 145, early ? adjusted_then : 145));
    }
    return out;
}

EarningsEvent report(const QDate& d, double eps) {
    EarningsEvent e;
    e.report_date = d;
    e.eps_actual = eps;
    return e;
}

/// A report every quarter from May 2021 on: 1.00 a share until November 2022, 1.25 afterwards.
QVector<EarningsEvent> quarterly() {
    QVector<EarningsEvent> out;
    for (int i = 0; i < 19; ++i) {
        const QDate d = day("2021-05-03").addDays(91 * i);
        out.append(report(d, d <= day("2022-12-19") ? 1.0 : 1.25));
    }
    return out;
}

const ReturnWindow* window(const QVector<ReturnWindow>& w, int years) {
    for (const ReturnWindow& x : w) {
        if (x.years == years)
            return &x;
    }
    return nullptr;
}

} // namespace

class TstReturnSources : public QObject {
    Q_OBJECT
  private slots:
    void with_and_without_dividends() {
        ReturnInputs in;
        in.daily = prices();
        const QVector<ReturnWindow> w = return_windows(in);
        QCOMPARE(w.size(), 4);
        const ReturnWindow* three = window(w, 3);
        QVERIFY(three);
        QCOMPARE(QDateTime::fromSecsSinceEpoch(three->from, QTimeZone::UTC).date(), day("2022-12-19"));
        NEAR(three->price, 0.45, 1e-12);
        NEAR(three->total, 0.55, 1e-9);
        NEAR(three->dividends, 0.10, 1e-9);
        NEAR(three->price_year, 0.1318511960, 1e-9);
        NEAR(three->total_year, 0.1572945273, 1e-9);
        NEAR(window(w, 1)->price, 0, 1e-12);
        NEAR(window(w, 10)->price_year, std::pow(1.45, 0.1) - 1, 1e-12);
    }

    void a_short_history_has_fewer_windows() {
        ReturnInputs in;
        in.daily = prices().mid(2000); // from September 2022 on
        const QVector<ReturnWindow> w = return_windows(in);
        QCOMPARE(w.size(), 2);
        QCOMPARE(w.last().years, 3);
        in.daily = in.daily.last(100);
        QVERIFY(return_windows(in).isEmpty());
        QVERIFY(return_windows(ReturnInputs()).isEmpty());
        // Trading was halted for the weeks around the day it would count from.
        in.daily = prices();
        in.daily.removeIf([](const Candle& c) {
            const QDate d = QDateTime::fromSecsSinceEpoch(c.timestamp, QTimeZone::UTC).date();
            return d > day("2022-11-20") && d < day("2023-01-20");
        });
        QVERIFY(!window(return_windows(in), 3));
        QVERIFY(window(return_windows(in), 5));
    }

    void dividends_a_source_does_not_count_are_not_zero() {
        ReturnInputs in;
        in.daily = prices(100);                                   // the adjusted close repeats the plain one
        NEAR(window(return_windows(in), 3)->dividends, 0, 1e-12); // nothing was paid: right
        in.dividends = {{day("2024-03-01"), 1.5}};
        QVERIFY(std::isnan(window(return_windows(in), 3)->total));
        NEAR(window(return_windows(in), 1)->total, 0, 1e-12); // paid before this window
        in.daily = prices(0);
        QVERIFY(std::isnan(window(return_windows(in), 3)->total));
        NEAR(window(return_windows(in), 3)->price, 0.45, 1e-12);
    }

    void earnings_and_multiple_add_up_to_the_price() {
        // 4.00 to 5.00 a share, 25 to 29 times earnings.
        ReturnInputs in;
        in.daily = prices();
        in.reports = quarterly();
        const QVector<ReturnWindow> w = return_windows(in);
        const ReturnWindow* three = window(w, 3);
        QCOMPARE(three->split, Split::Ok);
        NEAR(three->eps_then, 4, 1e-12);
        NEAR(three->eps_now, 5, 1e-12);
        NEAR(three->pe_then, 25, 1e-12);
        NEAR(three->pe_now, 29, 1e-12);
        NEAR(three->from_earnings, 0.2702487807, 1e-9);
        NEAR(three->from_multiple, 0.1797512193, 1e-9);
        NEAR(three->from_earnings + three->from_multiple, three->price, 1e-12);
        QCOMPARE(window(w, 5)->split, Split::NotOnFile); // the first report is of 2021
        in.unit = 0.01;                                  // quoted in pence, earnings in pounds
        NEAR(window(return_windows(in), 3)->pe_now, 0.29, 1e-12);
        NEAR(window(return_windows(in), 3)->from_earnings, 0.2702487807, 1e-9);
    }

    void twelve_months_of_earnings() {
        const QVector<EarningsEvent> q = quarterly();
        NEAR(trailing_earnings(q, day("2022-12-19")), 4, 1e-12);
        NEAR(trailing_earnings(q, day("2023-03-01")), 4.25, 1e-12);   // three old quarters, one new
        QVERIFY(std::isnan(trailing_earnings(q, day("2021-12-01")))); // three reports so far
        QVERIFY(std::isnan(trailing_earnings(q, day("2027-01-01")))); // long out of date
        QVector<EarningsEvent> gap = q;
        gap.removeAt(5); // one report is missing: no twelve months across it
        QVERIFY(std::isnan(trailing_earnings(gap, day("2022-12-19"))));
        NEAR(trailing_earnings(gap, day("2025-12-19")), 5, 1e-12);
        QVector<EarningsEvent> twice = q;
        twice.append(report(q.at(3).report_date.addDays(1), 1.0)); // the same one from another source
        NEAR(trailing_earnings(twice, day("2022-12-19")), 4, 1e-12);
        // Half-yearly and yearly reports.
        QVector<EarningsEvent> half, full;
        for (int i = 0; i < 6; ++i) {
            half.append(report(day("2022-08-01").addDays(182 * i), 2 + i));
            full.append(report(day("2018-03-01").addYears(i), 10 + i));
        }
        NEAR(trailing_earnings(half, day("2023-03-01")), 5, 1e-12);
        NEAR(trailing_earnings(full, day("2021-06-01")), 13, 1e-12);
        QVERIFY(std::isnan(trailing_earnings({}, day("2021-06-01"))));
        QVERIFY(std::isnan(trailing_earnings({q.first()}, day("2021-06-01"))));
    }

    void why_there_is_no_split() {
        ReturnInputs in;
        in.daily = prices();
        in.reports = quarterly();
        const auto split = [&in]() { return window(return_windows(in), 3)->split; };
        in.earnings_in_currency = false;
        QCOMPARE(split(), Split::Currency);
        in.earnings_in_currency = true;
        for (EarningsEvent& e : in.reports)
            e.eps_actual = e.report_date <= day("2022-12-19") ? -1 : 1.25;
        QCOMPARE(split(), Split::LossThen);
        for (EarningsEvent& e : in.reports)
            e.eps_actual = e.report_date <= day("2022-12-19") ? 1 : -0.1;
        QCOMPARE(split(), Split::LossNow);
        for (EarningsEvent& e : in.reports)
            e.eps_actual = e.report_date <= day("2022-12-19") ? 0.05 : 1.25;
        QCOMPARE(split(), Split::NearZero); // 25 times as much: a multiple of 500 before says nothing
        // Four shares for one in 2024, and the earlier earnings still per old share.
        in.reports = quarterly();
        in.splits = {{day("2024-06-10"), 4.0}};
        QCOMPARE(split(), Split::Ok); // they know it
        for (EarningsEvent& e : in.reports)
            e.eps_actual = e.report_date <= day("2024-06-10") ? 4 : 1.05;
        QCOMPARE(split(), Split::BeforeSplit);
    }

    void what_is_said() {
        ReturnInputs in;
        in.daily = prices();
        in.reports = quarterly();
        const QVector<ReturnFact> facts = return_facts(return_windows(in));
        QCOMPARE(facts.size(), 2);                // nothing moved in the last year: nothing to explain
        QCOMPARE(facts.at(0).kind, Kind::BothUp); // three years
        QCOMPARE(facts.at(0).window, 1);
        QCOMPARE(facts.at(1).kind, Kind::Dividends);
        QCOMPARE(facts.at(1).window, 3); // the longest: ten years
        QVERIFY(facts.at(1).a > facts.at(1).b);

        const auto kind = [](double price, double earnings, double multiple) {
            ReturnWindow w;
            w.years = 5;
            w.price = price;
            w.split = Split::Ok;
            w.from_earnings = earnings;
            w.from_multiple = multiple;
            return return_facts({w}).at(0).kind;
        };
        QCOMPARE(kind(0.5, 0.7, -0.2), Kind::EarningsUp);
        QCOMPARE(kind(0.5, -0.2, 0.7), Kind::MultipleUp);
        QCOMPARE(kind(-0.3, -0.1, -0.2), Kind::BothDown);
        QCOMPARE(kind(-0.3, 0.2, -0.5), Kind::MultipleDown);
        QCOMPARE(kind(-0.3, -0.5, 0.2), Kind::EarningsDown);
        QVERIFY(return_facts({}).isEmpty());
        QVERIFY(return_facts({ReturnWindow()}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstReturnSources)
#include "tst_return_sources.moc"

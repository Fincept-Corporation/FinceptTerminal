// Unit tests for src/services/equity/MultipleHistory.h: which report a day's price is set against.

#include "services/equity/MultipleHistory.h"

#include <QTest>

#include <cmath>

using namespace fincept::services::equity;
using namespace fincept::services::equity::multiples;

namespace {

EarningsEvent tmh_report(const QDate& quarter, const QDate& day) {
    EarningsEvent e;
    e.quarter = quarter;
    e.report_date = day;
    return e;
}

const QDate kTmhY24(2024, 12, 31), kTmhY25(2025, 12, 31);

/// Two fiscal years: earnings of 8 and 10 a share, out in February.
Figures tmh_two_years() {
    const QVector<EarningsEvent> reports{tmh_report(kTmhY24, QDate(2025, 2, 12)),
                                         tmh_report(kTmhY25, QDate(2026, 2, 10))};
    Figures f;
    const struct {
        QDate end;
        double eps, book, ebitda, net_debt, shares;
    } rows[] = {{kTmhY24, 8, 40, 1000, 500, 100}, {kTmhY25, 10, 50, 1200, 300, 90}};
    for (const auto& r : rows) {
        const QDate out = published(r.end, reports).day;
        f.eps.add(r.end, out, r.eps);
        f.book.add(r.end, out, r.book);
        f.ebitda.add(r.end, out, r.ebitda);
        f.net_debt.add(r.end, out, r.net_debt);
        f.shares.add(r.end, out, r.shares);
    }
    return f;
}

} // namespace

class TstMultipleHistory : public QObject {
    Q_OBJECT
  private slots:
    void a_year_counts_from_its_report() {
        const Figures f = tmh_two_years();
        // January 2026: the year 2025 is over, its earnings are not out. 100 / 8, not 100 / 10.
        QCOMPARE(on(f, QDate(2026, 1, 15), 100).pe, 12.5);
        QCOMPARE(on(f, QDate(2026, 2, 9), 100).pe, 12.5);
        QCOMPARE(on(f, QDate(2026, 2, 10), 100).pe, 10.0);
        QCOMPARE(on(f, QDate(2026, 1, 15), 100).pb, 2.5);
        QCOMPARE(on(f, QDate(2026, 2, 10), 100).pb, 2.0);
        QVERIFY(std::isnan(on(f, QDate(2025, 2, 11), 100).pe)); // before the first report
    }

    void enterprise_value_by_hand() {
        const Figures f = tmh_two_years();
        // (100 x 100 + 500) / 1000 and (100 x 90 + 300) / 1200
        QCOMPARE(on(f, QDate(2026, 1, 15), 100).ev_ebitda, 10.5);
        QCOMPARE(on(f, QDate(2026, 3, 1), 100).ev_ebitda, 7.75);
        // More net cash than market value: no multiple.
        Figures cash = tmh_two_years();
        cash.net_debt = {};
        cash.net_debt.add(kTmhY25, QDate(2026, 2, 10), -10000);
        QVERIFY(std::isnan(on(cash, QDate(2026, 3, 1), 100).ev_ebitda));
        cash.net_debt = {};
        QVERIFY(std::isnan(on(cash, QDate(2026, 3, 1), 100).ev_ebitda)); // not known is not zero
    }

    void a_loss_has_no_multiple() {
        Figures f;
        f.eps.add(kTmhY25, QDate(2026, 2, 10), -3);
        const Multiples m = on(f, QDate(2026, 3, 1), 100);
        QVERIFY(std::isnan(m.pe) && std::isnan(m.pb) && std::isnan(m.ev_ebitda));
        QVERIFY(std::isnan(on(tmh_two_years(), QDate(2026, 3, 1), std::nan("")).pe));
    }

    void the_report_day() {
        // By its quarter, whose end the calendar may put some days off.
        const QVector<EarningsEvent> reports{tmh_report(QDate(2025, 9, 27), QDate(2025, 10, 30)),
                                             tmh_report({}, QDate(2024, 10, 31)), tmh_report({}, QDate(2025, 1, 30))};
        QCOMPARE(published(QDate(2025, 9, 30), reports).day, QDate(2025, 10, 30));
        QVERIFY(published(QDate(2025, 9, 30), reports).on_file);
        // Older reports name no quarter: the first after the period's end.
        QCOMPARE(published(QDate(2024, 9, 28), reports).day, QDate(2024, 10, 31));
        QCOMPARE(published(QDate(2024, 12, 28), reports).day, QDate(2025, 1, 30));
        // None on file: sixty days, and not called the company's day.
        const Published guess = published(QDate(2023, 9, 30), reports);
        QCOMPARE(guess.day, QDate(2023, 11, 29));
        QVERIFY(!guess.on_file);
        // A quarter without a day is no report day.
        QVERIFY(!published(kTmhY25, {tmh_report(kTmhY25, {})}).on_file);
    }

    void an_old_report_is_not_carried_on() {
        Figures f;
        f.eps.add(kTmhY24, QDate(2025, 2, 12), 8);
        QCOMPARE(on(f, QDate(2026, 3, 1), 100).pe, 12.5); // fourteen months: the next one is just due
        QVERIFY(std::isnan(on(f, QDate(2026, 8, 1), 100).pe));
    }

    void a_correction_of_an_older_period_does_not_replace_the_latest() {
        Figures f;
        f.eps.add(kTmhY25, QDate(2026, 2, 10), 10);
        f.eps.add(kTmhY24, QDate(2026, 3, 20), 7); // filed late
        QCOMPARE(on(f, QDate(2026, 4, 1), 100).pe, 10.0);
    }
};

QTEST_GUILESS_MAIN(TstMultipleHistory)
#include "tst_multiple_history.moc"

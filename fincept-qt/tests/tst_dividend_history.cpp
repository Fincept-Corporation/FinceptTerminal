// Unit tests for src/services/equity/DividendHistory.h: what a share pays in a year, whatever the
// calendar does with its ex-dates.

#include "services/equity/DividendHistory.h"

#include <QTest>

#include <cmath>
#include <initializer_list>

using namespace fincept::services::equity;
using namespace fincept::services::equity::dividends;

namespace {

struct TdhPayment {
    const char* day;
    double amount;
};

QVector<DividendEvent> tdh_paid(std::initializer_list<TdhPayment> list) {
    QVector<DividendEvent> out;
    for (const auto& p : list)
        out.append({QDate::fromString(QLatin1String(p.day), Qt::ISODate), p.amount});
    return out;
}

bool tdh_same(const QVector<double>& a, const QVector<double>& b) {
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i)
        if (std::abs(a[i] - b[i]) > 1e-9)
            return false;
    return true;
}

/// One dollar a quarter: five ex-dates in 2024, three in 2025.
const QVector<DividendEvent> kTdhMoving = tdh_paid({{"2024-01-02", 1},
                                                    {"2024-04-02", 1},
                                                    {"2024-07-02", 1},
                                                    {"2024-10-02", 1},
                                                    {"2024-12-31", 1},
                                                    {"2025-04-01", 1},
                                                    {"2025-07-01", 1},
                                                    {"2025-10-01", 1},
                                                    {"2026-01-02", 1}});

/// A quarterly dividend, raised once, and 15 on top in between.
const QVector<DividendEvent> kTdhSpecial = tdh_paid({{"2023-02-02", 0.90},
                                                     {"2023-05-04", 1.02},
                                                     {"2023-08-24", 1.02},
                                                     {"2023-11-02", 1.02},
                                                     {"2023-12-27", 15.0},
                                                     {"2024-02-01", 1.02},
                                                     {"2024-05-09", 1.16},
                                                     {"2024-08-23", 1.16},
                                                     {"2024-11-01", 1.16},
                                                     {"2025-02-07", 1.16}});

} // namespace

class TstDividendHistory : public QObject {
    Q_OBJECT
  private slots:
    void an_ex_date_that_moves_is_no_raise_and_no_cut() {
        const Record r = split_specials(kTdhMoving);
        QVERIFY(r.special.isEmpty());
        const auto years = yearly(r, QDate(2026, 1, 15));
        QVERIFY(tdh_same(years, {4, 4})); // by calendar year 5, then 3; the first payment alone is no year
        QCOMPARE(streaks(years).raised, 0);
        QCOMPARE(streaks(years).kept, 1);
        // The twelve months to New Year's Eve 2024 hold five ex-dates.
        QCOMPARE(trailing(r, QDate(2024, 12, 31)), 4.0);
        QCOMPARE(trailing(r, QDate(2025, 12, 28)), 4.0);
        QCOMPARE(trailing(r, QDate(2026, 1, 2)), 4.0);
    }

    void a_special_payment_is_no_raise() {
        const Record r = split_specials(kTdhSpecial);
        QCOMPARE(r.special.size(), 1);
        QCOMPARE(r.special.first().amount, 15.0);
        QCOMPARE(r.regular.size(), 9);
        QVERIFY(tdh_same(yearly(r, QDate(2025, 3, 1)), {4.08, 4.64}));
        QCOMPARE(streaks(yearly(r, QDate(2025, 3, 1))).raised, 1);
        QVERIFY(std::abs(trailing(r, QDate(2024, 3, 1)) - 4.08) < 1e-9); // not 19.08
    }

    void a_large_raise_is_kept_up() {
        // From 0.08 to 0.28, just paid for the first time, on the usual day.
        auto paid = tdh_paid({{"2023-03-04", 0.08},
                              {"2023-06-26", 0.08},
                              {"2023-09-25", 0.08},
                              {"2023-12-27", 0.08},
                              {"2024-03-26", 0.08},
                              {"2024-06-25", 0.28}});
        QVERIFY(split_specials(paid).special.isEmpty());
        // And with the next one there.
        paid += tdh_paid({{"2024-09-24", 0.28}});
        QVERIFY(split_specials(paid).special.isEmpty());
        // The same amount a month after a regular payment is another matter.
        const auto extra = tdh_paid({{"2023-06-26", 0.08},
                                     {"2023-09-25", 0.08},
                                     {"2023-12-27", 0.08},
                                     {"2024-03-26", 0.08},
                                     {"2024-04-24", 0.28}});
        QCOMPARE(split_specials(extra).special.size(), 1);
    }

    void an_interim_and_a_final_make_a_year() {
        // Three months apart, then nine; the final is twice the interim.
        const Record r = split_specials(tdh_paid({{"2023-08-10", 10},
                                                  {"2023-11-10", 20},
                                                  {"2024-08-08", 11},
                                                  {"2024-11-07", 22},
                                                  {"2025-08-07", 12},
                                                  {"2025-11-06", 24}}));
        QVERIFY(r.special.isEmpty());
        QVERIFY(tdh_same(yearly(r, QDate(2025, 12, 1)), {30, 33, 36}));
        QCOMPARE(streaks(yearly(r, QDate(2025, 12, 1))).raised, 2);
        QCOMPARE(trailing(r, QDate(2025, 9, 1)), 34.0); // the interim of 2025 and the final of 2024
    }

    void a_large_final_dividend_is_no_special() {
        // Five times the interim one, every year.
        const Record r = split_specials(tdh_paid({{"2022-01-13", 12.5},
                                                  {"2022-08-11", 67.5},
                                                  {"2023-01-12", 15},
                                                  {"2023-08-10", 85},
                                                  {"2024-01-11", 15.75},
                                                  {"2024-08-08", 89.25}}));
        QVERIFY(r.special.isEmpty());
        QVERIFY(tdh_same(yearly(r, QDate(2024, 12, 1)), {80, 100, 105}));
    }

    void an_annual_dividend_that_moves_by_months() {
        // The meeting of 2020 was held in August.
        const Record r = split_specials(tdh_paid(
            {{"2018-05-10", 2.0}, {"2019-05-09", 2.2}, {"2020-08-27", 2.2}, {"2021-05-04", 2.4}, {"2022-05-05", 2.6}}));
        QVERIFY(tdh_same(yearly(r, QDate(2022, 6, 1)), {2.0, 2.2, 2.2, 2.4, 2.6}));
        QCOMPARE(trailing(r, QDate(2021, 5, 5)), 2.4);  // not two of them
        QCOMPARE(trailing(r, QDate(2020, 7, 1)), 0.0);  // nothing for more than a year then
        QCOMPARE(trailing(r, QDate(2020, 5, 20)), 2.2); // two weeks late
    }

    void a_year_that_paid_the_same_ends_the_growth() {
        QCOMPARE(streaks({3, 4, 4, 5}).raised, 1);
        QCOMPARE(streaks({3, 4, 4, 5}).kept, 3);
        QCOMPARE(streaks({4, 4, 4}).raised, 0);
        QCOMPARE(streaks({4, 4, 4}).kept, 2);
        QCOMPARE(streaks({5, 4}).kept, 0);
        QCOMPARE(streaks({5}).raised, 0);
        QCOMPARE(streaks({}).kept, 0);
    }

    void from_two_payments_a_year_to_four() {
        const Record r = split_specials(tdh_paid({{"2021-06-15", 2},
                                                  {"2021-12-15", 2},
                                                  {"2022-06-15", 2},
                                                  {"2022-12-15", 2},
                                                  {"2023-03-15", 1.1},
                                                  {"2023-06-15", 1.1},
                                                  {"2023-09-15", 1.1},
                                                  {"2023-12-15", 1.1}}));
        QVERIFY(tdh_same(yearly(r, QDate(2024, 1, 1)), {4, 4, 4.4}));
    }

    void a_suspended_dividend() {
        const Record r = split_specials(tdh_paid({{"2019-06-14", 1},
                                                  {"2019-09-13", 1},
                                                  {"2019-12-13", 1},
                                                  {"2020-03-13", 1},
                                                  {"2022-03-15", 1},
                                                  {"2022-06-15", 1},
                                                  {"2022-09-15", 1},
                                                  {"2022-12-15", 1}}));
        QCOMPARE(trailing(r, QDate(2020, 12, 13)), 2.0); // two of the last twelve months, not four
        QCOMPARE(trailing(r, QDate(2021, 6, 1)), 0.0);
        QCOMPARE(trailing(r, QDate(2022, 7, 1)), 2.0);
        const auto years = yearly(r, QDate(2023, 1, 10));
        QVERIFY(tdh_same(years, {4})); // the year before the break is not the year before
        QCOMPARE(streaks(years).kept, 0);
    }

    void a_dividend_that_stopped_has_no_streak() {
        const Record r = split_specials(
            tdh_paid({{"2017-03-13", 1.0}, {"2018-03-13", 1.1}, {"2019-03-13", 1.2}, {"2020-03-13", 1.3}}));
        QCOMPARE(streaks(yearly(r, QDate(2020, 6, 1))).raised, 3);
        QCOMPARE(streaks(yearly(r, QDate(2021, 3, 25))).raised, 3); // twelve days late
        QVERIFY(yearly(r, QDate(2021, 6, 1)).isEmpty());
        QVERIFY(yearly(r, QDate(2016, 1, 1)).isEmpty()); // before the first
    }

    void a_payment_left_out_is_a_cut() {
        const Record r = split_specials(tdh_paid({{"2022-03-15", 1},
                                                  {"2022-06-15", 1},
                                                  {"2022-09-15", 1},
                                                  {"2022-12-15", 1},
                                                  {"2023-03-15", 1},
                                                  {"2023-06-15", 1},
                                                  {"2023-09-15", 1},
                                                  {"2024-03-15", 1},
                                                  {"2024-06-14", 1},
                                                  {"2024-09-13", 1},
                                                  {"2024-12-13", 1}}));
        QVERIFY(tdh_same(yearly(r, QDate(2025, 1, 1)), {4, 3, 4}));
        QCOMPARE(streaks(yearly(r, QDate(2025, 1, 1))).kept, 1);
    }

    void a_monthly_dividend() {
        QVector<DividendEvent> paid;
        for (int m = 0; m < 30; ++m) // the first or the last days of a month, in turn
            paid.append({QDate(2023, 1, 1).addMonths(m).addDays(m % 2 ? 0 : -1), m < 18 ? 0.25 : 0.26});
        const Record r = split_specials(paid);
        QVERIFY(r.special.isEmpty());
        const auto years = yearly(r, QDate(2025, 6, 10));
        QCOMPARE(years.size(), 2); // the first six months are no year
        QVERIFY(std::abs(years.last() - 12 * 0.26) < 1e-9);
        QVERIFY(std::abs(years.first() - 12 * 0.25) < 1e-9);
    }

    void nothing_paid() {
        const Record r = split_specials(tdh_paid({{"2024-01-02", 0}, {"", 1}}));
        QVERIFY(r.regular.isEmpty() && r.special.isEmpty());
        QCOMPARE(trailing(r, QDate(2024, 6, 1)), 0.0);
        QVERIFY(yearly(r, QDate(2024, 6, 1)).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstDividendHistory)
#include "tst_dividend_history.moc"

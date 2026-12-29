// CreditOutlook: how long a balance lasts. Figures worked out by hand.

#include "services/analytics/CreditOutlook.h"

#include <QtTest>

#include <cmath>

using namespace fincept::services::analytics;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

class TstCreditOutlook : public QObject {
    Q_OBJECT
    const QDate today{2026, 12, 28};

  private slots:
    void a_month_of_use() {
        // 10 a day on every second day from Nov 29 (29 days ago): 15 days, 150 credits, 5 a day.
        QVector<CreditDay> used;
        for (int ago = 29; ago >= 0; ago -= 2)
            used.append({today.addDays(-ago), 10});
        const CreditOutlook o = credit_outlook(used, 30, 100, today, today.addDays(12),
                                               {{QStringLiteral("chat"), 120}, {QStringLiteral("news"), 30}});
        QCOMPARE(o.days, 30);
        QCOMPARE(o.used_days, 15);
        NEAR(o.per_day, 5, 1e-12);
        NEAR(o.days_left, 20, 1e-12);
        NEAR(o.week_per_day, 30.0 / 7, 1e-12); // 5, 3 and 1 day ago
        QCOMPARE(o.days_to_expiry, 12);
        NEAR(o.expiring, 40, 1e-12); // 100 less 12 days of 5
        QCOMPARE(o.largest.name, QStringLiteral("chat"));
        NEAR(o.largest_share, 0.8, 1e-12);
    }

    void the_pace_starts_with_the_first_use() {
        // Ten days old: 40 credits over ten days, not over thirty.
        const CreditOutlook o = credit_outlook({{today.addDays(-9), 30}, {today, 10}}, 30, 8, today, QDate(), {});
        QCOMPARE(o.days, 10);
        NEAR(o.per_day, 4, 1e-12);
        NEAR(o.days_left, 2, 1e-12);
        QVERIFY(std::isnan(o.week_per_day)); // the week is most of the record
        QCOMPARE(o.days_to_expiry, -1);
        QVERIFY(std::isnan(o.expiring));
        QCOMPARE(o.busiest.day, today.addDays(-9));
        NEAR(o.busiest_share, 0.75, 1e-12);
    }

    void too_little_to_say() {
        QVERIFY(std::isnan(credit_outlook({}, 30, 50, today, QDate(), {}).per_day));
        QVERIFY(std::isnan(credit_outlook({{today, 10}, {today.addDays(-2), 5}}, 30, 50, today, QDate(), {}).per_day));
        QVERIFY(std::isnan(credit_outlook({{today.addDays(-20), 10}}, 30, 50, today, QDate(), {}).per_day)); // one day
    }

    void odd_input() {
        const CreditOutlook o = credit_outlook({{today.addDays(-40), 99},
                                                {today.addDays(3), 99},
                                                {QDate(), 99},
                                                {today.addDays(-8), -5},
                                                {today.addDays(-8), 6},
                                                {today, 3}},
                                               30, -2, today, today.addDays(-1), {{QStringLiteral("x"), 0}});
        QCOMPARE(o.used_days, 2);
        NEAR(o.per_day, 1, 1e-12);
        NEAR(o.days_left, 0, 1e-12); // an overdrawn balance
        QCOMPARE(o.days_to_expiry, -1);
        QVERIFY(std::isnan(o.largest_share));
    }

    void used_up_before_it_expires() {
        const CreditOutlook o =
            credit_outlook({{today.addDays(-9), 50}, {today, 50}}, 30, 60, today, today.addDays(30), {});
        NEAR(o.days_left, 6, 1e-12);
        NEAR(o.expiring, 0, 1e-12);
    }
};

QTEST_APPLESS_MAIN(TstCreditOutlook)
#include "tst_credit_outlook.moc"

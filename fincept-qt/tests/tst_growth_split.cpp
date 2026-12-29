// GrowthSplit: the parts add up to the growth, whatever the factors are and in whatever order.

#include "services/equity/GrowthSplit.h"

#include <QtTest>

#include <cmath>
#include <limits>

using namespace fincept::services::equity;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

class TstGrowthSplit : public QObject {
    Q_OBJECT
  private slots:
    void equal_factors_share_equally() {
        const QVector<double> p = split_growth({1.1, 1.1}); // +10 % twice makes +21 %
        QCOMPARE(p.size(), 2);
        NEAR(p.at(0), 0.105, 1e-12);
        NEAR(p.at(1), 0.105, 1e-12);
    }

    void parts_add_up_in_any_order() {
        // 1.2 × 0.9 × 1.05 = 1.134. Worked out in Python: growth × ln(r) ÷ ln(1.134).
        const QVector<double> p = split_growth({1.2, 0.9, 1.05});
        NEAR(p.at(0), 0.194281148646, 1e-11);
        NEAR(p.at(1), -0.112271759653, 1e-11);
        NEAR(p.at(2), 0.051990611007, 1e-11);
        NEAR(p.at(0) + p.at(1) + p.at(2), 0.134, 1e-12);
        const QVector<double> q = split_growth({1.05, 1.2, 0.9});
        NEAR(q.at(1), p.at(0), 1e-12);
        NEAR(q.at(2), p.at(1), 1e-12);
    }

    void one_factor_is_all_of_it() {
        NEAR(split_growth({0.5}).at(0), -0.5, 1e-12);
        NEAR(split_growth({3.0}).at(0), 2.0, 1e-12);
        NEAR(split_growth({1.0}).at(0), 0.0, 1e-15);
    }

    void factors_that_cancel_out_do_not_divide_by_zero() {
        const QVector<double> p = split_growth({2.0, 0.5});
        NEAR(p.at(0), std::log(2.0), 1e-9);
        NEAR(p.at(1), -std::log(2.0), 1e-9);
        const QVector<double> q = split_growth({1 + 1e-12, 1.0});
        NEAR(q.at(0), 1e-12, 1e-15);
    }

    void huge_and_tiny_ratios_stay_exact() {
        const QVector<double> p = split_growth({1e6, 1e-3});
        NEAR(p.at(0) + p.at(1), 999.0, 1e-9);
        QVERIFY(p.at(0) > 0 && p.at(1) < 0);
    }

    void losses_and_gaps_have_no_answer() {
        QVERIFY(split_growth({}).isEmpty());
        QVERIFY(split_growth({1.1, 0.0}).isEmpty());
        QVERIFY(split_growth({-1.1}).isEmpty());
        QVERIFY(split_growth({1.1, std::numeric_limits<double>::quiet_NaN()}).isEmpty());
        QVERIFY(split_growth({std::numeric_limits<double>::infinity()}).isEmpty());
    }

    void split_like_share_counts() {
        for (const double r : {2.0, 1.94, 0.5, 0.52, 10.0, 0.1, 3.05, 1.5, 1.45, 20.4, 13.0})
            QVERIFY2(looks_like_split(r), qPrintable(QString::number(r)));
        for (const double r : {1.0, 0.97, 1.03, 1.3, 0.75, 1.42, 1.7, 0.0, -2.0})
            QVERIFY2(!looks_like_split(r), qPrintable(QString::number(r)));
        QVERIFY(!looks_like_split(std::numeric_limits<double>::quiet_NaN()));
    }
};

QTEST_GUILESS_MAIN(TstGrowthSplit)
#include "tst_growth_split.moc"

// AltInsights: a book of funds per unit paid in, and the break-even occupancy of a property. The
// property figures come from scripts/Analytics/alternateInvestment/real_estate_proforma.py and were
// worked out from its yearly table in Python; each cushion also has to give back that year's cash.

#include "services/alt_investments/AltInsights.h"

#include <QJsonArray>
#include <QtTest>

#include <cmath>

using namespace fincept::services::alt;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

QJsonObject fund(const QString& strategy, int vintage, const QString& currency, double paid_in, double distributed,
                 const QJsonValue& nav) {
    return {{"strategy", strategy}, {"vintage", vintage},         {"currency", currency},
            {"paid_in", paid_in},   {"distributed", distributed}, {"nav", nav}};
}

QJsonObject year(int n, double potential, double other, double vacancy, double fee, double opex, double capex,
                 double debt) {
    const double lost = vacancy * (potential + other);
    const double egi = potential + other - lost;
    return {{"year", n},
            {"potential_rent", potential},
            {"other_income", other},
            {"vacancy", lost},
            {"egi", egi},
            {"mgmt_fee", fee * egi},
            {"opex", opex},
            {"capex", capex},
            {"debt_service", debt},
            {"cfads", egi * (1 - fee) - opex - capex - debt}};
}

} // namespace

class TstAltInsights : public QObject {
    Q_OBJECT
  private slots:
    void a_book_by_strategy_and_vintage() {
        // Amounts in millions. EUR comes first in `pooled`, as the script sorts by currency.
        const QJsonObject book{
            {"pooled", QJsonArray{QJsonObject{{"currency", "EUR"}}, QJsonObject{{"currency", "USD"}}}},
            {"funds", QJsonArray{fund("venture", 2018, "USD", 4.5, 0.6, 5.9), fund("buyout", 2016, "USD", 9, 15, 3.2),
                                 fund("buyout", 2020, "USD", 9, 3, 10.1), fund("venture", 0, "USD", 2.5, 0, 2.1),
                                 fund("real_estate", 2019, "USD", 3, 1, QJsonValue::Null), // no NAV statement
                                 fund("buyout", 2026, "USD", 0, 0, QJsonValue::Null),      // nothing called yet
                                 fund("buyout", 2019, "EUR", 4, 3, 4)}}};
        const QVector<BookValue> all = book_value(book);
        QCOMPARE(all.size(), 2);
        QCOMPARE(all[0].currency, QStringLiteral("EUR"));
        NEAR(all[0].all.multiple(), 1.75, 1e-12);
        NEAR(all[0].all.paid_back(), 0.75, 1e-12);
        const BookValue& b = all[1];
        QCOMPARE(b.all.funds, 4);
        NEAR(b.all.paid_in, 25, 1e-12);
        NEAR(b.all.multiple(), 39.9 / 25, 1e-12);
        NEAR(b.all.gain(), 14.9, 1e-12);
        QCOMPARE(b.unvalued, 1);
        NEAR(b.unvalued_paid_in, 3, 0);
        QCOMPARE(b.not_called, 1);
        QCOMPARE(b.by_strategy.size(), 2); // the fund without a valuation is no 0.33x strategy
        QCOMPARE(b.by_strategy[0].key, QStringLiteral("buyout"));
        QCOMPARE(b.by_strategy[0].funds, 2);
        NEAR(b.by_strategy[0].multiple(), 31.3 / 18, 1e-12);
        NEAR(b.by_strategy[0].paid_back(), 1, 1e-12);
        NEAR(b.by_strategy[1].multiple(), 8.6 / 7, 1e-12);
        NEAR(b.by_strategy[0].gain() + b.by_strategy[1].gain(), b.all.gain(), 1e-12);
        QCOMPARE(b.by_vintage.size(), 4);
        QCOMPARE(b.by_vintage[0].key, QStringLiteral("2016"));
        QCOMPARE(b.by_vintage[2].key, QStringLiteral("2020"));
        QVERIFY(b.by_vintage[3].key.isEmpty());
        NEAR(b.by_vintage[3].multiple(), 0.84, 1e-12);
    }

    void an_empty_book() {
        QVERIFY(book_value({}).isEmpty());
        const QVector<BookValue> b =
            book_value({{"funds", QJsonArray{fund("buyout", 2026, "USD", 0, 0, QJsonValue::Null)}}});
        QCOMPARE(b.size(), 1);
        QCOMPARE(b[0].all.funds, 0);
        QVERIFY(std::isnan(b[0].all.multiple()));
        QVERIFY(b[0].by_strategy.isEmpty());
    }

    void break_even_occupancy_of_a_property() {
        // 5 million bought with 65 % debt at 6.2 %, interest only for two years: years 1 and 3.
        const QJsonObject first = year(1, 620000, 18000, 0.05, 0.04, 175000, 20000, 201500);
        const QJsonObject third = year(3, 657758, 19096.2, 0.05, 0.04, 185657.5, 21218, 238862.90119625579);
        const OccupancyPlan p = occupancy_plan({{"years", QJsonArray{first, third}}});
        QVERIFY(p.has_loan);
        QCOMPARE(p.years.size(), 2);
        NEAR(p.years[0].planned, 95, 1e-9);
        NEAR(p.years[0].break_even, 64.7368077325, 1e-8);
        NEAR(p.years[0].cushion(), 30.2631922675, 1e-8);
        NEAR(p.years[0].may_fall(), 31.8559918605, 1e-8);
        QCOMPARE(p.tightest, 1); // the loan starts to be repaid
        QCOMPARE(p.years[1].year, 3);
        NEAR(p.years[1].break_even, 68.5983531726, 1e-8);
        // The cushion is the year's cash: 638 000 of potential income, 96 % of it kept.
        NEAR(p.years[0].cushion() / 100 * 638000 * 0.96, p.years[0].cash, 1e-6);
        NEAR(p.years[0].cash, 185356, 1e-6);
    }

    void more_debt_than_a_full_house_carries() {
        const OccupancyPlan p = occupancy_plan({{"years", QJsonArray{year(1, 100, 0, 0.1, 0, 50, 0, 60)}}});
        NEAR(p.years[0].break_even, 110, 1e-9);
        NEAR(p.years[0].cushion(), -20, 1e-9);
        NEAR(p.years[0].cash, -20, 1e-9);
        QVERIFY(p.years[0].may_fall() < 0);
    }

    void without_a_loan_only_running_costs_count() {
        const OccupancyPlan p =
            occupancy_plan({{"years", QJsonArray{year(1, 638000, 0, 0.05, 0.04, 175000, 20000, 0)}}});
        QVERIFY(!p.has_loan);
        NEAR(p.years[0].break_even, 31.8377742947, 1e-8);
        NEAR(p.years[0].cushion(), 63.1622257053, 1e-8);
    }

    void unusable_years_are_left_out() {
        QCOMPARE(occupancy_plan({}).tightest, -1);
        QJsonObject no_income = year(1, 0, 0, 0, 0, 10, 0, 0);
        QJsonObject no_debt_figure = year(2, 100, 0, 0.1, 0, 50, 0, 10);
        no_debt_figure.remove(QStringLiteral("debt_service"));
        const OccupancyPlan p =
            occupancy_plan({{"years", QJsonArray{no_income, no_debt_figure, year(3, 100, 0, 0.1, 0, 50, 0, 10)}}});
        QCOMPARE(p.years.size(), 1);
        QCOMPARE(p.years[0].year, 3);
        QCOMPARE(p.tightest, 0);
    }
};

QTEST_APPLESS_MAIN(TstAltInsights)
#include "tst_alt_insights.moc"

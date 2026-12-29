// Unit tests for src/services/equity/IncomeReadings.h with bank statements as Yahoo sends them
// (December 2026, millions).

#include "services/equity/IncomeReadings.h"

#include <QTest>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace income = fincept::services::equity::income;
using income::RevenueKind;

namespace {

QJsonObject tir_statement(std::initializer_list<std::pair<const char*, double>> lines) {
    QJsonObject o;
    for (const auto& line : lines)
        o.insert(QLatin1String(line.first), line.second);
    return o;
}

/// Bank of America: costs by line, no one-off items filed.
QJsonObject tir_bac_2024() {
    return tir_statement({{"Operating Revenue", 105856},
                          {"Selling General And Administration", 49623},
                          {"Salaries And Wages", 40182},
                          {"Occupancy And Equipment", 7289},
                          {"Professional Expense And Contract Services Expense", 2669},
                          {"Other Non Interest Expense", 7231},
                          {"Pretax Income", 33223}});
}

/// Its 2023: a one-off charge that is in the costs already.
QJsonObject tir_bac_2023() {
    return tir_statement({{"Operating Revenue", 102769},
                          {"Selling General And Administration", 49815},
                          {"Occupancy And Equipment", 7164},
                          {"Professional Expense And Contract Services Expense", 2159},
                          {"Other Non Interest Expense", 6707},
                          {"Special Income Charges", -2100},
                          {"Pretax Income", 32530}});
}

QJsonObject tir_with(QJsonObject o, const char* line, double value) {
    o.insert(QLatin1String(line), value);
    return o;
}

} // namespace

class TstIncomeReadings : public QObject {
    Q_OBJECT
  private slots:
    void which_revenue() {
        const auto both = tir_statement({{"Total Revenue", 110}, {"Operating Revenue", 100}});
        QCOMPARE(income::revenue(both).amount, 110.0);
        QCOMPARE(income::revenue(both).kind, RevenueKind::Total);
        QCOMPARE(income::revenue(tir_bac_2024()).amount, 105856.0);
        QCOMPARE(income::revenue(tir_bac_2024()).kind, RevenueKind::Operating);
        const auto parts = tir_statement({{"Net Interest Income", 60}, {"Non Interest Income", 40}});
        QCOMPARE(income::revenue(parts).amount, 100.0);
        QCOMPARE(income::revenue(parts).kind, RevenueKind::Parts);
        // Half of the parts is no revenue.
        const auto half = income::revenue(tir_statement({{"Net Interest Income", 60}}));
        QVERIFY(std::isnan(half.amount));
        QCOMPARE(half.kind, RevenueKind::Missing);
    }

    void what_running_a_bank_costs() {
        QCOMPARE(income::bank_costs(tir_bac_2024()), 66812.0);
        QCOMPARE(income::bank_costs(tir_with(tir_bac_2024(), "Non Interest Expense", 66900)), 66900.0);
        // HSBC names its administration, no staff costs, and a total.
        const auto hsbc = tir_statement(
            {{"Operating Revenue", 71020}, {"Selling General And Administration", 11959}, {"Pretax Income", 29907}});
        QVERIFY(std::isnan(income::bank_costs(hsbc)));
        QCOMPARE(income::bank_costs(tir_with(hsbc, "Operating Expense", 33059)), 33059.0);
        // A total smaller than its lines is not one; one with the interest in it is not the running costs.
        QVERIFY(std::isnan(income::bank_costs(tir_with(hsbc, "Operating Expense", 9000))));
        QVERIFY(std::isnan(income::bank_costs(tir_with(hsbc, "Operating Expense", 90000))));
        QVERIFY(std::isnan(income::bank_costs({})));
    }

    void a_charge_is_a_cost_whatever_its_sign() {
        for (const double filed : {5821.0, -5821.0}) {
            const auto p = income::credit_losses(tir_with(tir_bac_2024(), "Credit Losses Provision", filed));
            QVERIFY(p.filed);
            QCOMPARE(p.cost, 5821.0);
        }
        // One-off items in the costs already ...
        QCOMPARE(income::credit_losses(tir_with(tir_bac_2023(), "Credit Losses Provision", -4394)).cost, 4394.0);
        // ... and beside them: JPMorgan's fiscal 2024.
        const auto jpm = tir_statement({{"Operating Revenue", 169439},
                                        {"Non Interest Expense", 89555},
                                        {"Special Income Charges", 5851},
                                        {"Pretax Income", 75081},
                                        {"Provision For Doubtful Accounts", -10678}});
        QCOMPARE(income::credit_losses(jpm).cost, 10678.0);
    }

    void a_release_is_none_whatever_its_sign() {
        // JPMorgan let 9,256 go in 2021: 121,649 of revenue, 71,343 of costs, 59,562 before tax.
        for (const double filed : {9256.0, -9256.0}) {
            const auto p = income::credit_losses(tir_statement({{"Total Revenue", 121649},
                                                                {"Non Interest Expense", 71343},
                                                                {"Pretax Income", 59562},
                                                                {"Credit Losses Provision", filed}}));
            QCOMPARE(p.cost, -9256.0);
        }
    }

    void not_clear() {
        const auto statement = [](double pretax, double one_off, double provision) {
            return tir_statement({{"Total Revenue", 100},
                                  {"Non Interest Expense", 60},
                                  {"Pretax Income", pretax},
                                  {"Special Income Charges", one_off},
                                  {"Credit Losses Provision", provision}});
        };
        // Nothing is missing, so 5 was neither charged nor released.
        QVERIFY(std::isnan(income::credit_losses(statement(40, 0, 5)).cost));
        QVERIFY(income::credit_losses(statement(40, 0, 5)).filed);
        // 5 are missing; with a one-off charge of 10 beside the costs, 5 too much is there.
        QVERIFY(std::isnan(income::credit_losses(statement(35, -10, 5)).cost));
        QCOMPARE(income::credit_losses(statement(35, 0, 5)).cost, 5.0);
        // Nothing to compare it with.
        const auto alone =
            income::credit_losses(tir_statement({{"Credit Losses Provision", 5}, {"Total Revenue", 100}}));
        QVERIFY(alone.filed && std::isnan(alone.cost));
        // None filed, and none needed.
        QVERIFY(!income::credit_losses(tir_bac_2024()).filed);
        QVERIFY(std::isnan(income::credit_losses(tir_bac_2024()).cost));
        QCOMPARE(income::credit_losses(statement(40, 0, 0)).cost, 0.0);
    }
};

QTEST_GUILESS_MAIN(TstIncomeReadings)
#include "tst_income_readings.moc"

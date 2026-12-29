// Unit tests for src/services/equity/ProfileReadings.h (a figure the source did not send is not a
// negative one, and a bank's cash flow is not its own) and ReportReactions.h.

#include "services/equity/ProfileReadings.h"
#include "services/equity/ReportReactions.h"

#include <QTest>

#include <cmath>
#include <limits>

using namespace fincept::services::equity;
using namespace fincept::services::equity::readings;

namespace {

CashFlow tpr_read(double free, double operating, const char* industry = "Software - Application",
                  const char* sector = "Technology") {
    return cash_flow(free, operating, QLatin1String(sector), QLatin1String(industry));
}

} // namespace

class TstProfileReadings : public QObject {
    Q_OBJECT
  private slots:
    void both_figures_reported() {
        QCOMPARE(tpr_read(8e9, 11e9), CashFlow::Strong);
        QCOMPARE(tpr_read(-2e9, 5e9), CashFlow::Reinvesting);
        QCOMPARE(tpr_read(-3e9, -1e9), CashFlow::Burning);
        // Yahoo works out free cash flow its own way: above zero, it does not undo a loss of cash in operations.
        QCOMPARE(tpr_read(1e8, -4e8), CashFlow::Burning);
    }

    void a_missing_figure_is_not_a_negative_one() {
        QCOMPARE(tpr_read(0.0, 5e9), CashFlow::OperatingOnly); // was "FCF is negative (heavy investment)"
        QCOMPARE(tpr_read(-2e9, 0.0), CashFlow::FreeNegative); // was "Operations are consuming cash"
        QCOMPARE(tpr_read(2e9, 0.0), CashFlow::Strong);
        QCOMPARE(tpr_read(0.0, -5e8), CashFlow::Burning);
        QCOMPARE(tpr_read(0.0, 0.0), CashFlow::NotReported);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        QCOMPARE(tpr_read(nan, 5e9), CashFlow::OperatingOnly);
        QCOMPARE(tpr_read(nan, nan), CashFlow::NotReported);
    }

    void banks_insurers_and_brokers_are_not_judged() {
        for (const char* industry : {"Banks - Diversified", "Banks - Regional", "Insurance - Life", "Capital Markets",
                                     "Mortgage Finance", "Financial Conglomerates"}) {
            QCOMPARE(tpr_read(0.0, -4.2e10, industry, "Financial Services"), CashFlow::ClientMoney);
            QCOMPARE(tpr_read(3e10, 4e10, industry, "Financial Services"), CashFlow::ClientMoney);
        }
        QCOMPARE(tpr_read(0.0, -4.2e10, "", "Financial Services"), CashFlow::ClientMoney); // which kind is not said
        QCOMPARE(tpr_read(0.0, 0.0, "Banks - Regional", "Financial Services"), CashFlow::NotReported);
    }

    void other_financial_companies_are() {
        QCOMPARE(tpr_read(2e10, 2.2e10, "Credit Services", "Financial Services"), CashFlow::Strong); // a card network
        QCOMPARE(tpr_read(-7e9, -7e9, "Credit Services", "Financial Services"), CashFlow::ClientMoney); // loans made
        QCOMPARE(tpr_read(4e9, 5e9, "Financial Data & Stock Exchanges", "Financial Services"), CashFlow::Strong);
        QCOMPARE(tpr_read(-1e8, -1e8, "Insurance Brokers", "Financial Services"), CashFlow::Burning);
    }

    void a_report_day_that_was_picked_for_its_move_is_not_averaged() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-12; };
        const ReactionAverages a = average_reactions({{0.04, 0.03, 0.06, false},
                                                      {-0.02, -0.01, nan, false},
                                                      {0.15, 0.14, 0.20, true}, // was in all three
                                                      {nan, nan, nan, true}});
        QCOMPARE(a.day.count, 2);
        QVERIFY(near(a.day.mean, 0.01) && near(a.day.mean_size, 0.03));
        QVERIFY(near(a.day_less_index.mean, 0.01));
        QCOMPARE(a.week.count, 1);
        QVERIFY(near(a.week.mean, 0.06));
        QCOMPARE(a.left_out, 1);

        const ReactionAverages none = average_reactions({{0.15, nan, nan, true}});
        QCOMPARE(none.day.count, 0);
        QVERIFY(std::isnan(none.day.mean));
        QCOMPARE(none.left_out, 1);
    }

    void a_smaller_loss_is_an_upward_revision() {
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-9; };
        QVERIFY(near(revision_pct(-0.80, -1.00), 20.0)); // was -20 %
        QVERIFY(near(revision_pct(-1.50, -1.00), -50.0));
        QVERIFY(near(revision_pct(1.10, 1.00), 10.0));
        QVERIFY(near(revision_pct(0.75, 1.00), -25.0));
        QVERIFY(near(revision_pct(0.0, -1.00), 100.0));
        QVERIFY(std::isnan(revision_pct(0.05, -0.10)));
        QVERIFY(std::isnan(revision_pct(-0.05, 0.10)));
        QVERIFY(std::isnan(revision_pct(1.0, 0.0)));
        QVERIFY(std::isnan(revision_pct(std::numeric_limits<double>::quiet_NaN(), 1.0)));
    }
};

QTEST_GUILESS_MAIN(TstProfileReadings)
#include "tst_profile_readings.moc"

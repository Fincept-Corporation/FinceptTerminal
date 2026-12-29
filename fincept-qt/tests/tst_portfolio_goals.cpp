// Unit tests for src/services/portfolio/PortfolioGoals.h: goals count down to their date, keep the
// return they were planned with, and goals saved with a number of years get their date.

#include "services/portfolio/PortfolioGoals.h"

#include <QtTest>

using namespace fincept::portfolio;

class TstPortfolioGoals : public QObject {
    Q_OBJECT

  private slots:
    void whole_months();
    void projection_by_hand();
    void a_goal_counts_down();
    void goals_saved_with_years_get_a_date();
};

void TstPortfolioGoals::whole_months() {
    QCOMPARE(months_between(QDate(2026, 12, 28), QDate(2031, 12, 28)), 60);
    QCOMPARE(months_between(QDate(2026, 12, 28), QDate(2031, 12, 27)), 59);
    QCOMPARE(months_between(QDate(2026, 1, 31), QDate(2026, 2, 28)), 1); // the month's last day
    QCOMPARE(months_between(QDate(2026, 1, 31), QDate(2026, 2, 27)), 0);
    QCOMPARE(months_between(QDate(2026, 5, 1), QDate(2026, 5, 1)), 0);
    QCOMPARE(months_between(QDate(2026, 5, 2), QDate(2026, 5, 1)), 0);
}

void TstPortfolioGoals::projection_by_hand() {
    // 10 % of 100,000 at 21 % a year for two years: 10,000 x 1.21^2 = 14,641.
    SavingsGoal g{QStringLiteral("House"), 20000, QDate(2028, 6, 1), 0, 10, 21.0};
    GoalProjection p = project_goal(g, 100000, 21, QDate(2026, 6, 1));
    QCOMPARE(p.months, 24);
    QCOMPARE(p.start, 10000.0);
    QCOMPARE(p.projected, 14641.0);
    QCOMPARE(p.funded_pct, 50.0);
    QCOMPARE(p.projected_pct, 73.205);
    // Saving what it asks for reaches the target exactly.
    g.monthly = *p.required_monthly;
    QCOMPARE(project_goal(g, 100000, 21, QDate(2026, 6, 1)).projected, 20000.0);
    // Without growth: 5,359 short over 24 months.
    g.monthly = 100;
    p = project_goal(g, 100000, 0, QDate(2026, 6, 1));
    QCOMPARE(p.projected, 12400.0);
    QCOMPARE(*p.required_monthly, 10000.0 / 24);
    // The date has come: what is there is there.
    p = project_goal(g, 100000, 21, QDate(2028, 6, 1));
    QCOMPARE(p.months, 0);
    QCOMPARE(p.projected, 10000.0);
    QVERIFY(!p.required_monthly);
    QCOMPARE(project_goal(g, std::nan(""), 21, QDate(2026, 6, 1)).start, 0.0);
}

void TstPortfolioGoals::a_goal_counts_down() {
    const QVector<SavingsGoal> saved = {{QStringLiteral("Car"), 12000, QDate(2031, 1, 15), 200, 0, 0.0}};
    bool dated = true;
    const auto later = goals_from_json(goals_to_json(saved, QDate(2026, 1, 15)), QDate(2029, 1, 15), &dated);
    QVERIFY(!dated);
    QCOMPARE(later.size(), 1);
    QCOMPARE(later[0].due, saved[0].due);
    QCOMPARE(later[0].annual_return.value_or(-1), 0.0);
    // Three years on, 24 of the 60 months are left: 200 a month no longer make 12,000.
    QCOMPARE(project_goal(later[0], 0, 0, QDate(2026, 1, 15)).projected, 12000.0);
    QCOMPARE(project_goal(later[0], 0, 0, QDate(2029, 1, 15)).projected, 4800.0);
}

void TstPortfolioGoals::goals_saved_with_years_get_a_date() {
    const QString old = QStringLiteral(R"([{"name":"House","target":100000,"years":5,"monthly":1000,"alloc":10}])");
    bool dated = false;
    const auto goals = goals_from_json(old, QDate(2025, 3, 1), &dated);
    QVERIFY(dated);
    QCOMPARE(goals[0].due, QDate(2030, 3, 1)); // counted from the day it was saved, not from today
    QVERIFY(!goals[0].annual_return);
    QCOMPARE(goals[0].monthly, 1000.0);
    // Earlier versions read years: what is left, rounded, never 0.
    const QString text = goals_to_json(goals, QDate(2026, 12, 28));
    QCOMPARE(QJsonDocument::fromJson(text.toUtf8()).array()[0].toObject()["years"].toInt(), 3);
    QVERIFY(goals_from_json(QStringLiteral("not json"), QDate(2025, 3, 1)).isEmpty());
}

QTEST_GUILESS_MAIN(TstPortfolioGoals)
#include "tst_portfolio_goals.moc"

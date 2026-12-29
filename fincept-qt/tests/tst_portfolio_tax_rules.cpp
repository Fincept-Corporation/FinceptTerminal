// Unit tests for src/services/portfolio/PortfolioTaxRules.h: tax years that do not start on
// 1 January, holding periods counted in calendar months, and what is kept of the user's choice.

#include "services/portfolio/PortfolioTaxRules.h"

#include <QtTest>

using namespace fincept::portfolio;

class TstPortfolioTaxRules : public QObject {
    Q_OBJECT

  private slots:
    void more_than_twelve_months();
    void days_and_no_rule();
    void tax_years();
    void choices_are_kept();
};

void TstPortfolioTaxRules::more_than_twelve_months() {
    const HoldingRule year;                                                 // more than 12 months
    QVERIFY(!held_long_term(year, QDate(2023, 1, 15), QDate(2024, 1, 15))); // exactly one year
    QVERIFY(held_long_term(year, QDate(2023, 1, 15), QDate(2024, 1, 16)));
    // Across 29 February a year has 366 days: 365 days would have said "long-term" a day early.
    QVERIFY(!held_long_term(year, QDate(2023, 3, 1), QDate(2024, 3, 1)));
    QVERIFY(held_long_term(year, QDate(2023, 3, 1), QDate(2024, 3, 2)));
    // Bought on the last day of a month: from the first day of the month after next year's.
    QCOMPARE(first_long_term_day(year, QDate(2023, 1, 31)), QDate(2024, 2, 1));
    QCOMPARE(first_long_term_day(year, QDate(2023, 2, 28)), QDate(2024, 3, 1));
    QCOMPARE(first_long_term_day(year, QDate(2024, 2, 29)), QDate(2025, 3, 1));
    const HoldingRule two_years{HoldingRule::Unit::Months, 24};
    QVERIFY(!held_long_term(two_years, QDate(2023, 6, 1), QDate(2025, 6, 1)));
    QVERIFY(held_long_term(two_years, QDate(2023, 6, 1), QDate(2025, 6, 2)));
    QVERIFY(!held_long_term(year, {}, QDate(2025, 6, 2)));
}

void TstPortfolioTaxRules::days_and_no_rule() {
    const HoldingRule days{HoldingRule::Unit::Days, 180};
    QVERIFY(!held_long_term(days, QDate(2025, 1, 1), QDate(2025, 6, 30))); // 180 days
    QVERIFY(held_long_term(days, QDate(2025, 1, 1), QDate(2025, 7, 1)));
    const HoldingRule none{HoldingRule::Unit::None, 0};
    QVERIFY(!held_long_term(none, QDate(1990, 1, 1), QDate(2025, 1, 1)));
    QVERIFY(!first_long_term_day(none, QDate(1990, 1, 1)).isValid());
    QVERIFY(none == (HoldingRule{HoldingRule::Unit::None, 12}));
    QVERIFY(!(HoldingRule{HoldingRule::Unit::Days, 0}).valid());
}

void TstPortfolioTaxRules::tax_years() {
    const TaxRules calendar;
    QCOMPARE(tax_year_of(calendar, QDate(2025, 1, 1)), 2025);
    QCOMPARE(tax_year_label(calendar, 2025), QStringLiteral("2025"));
    TaxRules uk;
    uk.start_month = 4;
    uk.start_day = 6;
    QCOMPARE(tax_year_of(uk, QDate(2026, 4, 5)), 2025); // the last day of 2025/26
    QCOMPARE(tax_year_of(uk, QDate(2026, 4, 6)), 2026);
    QCOMPARE(tax_year_label(uk, 2025), QStringLiteral("2025/26"));
    QCOMPARE(tax_year_label(uk, 1999), QStringLiteral("1999/00"));
    TaxRules india;
    india.start_month = 4;
    QCOMPARE(tax_year_of(india, QDate(2026, 3, 31)), 2025);
    QCOMPARE(tax_year_of(india, QDate(2026, 4, 1)), 2026);
}

void TstPortfolioTaxRules::choices_are_kept() {
    TaxRules r = tax_rules_from_json({}, 365);
    QVERIFY(!r.long_term_chosen && !r.year_chosen);
    QVERIFY(r.long_term == HoldingRule{}); // 365 days was a default: one year is what it meant
    QCOMPARE(tax_rules_to_json(r), QStringLiteral("{}"));
    // Another number of days was somebody's choice.
    QVERIFY(tax_rules_from_json({}, 730).long_term == (HoldingRule{HoldingRule::Unit::Days, 730}));
    QVERIFY(tax_rules_from_json({}, 730).long_term_chosen);

    r.start_month = 4;
    r.start_day = 6;
    r.year_chosen = true;
    TaxRules back = tax_rules_from_json(tax_rules_to_json(r), 365);
    QVERIFY(back.year_chosen && !back.long_term_chosen);
    QCOMPARE(back.start_month, 4);
    QCOMPARE(back.start_day, 6);
    for (const HoldingRule& rule :
         {HoldingRule{HoldingRule::Unit::Months, 24}, HoldingRule{HoldingRule::Unit::Days, 365},
          HoldingRule{HoldingRule::Unit::None, 0}}) {
        r.long_term = rule;
        r.long_term_chosen = true;
        back = tax_rules_from_json(tax_rules_to_json(r), 365);
        QVERIFY(back.long_term == rule);
        QVERIFY(back.long_term_chosen);
    }
    // Unreadable: assumed again, and shown as assumed.
    back = tax_rules_from_json(QStringLiteral(R"({"long_term":"xm","year_start":"13-01"})"), 365);
    QVERIFY(!back.long_term_chosen && !back.year_chosen);
    QVERIFY(back.long_term == HoldingRule{});
    QCOMPARE(back.start_month, 1);
}

QTEST_GUILESS_MAIN(TstPortfolioTaxRules)
#include "tst_portfolio_tax_rules.moc"

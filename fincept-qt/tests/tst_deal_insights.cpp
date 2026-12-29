// DealInsights: the parts of an LBO's gain and the prices paid. The three buyouts are results of
// scripts/Analytics/corporateFinance/lbo/lbo_model.py; their parts were worked out from its figures
// in Python. The deals are small enough to check by hand.

#include "services/ma_analytics/DealInsights.h"

#include <QJsonArray>
#include <QtTest>

#include <cmath>

using namespace fincept::services::ma;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

struct Exit {
    double multiple;
    double equity;
};

/// The fields of an `lbo_model.py build` result this reads.
QJsonObject model(double entry_ebitda, double entry_multiple, double debt, double exit_ebitda, double net_debt,
                  int years, const QVector<Exit>& exits, double exit_equity, double irr) {
    QJsonObject scenarios;
    for (const Exit& e : exits)
        scenarios.insert(QString::number(e.multiple, 'f', 1), QJsonObject{{"exit_multiple", e.multiple},
                                                                          {"exit_ebitda", exit_ebitda},
                                                                          {"exit_net_debt", net_debt},
                                                                          {"exit_equity_value", e.equity}});
    return {
        {"transaction_summary",
         QJsonObject{{"entry_ebitda", entry_ebitda}, {"entry_multiple", entry_multiple}, {"holding_period", years}}},
        {"capital_structure", QJsonObject{{"leverage_metrics", QJsonObject{{"total_debt", debt}}}}},
        {"exit_scenarios", scenarios},
        {"returns", QJsonObject{{"entry_equity", entry_ebitda * entry_multiple - debt},
                                {"exit_equity", exit_equity},
                                {"irr_pct", irr}}},
        {"assumptions", QJsonObject{{"target_irr_pct", 20.0}}}};
}

PaidDeal deal(int year, const QString& industry, double premium, double multiple, bool verified = true) {
    PaidDeal d;
    d.verified = verified;
    d.year = year;
    d.industry = industry;
    d.premium = premium;
    d.ev_ebitda = multiple;
    return d;
}

const double kBlank = qQNaN();

} // namespace

class TstDealInsights : public QObject {
    Q_OBJECT
  private slots:
    void the_parts_add_up_to_the_gain() {
        // 100 EBITDA at 10x with 550 debt, 8 % growth, sold at 11x after five years.
        const LboBridge b = lbo_bridge(model(100, 10, 550, 146.9328076800, 281.4279841086, 5, {{11, 1334.8329003714}},
                                             1334.8329003714, 24.2919145));
        QVERIFY(b.ok);
        NEAR(b.equity_in, 450, 1e-9);
        NEAR(b.growth, 469.3280768000, 1e-6);
        NEAR(b.multiple, 146.9328076800, 1e-6);
        NEAR(b.debt, 268.5720158914, 1e-6);
        QCOMPARE(b.lenders, 0.0);
        NEAR(b.growth + b.multiple + b.debt, b.gain(), 1e-6);
        NEAR(b.gain(), 884.8329003714, 1e-6);
        NEAR(b.moic, 2.966295334, 1e-6);
        NEAR(b.irr, 24.2919145, 1e-9);
        NEAR(b.flat_moic, 2.6397779838, 1e-6);
        NEAR(b.flat_irr, 21.4265009520, 1e-6);
        NEAR(b.break_even_multiple, 4.9779759582, 1e-6);
        NEAR(b.target_multiple, 9.5361410854, 1e-6);
    }

    void lenders_bear_what_the_equity_cannot() {
        // Shrinking, sold at half the multiple: the sale leaves 685 of the debt unpaid.
        const LboBridge b = lbo_bridge(model(100, 10, 850, 52.7731916800, 948.8128593920, 5, {{5, 0}}, 0, -100));
        QVERIFY(b.ok);
        NEAR(b.growth, -472.2680832000, 1e-6);
        NEAR(b.multiple, -263.8659584000, 1e-6);
        NEAR(b.debt, -98.8128593920, 1e-6); // no cash left: the debt grew
        NEAR(b.lenders, 684.9469009920, 1e-6);
        NEAR(b.growth + b.multiple + b.debt + b.lenders, -150, 1e-6);
        QCOMPARE(b.moic, 0.0);
        QCOMPARE(b.flat_moic, 0.0);
        NEAR(b.flat_irr, -100, 1e-9);
        NEAR(b.break_even_multiple, 20.8214213394, 1e-6);
    }

    void an_unchanged_multiple_adds_nothing() {
        const LboBridge b = lbo_bridge(
            model(100, 9, 500, 121.5506250000, 278.1682405000, 4, {{9, 815.7873845}}, 815.7873845, 19.5031212));
        QVERIFY(b.ok);
        QCOMPARE(b.multiple, 0.0);
        NEAR(b.growth, 193.9556250, 1e-6);
        NEAR(b.debt, 221.8317595, 1e-6);
        NEAR(b.flat_irr, 19.5031212063, 1e-6);
        NEAR(b.target_multiple, 9.1123204056, 1e-6);
    }

    void of_several_exits_the_middle_one_is_meant() {
        const double ebitda = 146.9328076800, net = 281.4279841086;
        const auto equity = [&](double multiple) { return ebitda * multiple - net; };
        const LboBridge b = lbo_bridge(model(100, 10, 550, ebitda, net, 5,
                                             {{12, equity(12)}, {8, equity(8)}, {10, equity(10)}}, equity(10), 21.4));
        QVERIFY(b.ok);
        QCOMPARE(b.exit_multiple, 10.0);
        QCOMPARE(b.multiple, 0.0);
    }

    void says_nothing_when_figures_are_missing_or_do_not_add_up() {
        QVERIFY(!lbo_bridge({}).ok);
        QJsonObject m = model(100, 10, 550, 146.93, 281.43, 5, {{11, 1335.8}}, 1335.8, 24.3);
        QVERIFY(!lbo_bridge(m).ok); // the parts give 1334.8
        m = model(100, 10, 550, 146.9328076800, 281.4279841086, 5, {{11, 1334.8329003714}}, 1334.8329003714, 24.3);
        m.remove(QStringLiteral("capital_structure"));
        QVERIFY(!lbo_bridge(m).ok);
        QVERIFY(!lbo_bridge(model(100, 10, 1000, 120, 500, 5, {{10, 700}}, 700, 0)).ok); // no equity went in
    }

    void a_row_of_the_database() {
        PaidDeal d = paid_deal({{"verified", 1},
                                {"deal_status", "Completed"},
                                {"announcement_date", "2026-03-04"},
                                {"industry", "  Health  care "},
                                {"premium_1day", 32.5},
                                {"ev_ebitda", "14.2"}});
        QVERIFY(d.verified && !d.called_off);
        QCOMPARE(d.year, 2026);
        QCOMPARE(d.industry, QStringLiteral("Health care"));
        NEAR(d.premium, 32.5, 0);
        NEAR(d.ev_ebitda, 14.2, 0);
        d = paid_deal({{"verified", 0},
                       {"deal_status", "terminated"},
                       {"announcement_date", QJsonValue::Null},
                       {"premium_1day", QJsonValue::Null},
                       {"ev_ebitda", ""}});
        QVERIFY(!d.verified && d.called_off);
        QCOMPARE(d.year, 0);
        QVERIFY(std::isnan(d.premium) && std::isnan(d.ev_ebitda));
    }

    void blanks_are_left_out_not_counted_as_zero() {
        QVector<PaidDeal> deals{
            deal(2026, "Energy", 10, 5), deal(2026, "energy", 20, 7),          deal(2026, "Energy", 30, kBlank),
            deal(2025, "Energy", 40, 9), deal(2025, "Energy", kBlank, 11),     deal(2025, "Media", -5, -3),
            deal(0, "", 60, 13),         deal(2026, "Energy", 900, 99, false),
        };
        deals.append(deal(2026, "Media", 77, 77));
        deals.last().called_off = true;
        const PricesPaid p = prices_paid(deals);
        QCOMPARE(p.listed, 9);
        QCOMPARE(p.unverified, 1);
        QCOMPARE(p.called_off, 1);
        QCOMPARE(p.all.deals, 7);
        QCOMPARE(p.no_premium, 1);
        QCOMPARE(p.no_multiple, 1);
        QCOMPARE(p.no_earnings, 1);
        QCOMPARE(p.no_industry, 1);
        QCOMPARE(p.no_year, 1);
        // Premiums -5 10 20 30 40 60: median 25, quartiles 12.5 and 37.5.
        QCOMPARE(p.all.premium.deals, 6);
        NEAR(p.all.premium.median, 25, 1e-12);
        NEAR(p.all.premium.q1, 12.5, 1e-12);
        NEAR(p.all.premium.q3, 37.5, 1e-12);
        NEAR(p.all.premium.low, -5, 0);
        // Multiples 5 7 9 11 13: the negative one says nothing.
        QCOMPARE(p.all.ev_ebitda.deals, 5);
        NEAR(p.all.ev_ebitda.median, 9, 1e-12);
        QCOMPARE(p.by_industry.size(), 2);
        QCOMPARE(p.by_industry[0].name, QStringLiteral("Energy")); // one industry in two spellings
        QCOMPARE(p.by_industry[0].deals, 5);
        NEAR(p.by_industry[0].premium.median, 25, 1e-12);
        QCOMPARE(p.by_industry[1].premium.deals, 1);
        QVERIFY(std::isnan(p.by_industry[1].premium.q1)); // one deal has no middle half
        QCOMPARE(p.by_industry[1].ev_ebitda.deals, 0);
        QVERIFY(std::isnan(p.by_industry[1].ev_ebitda.median));
        QCOMPARE(p.by_year.size(), 2);
        QCOMPARE(p.by_year[0].name, QStringLiteral("2026"));
        QCOMPARE(p.by_year[0].premium.deals, 3);
        NEAR(p.by_year[0].premium.median, 20, 1e-12);
        QVERIFY(std::isnan(p.by_year[0].premium.q3));
        QCOMPARE(p.by_year[1].deals, 3);
    }

    void no_deals() {
        const PricesPaid p = prices_paid({});
        QCOMPARE(p.all.deals, 0);
        QVERIFY(std::isnan(p.all.premium.median));
        QVERIFY(p.by_industry.isEmpty() && p.by_year.isEmpty());
        QCOMPARE(prices_paid({deal(2026, "Energy", 10, 5, false)}).all.deals, 0);
    }
};

QTEST_APPLESS_MAIN(TstDealInsights)
#include "tst_deal_insights.moc"

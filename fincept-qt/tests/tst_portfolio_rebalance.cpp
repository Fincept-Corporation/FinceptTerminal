// plan_rebalance() — the trades that move a book to optimised weights. Every expected
// number is worked out by hand in the test that uses it.
#include "services/portfolio/PortfolioRebalance.h"

#include <QtTest>

using namespace fincept::portfolio;

namespace {

RebalancePosition tpr_pos(const char* symbol, double quantity, double market_value, bool whole = true) {
    RebalancePosition p;
    p.symbol = QString::fromLatin1(symbol);
    p.quantity = quantity;
    p.market_value = market_value;
    p.whole_units = whole;
    return p;
}

QHash<QString, double> tpr_target(std::initializer_list<std::pair<const char*, double>> weights) {
    QHash<QString, double> t;
    for (const auto& w : weights)
        t.insert(QString::fromLatin1(w.first), w.second);
    return t;
}

bool tpr_near(double a, double b, double tol = 1e-9) {
    return std::isfinite(a) && std::abs(a - b) <= tol;
}

} // namespace

class TestPortfolioRebalance : public QObject {
    Q_OBJECT
  private slots:

    void foreign_holding_is_traded_at_its_base_value() {
        // Rupee book of 1,000,000: 20 AAPL at $230 with the dollar at 85 = 20 × 19,550 = 391,000
        // (39.1 %) and 435 RELIANCE.NS at 1,400 = 609,000 (60.9 %).
        // AAPL to 49.1 % = +100,000 = 5.115 shares → 5, worth 97,750. (100,000 / 230 would be 435.)
        // RELIANCE to 50.9 % = −100,000 = −71.43 shares → −71, worth −99,400.
        const auto plan = plan_rebalance({tpr_pos("AAPL", 20, 391000), tpr_pos("RELIANCE.NS", 435, 609000)},
                                         tpr_target({{"AAPL", 0.491}, {"RELIANCE.NS", 0.509}}));
        QCOMPARE(plan.lines.size(), 2);
        QVERIFY(tpr_near(plan.base_value, 1000000));
        QCOMPARE(plan.lines[0].action, RebalanceAction::Buy);
        QCOMPARE(plan.lines[0].quantity, 5.0);
        QVERIFY(tpr_near(plan.lines[0].value, 97750, 1e-6));
        QCOMPARE(plan.lines[1].action, RebalanceAction::Sell);
        QCOMPARE(plan.lines[1].quantity, -71.0);
        QVERIFY(tpr_near(plan.lines[1].value, -99400, 1e-6));
        QVERIFY(tpr_near(plan.net_value, -1650, 1e-6)); // rounding frees 1,650
        QVERIFY(tpr_near(plan.turnover, 0.10));
    }

    void pence_quote() {
        // 1,000 VOD.L at 75p = £750 and 5 HSBA.L-like shares at £50 = £250. VOD to 50 % = −£250 at
        // £0.75 a share = −333.33 → −333 shares, £249.75 (dividing by the 75 of the quote gives −3).
        const auto plan = plan_rebalance({tpr_pos("VOD.L", 1000, 750), tpr_pos("BIG.L", 5, 250)},
                                         tpr_target({{"VOD.L", 0.5}, {"BIG.L", 0.5}}));
        QCOMPARE(plan.lines[0].quantity, -333.0);
        QVERIFY(tpr_near(plan.lines[0].value, -249.75, 1e-9));
        QCOMPARE(plan.lines[1].quantity, 5.0);
    }

    void closing_a_position_sells_exactly_what_is_held() {
        // The weights are of the holdings, so tracked cash cannot turn "to zero" into a double sale.
        const auto plan = plan_rebalance({tpr_pos("AAA", 10, 1000), tpr_pos("BBB", 10, 1000)},
                                         tpr_target({{"AAA", 1e-17}, {"BBB", 1.0}}));
        QCOMPARE(plan.lines[0].quantity, -10.0);
        QCOMPARE(plan.lines[0].target_weight, 0.0);
        QCOMPARE(plan.lines[1].quantity, 10.0);
        QVERIFY(tpr_near(plan.net_value, 0.0));
        // Fractional position: no dust left behind.
        const auto coin = plan_rebalance({tpr_pos("BTC-USD", 0.12345678, 9000, false), tpr_pos("BBB", 10, 1000)},
                                         tpr_target({{"BTC-USD", 3e-17}, {"BBB", 1.0}}));
        QCOMPARE(coin.lines[0].quantity, -0.12345678);
    }

    void holding_without_history_keeps_its_place() {
        // 4,000 / 4,000 / 2,000, the last one unknown to the optimiser. Its 75 / 25 split applies to
        // the other 80 %: targets 60 % and 20 %, i.e. +2,000 and −2,000. Unscaled the list would buy
        // 3,500 and sell 1,500 — 2,000 nobody has.
        const auto plan = plan_rebalance({tpr_pos("AAA", 40, 4000), tpr_pos("BBB", 40, 4000), tpr_pos("NEW", 20, 2000)},
                                         tpr_target({{"AAA", 0.75}, {"BBB", 0.25}}));
        QVERIFY(tpr_near(plan.kept_weight, 0.2));
        QVERIFY(tpr_near(plan.lines[0].target_weight, 0.6));
        QCOMPARE(plan.lines[0].quantity, 20.0);
        QVERIFY(tpr_near(plan.lines[1].target_weight, 0.2));
        QCOMPARE(plan.lines[1].quantity, -20.0);
        QCOMPARE(plan.lines[2].action, RebalanceAction::NoHistory);
        QVERIFY(tpr_near(plan.lines[2].target_weight, 0.2));
        QCOMPARE(plan.lines[2].quantity, 0.0);
        QVERIFY(tpr_near(plan.net_value, 0.0));
        double total = 0;
        for (const auto& l : plan.lines)
            total += l.target_weight;
        QVERIFY(tpr_near(total, 1.0));
    }

    void unvalued_holding_has_no_weight_and_no_trade() {
        const auto plan =
            plan_rebalance({tpr_pos("AAA", 10, 1000), tpr_pos("GONE", 5, kAbsent), tpr_pos("BBB", 30, 3000)},
                           tpr_target({{"AAA", 0.5}, {"BBB", 0.5}}));
        QVERIFY(tpr_near(plan.base_value, 4000));
        QCOMPARE(plan.lines[1].action, RebalanceAction::NotValued);
        QVERIFY(std::isnan(plan.lines[1].current_weight));
        QCOMPARE(plan.lines[1].quantity, 0.0);
        QCOMPARE(plan.lines[0].quantity, 10.0); // 25 % → 50 % of 4,000
        QCOMPARE(plan.lines[2].quantity, -10.0);
    }

    void whole_and_fractional_units() {
        // One share worth 600,000 in a 1,000,000 book, to 50 %: −100,000 is a sixth of a share.
        auto plan = plan_rebalance({tpr_pos("BRK-A", 1, 600000), tpr_pos("BBB", 4000, 400000)},
                                   tpr_target({{"BRK-A", 0.5}, {"BBB", 0.5}}));
        QCOMPARE(plan.lines[0].action, RebalanceAction::BelowOneUnit);
        QCOMPARE(plan.lines[0].quantity, 0.0);
        QCOMPARE(plan.lines[1].quantity, 1000.0);
        QVERIFY(tpr_near(plan.net_value, 100000)); // the buy is not funded by a sale: reported, not hidden
        // The same value held as a coin can be cut.
        plan = plan_rebalance({tpr_pos("BTC-USD", 1, 600000, false), tpr_pos("BBB", 4000, 400000)},
                              tpr_target({{"BTC-USD", 0.5}, {"BBB", 0.5}}));
        QVERIFY(tpr_near(plan.lines[0].quantity, -1.0 / 6.0));
        QVERIFY(tpr_near(plan.lines[0].value, -100000, 1e-6));
    }

    void small_changes_are_not_traded() {
        // 50.0 → 50.4 % is below half a percentage point; 50 → 50.6 % is not.
        auto plan = plan_rebalance({tpr_pos("AAA", 500, 50000), tpr_pos("BBB", 500, 50000)},
                                   tpr_target({{"AAA", 0.504}, {"BBB", 0.496}}));
        QCOMPARE(plan.lines[0].action, RebalanceAction::Hold);
        QCOMPARE(plan.lines[0].quantity, 0.0);
        plan = plan_rebalance({tpr_pos("AAA", 500, 50000), tpr_pos("BBB", 500, 50000)},
                              tpr_target({{"AAA", 0.506}, {"BBB", 0.494}}));
        QCOMPARE(plan.lines[0].quantity, 6.0);
        QCOMPARE(plan.lines[1].quantity, -6.0);
    }

    void empty_and_degenerate_books() {
        QVERIFY(plan_rebalance({}, {}).lines.isEmpty());
        const auto nothing = plan_rebalance({tpr_pos("AAA", 10, kAbsent)}, tpr_target({{"AAA", 1.0}}));
        QCOMPARE(nothing.lines[0].action, RebalanceAction::NotValued);
        QCOMPARE(nothing.base_value, 0.0);
        // The optimiser saw none of the valued holdings: everything keeps its place.
        const auto kept = plan_rebalance({tpr_pos("AAA", 10, 1000)}, {});
        QCOMPARE(kept.lines[0].action, RebalanceAction::NoHistory);
        QVERIFY(tpr_near(kept.kept_weight, 1.0));
        QCOMPARE(kept.net_value, 0.0);
        // A NaN target is "not seen", never a trade.
        const auto nan = plan_rebalance({tpr_pos("AAA", 10, 1000), tpr_pos("BBB", 10, 1000)},
                                        tpr_target({{"AAA", kAbsent}, {"BBB", 1.0}}));
        QCOMPARE(nan.lines[0].action, RebalanceAction::NoHistory);
        QVERIFY(tpr_near(nan.lines[1].target_weight, 0.5));
    }
};

QTEST_GUILESS_MAIN(TestPortfolioRebalance)
#include "tst_portfolio_rebalance.moc"

// Unit tests for src/algo_engine/OrderSizing.h and PaperFillRules.h (header-only, plus
// ExecutionModel.cpp for the costs): how large an entry is, and on which price a paper order
// may fill.
//   * a percentage of the capital buys exactly what the backtest would buy, costs included,
//     and grows and shrinks with the results,
//   * a size that nothing can be bought for is 0, never a fraction of a lot or a negative number,
//   * an order never fills on a price of an earlier session, and the closed hours do not use
//     up its time.

#include "algo_engine/OrderSizing.h"
#include "algo_engine/PaperFillRules.h"

#include <QTest>

using fincept::algo::CostModel;
using fincept::algo::FillSide;
using fincept::algo::OrderSizing;
using fincept::algo::SizeMode;
namespace pf = fincept::algo::paper_fill;

namespace {

OrderSizing os_sizing(SizeMode mode, double value, double capital = 0) {
    OrderSizing s;
    s.mode = mode;
    s.value = value;
    s.capital = capital;
    return s;
}

} // namespace

class TstAlgoOrderSizing : public QObject {
    Q_OBJECT

  private slots:
    void an_amount_buys_whole_units() {
        const CostModel none;
        QCOMPARE(os_sizing(SizeMode::Amount, 1000).units(none, FillSide::Buy, 99.0, 0, 0), 10.0);
        QCOMPARE(os_sizing(SizeMode::Amount, 98).units(none, FillSide::Buy, 99.0, 0, 0), 0.0);
    }

    void a_share_of_the_capital_is_the_backtests_size() {
        CostModel costs;
        costs.commission_pct = 0.1;
        const auto s = os_sizing(SizeMode::Capital, 50, 10000);
        QCOMPARE(s.units(costs, FillSide::Buy, 100.0, 0, 0),
                 fincept::algo::execution::max_affordable_qty(costs, FillSide::Buy, 5000, 100.0));
        QCOMPARE(s.units(costs, FillSide::Buy, 100.0, 0, 0), 49.0); // 50 would leave nothing for the fees
        // Profits are reinvested, losses make the next trade smaller.
        QCOMPARE(s.units(costs, FillSide::Buy, 100.0, 10000, 0), 99.0);
        QCOMPARE(s.units(costs, FillSide::Buy, 100.0, -5000, 0), 24.0);
        QCOMPARE(s.units(costs, FillSide::Buy, 100.0, -20000, 0), 0.0);
    }

    void the_stop_loss_costs_the_chosen_share() {
        const CostModel none;
        const auto s = os_sizing(SizeMode::Risk, 1, 10000); // 100 at risk
        QCOMPARE(s.units(none, FillSide::Buy, 50.0, 0, 5), 40.0); // 2.50 a share
        QCOMPARE(s.units(none, FillSide::Buy, 50.0, 0, 0.1), 200.0); // no more than the capital buys
        QVERIFY(!s.valid(0));
        QCOMPARE(s.units(none, FillSide::Buy, 50.0, 0, 0), 0.0);
    }

    void coins_are_bought_in_fractions() {
        const CostModel coin = fincept::algo::with_tradable_lot(CostModel{}, true);
        const double units = os_sizing(SizeMode::Amount, 1000).units(coin, FillSide::Buy, 90000, 0, 0);
        QVERIFY(units > 0.011 && units < 0.0112);
        CostModel lots;
        lots.lot_size = 10; // what the user chose stays
        QCOMPARE(fincept::algo::with_tradable_lot(lots, true).lot_size, 10.0);
        QCOMPARE(fincept::algo::with_tradable_lot(CostModel{}, false).lot_size, 1.0);
    }

    void a_deployment_pays_what_its_backtest_paid() {
        namespace ex = fincept::algo::execution;
        // Nothing chosen: the exchange's usual costs, not none.
        QCOMPARE(ex::model_or_default({}, QStringLiteral("IN"), true).preset, QStringLiteral("in_equity_intraday"));
        QVERIFY(ex::model_or_default({}, QStringLiteral("CRYPTO"), true).slippage_bps > 0);
        // "No costs" is a choice too, and stands.
        QVERIFY(ex::model_or_default(ex::preset(QStringLiteral("none")).model.to_json(), QStringLiteral("IN"), true).is_zero());
    }

    void nonsense_buys_nothing() {
        const CostModel none;
        for (const double price : {0.0, -1.0, qQNaN(), qInf()})
            QCOMPARE(os_sizing(SizeMode::Amount, 1000).units(none, FillSide::Buy, price, 0, 0), 0.0);
        QCOMPARE(os_sizing(SizeMode::Capital, 150, 1000).units(none, FillSide::Buy, 1, 0, 0), 0.0);
        QCOMPARE(os_sizing(SizeMode::Capital, 50, 0).units(none, FillSide::Buy, 1, 0, 0), 0.0);
        QCOMPARE(OrderSizing{}.units(none, FillSide::Buy, 1, 0, 0), 0.0); // the fixed quantity is the deployment's
        QVERIFY(OrderSizing{}.valid(0));
    }

    void it_is_stored_with_the_risk_limits() {
        const auto s = os_sizing(SizeMode::Risk, 1.5, 25000);
        const QJsonObject limits{{"max_drawdown", 5.0}, {OrderSizing::json_key(), s.to_json()}};
        const auto back = OrderSizing::from_risk_limits(limits);
        QVERIFY(back.mode == SizeMode::Risk);
        QCOMPARE(back.value, 1.5);
        QCOMPARE(back.capital, 25000.0);
        QVERIFY(OrderSizing::from_risk_limits(QJsonObject{{"max_drawdown", 5.0}}).is_fixed()); // older deployments
    }

    void a_paper_order_waits_for_a_price_of_the_session() {
        constexpr int64_t min = 60000;
        const pf::Session closed{false, 0};
        const pf::Session open{true, 1000 * min};
        QVERIFY(!pf::may_fill(closed, 900 * min, 901 * min, 901 * min)); // the last price, repeated at night
        QVERIFY(!pf::may_fill(open, 900 * min, 880 * min, 1001 * min));  // yesterday's close at the opening bell
        QVERIFY(pf::may_fill(open, 900 * min, 1001 * min, 1016 * min));  // the first price, 15 minutes late
        QVERIFY(pf::may_fill(open, 1050 * min, 1036 * min, 1051 * min)); // a late feed during the session
        QVERIFY(!pf::may_fill(open, 1050 * min, 1036 * min, 1050 * min)); // the price it was decided on
        QVERIFY(pf::may_fill(pf::Session{}, 5 * min, 5 * min, 6 * min));  // never closes
    }

    void closed_hours_do_not_use_up_its_time() {
        constexpr int64_t min = 60000;
        QCOMPARE(pf::waited_ms({false, 0}, 100 * min, 5000 * min), int64_t(0));
        QCOMPARE(pf::waited_ms({true, 1000 * min}, 100 * min, 1010 * min), 10 * min);
        QCOMPARE(pf::waited_ms({true, 1000 * min}, 1005 * min, 1010 * min), 5 * min);
        QCOMPARE(pf::waited_ms({true, 0}, 100 * min, 130 * min), 30 * min);
    }
};

QTEST_GUILESS_MAIN(TstAlgoOrderSizing)
#include "tst_algo_order_sizing.moc"

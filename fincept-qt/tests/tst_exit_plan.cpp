// The rules that protect a position with a stop and a target (ExitPlan.h).

#include "trading/ExitPlan.h"

#include <QTest>

using namespace fincept::trading;

namespace {

ExitPlan plan(ExitMethod method, double stop = 95, double target = 110, OrderSide side = OrderSide::Buy) {
    ExitPlan p;
    p.id = 7;
    p.symbol = "RELIANCE";
    p.exchange = "NSE";
    p.product = "MIS";
    p.entry_order_id = "E1";
    p.entry_side = side;
    p.stop = stop;
    p.target = target;
    p.method = method;
    return p;
}

const ExitRules kIndia{};
const ExitRules kAmerica{.tick = 0.01, .option = false, .stop_limit = false, .day_orders = false};

BrokerOrderInfo booked(const QString& id, const QString& status, double quantity, double filled) {
    BrokerOrderInfo o;
    o.order_id = id;
    o.status = status;
    o.quantity = quantity;
    o.filled_qty = filled;
    return o;
}

} // namespace

class TstExitPlan : public QObject {
    Q_OBJECT

  private slots:
    void levels_belong_on_their_sides() {
        QVERIFY(exit_levels_fit(OrderSide::Buy, 100, 95, 110));
        QVERIFY(exit_levels_fit(OrderSide::Buy, 100, 95, 0));
        QVERIFY(!exit_levels_fit(OrderSide::Buy, 100, 101, 110));
        QVERIFY(!exit_levels_fit(OrderSide::Buy, 100, 95, 99));
        QVERIFY(exit_levels_fit(OrderSide::Sell, 100, 105, 90));
        QVERIFY(!exit_levels_fit(OrderSide::Sell, 100, 95, 110));
        QVERIFY(exit_levels_fit(OrderSide::Buy, 0, 95, 110)); // price not known: only against each other
        QVERIFY(!exit_levels_fit(OrderSide::Buy, 0, 110, 95));
    }

    void the_strongest_means_the_venue_has() {
        QCOMPARE(exit_method({.simulated = true}, 95, 110), ExitMethod::Simulated);
        QCOMPARE(exit_method({.trigger_orders = true, .one_cancels_other = true}, 95, 110), ExitMethod::Trigger);
        // Two trigger orders that do not know of each other could both fill.
        QCOMPARE(exit_method({.trigger_orders = true}, 95, 110), ExitMethod::Resting);
        QCOMPARE(exit_method({.trigger_orders = true}, 95, 0), ExitMethod::Trigger);
        QCOMPARE(exit_method({}, 95, 110), ExitMethod::Resting);
    }

    void only_what_has_filled_is_covered() {
        ExitPlan p = plan(ExitMethod::Resting);
        QCOMPARE(cover_step(p, 0, 100).kind, ExitStep::Kind::Nothing);
        ExitStep step = cover_step(p, 30, 100);
        QCOMPARE(step.kind, ExitStep::Kind::PlaceResting);
        QCOMPARE(step.quantity, 30.0);
        p.covered = 30;
        p.orders = {"S1"};
        p.state = ExitState::Active;
        QCOMPARE(cover_step(p, 30, 100).kind, ExitStep::Kind::Nothing);
        step = cover_step(p, 50, 100); // the same order grows
        QCOMPARE(step.kind, ExitStep::Kind::Resize);
        QCOMPARE(step.quantity, 50.0);

        p = plan(ExitMethod::Trigger);
        p.covered = 30;
        p.orders = {"G1"};
        step = cover_step(p, 50, 100); // another trigger order for the rest
        QCOMPARE(step.kind, ExitStep::Kind::PlaceTrigger);
        QCOMPARE(step.quantity, 20.0);
    }

    void a_fill_beyond_the_stop_is_sold_at_once() {
        ExitPlan part = plan(ExitMethod::Resting);
        part.covered = 20;
        part.orders = {"S1"};
        const ExitStep more = cover_step(part, 50, 94);
        QCOMPARE(more.kind, ExitStep::Kind::ExitNow);
        QCOMPARE(more.quantity, 30.0); // its order has the other 20
        QCOMPARE(cover_step(plan(ExitMethod::Trigger), 50, 94.9).kind, ExitStep::Kind::ExitNow);
        QCOMPARE(cover_step(plan(ExitMethod::Resting, 105, 90, OrderSide::Sell), 50, 106).kind,
                 ExitStep::Kind::ExitNow);
        QCOMPARE(cover_step(plan(ExitMethod::Resting), 50, 0).kind, ExitStep::Kind::PlaceResting); // no price known
    }

    void a_finished_plan_does_nothing() {
        ExitPlan p = plan(ExitMethod::Resting);
        p.state = ExitState::Done;
        QCOMPARE(cover_step(p, 50, 100).kind, ExitStep::Kind::Nothing);
        p.state = ExitState::Failed;
        QCOMPARE(cover_step(p, 50, 100).kind, ExitStep::Kind::Nothing);
    }

    void the_resting_stop_becomes_the_target_order() {
        ExitPlan p = plan(ExitMethod::Resting);
        p.state = ExitState::Active;
        p.orders = {"S1"};
        QVERIFY(!take_target_now(p, 109.95));
        QVERIFY(take_target_now(p, 110));
        UnifiedOrder o = exit_resting_order(p, 50, kIndia);
        QCOMPARE(o.side, OrderSide::Sell);
        QCOMPARE(o.order_type, OrderType::StopLossLimit);
        QCOMPARE(o.stop_price, 95.0);
        QCOMPARE(o.price, 93.1); // 2% below a trigger under 100
        QCOMPARE(o.source, "exit_plan:7");
        p.state = ExitState::Taking;
        QVERIFY(!take_target_now(p, 111)); // it is on its way
        o = exit_resting_order(p, 50, kIndia);
        QCOMPARE(o.order_type, OrderType::Limit);
        QCOMPARE(o.price, 110.0);
        QCOMPARE(o.stop_price, 0.0);
        // The price falls away from the target: a third of the way back it is a stop again.
        QVERIFY(!back_to_stop_now(p, 105.1));
        QVERIFY(back_to_stop_now(p, 105));
        p.state = ExitState::Active;
        QVERIFY(!back_to_stop_now(p, 96));
    }

    void a_stop_without_a_limit_where_markets_allow_it() {
        const UnifiedOrder o =
            exit_resting_order(plan(ExitMethod::Resting, 105, 0, OrderSide::Sell), 10, kAmerica);
        QCOMPARE(o.side, OrderSide::Buy);
        QCOMPARE(o.order_type, OrderType::StopLoss);
        QCOMPARE(o.price, 0.0);
        QCOMPARE(o.validity, "GTC"); // nobody closes the position there when the day ends
        QCOMPARE(exit_resting_order(plan(ExitMethod::Resting), 10, kIndia).validity, "DAY");
    }

    void only_a_target_is_a_limit_order() {
        const UnifiedOrder o = exit_resting_order(plan(ExitMethod::Resting, 0, 110), 10, kIndia);
        QCOMPARE(o.order_type, OrderType::Limit);
        QCOMPARE(o.price, 110.0);
    }

    void the_trigger_order_has_a_leg_for_each_level() {
        const GttOrder both = exit_trigger_order(plan(ExitMethod::Trigger, 95, 110), 25, 100, kIndia);
        QCOMPARE(both.type, GttOrderType::OCO);
        QCOMPARE(both.triggers.size(), 2);
        QCOMPARE(both.triggers[0].trigger_price, 95.0);
        QCOMPARE(both.triggers[0].limit_price, 93.1);
        QCOMPARE(both.triggers[1].limit_price, 110.0);
        QCOMPARE(both.triggers[1].side, OrderSide::Sell);
        QCOMPARE(both.triggers[1].quantity, 25.0);
        QCOMPARE(both.last_price, 100.0);
        QCOMPARE(exit_trigger_order(plan(ExitMethod::Trigger, 95, 0), 25, 100, kIndia).type, GttOrderType::Single);
    }

    void closing_part_by_hand_shrinks_the_newest_first() {
        ExitPlan a = plan(ExitMethod::Trigger), b = a;
        a.id = 1;
        a.covered = 50;
        b.id = 2;
        b.covered = 30;
        // 80 covered, 40 sold, 40 left
        auto to = shrink_plans({a, b}, 40, 40);
        QCOMPARE(to.value(2, -1), 0.0);
        QCOMPARE(to.value(1, -1), 40.0);
        // More is held than the plans cover: nothing to do.
        QVERIFY(shrink_plans({a, b}, 100, 40).isEmpty());
        // This broker takes sold shares off twice (0 left); only what was sold counts.
        to = shrink_plans({a}, 0, 20);
        QCOMPARE(to.value(1, -1), 30.0);
        // All gone
        to = shrink_plans({a, b}, 0, 80);
        QCOMPARE(to.value(1, -1), 0.0);
        QCOMPARE(to.value(2, -1), 0.0);
    }

    void reading_the_order_book() {
        ExitPlan p = plan(ExitMethod::Resting);
        ExitNews news = exit_news(p, {booked("X", "filled", 5, 5)});
        QVERIFY(news.entry_missing);
        QCOMPARE(news.opened, 0.0);
        news = exit_news(p, {booked("E1", "partial", 50, 20)});
        QVERIFY(!news.entry_missing);
        QVERIFY(!news.entry_over);
        QCOMPARE(news.opened, 20.0);
        news = exit_news(p, {booked("E1", "COMPLETE", 50, 0)}); // a broker that does not count fills
        QCOMPARE(news.opened, 50.0);
        QVERIFY(news.entry_over);
        news = exit_news(p, {booked("E1", "cancelled", 50, 0)});
        QVERIFY(news.entry_over);
        QCOMPARE(news.opened, 0.0);

        p.covered = 50;
        p.orders = {"S1"};
        news = exit_news(p, {booked("E1", "filled", 50, 50), booked("S1", "filled", 50, 50)});
        QVERIFY(news.exit_filled);
        news = exit_news(p, {booked("E1", "filled", 50, 50), booked("S1", "expired", 50, 0)});
        QVERIFY(!news.exit_filled);
        QCOMPARE(news.exit_lost, "expired");
    }

    void what_still_needs_an_exit() {
        ExitPlan p = plan(ExitMethod::Trigger);
        p.opened = 50;
        p.netted = 30; // of the 50 closed a short position: no exit for those
        QCOMPARE(exit_due(p), 20.0);
        p.covered = 20;
        QCOMPARE(exit_due(p), 0.0);
        p.netted = 40; // more was sold than its orders know
        QCOMPARE(exit_due(p), 0.0);
        p.covered = 0;
        p.state = ExitState::Closing; // another order is at it
        QCOMPARE(exit_due(p), 0.0);
    }

    void an_order_that_is_to_close_the_position() {
        ExitPlan p = plan(ExitMethod::Trigger);
        p.state = ExitState::Closing;
        p.covered = 50;
        p.orders = {"C1", "C2"};
        QVERIFY(close_news(p, {booked("C1", "filled", 30, 30)}).missing);
        CloseNews news = close_news(p, {booked("C1", "filled", 30, 30), booked("C2", "open", 20, 5)});
        QVERIFY(news.open && !news.missing && !news.unanswered && news.refused.isEmpty());
        BrokerOrderInfo refused = booked("C2", "rejected", 20, 0);
        refused.message = "Insufficient holdings";
        news = close_news(p, {booked("C1", "filled", 30, 30), refused});
        QVERIFY(!news.open);
        QCOMPARE(news.refused, "Insufficient holdings");
        news = close_news(p, {booked("C1", "filled", 30, 30), booked("C2", "COMPLETE", 20, 0)});
        QVERIFY(!news.open && !news.missing && news.refused.isEmpty());
        p.orders = {"C1", kNoCloseAnswer}; // nobody answered to the second one
        news = close_news(p, {booked("C1", "filled", 30, 30)});
        QVERIFY(news.unanswered && !news.missing && !news.part);
        p.orders = {"C1", kClosesPart}; // it was refused at once
        news = close_news(p, {booked("C1", "filled", 30, 30)});
        QVERIFY(news.part && !news.missing && !news.unanswered);
        p.orders = {};
        QVERIFY(close_news(p, {}).unanswered);
    }

    void a_trailing_stop_only_moves_towards_the_profit() {
        ExitPlan p = plan(ExitMethod::Resting, 95, 0);
        p.trail = 5;
        QCOMPARE(trailed_stop(p, 110, 0.05), 0.0); // nothing has been bought yet
        p.state = ExitState::Active;
        QCOMPARE(trailed_stop(p, 98, 0.05), 0.0);    // the price fell
        QCOMPARE(trailed_stop(p, 100.4, 0.05), 0.0); // less than a tenth of the distance
        QCOMPARE(trailed_stop(p, 100.5, 0.05), 95.5);
        QCOMPARE(trailed_stop(p, 103.13, 0.05), 98.1); // the tick further away
        ExitPlan sold = plan(ExitMethod::Resting, 105, 0, OrderSide::Sell);
        sold.trail = 5;
        sold.state = ExitState::Active;
        QCOMPARE(trailed_stop(sold, 102, 0.05), 0.0);
        QCOMPARE(trailed_stop(sold, 96.87, 0.05), 101.9);
        p.trail = 0;
        QCOMPARE(trailed_stop(p, 120, 0.05), 0.0); // a fixed stop stays
    }
};

QTEST_GUILESS_MAIN(TstExitPlan)
#include "tst_exit_plan.moc"

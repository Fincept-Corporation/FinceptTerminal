// Unit tests for the risk bookkeeping in src/algo_engine/PositionManager.{h,cpp}
//
// PositionManager.cpp includes only its own header, which includes
// algo_engine/AlgoEngineTypes.h (Qt Core + plain structs). One extra TU.
//
// Covers the (more conservative) risk rules the live / paper runner relies on:
//   * fees are carried with the position and deducted from the trade's P&L,
//   * the daily-loss limit counts the open position's UNREALIZED loss,
//   * the max-drawdown limit measures realized + unrealized P&L from its peak and
//     stays latched across a day rollover until a manual clear,
//   * the daily figures roll over on the EXCHANGE trading date and survive a
//     restart only within the same trading day,
//   * an exit filled in parts leaves the rest open and managed, and is one trade,
//   * the trailing stop runs from the best price since entry,
//   * a position carried overnight counts against the daily limit only with what it
//     lost today,
//   * a saved state brings all of this back,
// plus the behaviour the F&O selftest pins (latch on the realizing exit).

#include "algo_engine/AlgoEngineTypes.h"
#include "algo_engine/PositionManager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

#include <cmath>

using fincept::algo::AlgoLegPosition;
using fincept::algo::PositionManager;
using fincept::algo::PositionSide;
using fincept::algo::RiskState;

namespace {
bool pr_near(double a, double b) {
    return std::abs(a - b) < 1e-7;
}
AlgoLegPosition pr_leg(const QString& symbol, int sign, double qty, double entry, double fees = 0) {
    AlgoLegPosition leg;
    leg.symbol = symbol;
    leg.side_sign = sign;
    leg.quantity = qty;
    leg.entry_price = entry;
    leg.current_price = entry;
    leg.entry_fees = fees;
    return leg;
}
// The state as it is really stored: written as text and read back.
QJsonObject pr_stored(const PositionManager& pm) {
    return QJsonDocument::fromJson(QJsonDocument(pm.to_json()).toJson(QJsonDocument::Compact)).object();
}
} // namespace

class TstAlgoPositionRisk : public QObject {
    Q_OBJECT

  private slots:
    void fees_are_deducted_from_trade_pnl() {
        PositionManager pm("fees", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0, 5.0);
        pm.update_price(50.0);
        // Flat price: the open position is the entry fee under water.
        QCOMPARE(pm.metrics().unrealized_pnl, -5.0);
        const double net = pm.record_exit(100, 51.0, 1, 4.0);
        QCOMPARE(net, 100.0 - 5.0 - 4.0);
        QCOMPARE(pm.last_exit_gross(), 100.0);
        QCOMPARE(pm.metrics().total_pnl, 91.0);
        QCOMPARE(pm.metrics().total_fees, 9.0);
        QCOMPARE(pm.metrics().winning_trades, 1);
    }

    void short_side_pnl() {
        PositionManager pm("short", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Short, 10, 100.0, 0);
        pm.update_price(90.0);
        QCOMPARE(pm.metrics().unrealized_pnl, 100.0);
        QCOMPARE(pm.record_exit(10, 95.0, 1), 50.0);
    }

    void daily_loss_counts_unrealized() {
        // Limit 1000; no realized loss yet, but the open position is down 1200.
        PositionManager pm("daily", 0, 0, 0, 0, 1000.0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.update_price(38.0);
        const auto sig = pm.check_risk(38.0);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->reason, QStringLiteral("daily_loss_limit"));
        QCOMPARE(sig->side, QStringLiteral("SELL"));
        QCOMPARE(sig->quantity, 100.0);
        QVERIFY(pm.is_paused());
        QVERIFY(pm.metrics().risk_halted);
    }

    void daily_loss_latches_on_the_realizing_exit() {
        PositionManager pm("latch", 0.0, 0.0, 0.0, 0.0, 1000.0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.record_exit(100, 45.0, 1); // -500
        QVERIFY(!pm.is_paused());
        pm.record_entry(PositionSide::Long, 100, 50.0, 2);
        pm.record_exit(100, 39.0, 3); // -1100 → -1600 cumulative
        QVERIFY(pm.is_paused());
        pm.reset_daily();
        QVERIFY(!pm.is_paused());
    }

    void drawdown_limit_includes_unrealized_and_survives_rollover() {
        PositionManager pm("dd", 0, 0, 0, 0, 0);
        pm.set_max_drawdown_limit(300.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 100, 10.0, 0);
        pm.update_price(14.0); // +400 peak
        QVERIFY(!pm.check_risk(14.0).has_value());
        pm.update_price(11.0); // +100 → 300 below the peak
        const auto sig = pm.check_risk(11.0);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->reason, QStringLiteral("max_drawdown_limit"));
        QVERIFY(pm.is_paused());
        QCOMPARE(pm.metrics().max_drawdown, 300.0);
        pm.record_exit(100, 11.0, 1);
        // Not a daily limit: a new trading day does not clear it.
        QVERIFY(pm.reset_daily_if_new_day(20261117));
        QVERIFY(pm.is_paused());
        // A manual clear does, and re-bases the peak (no immediate re-trip).
        pm.clear_halts();
        QVERIFY(!pm.is_paused());
        pm.record_entry(PositionSide::Long, 100, 11.0, 2);
        pm.update_price(10.5);
        QVERIFY(!pm.check_risk(10.5).has_value());
    }

    void exchange_day_rollover() {
        PositionManager pm("roll", 0, 0, 0, 0, 1000.0);
        QVERIFY(!pm.reset_daily_if_new_day(20261116)); // first stamp
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.record_exit(100, 38.0, 1); // -1200 → latched
        QVERIFY(pm.is_paused());
        QCOMPARE(pm.metrics().trades_today, 1);
        QVERIFY(!pm.reset_daily_if_new_day(20261116)); // same exchange day
        QVERIFY(pm.is_paused());
        QVERIFY(pm.reset_daily_if_new_day(20261117)); // next exchange day
        QVERIFY(!pm.is_paused());
        QCOMPARE(pm.metrics().daily_pnl, 0.0);
        QCOMPARE(pm.metrics().trades_today, 0);
        QVERIFY(!pm.reset_daily_if_new_day(0)); // unknown day: no-op
    }

    void every_filled_order_counts_for_its_day() {
        PositionManager pm("orders", 0, 0, 0, 0, 1000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.count_orders(1);
        pm.record_exit(40, 51.0, 1); // the exit takes two orders
        pm.count_orders(1);
        pm.record_exit(60, 30.0, 2); // -1160: halted
        pm.count_orders(1);
        QCOMPARE(pm.metrics().orders_today, 3);
        QCOMPARE(pm.metrics().trades_today, 1); // one position opened
        QCOMPARE(pm.metrics().total_trades, 1);
        // A resume grants a new budget; the orders of today stay filled.
        pm.clear_halts();
        QCOMPARE(pm.metrics().orders_today, 3);

        PositionManager same("orders", 0, 0, 0, 0, 1000.0);
        QVERIFY(same.restore(pr_stored(pm), 20261116));
        QCOMPARE(same.metrics().orders_today, 3);
        PositionManager next("orders", 0, 0, 0, 0, 1000.0);
        QVERIFY(next.restore(pr_stored(pm), 20261117));
        QCOMPARE(next.metrics().orders_today, 0);

        QVERIFY(pm.reset_daily_if_new_day(20261117));
        QCOMPARE(pm.metrics().orders_today, 0);
        // A basket is one trade and an order for every leg; expired contracts end without one.
        pm.record_entry_legs({pr_leg("CE", -1, 50, 100.0), pr_leg("PE", -1, 50, 90.0)}, 3);
        pm.count_orders(2);
        pm.record_exit_legs(4);
        QCOMPARE(pm.metrics().orders_today, 2);
        QCOMPARE(pm.metrics().trades_today, 1);
    }

    void restore_only_within_the_same_trading_day() {
        RiskState rs;
        rs.day_key = 20261116;
        rs.daily_pnl = -1500;
        rs.paused_by_loss_limit = true;
        rs.trades_today = 3;
        rs.peak_equity = 800;
        rs.halt_reason = QStringLiteral("daily_loss_limit");

        PositionManager same("same", 0, 0, 0, 0, 1000.0);
        same.restore_risk_state(rs, 20261116, 12.5);
        QVERIFY(same.is_paused());
        QCOMPARE(same.metrics().daily_pnl, -1500.0);
        QCOMPARE(same.metrics().trades_today, 3);
        QCOMPARE(same.metrics().orders_today, 3); // as far as that record tells
        QCOMPARE(same.metrics().total_fees, 12.5);

        PositionManager next("next", 0, 0, 0, 0, 1000.0);
        next.restore_risk_state(rs, 20261117, 0);
        QVERIFY(!next.is_paused());
        QCOMPARE(next.metrics().daily_pnl, 0.0);

        // A drawdown halt is restored whatever the day.
        RiskState dd;
        dd.day_key = 20261110;
        dd.halted_by_drawdown = true;
        dd.halt_reason = QStringLiteral("max_drawdown_limit");
        PositionManager halted("dd", 0, 0, 0, 0, 0);
        halted.restore_risk_state(dd, 20261117, 0);
        QVERIFY(halted.is_paused());
        QCOMPARE(halted.metrics().halt_reason, QStringLiteral("max_drawdown_limit"));
    }

    void no_limits_no_signals() {
        PositionManager pm("none", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 1, 100.0, 0);
        pm.update_price(1.0);
        QVERIFY(!pm.check_risk(1.0).has_value());
        QVERIFY(!pm.is_paused());
    }

    // ── Fills in parts ──────────────────────────────────────────────────────

    void a_partial_exit_leaves_the_rest_open_and_protected() {
        PositionManager pm("part", 5.0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 7, 10.0);
        // 40 of the 100 fill at 51: 40 won, 4 of the entry fees and the exit fees are due.
        QVERIFY(pr_near(pm.record_exit(40, 51.0, 8, 2.0), 40.0 - 4.0 - 2.0));
        QCOMPARE(pm.last_exit_gross(), 40.0);
        QVERIFY(pm.has_position());
        const auto pos = pm.position();
        QCOMPARE(pos.side, PositionSide::Long);
        QCOMPARE(pos.quantity, 60.0);
        QCOMPARE(pos.entry_price, 50.0);
        QCOMPARE(pos.entry_time, int64_t(7));
        QVERIFY(pr_near(pos.entry_fees, 6.0));
        QVERIFY(pr_near(pm.metrics().unrealized_pnl, 60.0 - 6.0));
        QCOMPARE(pm.metrics().current_position_qty, 60.0);
        QCOMPARE(pm.metrics().total_trades, 0); // the round trip is not over
        // The stop-loss goes on, for what is left.
        pm.update_price(47.5);
        const auto sig = pm.check_risk(47.5);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->reason, QStringLiteral("stop_loss"));
        QCOMPARE(sig->quantity, 60.0);
        // The rest closes at 49: one trade in all, judged by its total.
        QVERIFY(pr_near(pm.record_exit(60, 49.0, 9, 3.0), -60.0 - 6.0 - 3.0));
        QVERIFY(!pm.has_position());
        const auto m = pm.metrics();
        QCOMPARE(m.total_trades, 1);
        QCOMPARE(m.winning_trades, 0);
        QCOMPARE(m.losing_trades, 1);
        QVERIFY(pr_near(m.total_pnl, 34.0 - 69.0));
        QVERIFY(pr_near(m.daily_pnl, 34.0 - 69.0));
        QVERIFY(pr_near(m.total_fees, 15.0));
        QCOMPARE(m.unrealized_pnl, 0.0);
        QCOMPARE(m.current_position_side, QStringLiteral("NONE"));
    }

    void a_round_trip_is_won_or_lost_as_a_whole() {
        PositionManager pm("trip", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Short, 30, 100.0, 0);
        pm.record_exit(10, 101.0, 1); // -10
        pm.record_exit(10, 99.0, 2);  // +10
        QCOMPARE(pm.metrics().total_trades, 0);
        pm.record_exit(10, 95.0, 3); // +50
        QCOMPARE(pm.metrics().total_trades, 1);
        QCOMPARE(pm.metrics().winning_trades, 1);
        QCOMPARE(pm.metrics().losing_trades, 0);
        QCOMPARE(pm.metrics().win_rate, 100.0);
        // The next trip starts from zero.
        pm.record_entry(PositionSide::Short, 10, 100.0, 4);
        pm.record_exit(10, 101.0, 5);
        QCOMPARE(pm.metrics().total_trades, 2);
        QCOMPARE(pm.metrics().losing_trades, 1);
        QCOMPARE(pm.metrics().win_rate, 50.0);
    }

    void never_closes_more_than_is_held() {
        PositionManager pm("over", 0, 0, 0, 0, 0);
        QCOMPARE(pm.record_exit(10, 100.0, 0, 5.0), 0.0); // nothing held
        QCOMPARE(pm.metrics().total_trades, 0);
        QCOMPARE(pm.metrics().total_fees, 0.0);
        pm.record_entry(PositionSide::Long, 10, 100.0, 1);
        QCOMPARE(pm.record_exit(25, 110.0, 2), 100.0); // 10 x 10, not 25 x 10
        QVERIFY(!pm.has_position());
        pm.record_entry(PositionSide::Long, 10, 100.0, 3);
        QCOMPARE(pm.record_exit(0, 110.0, 4), 0.0);
        QCOMPARE(pm.record_exit(-5, 110.0, 5), 0.0);
        QCOMPARE(pm.position().quantity, 10.0);
    }

    void an_entry_in_parts_is_one_position() {
        PositionManager pm("adds", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 40, 50.0, 1, 4.0);
        pm.update_price(53.0);
        QVERIFY(!pm.check_risk(53.0).has_value());
        pm.record_entry(PositionSide::Long, 60, 51.0, 2, 6.0);
        const auto pos = pm.position();
        QCOMPARE(pos.quantity, 100.0);
        QVERIFY(pr_near(pos.entry_price, 50.6));
        QVERIFY(pr_near(pos.entry_fees, 10.0));
        QCOMPARE(pos.entry_time, int64_t(1));
        QCOMPARE(pm.metrics().trades_today, 1);
        QVERIFY(pr_near(pm.metrics().unrealized_pnl, 40.0 - 10.0)); // marked at the last fill, 51
        QVERIFY(pr_near(pm.record_exit(100, 51.6, 3, 1.0), 100.0 - 10.0 - 1.0));
        QCOMPARE(pm.metrics().total_trades, 1);
        pm.record_entry(PositionSide::Long, 0, 51.0, 4); // an empty fill opens nothing
        pm.record_entry(PositionSide::None, 5, 51.0, 4);
        QVERIFY(!pm.has_position());
        QCOMPARE(pm.metrics().trades_today, 1);
    }

    void an_opposite_fill_closes_before_it_opens() {
        PositionManager pm("flip", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 1);
        pm.record_entry(PositionSide::Short, 150, 52.0, 2, 3.0);
        const auto pos = pm.position();
        QCOMPARE(pos.side, PositionSide::Short);
        QCOMPARE(pos.quantity, 50.0);
        QCOMPARE(pos.entry_price, 52.0);
        QVERIFY(pr_near(pos.entry_fees, 1.0)); // a third of the fees opened the short
        QVERIFY(pr_near(pm.metrics().total_pnl, 200.0 - 2.0));
        QVERIFY(pr_near(pm.metrics().total_fees, 3.0));
        QCOMPARE(pm.metrics().total_trades, 1);
        QCOMPARE(pm.metrics().trades_today, 2);
        // Exactly the held quantity: flat, nothing opened.
        pm.record_entry(PositionSide::Long, 50, 51.0, 3);
        QVERIFY(!pm.has_position());
        QCOMPARE(pm.metrics().total_trades, 2);
    }

    void fractions_add_up_to_flat() {
        PositionManager pm("frac", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 0.1, 100.0, 0);
        pm.record_entry(PositionSide::Long, 0.2, 100.0, 1);
        pm.record_exit(0.3, 101.0, 2);
        QVERIFY(!pm.has_position());
        QCOMPARE(pm.metrics().total_trades, 1);
        pm.record_entry(PositionSide::Long, 0.3, 100.0, 3);
        pm.record_exit(0.1, 101.0, 4);
        pm.record_exit(0.2, 101.0, 5);
        QVERIFY(!pm.has_position());
        // A real remainder is not rounded away.
        pm.record_entry(PositionSide::Long, 0.001, 60000.0, 6);
        pm.record_exit(0.0009, 60000.0, 7);
        QVERIFY(pm.has_position());
    }

    // ── Trailing stop ───────────────────────────────────────────────────────

    void trailing_stop_runs_from_the_best_price() {
        PositionManager lng("tl", 0, 0, 5.0, 0, 0);
        lng.record_entry(PositionSide::Long, 10, 100.0, 0);
        QVERIFY(!lng.check_risk(150.0).has_value());
        QVERIFY(!lng.check_risk(145.0).has_value()); // 5 points of the entry price, not 5 % off the high
        QVERIFY(!lng.check_risk(142.51).has_value());
        const auto a = lng.check_risk(142.5);
        QVERIFY(a.has_value());
        QCOMPARE(a->reason, QStringLiteral("trailing_stop"));
        QCOMPARE(a->side, QStringLiteral("SELL"));

        PositionManager sht("ts", 0, 0, 5.0, 0, 0);
        sht.record_entry(PositionSide::Short, 10, 100.0, 0);
        QVERIFY(!sht.check_risk(50.0).has_value());
        QVERIFY(!sht.check_risk(52.49).has_value());
        const auto b = sht.check_risk(52.5);
        QVERIFY(b.has_value());
        QCOMPARE(b->reason, QStringLiteral("trailing_stop"));
        QCOMPARE(b->side, QStringLiteral("BUY"));

        // Straight down from the entry: the entry itself is the best price.
        PositionManager down("td", 0, 0, 5.0, 0, 0);
        down.record_entry(PositionSide::Long, 10, 100.0, 0);
        QVERIFY(!down.check_risk(95.5).has_value());
        QVERIFY(down.check_risk(95.0).has_value());
    }

    void a_partial_exit_keeps_the_best_price() {
        PositionManager pm("tp", 0, 0, 10.0, 0, 0);
        pm.record_entry(PositionSide::Long, 10, 100.0, 0);
        QVERIFY(!pm.check_risk(200.0).has_value());
        pm.record_exit(4, 190.0, 1);
        const auto sig = pm.check_risk(180.0);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->quantity, 6.0);
    }

    // ── Daily loss and positions carried overnight ──────────────────────────

    void yesterdays_gain_does_not_hide_todays_loss() {
        PositionManager pm("on1", 0, 0, 0, 0, 1000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.update_price(70.0); // +2000 by the evening
        QVERIFY(pm.reset_daily_if_new_day(20261117));
        pm.update_price(60.5); // -950 today, still +1050 in all
        QVERIFY(!pm.check_risk(60.5).has_value());
        pm.update_price(60.0); // -1000 today
        const auto sig = pm.check_risk(60.0);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->reason, QStringLiteral("daily_loss_limit"));
        // Closing it books today's result as today's, all of it in the total.
        pm.record_exit(100, 60.0, 1);
        QCOMPARE(pm.metrics().daily_pnl, -1000.0);
        QCOMPARE(pm.metrics().total_pnl, 1000.0);
        QVERIFY(pm.is_paused());
    }

    void yesterdays_loss_does_not_use_up_todays_limit() {
        PositionManager pm("on2", 0, 0, 0, 0, 1000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Short, 100, 50.0, 0);
        pm.update_price(59.0); // -900 by the evening
        QVERIFY(!pm.check_risk(59.0).has_value());
        QVERIFY(pm.reset_daily_if_new_day(20261117));
        pm.update_price(61.0); // -1100 in all, -200 today
        QVERIFY(!pm.check_risk(61.0).has_value());
        // Half of it closes: half of yesterday's loss stays out of today's figure.
        pm.record_exit(50, 61.0, 1);
        QVERIFY(pr_near(pm.metrics().daily_pnl, -100.0));
        QVERIFY(pr_near(pm.risk_state().day_start_unrealized, -450.0));
        QVERIFY(!pm.is_paused());
        pm.update_price(77.9); // the rest: 50 x -27.9 = -1395, of it -945 today, with -100 realized -1045
        QVERIFY(pm.check_risk(77.9).has_value());
    }

    void a_manual_resume_does_not_trip_again_at_once() {
        PositionManager pm("res", 0, 0, 0, 0, 1000.0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.update_price(39.0);
        QVERIFY(pm.check_risk(39.0).has_value());
        QVERIFY(pm.is_paused());
        pm.clear_halts();
        QVERIFY(!pm.check_risk(39.0).has_value()); // the resume grants a new limit from here
        QVERIFY(!pm.is_paused());
        pm.update_price(29.0);
        QVERIFY(pm.check_risk(29.0).has_value());
    }

    // ── Saved state ─────────────────────────────────────────────────────────

    void a_saved_state_brings_everything_back() {
        PositionManager pm("save", 0, 0, 10.0, 0, 5000.0);
        pm.set_max_drawdown_limit(9000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 100, 50.0, 111, 10.0);
        pm.update_price(80.0);
        QVERIFY(!pm.check_risk(80.0).has_value()); // best price 80
        pm.record_exit(40, 75.0, 222, 5.0);
        pm.update_price(74.0);

        PositionManager back("save", 0, 0, 10.0, 0, 5000.0);
        back.set_max_drawdown_limit(9000.0);
        QVERIFY(back.restore(pr_stored(pm), 20261116));
        const auto a = pm.position();
        const auto b = back.position();
        QCOMPARE(b.side, a.side);
        QCOMPARE(b.quantity, 60.0);
        QCOMPARE(b.entry_price, a.entry_price);
        QCOMPARE(b.entry_time, int64_t(111));
        QCOMPARE(b.entry_fees, a.entry_fees);
        QCOMPARE(b.unrealized_pnl, a.unrealized_pnl);
        QCOMPARE(b.highest_since_entry, 80.0);
        QCOMPARE(b.realized_pnl, a.realized_pnl);
        const auto ma = pm.metrics();
        const auto mb = back.metrics();
        QCOMPARE(mb.total_pnl, ma.total_pnl);
        QCOMPARE(mb.total_fees, ma.total_fees);
        QCOMPARE(mb.daily_pnl, ma.daily_pnl);
        QCOMPARE(mb.trades_today, 1);
        QCOMPARE(mb.current_price, 74.0);
        QCOMPARE(mb.max_drawdown, ma.max_drawdown);
        QCOMPARE(back.risk_state().peak_equity, pm.risk_state().peak_equity);
        // The trailing stop goes on from the old best price: 10 % off 80.
        QVERIFY(!back.check_risk(72.1).has_value());
        QVERIFY(back.check_risk(72.0).has_value());
        // One trade once the rest is closed, its first part included.
        back.record_exit(60, 49.0, 333);
        QCOMPARE(back.metrics().total_trades, 1);
        QCOMPARE(back.metrics().winning_trades, 1);
    }

    void a_saved_state_on_another_day_starts_that_day() {
        PositionManager pm("save2", 0, 0, 0, 0, 1000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 10, 500.0, 0);
        pm.record_exit(10, 380.0, 1); // -1200: halted
        QVERIFY(pm.is_paused());
        pm.reset_daily();
        pm.record_entry(PositionSide::Long, 100, 50.0, 2);
        pm.update_price(45.0); // -500 when the terminal was closed

        PositionManager same("save2", 0, 0, 0, 0, 1000.0);
        QVERIFY(same.restore(pr_stored(pm), 20261116));
        QCOMPARE(same.metrics().trades_today, 1);
        PositionManager next("save2", 0, 0, 0, 0, 1000.0);
        QVERIFY(next.restore(pr_stored(pm), 20261117));
        QCOMPARE(next.metrics().trades_today, 0);
        QCOMPARE(next.metrics().daily_pnl, 0.0);
        QCOMPARE(next.risk_state().day_key, 20261117);
        QCOMPARE(next.risk_state().day_start_unrealized, -500.0);
        next.update_price(36.0); // -1400 in all, -900 since the last price seen
        QVERIFY(!next.check_risk(36.0).has_value());
        next.update_price(35.0);
        QVERIFY(next.check_risk(35.0).has_value());
    }

    void a_saved_halt_is_still_a_halt() {
        PositionManager pm("save3", 0, 0, 0, 0, 1000.0);
        pm.set_max_drawdown_limit(500.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.update_price(45.0);
        QVERIFY(pm.check_risk(45.0).has_value());
        pm.record_exit(100, 45.0, 1);
        PositionManager back("save3", 0, 0, 0, 0, 1000.0);
        back.set_max_drawdown_limit(500.0);
        QVERIFY(back.restore(pr_stored(pm), 20261120));
        QVERIFY(back.is_paused());
        QCOMPARE(back.metrics().halt_reason, QStringLiteral("max_drawdown_limit"));
    }

    void nothing_saved_changes_nothing() {
        PositionManager pm("empty", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 5, 10.0, 0);
        QVERIFY(!pm.restore(QJsonObject{}, 20261116));
        QVERIFY(!pm.restore(QJsonObject{{QStringLiteral("position"), QJsonObject{}}}, 20261116));
        QCOMPARE(pm.position().quantity, 5.0);
    }

    // ── Position ended elsewhere ────────────────────────────────────────────

    void keep_only_books_nothing_for_the_missing_part() {
        PositionManager pm("keep", 5.0, 0, 0, 0, 0);
        pm.set_max_drawdown_limit(400.0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0, 10.0);
        pm.update_price(48.0); // -200 - 10
        pm.keep_only(60);
        QCOMPARE(pm.position().quantity, 60.0);
        QVERIFY(pr_near(pm.position().entry_fees, 6.0));
        QVERIFY(pr_near(pm.metrics().unrealized_pnl, -126.0));
        QCOMPARE(pm.metrics().total_pnl, 0.0);
        QCOMPARE(pm.metrics().total_trades, 0);
        // The drawdown in progress is neither made worse nor forgotten: 210 under the peak.
        QVERIFY(pr_near(pm.risk_state().peak_equity - (pm.metrics().total_pnl + pm.metrics().unrealized_pnl), 210.0));
        QVERIFY(!pm.check_risk(48.0).has_value());
        const auto sig = pm.check_risk(47.5);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->quantity, 60.0);

        pm.keep_only(500); // never more than is held
        QCOMPARE(pm.position().quantity, 60.0);
        pm.keep_only(0);
        QVERIFY(!pm.has_position());
        QCOMPARE(pm.metrics().total_trades, 0);
        QCOMPARE(pm.metrics().unrealized_pnl, 0.0);
    }

    void a_trip_closed_partly_by_us_still_counts() {
        PositionManager pm("keep2", 0, 0, 0, 0, 0);
        pm.record_entry(PositionSide::Long, 100, 50.0, 0);
        pm.record_exit(40, 55.0, 1);
        pm.keep_only(0);
        QCOMPARE(pm.metrics().total_trades, 1);
        QCOMPARE(pm.metrics().winning_trades, 1);
        QCOMPARE(pm.metrics().total_pnl, 200.0);
    }

    // ── F&O baskets ─────────────────────────────────────────────────────────

    void a_basket_pays_its_fees() {
        PositionManager pm("bask", 20.0, 0, 0, 0, 1000.0);
        pm.record_entry_legs({pr_leg("CE", 1, 50, 100.0, 40.0), pr_leg("PE", -1, 50, 80.0, 22.5)}, 0);
        QCOMPARE(pm.metrics().current_position_side, QStringLiteral("BASKET"));
        QCOMPARE(pm.metrics().unrealized_pnl, -62.5);
        QCOMPARE(pm.metrics().total_fees, 62.5);
        // 937.5 of price move and 62.5 of fees reach the limit of 1000 (the move alone is 10.4 %).
        pm.update_leg_price("CE", 81.25);
        QCOMPARE(pm.metrics().unrealized_pnl, -1000.0);
        const auto sig = pm.check_risk(0);
        QVERIFY(sig.has_value());
        QCOMPARE(sig->reason, QStringLiteral("daily_loss_limit"));
        const double pnl = pm.record_exit_legs(1, 40.0);
        QVERIFY(pr_near(pnl, -937.5 - 62.5 - 40.0));
        QVERIFY(pr_near(pm.last_exit_gross(), -937.5));
        QVERIFY(pr_near(pm.metrics().total_fees, 102.5));
        QVERIFY(pr_near(pm.metrics().daily_pnl, -1040.0));
        QCOMPARE(pm.metrics().total_trades, 1);
        QVERIFY(!pm.has_legs());
        QCOMPARE(pm.record_exit_legs(2, 40.0), 0.0); // nothing left to close
        QCOMPARE(pm.metrics().total_trades, 1);
    }

    void both_legs_of_one_contract_are_marked() {
        PositionManager pm("twin", 0, 0, 0, 0, 0);
        pm.record_entry_legs({pr_leg("CE", 1, 50, 100.0), pr_leg("CE", 1, 25, 90.0)}, 0);
        pm.update_leg_price("CE", 110.0);
        QCOMPARE(pm.metrics().unrealized_pnl, 500.0 + 500.0);
    }

    void a_saved_basket_starts_from_its_last_marks() {
        PositionManager pm("bsave", 0, 0, 0, 0, 1000.0);
        pm.reset_daily_if_new_day(20261116);
        pm.record_entry_legs({pr_leg("CE", 1, 50, 100.0, 20.0)}, 0);
        pm.update_leg_price("CE", 200.0); // +5000
        PositionManager back("bsave", 0, 0, 0, 0, 1000.0);
        QVERIFY(back.restore(pr_stored(pm), 20261117));
        QVERIFY(back.has_legs());
        QCOMPARE(back.metrics().unrealized_pnl, 4980.0);
        // No mark has arrived yet: the overnight gain must not read as a loss of today.
        QVERIFY(!back.check_risk(0).has_value());
        back.update_leg_price("CE", 180.0);
        QVERIFY(back.check_risk(0).has_value()); // -1000 today
        QCOMPARE(back.record_exit_legs(1), 4000.0 - 20.0);
        QCOMPARE(back.metrics().daily_pnl, -1000.0);
    }

    void reattaching_a_basket_is_not_a_trade() {
        PositionManager pm("bold", 0, 0, 0, 0, 0);
        pm.restore_legs({pr_leg("CE", 1, 50, 100.0)});
        QVERIFY(pm.has_legs());
        QCOMPARE(pm.metrics().trades_today, 0);
        QCOMPARE(pm.metrics().current_position_side, QStringLiteral("BASKET"));
        pm.keep_only(0);
        QVERIFY(!pm.has_legs());
        QCOMPARE(pm.metrics().total_trades, 0);
    }
};

QTEST_GUILESS_MAIN(TstAlgoPositionRisk)
#include "tst_algo_position_risk.moc"

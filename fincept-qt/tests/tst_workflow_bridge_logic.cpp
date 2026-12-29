// The pure rules behind the workflow's trading nodes (TradingBridgeLogic.h): which symbols are the
// same instrument, which price an order may be booked at, and how a scale-in is cut into orders.

#include "services/workflow/adapters/TradingBridgeLogic.h"

#include <QTest>

#include <limits>

using namespace fincept::workflow::bridge_logic;

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
} // namespace

class TstWorkflowBridgeLogic : public QObject {
    Q_OBJECT

  private slots:
    // ── Symbols ─────────────────────────────────────────────────────────────────────────────────
    void one_instrument_in_every_spelling() {
        for (const char* s :
             {"RELIANCE", "reliance", " NSE:RELIANCE-EQ ", "RELIANCE.NS", "BSE:RELIANCE", "RELIANCE.BO"})
            QCOMPARE(comparable_symbol(s), QString("RELIANCE"));
        QCOMPARE(comparable_symbol("BRK.B"), comparable_symbol("BRK-B"));
        QVERIFY(comparable_symbol("BRK.A") != comparable_symbol("BRK.B"));
        QVERIFY(comparable_symbol("RELIANCE") != comparable_symbol("RELIANCEPP"));
        QVERIFY(comparable_symbol("").isEmpty());
        QVERIFY(comparable_symbol("  ").isEmpty());

        // An empty symbol matches nothing, not even another empty one.
        QVERIFY(!symbols_match("", ""));
        QVERIFY(symbols_match("NSE:TCS-EQ", "tcs"));
        QVERIFY(!symbols_match("TCS", "TCSX"));
    }

    // ── The price a paper order may be booked at ────────────────────────────────────────────────
    void price_of_this_symbol_only() {
        const QJsonObject nifty{{"symbol", "NIFTY 50"}, {"ltp", 25000.0}};
        const QJsonObject aapl{{"symbol", "AAPL"}, {"ltp", 210.0}};
        // The order for AAPL that a NIFTY quote triggered used to be booked at 25 000.
        QCOMPARE(reference_price({nifty}, "AAPL"), 0.0);
        QCOMPARE(reference_price({nifty, aapl}, "AAPL"), 210.0);
        QCOMPARE(reference_price({aapl, nifty}, "NIFTY 50"), 25000.0);
        QCOMPARE(reference_price({QJsonObject{{"symbol", "RELIANCE.NS"}, {"price", 1300.0}}}, "NSE:RELIANCE-EQ"),
                 1300.0);
        // Data that names no symbol belongs to whatever it is wired into.
        QCOMPARE(reference_price({QJsonObject{{"price", 9.5}}}, "AAPL"), 9.5);
    }

    void price_must_be_a_price() {
        QCOMPARE(reference_price({}, "AAPL"), 0.0);
        QCOMPARE(reference_price({QJsonValue(210.0), QJsonValue("210"), QJsonValue()}, "AAPL"), 0.0);
        QCOMPARE(reference_price({QJsonObject{{"price", 0}, {"ltp", -3}, {"last", "210"}}}, "AAPL"), 0.0);
        QCOMPARE(reference_price({QJsonObject{{"price", QJsonValue()}, {"close", 208.5}}}, "AAPL"), 208.5);
        // The first of price, ltp, last and close that is there.
        QCOMPARE(reference_price({QJsonObject{{"close", 1.0}, {"last", 2.0}, {"ltp", 3.0}, {"price", 4.0}}}, "X"), 4.0);
        QCOMPARE(reference_price({QJsonObject{{"close", 1.0}, {"last", 2.0}}}, "X"), 2.0);
    }

    // ── Which position a node acts on ───────────────────────────────────────────────────────────
    void the_position_a_node_means() {
        const PositionLine other{}; // another symbol, or closed
        const PositionLine delivery{true, true, true};
        const PositionLine intraday{true, false, true};
        const PositionLine delivery_elsewhere{true, true, false};
        const PositionLine margin_elsewhere{true, false, false};

        QCOMPARE(pick_position({}), kNoPosition);
        QCOMPARE(pick_position({other, other}), kNoPosition);
        // The only one, whatever the node's product and exchange happen to say.
        QCOMPARE(pick_position({other, intraday}), 1);
        QCOMPARE(pick_position({margin_elsewhere}), 0);
        // Several: the node's product decides, then its exchange.
        QCOMPARE(pick_position({intraday, delivery}), 1);
        QCOMPARE(pick_position({delivery, intraday, other}), 0);
        QCOMPARE(pick_position({delivery_elsewhere, intraday, delivery}), 2);
        // Never a guess.
        QCOMPARE(pick_position({intraday, margin_elsewhere}), kSeveralPositions);
        QCOMPARE(pick_position({delivery, delivery}), kSeveralPositions);
        QCOMPARE(pick_position({delivery_elsewhere, delivery_elsewhere}), kSeveralPositions);
    }

    // ── Closing and protecting a position ───────────────────────────────────────────────────────
    void close_never_flips() {
        QCOMPARE(close_quantity(5, 10), 5.0);
        QCOMPARE(close_quantity(50, 10), 10.0);
        QCOMPARE(close_quantity(0, 10), 10.0);
        QCOMPARE(close_quantity(-1, 10), 10.0);
        QCOMPARE(close_quantity(kNaN, 10), 10.0);
        QCOMPARE(close_quantity(5, 0), -1.0);
        QCOMPARE(close_quantity(5, -10), -1.0);
        QCOMPARE(close_quantity(5, kNaN), -1.0);
    }

    void direction_of_a_position() {
        QCOMPARE(position_direction(10, "LONG"), 1);
        QCOMPARE(position_direction(10, "short"), -1);
        QCOMPARE(position_direction(10, " SELL "), -1);
        QCOMPARE(position_direction(-10, ""), -1);
        QCOMPARE(position_direction(-10, "long"), -1); // a signed quantity wins
        QCOMPARE(position_direction(10, ""), 1);
        QCOMPARE(position_direction(0, "long"), 0);
        QCOMPARE(position_direction(kNaN, "long"), 0);
    }

    void protective_stop() {
        QCOMPARE(trailing_stop_price(100, 1, "percent", 5), 95.0);
        QCOMPARE(trailing_stop_price(100, -1, "percent", 5), 105.0);
        QCOMPARE(trailing_stop_price(100, 1, "points", 7.5), 92.5);
        QCOMPARE(trailing_stop_price(100, 1, "percent", 100), -1.0);
        QCOMPARE(trailing_stop_price(100, 1, "points", 100), -1.0); // a stop at 0 protects nothing
        QCOMPARE(trailing_stop_price(0, 1, "percent", 5), -1.0);
        QCOMPARE(trailing_stop_price(kNaN, 1, "percent", 5), -1.0);
        QCOMPARE(trailing_stop_price(100, 0, "percent", 5), -1.0);
        QCOMPARE(trailing_stop_price(100, 1, "percent", kNaN), -1.0);

        // Rounded away from the market, never tighter than asked.
        QCOMPARE(round_to_tick(95.07, "NSE", 1), 95.05);
        QCOMPARE(round_to_tick(95.07, "nse", -1), 95.10);
        QCOMPARE(round_to_tick(95.05, "NSE", 1), 95.05);
        QCOMPARE(round_to_tick(95.05, "NSE", -1), 95.05);
        QCOMPARE(round_to_tick(95.077, "NASDAQ", 1), 95.07);
        QCOMPARE(round_to_tick(95.071, "NASDAQ", -1), 95.08);

        // The instrument's own tick, where it is known: 0.10 for a share of 1300 rupees, 0.0025
        // for a currency future.
        QCOMPARE(round_to_tick(1234.57, "NSE", 1, 0.10), 1234.5);
        QCOMPARE(round_to_tick(1234.51, "NSE", -1, 0.10), 1234.6);
        QCOMPARE(round_to_tick(84.1234, "CDS", 1, 0.0025), 84.1225);
        QCOMPARE(round_to_tick(84.1225, "CDS", -1, 0.0025), 84.1225);
        QCOMPARE(round_to_tick(20055, "NSE", 1, 5), 20055.0);
    }

    // ── A stop that follows the price ───────────────────────────────────────────────────────────
    void a_position_without_a_stop_gets_one() {
        const TrailSteps steps = trail_steps({}, 1, 100, 95, 5);
        QVERIFY(steps.move.isEmpty());
        QCOMPARE(steps.uncovered, 100.0);
    }

    void running_again_does_not_add_a_second_stop() {
        // The stop of the last run follows the price already.
        const TrailSteps steps = trail_steps({{95, 5, 100}}, 1, 100, 95, 5);
        QVERIFY(steps.move.isEmpty());
        QCOMPARE(steps.uncovered, 0.0);
        // Nor is it sent to the broker again for a few ticks ("percent" of another price).
        QVERIFY(trail_steps({{95, 5, 100}}, 1, 100, 95.4, 5.1).move.isEmpty());
        QVERIFY(trail_steps({{105, 5, 100}}, -1, 100, 104.6, 4.9).move.isEmpty());
        // Nor after the price came back: the stop stays where the best price brought it.
        QVERIFY(trail_steps({{98, 5, 100}}, 1, 100, 90, 5).move.isEmpty());
        QVERIFY(trail_steps({{102, 5, 100}}, -1, 100, 110, 5).move.isEmpty());
    }

    void a_fixed_stop_starts_to_follow() {
        using Move = QVector<QPair<int, double>>;
        // The one an order brought along, moved up to the new distance ...
        QCOMPARE(trail_steps({{90, 0, 100}}, 1, 100, 95, 5).move, (Move{{0, 95.0}}));
        QCOMPARE(trail_steps({{110, 0, 100}}, -1, 100, 105, 5).move, (Move{{0, 105.0}}));
        // ... but never away from the price.
        QCOMPARE(trail_steps({{97, 0, 100}}, 1, 100, 95, 5).move, (Move{{0, 97.0}}));
        QCOMPARE(trail_steps({{103, 0, 100}}, -1, 100, 105, 5).move, (Move{{0, 103.0}}));
        // Only a target so far.
        QCOMPARE(trail_steps({{0, 0, 100}}, 1, 100, 95, 5).move, (Move{{0, 95.0}}));
        QCOMPARE(trail_steps({{0, 0, 100}}, -1, 100, 105, 5).move, (Move{{0, 105.0}}));
        // Another distance than the last time.
        QCOMPARE(trail_steps({{95, 5, 100}}, 1, 100, 98, 2).move, (Move{{0, 98.0}}));
        QCOMPARE(trail_steps({{95, 5, 100}}, 1, 100, 90, 10).move, (Move{{0, 95.0}}));
    }

    void only_what_has_no_stop_gets_a_new_one() {
        using Move = QVector<QPair<int, double>>;
        const TrailSteps bought_more = trail_steps({{95, 5, 60}}, 1, 100, 95, 5);
        QVERIFY(bought_more.move.isEmpty());
        QCOMPARE(bought_more.uncovered, 40.0);

        const TrailSteps mixed = trail_steps({{95, 5, 40}, {90, 0, 30}}, 1, 100, 95, 5);
        QCOMPARE(mixed.move, (Move{{1, 95.0}}));
        QCOMPARE(mixed.uncovered, 30.0);

        // Asked for a part of the position: the other stops are left as they are.
        const TrailSteps part = trail_steps({{90, 0, 40}, {90, 0, 60}}, 1, 40, 95, 5);
        QCOMPARE(part.move, (Move{{0, 95.0}}));
        QCOMPARE(part.uncovered, 0.0);
    }

    // ── Scale In ────────────────────────────────────────────────────────────────────────────────
    void tranches_are_as_equal_as_whole_units_allow() {
        QCOMPARE(split_tranches(10, 4), (QVector<double>{3, 3, 2, 2})); // was 2, 2, 2, 4
        QCOMPARE(split_tranches(100, 4), (QVector<double>{25, 25, 25, 25}));
        QCOMPARE(split_tranches(7, 7), (QVector<double>(7, 1.0)));
        QCOMPARE(split_tranches(5, 1), (QVector<double>{5}));
    }

    void tranches_that_cannot_be_ordered() {
        // 3 units in 4 orders used to be three orders for 0 and one for 3.
        QVERIFY(split_tranches(3, 4).isEmpty());
        QVERIFY(split_tranches(0, 4).isEmpty());
        QVERIFY(split_tranches(-10, 4).isEmpty());
        QVERIFY(split_tranches(10, 0).isEmpty());
        QVERIFY(split_tranches(10, -1).isEmpty());
        QVERIFY(split_tranches(kNaN, 4).isEmpty());
        QVERIFY(split_tranches(kInf, 4).isEmpty());
        QVERIFY(split_tranches(1e-9, 4).isEmpty());
    }

    void tranches_add_up_exactly() {
        for (int total = 1; total <= 60; ++total) {
            for (int n = 1; n <= total; ++n) {
                const QVector<double> parts = split_tranches(total, n);
                QCOMPARE(parts.size(), n);
                double sum = 0, least = parts.first(), most = parts.first();
                for (const double q : parts) {
                    QCOMPARE(q, std::floor(q));
                    sum += q;
                    least = std::min(least, q);
                    most = std::max(most, q);
                }
                QCOMPARE(sum, double(total));
                QVERIFY(least >= 1);
                QVERIFY(most - least <= 1);
            }
        }
        // Fractions (crypto, fractional shares) are not rounded away.
        const QVector<double> parts = split_tranches(0.5, 3);
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[0] + parts[1] + parts[2], 0.5);
        for (const double q : parts)
            QVERIFY(qAbs(q - 0.5 / 3) < 1e-7);
    }

    void journal_of_a_complete_scale_in() {
        ScaleInJournal j(10, split_tranches(10, 4));
        QList<double> sent;
        while (!j.finished()) {
            sent << j.next_size();
            j.add(QJsonObject{{"order_id", "A"}}, true, {});
        }
        QCOMPARE(sent, (QList<double>{3, 3, 2, 2}));
        QVERIFY(j.problem().isEmpty());
        const QJsonObject out = j.output("AAPL", "buy", "alpaca", "live");
        QCOMPARE(out["quantity_ordered"].toDouble(), 10.0);
        QCOMPARE(out["total_quantity"].toDouble(), 10.0);
        QCOMPARE(out["tranches_executed"].toInt(), 4);
        QCOMPARE(out["orders"].toArray().size(), 4);
        QCOMPARE(out["orders"].toArray()[2].toObject()["tranche"].toInt(), 3);
        QCOMPARE(out["orders"].toArray()[2].toObject()["quantity"].toDouble(), 2.0);
        QVERIFY(!out.contains("stopped_early"));
        // STOP pressed after the last order changes nothing about it.
        j.stop();
        QVERIFY(j.problem().isEmpty());
    }

    void journal_of_a_refused_tranche() {
        ScaleInJournal j(10, split_tranches(10, 4));
        j.add({}, true, {});
        j.add(QJsonObject{{"error", "margin"}}, false, "margin");
        QVERIFY(j.finished());
        QCOMPARE(j.problem(), QString("Tranche 2 of 4 was not accepted (margin). 3 of 10 were ordered."));
        const QJsonObject out = j.output("AAPL", "buy", "alpaca", "live");
        QCOMPARE(out["quantity_ordered"].toDouble(), 3.0);
        QCOMPARE(out["tranches_executed"].toInt(), 1);
        QCOMPARE(out["orders"].toArray().size(), 2);

        // A refusal without a reason is still a refusal.
        ScaleInJournal silent(4, split_tranches(4, 2));
        silent.add({}, false, {});
        QVERIFY(silent.finished());
        QVERIFY(silent.problem().contains("no reason was given"));
        QCOMPARE(silent.output("A", "buy", "x", "live")["quantity_ordered"].toDouble(), 0.0);
    }

    void journal_of_a_stopped_workflow() {
        ScaleInJournal j(10, split_tranches(10, 4));
        j.add({}, true, {});
        j.add({}, true, {});
        QVERIFY(!j.finished());
        j.stop();
        QCOMPARE(j.problem(), QString("The workflow was stopped after 2 of 4 tranches. 6 of 10 were ordered."));
        QVERIFY(j.output("AAPL", "buy", "paper", "paper")["stopped_early"].toBool());
    }

    // ── Stop loss and take profit of an order ───────────────────────────────────────────────────
    void exits_on_the_right_side() {
        QCOMPARE(exit_levels_problem(true, 100, 95, 110), QString());
        QCOMPARE(exit_levels_problem(false, 100, 105, 90), QString());
        QCOMPARE(exit_levels_problem(true, 100, 105, 110),
                 QString("The stop loss (105) must be below the entry price (100) of a buy"));
        QCOMPARE(exit_levels_problem(true, 100, 95, 90),
                 QString("The take profit (90) must be above the entry price (100) of a buy"));
        QCOMPARE(exit_levels_problem(false, 100, 95.5, 90),
                 QString("The stop loss (95.5) must be above the entry price (100) of a sell"));
        QCOMPARE(exit_levels_problem(false, 100, 105, 110),
                 QString("The take profit (110) must be below the entry price (100) of a sell"));
        // At the entry price itself it would close at once as well.
        QVERIFY(exit_levels_problem(true, 100, 100, 110).startsWith("The stop loss"));
        QVERIFY(exit_levels_problem(false, 100, 105, 100).startsWith("The take profit"));
    }

    void exits_are_optional() {
        QCOMPARE(exit_levels_problem(true, 100, 0, 0), QString());
        QCOMPARE(exit_levels_problem(true, 100, 95, 0), QString());
        QCOMPARE(exit_levels_problem(true, 100, 0, 110), QString());
        QCOMPARE(exit_levels_problem(false, 100, 0, 110),
                 QString("The take profit (110) must be below the entry price (100) of a sell"));
        QCOMPARE(exit_levels_problem(false, 100, 95, 0),
                 QString("The stop loss (95) must be above the entry price (100) of a sell"));
    }

    void exits_of_a_market_order() {
        // Its price is not known yet: only the two levels say something about each other.
        QCOMPARE(exit_levels_problem(true, 0, 95, 110), QString());
        QCOMPARE(exit_levels_problem(true, 0, 95, 0), QString());
        QCOMPARE(exit_levels_problem(false, 0, 110, 95), QString());
        QCOMPARE(exit_levels_problem(true, 0, 110, 95),
                 QString("The stop loss (110) must be below the take profit (95) of a buy"));
        QCOMPARE(exit_levels_problem(false, 0, 95, 110),
                 QString("The stop loss (95) must be above the take profit (110) of a sell"));
        QVERIFY(!exit_levels_problem(true, 0, 100, 100).isEmpty());
        QCOMPARE(exit_levels_problem(true, kNaN, 95, 110), QString());
    }

    void exits_that_are_no_prices() {
        QVERIFY(exit_levels_problem(true, 100, -5, 0).contains("cannot be negative"));
        QVERIFY(exit_levels_problem(true, 100, 0, -5).contains("cannot be negative"));
        QVERIFY(exit_levels_problem(true, 0, kNaN, 0).contains("cannot be negative"));
        QVERIFY(exit_levels_problem(true, 0, 0, kNaN).contains("cannot be negative"));
    }

    void a_stop_that_follows_the_price() {
        QCOMPARE(exit_levels_problem(true, 100, 95, 110, 2.5), QString());
        QCOMPARE(exit_levels_problem(true, 0, 95, 0, 2.5), QString());
        // Without a stop loss there is nothing that could follow, and the distance would do nothing.
        QCOMPARE(exit_levels_problem(true, 100, 0, 110, 2.5),
                 QString("Trail Distance needs a Stop Loss to start from"));
        QCOMPARE(exit_levels_problem(true, 100, 95, 110, -1), QString("Trail Distance cannot be negative"));
        QCOMPARE(exit_levels_problem(true, 100, 95, 110, kNaN), QString("Trail Distance cannot be negative"));
        QCOMPARE(exit_levels_problem(true, 100, 105, 110, 2.5),
                 QString("The stop loss (105) must be below the entry price (100) of a buy"));
    }

    // ── An order that went out as several ───────────────────────────────────────────────────────
    void a_tranche_that_went_out_in_part() {
        ScaleInJournal j(6000, split_tranches(6000, 2));
        j.add({}, true, {});
        j.add({}, false, "Only 1800 of 3000 went out", 1800);
        QVERIFY(j.finished());
        QCOMPARE(j.output("NIFTY", "buy", "x", "live")["quantity_ordered"].toDouble(), 4800.0);
        QCOMPARE(j.problem(),
                 QString("Tranche 2 of 2 was not accepted (Only 1800 of 3000 went out). 4800 of 6000 were ordered."));
    }

    void orders_that_count_as_one() {
        const OrderLine open{"open", "open", 0, {}, false};
        const OrderLine partial{"open", "partial", 300, {}, false};
        const OrderLine filled{"complete", "filled", 1800, {}, true};
        const OrderLine refused{"rejected", "rejected", 0, "Margin shortfall", true};
        const OrderLine cancelled{"cancelled", "cancelled", 500, {}, true};

        // One order is reported as it is.
        for (const OrderLine& line : {open, partial, filled, refused, cancelled}) {
            const OrderLine one = combined_line({line});
            QCOMPARE(one.state, line.state);
            QCOMPARE(one.status, line.status);
            QCOMPARE(one.filled, line.filled);
            QCOMPARE(one.over, line.over);
        }
        QCOMPARE(combined_line({}).over, false);

        OrderLine all = combined_line({filled, filled});
        QCOMPARE(all.state, QString("filled"));
        QCOMPARE(all.filled, 3600.0);
        QVERIFY(all.over);

        // Still working: what has filled so far belongs to the whole.
        all = combined_line({filled, open});
        QCOMPARE(all.state, QString("partial"));
        QCOMPARE(all.filled, 1800.0);
        QVERIFY(!all.over);
        QCOMPARE(combined_line({open, partial}).state, QString("partial"));
        QCOMPARE(combined_line({open, open}).state, QString("open"));

        // One of them is refused: the whole can no longer fill, and its reason is the one to show.
        for (const auto& lines :
             {QVector<OrderLine>{filled, open, refused}, QVector<OrderLine>{refused, open, filled}}) {
            all = combined_line(lines);
            QCOMPARE(all.state, QString("rejected"));
            QCOMPARE(all.message, QString("Margin shortfall"));
            QCOMPARE(all.filled, 1800.0);
            QVERIFY(all.over);
        }
        QCOMPARE(combined_line({filled, cancelled}).state, QString("cancelled"));
        QCOMPARE(combined_line({filled, cancelled}).filled, 2300.0);
    }
};

QTEST_APPLESS_MAIN(TstWorkflowBridgeLogic)
#include "tst_workflow_bridge_logic.moc"

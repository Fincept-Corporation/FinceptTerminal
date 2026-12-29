// TradeSetStats: a set of trades worked out in a separate script, a stop tried on ten trades by
// hand, and the check that a stop chosen on the first half has to pass on the second.

#include "services/analytics/TradeSetStats.h"

#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace fincept::services::analytics;
using namespace fincept::services::analytics::trades;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

TradeOutcome trade(double percent, double value = 10'000, double worst = kNoStat, double costs = kNoStat) {
    TradeOutcome t;
    t.percent = percent;
    t.value = value;
    t.net = percent / 100 * value;
    t.worst = worst;
    t.costs = costs;
    return t;
}

QVector<TradeOutcome> twenty_four() {
    QVector<TradeOutcome> out;
    for (double p : {2.0,  -1.0, 0.5,  -1.0, 3.0,  -0.8, 1.2,  -1.0, 0.4,  -0.6, 2.5,  -1.0,
                     -0.3, 1.1,  -0.9, 0.7,  -1.0, 4.0,  -0.5, 0.9,  -1.0, 1.6,  -0.7, 0.2})
        out.append(trade(p));
    return out;
}

bool has(const QVector<TradeFact>& facts, TradeFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const TradeFact& f) { return f.kind == kind; });
}

} // namespace

class TstTradeSetStats : public QObject {
    Q_OBJECT
  private slots:
    void edge_or_luck() {
        const TradeEdge e = trade_edge(twenty_four(), 2);
        QCOMPARE(e.n, 24);
        QCOMPARE(e.wins, 12);
        NEAR(e.total, 830, 1e-9);
        NEAR(e.average, 0.3458333333333333, 1e-12);
        NEAR(e.average_error, 0.2948211916130769, 1e-12);
        NEAR(e.average_win, 1.5083333333333335, 1e-12);
        NEAR(e.average_loss, -0.8166666666666665, 1e-12);
        NEAR(e.win_rate(), 0.5, 0);
        NEAR(e.win_rate_needed(), 0.3512544802867383, 1e-12);
        NEAR(e.sharpe.sharpe, 0.8294556229909118, 1e-9);
        NEAR(e.sharpe.error, 0.6466615904677611, 1e-9);
        NEAR(e.luck(), 1 - 0.9001967391441228, 1e-7);
        NEAR(e.trades_needed, 38.822494682067465, 1e-6);
        // Without a period the probability is the same, only the annual figures are per trade.
        const TradeEdge per_trade = trade_edge(twenty_four(), kNoStat);
        NEAR(per_trade.sharpe.above_zero, e.sharpe.above_zero, 1e-12);
        NEAR(per_trade.trades_needed, e.trades_needed, 1e-9);
    }

    void odd_sets() {
        QCOMPARE(trade_edge({}, 1).n, 0);
        QVERIFY(std::isnan(trade_edge({}, 1).total));
        QVERIFY(std::isnan(trade_edge({trade(1)}, 1).average_error));
        TradeOutcome broken;
        QCOMPARE(trade_edge({broken, trade(1), trade(qQNaN())}, 1).n, 1);
        QVector<TradeOutcome> same(30, trade(1)); // no spread: a ratio would be infinite
        const TradeEdge e = trade_edge(same, 1);
        QVERIFY(std::isnan(e.luck()));
        QVERIFY(std::isnan(e.win_rate_needed()));
        NEAR(e.average, 1, 1e-12);
        const TradeEdge zeros = trade_edge(QVector<TradeOutcome>(25, trade(0)), 1);
        QCOMPARE(zeros.wins, 0);
        QVERIFY(std::isnan(zeros.average_win));
        QVERIFY(trade_facts(trade_evidence(same, 1)).size() < 6);
    }

    void a_few_trades_or_many() {
        const auto t = twenty_four();
        NEAR(total_without_best(t, 0), 830, 1e-9);
        NEAR(total_without_best(t, 1), 430, 1e-9);
        NEAR(total_without_best(t, 3), -120, 1e-9);
        NEAR(total_without_best(t, 5), -480, 1e-9);
        QVERIFY(std::isnan(total_without_best(t, 24)));
        QCOMPARE(trades_that_carry(t), 3);
        QCOMPARE(trades_that_carry({trade(-1), trade(0.5)}), 0);
        QCOMPARE(trades_that_carry({}), 0);
        QCOMPARE(trades_that_carry({trade(1), trade(1)}), 2);
    }

    void a_stop_by_hand() {
        const QVector<QPair<double, double>> rows{{3, -0.5},  {2, -1.5}, {-4, -4.2}, {-5, -5.5},  {1, -0.2},
                                                  {-1, -1.1}, {4, -2.5}, {-3, -3.3}, {0.5, -0.4}, {-2, -2.4}};
        QVector<TradeOutcome> t;
        for (const auto& r : rows)
            t.append(trade(r.first, 1'000, r.second, 1));
        NEAR(total_with_stop(t, 0), -45, 1e-9);
        NEAR(total_with_stop(t, 2), -50, 1e-9);
        NEAR(total_with_stop(t, 3), -18, 1e-9);
        const StopCurve c = stop_curve(t);
        QCOMPARE(c.trades, 10);
        QCOMPARE(c.points.size(), 60);
        NEAR(c.actual, -45, 1e-9);
        NEAR(c.points.last().distance, 5.61, 1e-9);
        NEAR(c.points.last().total, -45, 1e-9); // wider than every loss: nothing changes
        QCOMPARE(c.points.last().stopped, 0);
        const StopPoint& best = c.points.at(c.best);
        QVERIFY(best.stopped <= 5);
        for (const StopPoint& p : c.points) {
            QVERIFY(p.total <= best.total || p.stopped > 5); // closing most trades is no candidate
            NEAR(p.total, total_with_stop(t, p.distance), 1e-9);
        }
        const auto two =
            std::find_if(c.points.cbegin(), c.points.cend(), [](const StopPoint& p) { return p.distance > 1.9; });
        QCOMPARE(two->stopped, 5);
        QCOMPARE(two->winners, 1);
        QVERIFY(std::isnan(c.checked_gain)); // ten trades cannot be split
        QVERIFY(stop_curve(t.mid(0, 9)).points.isEmpty());
        QVERIFY(stop_curve({}).points.isEmpty());
        QVERIFY(stop_curve(twenty_four()).points.isEmpty()); // no worst results on record
        QVERIFY(std::isnan(total_with_stop(twenty_four(), 2)));
        QVERIFY(stop_curve(QVector<TradeOutcome>(12, trade(1, 100, 0))).points.isEmpty()); // never under water
    }

    void a_stop_in_the_noise_is_not_proposed() {
        // Every trade dips 0.5 %, then the losers fall on: a stop at 0.4 % would have the best total
        // of all, and close every single trade.
        QVector<TradeOutcome> t;
        for (int i = 0; i < 40; ++i)
            t.append(i % 4 == 0 ? trade(0.1, 1'000, -0.5) : trade(-3, 1'000, -3));
        const StopCurve c = stop_curve(t);
        const auto top = std::max_element(c.points.cbegin(), c.points.cend(),
                                          [](const StopPoint& a, const StopPoint& b) { return a.total < b.total; });
        QCOMPARE(top->stopped, 40);
        QVERIFY(c.points.at(c.best).stopped <= 20);
        QVERIFY(std::isnan(c.checked_distance));
    }

    void one_disaster_does_not_stretch_the_axis() {
        QVector<TradeOutcome> t;
        for (int i = 0; i < 60; ++i)
            t.append(trade(i % 2 ? 1 : -1, 1'000, -1.0 - 0.01 * i));
        t.append(trade(-60, 1'000, -60));
        QVERIFY(stop_curve(t).points.last().distance < 3);
    }

    void the_second_half_decides() {
        QVector<TradeOutcome> t;
        for (int i = 0; i < 20; ++i)
            t.append(i % 2 ? trade(2, 1'000, -1) : trade(-6, 1'000, -6));
        QVector<TradeOutcome> holds = t + t;
        StopCurve c = stop_curve(holds);
        NEAR(c.checked_distance, 1.02, 1e-9);
        NEAR(c.checked_gain, 498, 1e-6); // ten losers cut from 6 % to 1.02 %
        QVERIFY(has(trade_facts(trade_evidence(holds, 1)), TradeFact::Kind::StopHoldsUp));

        QVector<TradeOutcome> fails = t;
        for (int i = 0; i < 20; ++i)
            fails.append(trade(2, 1'000, -3));
        c = stop_curve(fails);
        NEAR(c.checked_gain, -604, 1e-6); // twenty winners thrown out on the way
        const auto facts = trade_facts(trade_evidence(fails, 1));
        QVERIFY(!has(facts, TradeFact::Kind::StopHoldsUp));

        // Winners that all dip deeper than the losers fall: no distance helps.
        QVector<TradeOutcome> dips;
        for (int i = 0; i < 40; ++i)
            dips.append(i % 2 ? trade(5, 1'000, -4) : trade(-1, 1'000, -1));
        QVERIFY(std::isnan(stop_curve(dips).checked_distance));
        QVERIFY(has(trade_facts(trade_evidence(dips, 1)), TradeFact::Kind::StopHurts));
    }

    void the_stop_it_has() {
        QVector<TradeOutcome> t;
        for (int i = 0; i < 12; ++i)
            t.append(trade(1, 1'000, -0.5));
        for (double w : {-2.0, -2.1, -2.3}) {
            t.append(trade(w, 1'000, w));
            t.last().exit = "stop_loss";
        }
        t.append(trade(1, 1'000, -0.1));
        t.last().exit = "trailing_stop";
        while (t.size() < 24)
            t.append(trade(1, 1'000, -0.5));
        const auto facts = trade_facts(trade_evidence(t, 1));
        const auto own = std::find_if(facts.cbegin(), facts.cend(),
                                      [](const TradeFact& f) { return f.kind == TradeFact::Kind::OwnStop; });
        QVERIFY(own != facts.cend());
        QCOMPARE(own->n, 4);
        QCOMPARE(own->m, 24);
        const StopCurve c = stop_curve(t);
        QCOMPARE(c.own_stops, 4);
        NEAR(c.own_distance, 2.1, 1e-12);
        QVERIFY(is_stop_exit("SL"));
        QVERIFY(is_stop_exit(" Stop_Loss "));
        QVERIFY(!is_stop_exit("signal"));
        QVERIFY(!is_stop_exit(QString()));
    }

    void exits_and_sides() {
        QVector<TradeOutcome> t{trade(1), trade(2), trade(-3), trade(4), trade(-1)};
        t[0].exit = t[1].exit = t[2].exit = "signal";
        t[3].exit = "take_profit";
        t[4].exit = "stop_loss";
        t[2].is_short = t[4].is_short = true;
        const auto x = by_exit(t);
        QCOMPARE(x.size(), 3);
        QCOMPARE(x[0].key, QStringLiteral("take_profit"));
        QCOMPARE(x[1].key, QStringLiteral("signal"));
        QCOMPARE(x[1].n, 3);
        NEAR(x[1].total, 0, 1e-9);
        NEAR(x[1].win_rate(), 2.0 / 3, 1e-12);
        QCOMPARE(x[2].key, QStringLiteral("stop_loss"));
        const auto s = by_side(t);
        QCOMPARE(s.size(), 2);
        QCOMPARE(s[0].key, QStringLiteral("long"));
        NEAR(s[0].total, 700, 1e-9);
        NEAR(s[1].average, -2, 1e-12);
        QVERIFY(by_side({}).isEmpty());
    }

    void room_for_costs() {
        const CostRoom r = cost_room({trade(1, 1'000, kNoStat, 2), trade(-0.2, 3'000, kNoStat, 6)});
        NEAR(r.now, 0.2, 1e-12);
        NEAR(r.break_even, 0.3, 1e-12);
        NEAR(r.times(), 1.5, 1e-12);
        QVERIFY(std::isnan(cost_room({}).break_even));
        const CostRoom unknown = cost_room({trade(1, 1'000)});
        QVERIFY(std::isnan(unknown.now));
        NEAR(unknown.break_even, 1, 1e-12);
        QVERIFY(std::isnan(unknown.times()));
        QVERIFY(cost_room({trade(-1, 1'000, kNoStat, 2)}).break_even < 0);
        QVERIFY(std::isnan(cost_room({trade(-1, 1'000, kNoStat, 2)}).times()));
    }

    void the_course_of_a_trade() {
        QVector<TradeOutcome> t{trade(2), trade(3), trade(1), trade(-1), trade(-2), trade(-3)};
        const double best[] = {4, 4, 5, 1.5, 0.2, 1.0};
        const int bars[] = {3, 5, 9, 10, 2, 12};
        for (int i = 0; i < 6; ++i) {
            t[i].best = best[i];
            t[i].bars = bars[i];
        }
        const TradeCourse c = trade_course(t);
        NEAR(c.kept, 0.5, 1e-12);
        NEAR(c.ahead_by, 1, 1e-12);
        QCOMPARE(c.losers, 3);
        QCOMPARE(c.were_ahead, 2);
        NEAR(c.bars_winners, 5, 0);
        NEAR(c.bars_losers, 10, 0);
        QVERIFY(std::isnan(c.winner_depth)); // three winners
        QVERIFY(std::isnan(trade_course({}).kept));
    }

    void how_deep_winners_go() {
        // 21 winners 0 … 2 % under water in steps of 0.1, so 95 % of them within 1.9 %.
        QVector<TradeOutcome> t;
        for (int i = 0; i <= 20; ++i)
            t.append(trade(1, 1'000, -0.1 * i));
        for (double w : {-0.5, -1.9, -2.5, -4.0})
            t.append(trade(w, 1'000, w));
        const TradeCourse c = trade_course(t);
        NEAR(c.winner_depth, 1.9, 1e-9);
        NEAR(c.losers_deeper, 0.5, 1e-12);
        QVERIFY(has(trade_facts(trade_evidence(t, 1)), TradeFact::Kind::WinnersShallow));
        // Same shape for both: the depth says nothing.
        for (int i = 1; i <= 20; ++i)
            t.append(trade(-0.1 * i, 1'000, -0.1 * i));
        QVERIFY(!has(trade_facts(trade_evidence(t, 1)), TradeFact::Kind::WinnersShallow));
    }

    void what_is_worth_saying() {
        using Kind = TradeFact::Kind;
        QVERIFY(trade_facts(trade_evidence({}, 1)).isEmpty());
        const auto few = trade_facts(trade_evidence(twenty_four().mid(0, 12), 1));
        QCOMPARE(few.size(), 1); // nothing else is said about twelve trades
        QCOMPARE(few.first().kind, Kind::TooFew);

        auto f = trade_facts(trade_evidence(twenty_four(), 1));
        QCOMPARE(f.first().kind, Kind::EdgeUnproven);
        NEAR(f.first().a, 1 - 0.9001967391441228, 1e-7);
        QVERIFY(has(f, Kind::HangsOnFew));
        QVERIFY(!has(f, Kind::BroadBase));

        QVector<TradeOutcome> t;
        for (int i = 0; i < 100; ++i) {
            t.append(trade(i % 3 == 0 ? -1.0 : 1.0 + 0.01 * i, 1'000, -0.5, 1));
            t.last().is_short = i % 3 == 0;
            t.last().exit = i % 3 == 0 ? "timeout" : "signal";
        }
        f = trade_facts(trade_evidence(t, 1));
        QCOMPARE(f.first().kind, Kind::EdgeLikely);
        QVERIFY(has(f, Kind::BroadBase));
        QVERIFY(has(f, Kind::SideLoses));
        QVERIFY(!has(f, Kind::ExitLoses)); // all of them exactly −1 %: no spread to test
        QVERIFY(!has(f, Kind::CostsTight));
        for (TradeOutcome& x : t)
            x.costs = 30;
        QVERIFY(has(trade_facts(trade_evidence(t, 1)), Kind::CostsTight));
        for (TradeOutcome& x : t)
            x = trade(-x.percent, 1'000, -3, 1);
        f = trade_facts(trade_evidence(t, 1));
        QCOMPARE(f.first().kind, Kind::LossLikely);
        QVERIFY(has(f, Kind::LosesBeforeCosts));
        QVERIFY(std::is_sorted(f.cbegin(), f.cend(),
                               [](const TradeFact& a, const TradeFact& b) { return a.weight > b.weight; }));
    }
};

QTEST_APPLESS_MAIN(TstTradeSetStats)
#include "tst_trade_set_stats.moc"

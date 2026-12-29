// tst_algo_round_trips — the fills of a deployment counted as trades
// (services/algo_trading/AlgoRoundTrips.h). The history dialog counted exit fills: a position closed
// in two fills was two trades, and an option basket none at all.

#include "services/algo_trading/AlgoRoundTrips.h"

#include <QTest>

using fincept::algo::perf::ClosedTrade;
using fincept::algo::perf::trade_stats;
using fincept::services::algo::AlgoTradeRow;
using fincept::services::algo::round_trips;

namespace {

struct FillLine {
    const char* side;
    double quantity;
    double price;
    double pnl; // of an exit, net
    const char* reason;
    double fees = 0;
    const char* leg = "";
};

/// The rows as the store returns them: newest first.
QVector<AlgoTradeRow> stored(const QVector<FillLine>& in_order) {
    QVector<AlgoTradeRow> rows;
    qint64 t = 1000;
    for (const FillLine& line : in_order) {
        AlgoTradeRow row;
        row.t_ms = t;
        row.side = QString::fromLatin1(line.side);
        row.quantity = line.quantity;
        row.price = line.price;
        row.pnl = line.pnl;
        row.reason = QString::fromLatin1(line.reason);
        row.fees = line.fees;
        row.gross_pnl = row.is_exit() ? line.pnl + line.fees : 0;
        row.leg_symbol = QString::fromLatin1(line.leg);
        rows.prepend(row);
        t += 1000;
    }
    return rows;
}

constexpr const char* kIn = "entry_signal";

} // namespace

class TstAlgoRoundTrips : public QObject {
    Q_OBJECT
  private slots:
    void one_entry_and_one_exit() {
        const auto trades =
            round_trips(stored({{"BUY", 10, 100, 0, kIn, 1}, {"SELL", 10, 110, 98, "take_profit", 1}}), true);
        QCOMPARE(trades.size(), 1);
        QCOMPARE(trades[0].entry_ms, qint64(1000));
        QCOMPARE(trades[0].exit_ms, qint64(2000));
        QCOMPARE(trades[0].net_pnl, 98.0);
        QCOMPARE(trades[0].gross_pnl, 99.0);
        QCOMPARE(trades[0].fees, 2.0);
        QCOMPARE(trades[0].ret_pct, 9.8);
    }

    void an_exit_in_two_fills_is_one_trade() {
        // The first part made 40, the rest lost 100: a losing trade, not one win and one loss.
        const auto trades = round_trips(stored({{"BUY", 10, 100, 0, kIn},
                                                {"SELL", 4, 110, 40, "exit_signal"},
                                                {"SELL", 6, 83.3333, -100, "stop_loss"},
                                                {"BUY", 10, 90, 0, kIn},
                                                {"SELL", 10, 95, 50, "exit_signal"}}),
                                        true);
        const auto stats = trade_stats(trades);
        QCOMPARE(stats.trades, 2);
        QCOMPARE(stats.wins, 1);
        QCOMPARE(stats.losses, 1);
        QCOMPARE(stats.win_rate_pct, 50.0);
        QCOMPARE(trades[0].net_pnl, -60.0);
        QCOMPARE(trades[0].exit_ms, qint64(3000));
        QCOMPARE(trades[1].net_pnl, 50.0);
    }

    void a_short_trade() {
        const auto trades = round_trips(stored({{"SELL", 5, 200, 0, kIn}, {"BUY", 5, 180, 100, "exit_signal"}}), true);
        QCOMPARE(trades.size(), 1);
        QCOMPARE(trades[0].net_pnl, 100.0);
        QCOMPARE(trades[0].ret_pct, 10.0);
    }

    void an_open_position_is_no_closed_trade() {
        QVERIFY(round_trips(stored({{"BUY", 10, 100, 0, kIn}}), false).isEmpty());
        // Closed in part only: its result is not known yet.
        QVERIFY(round_trips(stored({{"BUY", 10, 100, 0, kIn}, {"SELL", 4, 110, 40, "exit_signal"}}), false).isEmpty());
        QVERIFY(round_trips({}, true).isEmpty());
        // Nothing was ever sold and yet nothing is held: closed elsewhere, at a price nobody knows.
        QVERIFY(round_trips(stored({{"BUY", 10, 100, 0, kIn}}), true).isEmpty());
    }

    void a_part_closed_at_the_broker_does_not_join_two_trades() {
        // 10 bought, 4 of them sold by hand elsewhere, 6 sold here; then a new trade.
        const QVector<FillLine> first = {{"BUY", 10, 100, 0, kIn}, {"SELL", 6, 110, 60, "exit_signal"}};
        QCOMPARE(round_trips(stored(first), true).size(), 1);
        QVector<FillLine> both = first;
        both << FillLine{"BUY", 10, 100, 0, kIn} << FillLine{"SELL", 10, 90, -100, "stop_loss"};
        const auto trades = round_trips(stored(both), true);
        QCOMPARE(trades.size(), 2);
        QCOMPARE(trades[0].net_pnl, 60.0);
        QCOMPARE(trades[1].net_pnl, -100.0);
    }

    void an_option_basket_is_one_trade() {
        // A short straddle: 100 + 90 received, bought back for 60 + 110, 5 of fees per fill.
        const auto trades = round_trips(stored({{"SELL", 50, 100, 0, kIn, 5, "CE"},
                                                {"SELL", 50, 90, 0, kIn, 5, "PE"},
                                                {"BUY", 50, 60, 1990, "stop_loss", 5, "CE"},
                                                {"BUY", 50, 110, -1010, "stop_loss", 5, "PE"}}),
                                        true);
        QCOMPARE(trades.size(), 1);
        QCOMPARE(trades[0].net_pnl, 980.0);
        QCOMPARE(trades[0].fees, 20.0);
        const auto stats = trade_stats(trades);
        QCOMPARE(stats.wins, 1);
        QCOMPARE(stats.win_rate_pct, 100.0);
    }

    void legs_stored_without_their_result() {
        // As written by earlier versions: pnl 0 on every leg. The prices tell: 40 won on one, 20 lost on the other.
        const QVector<FillLine> old = {{"SELL", 50, 100, 0, kIn, 0, "CE"},
                                       {"SELL", 50, 90, 0, kIn, 0, "PE"},
                                       {"BUY", 50, 60, 0, "exit_signal", 0, "CE"},
                                       {"BUY", 50, 110, 0, "exit_signal", 0, "PE"}};
        auto rows = stored(old);
        const auto trades = round_trips(rows, true);
        QCOMPARE(trades.size(), 1);
        QCOMPARE(trades[0].net_pnl, 1000.0);
        QCOMPARE(trades[0].gross_pnl, 1000.0);
        // With a leg missing the prices tell nothing, and 0 would be invented.
        rows.removeFirst();
        QVERIFY(round_trips(rows, true).isEmpty());
        QVERIFY(round_trips(rows, false).isEmpty());
    }

    void a_history_that_begins_in_the_middle_of_a_trade() {
        const auto trades = round_trips(
            stored(
                {{"SELL", 6, 110, 60, "exit_signal"}, {"BUY", 10, 100, 0, kIn}, {"SELL", 10, 90, -100, "stop_loss"}}),
            true);
        QCOMPARE(trades.size(), 2);
        QCOMPARE(trades[0].net_pnl, 60.0);
        QCOMPARE(trades[0].entry_ms, qint64(0));
        QCOMPARE(trades[1].net_pnl, -100.0);
    }

    void fractions_add_up_to_nothing() {
        const auto trades = round_trips(stored({{"BUY", 0.3, 100, 0, kIn},
                                                {"SELL", 0.1, 101, 0.1, "exit_signal"},
                                                {"SELL", 0.2, 101, 0.2, "exit_signal"}}),
                                        false);
        QCOMPARE(trades.size(), 1);
    }
};

QTEST_APPLESS_MAIN(TstAlgoRoundTrips)
#include "tst_algo_round_trips.moc"

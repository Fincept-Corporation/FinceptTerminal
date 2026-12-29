// DeploymentCheck: fills put together to positions, ranges checked against a separate script, and the
// cases where nothing may be claimed.

#include "services/algo_trading/DeploymentCheck.h"

#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace fincept::services::algo;
using namespace fincept::services::algo::check;

#define NEAR(actual, expected, eps)                                                                                    \
    QVERIFY2(std::abs((actual) - (expected)) <= (eps),                                                                 \
             qPrintable(QStringLiteral("%1 != %2").arg(double(actual), 0, 'g', 15).arg(double(expected), 0, 'g', 15)))

namespace {

AlgoTradeRow fill(qint64 t, bool exit, double qty, double price, double pnl = 0, double ref = 0,
                  const char* side = "") {
    AlgoTradeRow r;
    r.t_ms = t;
    r.reason = exit ? "exit_signal" : "entry_signal";
    r.quantity = qty;
    r.price = price;
    r.pnl = pnl;
    r.ref_price = ref;
    r.side = *side ? QString::fromLatin1(side) : exit ? QStringLiteral("SELL") : QStringLiteral("BUY");
    return r;
}

// `n` closed positions of 1,000 each, the first `wins` of them +2 %, the rest −1 %; newest first.
QVector<AlgoTradeRow> closed(int n, int wins) {
    QVector<AlgoTradeRow> f;
    for (int i = 0; i < n; ++i) {
        f.prepend(fill(1'000 * (2 * i + 1), false, 10, 100));
        f.prepend(fill(1'000 * (2 * i + 2), true, 10, 100, i < wins ? 20 : -10));
    }
    return f;
}

BacktestRecord hundred() {
    BacktestRecord b;
    b.trades = 100;
    b.wins = 52;
    b.average = 0.3;
    b.sd = 2.1;
    b.days = 365;
    return b;
}

bool has(const QVector<CheckFact>& facts, CheckFact::Kind kind) {
    return std::any_of(facts.cbegin(), facts.cend(), [kind](const CheckFact& f) { return f.kind == kind; });
}

} // namespace

class TstDeploymentCheck : public QObject {
    Q_OBJECT
  private slots:
    // How fills become trades is tst_algo_round_trips' subject; here only what is left out.
    void trades_that_can_be_compared() {
        const QVector<AlgoTradeRow> f{
            fill(9'000, false, 5, 110),    // still open
            fill(5'000, true, 6, 104, 24), // the second part of the first exit
            fill(4'000, true, 4, 105, 20), //
            fill(3'000, false, 4, 102.5),  // entered in two fills
            fill(2'000, false, 6, 100),    //
            fill(1'000, true, 3, 99, -5),  // its entry was not read
        };
        const auto t = closed_trades(f, false);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t[0].entry_ms, 2'000);
        QCOMPARE(t[0].exit_ms, 5'000);
        NEAR(t[0].net_pnl, 44, 1e-9);
        NEAR(t[0].ret_pct, 44.0 / 10.10, 1e-9);
        QVERIFY(closed_trades({}, true).isEmpty());
        // The newest trade was closed in part by hand at the broker: it counts once nothing is held.
        const QVector<AlgoTradeRow> part{fill(20, true, 6, 110, 60), fill(10, false, 10, 100)};
        QVERIFY(closed_trades(part, false).isEmpty());
        QCOMPARE(closed_trades(part, true).size(), 1);
    }

    void what_the_fills_cost() {
        const Slippage s = slippage({fill(1, false, 1, 100.05, 0, 100), fill(2, true, 1, 99.98, 0, 100),
                                     fill(3, false, 1, 200.1, 0, 200), fill(4, false, 1, 50, 0, 0),
                                     fill(5, false, 1, 50, 0, 49, "?")});
        QCOMPARE(s.fills, 3); // without a reference price or a side there is nothing to measure
        NEAR(s.average, 4, 1e-9);
        NEAR(s.error, 1, 1e-9);
        QVERIFY(std::isnan(slippage({}).average));
        QVERIFY(std::isnan(slippage({fill(1, false, 1, 101, 0, 100)}).error));
    }

    void win_rate_against_the_backtest() {
        const Measure m = check_wins(14, 34, 52, 100);
        NEAR(m.now, 14.0 / 34, 1e-12);
        NEAR(m.expected, 0.52, 1e-12);
        NEAR(m.low, 11.0 / 34, 1e-12);
        NEAR(m.high, 24.0 / 34, 1e-12);
        NEAR(m.luck, 0.346188069960949, 1e-9);
        NEAR(check_wins(5, 34, 52, 100).luck, 0.00014760229826924187, 1e-10);
        NEAR(check_wins(30, 34, 52, 100).luck, 0.00015824671044294887, 1e-10);
        QVERIFY(!check_wins(4, 9, 52, 100).known()); // too few
        QVERIFY(!check_wins(4, 20, 0, 0).known());
        QVERIFY(std::isnan(check_wins(0, 0, 52, 100).now));
        QVERIFY(check_wins(20, 20, 100, 100).luck > 0.5); // never lost in either
    }

    void average_trade_against_the_backtest() {
        const Measure m = check_average(-0.5, 34, hundred());
        NEAR(m.low, -0.5171096253583307, 1e-9);
        NEAR(m.high, 1.1171096253583306, 1e-9);
        NEAR(m.luck, 0.05499396566340775, 1e-7);
        QVERIFY(!check_average(-0.5, 5, hundred()).known());
        BacktestRecord old = hundred();
        old.average = old.sd = kNoCheck; // saved before the summary had it
        QVERIFY(!check_average(-0.5, 34, old).known());
        QVERIFY(!check_average(kNoCheck, 34, hundred()).known());
        BacktestRecord thin = hundred();
        thin.trades = 9;
        QVERIFY(!check_average(-0.5, 34, thin).known());
    }

    void as_often_as_in_the_backtest() {
        const Measure m = check_pace(34, 60, hundred());
        NEAR(m.expected, 100.0 / 365 * 60, 1e-9);
        NEAR(m.low, 9, 0);
        NEAR(m.high, 26, 0);
        NEAR(m.luck, 0.0007499834846345088, 1e-9);
        NEAR(check_pace(3, 60, hundred()).luck, 0.0002764969114208095, 1e-9);
        NEAR(check_pace(0, 60, hundred()).luck, 4.553815211597383e-07, 1e-12);
        QVERIFY(!check_pace(0, 2, hundred()).known()); // half a trade was due
        QVERIFY(!check_pace(5, 0, hundred()).known());
        QVERIFY(!check_pace(5, kNoCheck, hundred()).known());
    }

    void slippage_against_the_assumption() {
        const Measure m = check_slippage({40, 6, 1}, 2);
        NEAR(m.low, 2 - 1.959963984540054, 1e-12);
        QVERIFY(m.luck < 0.001);
        QVERIFY(!check_slippage({4, 6, 1}, 2).known());
        QVERIFY(!check_slippage({40, 6, 1}, kNoCheck).known());
    }

    void the_cone() {
        NEAR(cone_width(10, hundred()), 6.96491205974634, 1e-9);
        NEAR(cone_width(0, hundred()), 0, 0);
        QVERIFY(std::isnan(cone_width(5, BacktestRecord{})));
    }

    void the_whole_check() {
        using Kind = CheckFact::Kind;
        CheckInput in;
        in.fills = closed(34, 14);
        QCOMPARE(check_deployment(in).facts.first().kind, Kind::NoBacktest);

        in.backtest = hundred();
        in.days = 120;
        auto d = check_deployment(in);
        QCOMPARE(d.trips.size(), 34);
        QCOMPARE(d.wins, 14);
        NEAR(d.average, (14 * 2 - 20 * 1) / 34.0, 1e-9);
        QCOMPARE(d.measures, 3);
        NEAR(d.limit, 0.05 / 3, 1e-12);
        QCOMPARE(d.facts.first().kind, Kind::InLine);
        QVERIFY(has(d.facts, Kind::PaperFills));
        QVERIFY(!has(d.facts, Kind::WinsOff));

        in.fills = closed(34, 4);
        d = check_deployment(in);
        QVERIFY(has(d.facts, Kind::WinsOff));
        QVERIFY(!has(d.facts, Kind::InLine));

        in.fills = closed(34, 14);
        in.days = 30; // four times too many trades
        d = check_deployment(in);
        QVERIFY(has(d.facts, Kind::PaceOff));

        in.fills = closed(6, 0);
        in.days = 21;
        d = check_deployment(in);
        QCOMPARE(d.facts.first().kind, Kind::TooFew);
        QVERIFY(!d.win_rate.known());

        in.paper = false;
        in.assumed_slippage = 2;
        in.fills = closed(34, 14);
        in.days = 120;
        for (AlgoTradeRow& f : in.fills)
            f.ref_price = f.side == "BUY" ? 99.9 + (f.t_ms % 7) * 0.001 : 100.1 + (f.t_ms % 5) * 0.001; // 10 bps worse
        d = check_deployment(in);
        QCOMPARE(d.measures, 4);
        QVERIFY(has(d.facts, Kind::SlippageWorse));
        QVERIFY(!has(d.facts, Kind::PaperFills));

        in.same_instrument = false;
        d = check_deployment(in);
        QVERIFY(!d.average_trade.known());
        QVERIFY(has(d.facts, Kind::OtherInstrument));
        in.same_instrument = true;
        in.backtest.average = in.backtest.sd = kNoCheck;
        QVERIFY(has(check_deployment(in).facts, Kind::AverageMissing));
        in.backtest = {6, 4, 0.8, 1.5, 400};
        d = check_deployment(in);
        QVERIFY(has(d.facts, Kind::ThinBacktest));
        QVERIFY(!d.average_trade.known());
        QVERIFY(d.win_rate.high - d.win_rate.low > 0.6); // six trades say little about the true rate
        QCOMPARE(check_deployment({}).trips.size(), 0);
    }
};

QTEST_APPLESS_MAIN(TstDeploymentCheck)
#include "tst_deployment_check.moc"

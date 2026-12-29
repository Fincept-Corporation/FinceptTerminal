// Unit tests for src/services/algo_trading/TestedRules.{h,cpp}: a strategy of the Backtesting tab,
// deployed as Algo Trading rules, holds a position on exactly the bars on which the engine that
// tested it did. tests/data/backtesting/tested_rules.json holds those bars, written by the engines
// themselves (make_tested_rules.py beside it); here the algo engine's own evaluator decides.

#include "algo_engine/ConditionEvaluator.h"
#include "algo_engine/ExecutionModel.h"
#include "services/algo_trading/TestedRules.h"

#include <QFile>
#include <QJsonDocument>
#include <QTest>

using namespace fincept::services;
using fincept::algo::ConditionEvaluator;
using fincept::algo::OhlcvCandle;

namespace {

QJsonObject tr_reference() {
    QFile f(QStringLiteral(FINCEPT_SOURCE_DIR "/tests/data/backtesting/tested_rules.json"));
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
}

QVector<OhlcvCandle> tr_bars(const QJsonArray& rows) {
    QVector<OhlcvCandle> out;
    qint64 t = 1672617600000;
    for (const auto& r : rows) {
        const QJsonArray x = r.toArray();
        OhlcvCandle c;
        c.open_time = t;
        c.close_time = t += 86400000;
        c.open = x[0].toDouble();
        c.high = x[1].toDouble();
        c.low = x[2].toDouble();
        c.close = x[3].toDouble();
        c.volume = x[4].toDouble();
        c.is_closed = true;
        out.append(c);
    }
    return out;
}

backtest::BtSetup tr_setup(const QString& engine, const QString& strategy) {
    backtest::BtSetup s;
    s.engine = engine;
    s.strategy_id = strategy;
    s.strategy_name = strategy;
    s.symbols = {QStringLiteral("SPY")};
    return s;
}

} // namespace

class TstTestedRules : public QObject {
    Q_OBJECT

  private slots:
    void the_same_bars_as_the_engine_that_tested_it_data() {
        QTest::addColumn<QJsonObject>("reference");
        const QJsonArray cases = tr_reference().value("cases").toArray();
        QVERIFY(cases.size() > 50);
        for (const auto& c : cases) {
            const QJsonObject o = c.toObject();
            QTest::newRow(qPrintable(QStringLiteral("%1 %2 %3").arg(
                o["engine"].toString(), o["strategy"].toString(),
                QString::fromUtf8(QJsonDocument(o["params"].toObject()).toJson(QJsonDocument::Compact)))))
                << o;
        }
    }

    void the_same_bars_as_the_engine_that_tested_it() {
        QFETCH(QJsonObject, reference);
        static const QVector<OhlcvCandle> bars = tr_bars(tr_reference().value("bars").toArray());
        algo::AlgoStrategy s;
        QVERIFY(algo::rules_of_tested(reference["engine"].toString(), reference["strategy"].toString(),
                                      reference["params"].toObject(), s));
        const QString expected = reference["held"].toString();
        QCOMPARE(expected.size(), bars.size());
        bool held = false;
        for (int i = 1; i < bars.size(); ++i) {
            const auto window = bars.mid(0, i + 1);
            held = held ? !ConditionEvaluator::evaluate_group(s.exit_conditions, s.exit_logic, window).triggered
                        : ConditionEvaluator::evaluate_group(s.entry_conditions, s.entry_logic, window).triggered &&
                              !ConditionEvaluator::evaluate_group(s.exit_conditions, s.exit_logic, window).triggered;
            if (held != (expected[i] == QLatin1Char('1')))
                QFAIL(qPrintable(QStringLiteral("bar %1: %2, the engine %3")
                                     .arg(i)
                                     .arg(held ? "held" : "flat", expected[i] == QLatin1Char('1') ? "held" : "flat")));
        }
    }

    void what_cannot_be_written_is_refused() {
        const QList<std::pair<const char*, const char*>> refused{
            {"vectorbt", "buy_and_hold"}, {"vectorbt", "rebalance_periodic"}, {"vectorbt", "keltner_breakout"},
            {"vectorbt", "obv_trend"},    {"backtestingpy", "rsi"},           {"backtestingpy", "breakout"},
            {"backtestingpy", "psar"},    {"zipline", "dual_momentum"},       {"bt", "dual_momentum"},
            {"fincept", "sma_crossover"}, {"vectorbt", "no_such_strategy"}};
        for (const auto& [engine, strategy] : refused) {
            const auto r = algo::from_backtest(tr_setup(QLatin1String(engine), QLatin1String(strategy)));
            QVERIFY2(!r.why_not.isEmpty(), strategy);
            QVERIFY2(r.strategy.entry_conditions.isEmpty() && r.strategy.id.isEmpty(), strategy);
        }
        auto weekly = tr_setup(QStringLiteral("vectorbt"), QStringLiteral("rsi"));
        weekly.interval = QStringLiteral("1wk");
        QVERIFY(!algo::from_backtest(weekly).why_not.isEmpty());
    }

    void stops_size_and_costs_come_along() {
        auto setup = tr_setup(QStringLiteral("vectorbt"), QStringLiteral("rsi"));
        setup.stop_loss_pct = 4;
        setup.take_profit_pct = 9;
        setup.sizing_value = 30;
        setup.cost_preset = QStringLiteral("generic_bps");
        const auto r = algo::from_backtest(setup);
        QVERIFY(r.why_not.isEmpty());
        QCOMPARE(r.strategy.stop_loss, 4.0);
        QCOMPARE(r.strategy.take_profit, 9.0);
        QCOMPARE(r.strategy.position_size_pct, 30.0);
        const auto costs = fincept::algo::CostModel::from_json(r.strategy.cost_model);
        QVERIFY(std::abs(costs.commission_pct - 0.1) < 1e-9); // 10 bp
        QVERIFY(std::abs(costs.slippage_bps - 5.0) < 1e-9);
        QCOMPARE(algo::from_backtest(setup).strategy.id, r.strategy.id); // the same setup, the same strategy
        setup.strategy_params = QJsonObject{{"period", 7}};
        QVERIFY(algo::from_backtest(setup).strategy.id != r.strategy.id);
        setup.allow_short = true;
        setup.leverage = 2;
        QVERIFY(algo::from_backtest(setup).notes.size() > r.notes.size());
    }

    void the_summary_counts_closed_trades() {
        backtest::BtRun run;
        QVERIFY(algo::summary_of_run(run, tr_setup(QStringLiteral("vectorbt"), QStringLiteral("rsi"))).isEmpty());
        run.t = {1000, 2000, 3000};
        run.equity = {100000, 120000, 90000};
        for (const double pct : {0.10, -0.04, 0.03}) {
            backtest::BtTrade t;
            t.pnl_pct = pct;
            t.pnl = pct * 1000;
            run.trades.append(t);
        }
        run.trades.last().open = true;
        const auto s = algo::summary_of_run(run, tr_setup(QStringLiteral("vectorbt"), QStringLiteral("rsi")));
        QCOMPARE(s["total_trades"].toInt(), 2);
        QCOMPARE(s["win_rate"].toDouble(), 50.0);
        QVERIFY(std::abs(s["trade_avg_pct"].toDouble() - 3.0) < 1e-9);
        QVERIFY(std::abs(s["trade_sd_pct"].toDouble() - 9.899494936611665) < 1e-9);
        QVERIFY(std::abs(s["total_return"].toDouble() + 10.0) < 1e-9);
        QVERIFY(std::abs(s["max_drawdown"].toDouble() - 25.0) < 1e-9);
    }
};

QTEST_GUILESS_MAIN(TstTestedRules)
#include "tst_tested_rules.moc"

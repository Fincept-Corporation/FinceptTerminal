#include "services/algo_trading/TestedRules.h"

#include "algo_engine/ExecutionModel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>

#include <cmath>
#include <initializer_list>

namespace fincept::services::algo {

namespace {

/// One side of a comparison: an indicator's line, or a number.
struct Operand {
    QString indicator; ///< empty = `number`
    QJsonObject params;
    QString field = QStringLiteral("value");
    int bars_ago = 0;
    double number = 0;
};

Operand num(double v) {
    Operand o;
    o.number = v;
    return o;
}
Operand line(const char* indicator, const QJsonObject& params = {}, const char* field = "value", int bars_ago = 0) {
    Operand o;
    o.indicator = QLatin1String(indicator);
    o.params = params;
    o.field = QLatin1String(field);
    o.bars_ago = bars_ago;
    return o;
}
Operand over(const char* indicator, int period) {
    return line(indicator, {{"period", period}});
}
Operand close_price() {
    return line("CLOSE");
}
Operand band(int period, double std_dev, const char* field) {
    return line("BOLLINGER", {{"period", period}, {"std_dev", std_dev}}, field);
}

QJsonObject rule(const Operand& a, const char* op, const Operand& b) {
    QJsonObject r{{"indicator", a.indicator},
                  {"params", a.params},
                  {"field", a.field},
                  {"offset", a.bars_ago},
                  {"operator", QLatin1String(op)}};
    if (b.indicator.isEmpty()) {
        r["compare_mode"] = QStringLiteral("value");
        r["value"] = b.number;
        return r;
    }
    r["compare_mode"] = QStringLiteral("indicator");
    r["compare_indicator"] = b.indicator;
    r["compare_params"] = b.params;
    r["compare_field"] = b.field;
    r["compare_offset"] = b.bars_ago;
    return r;
}

QJsonObject all_of(const QJsonArray& rules) {
    return QJsonObject{{"type", "group"}, {"logic", "AND"}, {"children", rules}};
}

/// The parameters as the engines read them: the first name that is there, whole numbers rounded.
struct Params {
    const QJsonObject& given;
    double number(std::initializer_list<const char*> names, double otherwise) const {
        for (const char* n : names)
            if (const QJsonValue v = given.value(QLatin1String(n)); v.isDouble())
                return v.toDouble();
        return otherwise;
    }
    int whole(std::initializer_list<const char*> names, int otherwise) const {
        return static_cast<int>(std::lround(number(names, otherwise)));
    }
};

} // namespace

bool rules_of_tested(const QString& engine, const QString& id, const QJsonObject& params, AlgoStrategy& out) {
    const Params p{params};
    const bool vbt = engine == QLatin1String("vectorbt");
    const bool bt = engine == QLatin1String("bt");
    const bool zl = engine == QLatin1String("zipline");
    const bool btp = engine == QLatin1String("backtestingpy");
    if (!vbt && !bt && !zl && !btp)
        return false;
    // bt and zipline hold a position while a condition lasts; the other two act when lines cross.
    const bool state = bt || zl;

    const auto set = [&out](const QJsonArray& entry, const QJsonArray& exit, const char* exit_logic = "AND") {
        out.entry_conditions = entry;
        out.entry_logic = QStringLiteral("AND");
        out.exit_conditions = exit;
        out.exit_logic = QLatin1String(exit_logic);
        return true;
    };
    const auto above_below = [&](const Operand& a, const Operand& b) {
        return state ? set({rule(a, ">", b)}, {rule(a, "<=", b)})
                     : set({rule(a, "crosses_above", b)}, {rule(a, "crosses_below", b)});
    };
    // bt's and zipline's z-score, and all of Backtesting.py's bands, divide by n - 1.
    const auto sample = [](int n) { return n > 1 ? std::sqrt(static_cast<double>(n) / (n - 1)) : 1.0; };
    const auto macd = [&p](const char* field) {
        return line("MACD",
                    {{"fast", p.whole({"fastPeriod", "macdFast"}, 12)},
                     {"slow", p.whole({"slowPeriod", "macdSlow"}, 26)},
                     {"signal", p.whole({"signalPeriod"}, 9)}},
                    field);
    };
    const Operand close = close_price();

    if (id == QLatin1String("sma_crossover") || id == QLatin1String("ema_crossover")) {
        const char* kind = id.startsWith(QLatin1Char('s')) ? "SMA" : "EMA";
        return above_below(over(kind, p.whole({"fastPeriod"}, 10)), over(kind, p.whole({"slowPeriod"}, 20)));
    }
    if (id == QLatin1String("macd"))
        return above_below(macd("line"), macd("signal_line"));
    if (id == QLatin1String("macd_zero_cross") && (zl || btp))
        return set({rule(macd("line"), "crosses_above", num(0))}, {rule(macd("line"), "crosses_below", num(0))});
    if (id == QLatin1String("triple_ma") && !bt) {
        const char* kind = vbt ? "EMA" : "SMA";
        const Operand fast = over(kind, p.whole({"fastPeriod"}, zl ? 10 : 5));
        const Operand medium = over(kind, p.whole({"mediumPeriod"}, 20));
        const Operand slow = over(kind, p.whole({"slowPeriod"}, 50));
        QJsonArray exit{rule(fast, "<", medium)};
        if (btp)
            exit.append(rule(medium, "<", slow));
        return set({rule(fast, ">", medium), rule(medium, ">", slow)}, exit);
    }
    if (id == QLatin1String("adx_trend") && !btp) { // Backtesting.py smooths its ADX differently
        const int n = p.whole({"adxPeriod", "period"}, 14);
        const double level = p.number({"adxThreshold", "threshold"}, 25);
        const Operand adx = line("ADX", {{"period", n}});
        const Operand up = line("ADX", {{"period", n}}, "plus_di");
        const Operand down = line("ADX", {{"period", n}}, "minus_di");
        if (zl)
            return set({rule(adx, ">", num(level)), rule(close, ">", over("SMA", n))},
                       {rule(adx, "<=", num(level)), rule(close, "<=", over("SMA", n))}, "OR");
        const QJsonArray entry{rule(adx, ">", num(level)), rule(up, ">", down)};
        if (bt)
            return set(entry, {rule(adx, "<=", num(level)), rule(up, "<=", down)}, "OR");
        return set(entry, {all_of({rule(adx, ">", num(level)), rule(down, ">", up)}), rule(adx, "<", num(level * 0.7))},
                   "OR");
    }
    if (id == QLatin1String("bollinger_bands")) {
        const int n = p.whole({"period"}, 20);
        const double k = p.number({"stdDev"}, 2.0) * (btp ? sample(n) : 1.0);
        return set({rule(close, "<", band(n, k, "lower"))}, {rule(close, ">", band(n, k, "upper"))});
    }
    if (id == QLatin1String("mean_reversion")) {
        const int n = p.whole({"period", "window"}, 20);
        const double z = p.number({"zThreshold", "z_threshold", "threshold"}, 2.0);
        if (vbt)
            return set({rule(close, "crosses_below", band(n, z, "lower"))},
                       {rule(close, "crosses_above", band(n, z / 2, "upper"))});
        const QJsonArray entry{rule(close, "<", band(n, z * sample(n), "lower"))};
        if (state)
            return set(entry, {rule(close, ">=", band(n, p.number({"exitZ"}, 0.0) * sample(n), "upper"))});
        // Out within half a deviation of the mean, or beyond the level on the other side.
        const Operand near_mean = band(n, sample(n) * 0.5, "pct_b");
        return set(entry,
                   {all_of({rule(near_mean, ">", num(0)), rule(near_mean, "<", num(1))}),
                    rule(close, ">", band(n, z * sample(n), "upper"))},
                   "OR");
    }
    if (id == QLatin1String("rsi") && !btp) { // Backtesting.py's RSI is the simple-average one
        const Operand rsi = over("RSI", p.whole({"period"}, 14));
        const Operand low = num(p.number({"oversold"}, 30)), high = num(p.number({"overbought"}, 70));
        return state ? set({rule(rsi, "<", low)}, {rule(rsi, ">", high)})
                     : set({rule(rsi, "crosses_below", low)}, {rule(rsi, "crosses_above", high)});
    }
    if (id == QLatin1String("stochastic")) {
        const QJsonObject periods{{"k_period", p.whole({"kPeriod", "k_period"}, 14)},
                                  {"d_period", p.whole({"dPeriod", "d_period"}, 3)}};
        const Operand k = line("STOCHASTIC", periods, "k"), d = line("STOCHASTIC", periods, "d");
        const Operand low = num(p.number({"oversold"}, 20)), high = num(p.number({"overbought"}, 80));
        if (zl)
            return set({rule(d, "<", low)}, {rule(d, ">", high)});
        return set({rule(k, "crosses_above", d), rule(k, "<", low)}, {rule(k, "crosses_below", d), rule(k, ">", high)});
    }
    if (id == QLatin1String("williams_r") && !bt) {
        const Operand r = over("WILLIAMS_R", p.whole({"period"}, 14));
        return set({rule(r, "<", num(p.number({"oversold"}, -80)))},
                   {rule(r, ">", num(p.number({"overbought"}, -20)))});
    }
    if (id == QLatin1String("cci") && !bt) {
        const Operand cci = over("CCI", p.whole({"period"}, 20));
        const double level = p.number({"threshold"}, 100);
        return set({rule(cci, "<", num(zl ? -level : p.number({"lower"}, -100)))},
                   {rule(cci, ">", num(zl ? level : p.number({"upper"}, 100)))});
    }
    if (id == QLatin1String("momentum")) {
        const Operand roc = over("ROC", p.whole({"lookback", "period"}, state ? 12 : 20));
        // bt and zipline take a fraction, the others percent.
        const double level = state ? p.number({"threshold"}, 0.02) * 100.0 : p.number({"threshold"}, 0.0);
        return set({rule(roc, ">", num(level))}, {rule(roc, "<", num(-level))});
    }
    if (id == QLatin1String("dual_momentum") && !state) { // the other two rank a portfolio with it
        const Operand short_roc = over("ROC", p.whole({"shortLookback"}, 20));
        const Operand long_roc = over("ROC", p.whole({"longLookback"}, 60));
        const double level = p.number({"threshold"}, 0.0);
        return set({rule(short_roc, ">", num(level)), rule(long_roc, ">", num(level))},
                   {rule(short_roc, "<", num(-level))});
    }
    if (id == QLatin1String("breakout")) {
        if (btp && p.number({"atrStop", "atrMult"}, 1.5) > 0)
            return false; // its stop is a multiple of the ATR
        const QJsonObject n{{"period", p.whole({"period"}, 20)}};
        return set({rule(close, ">", line("DONCHIAN", n, "upper", 1))},
                   {rule(close, "<", line("DONCHIAN", n, "lower", 1))});
    }
    if (id == QLatin1String("macd_adx") && (vbt || zl)) {
        const Operand adx = over("ADX", p.whole({"adxPeriod"}, 14));
        const Operand level = num(p.number({"adxThreshold", "threshold"}, 25));
        if (zl)
            return set({rule(macd("line"), ">", num(0)), rule(adx, ">", level)},
                       {rule(macd("line"), "<=", num(0)), rule(adx, "<=", level)}, "OR");
        return set({rule(macd("line"), ">", macd("signal_line")), rule(adx, ">", level)},
                   {rule(macd("line"), "<", macd("signal_line"))});
    }
    if (id == QLatin1String("bollinger_rsi") && (vbt || zl)) {
        const int n = p.whole({"bbPeriod", "period"}, 20);
        const double k = p.number({"stdDev"}, 2.0);
        const Operand rsi = over("RSI", p.whole({"rsiPeriod"}, 14));
        return set(
            {rule(close, "<", band(n, k, "lower")), rule(rsi, "<", num(p.number({"oversold", "rsiOversold"}, 30)))},
            {rule(close, ">", band(n, k, vbt ? "upper" : "middle")),
             rule(rsi, ">", num(p.number({"overbought", "rsiOverbought"}, 70)))},
            "OR");
    }
    if (id == QLatin1String("rsi_macd") && zl) {
        const Operand rsi = over("RSI", p.whole({"rsiPeriod"}, 14));
        return set({rule(rsi, "<", num(p.number({"rsiLower"}, 40))), rule(macd("line"), ">", num(0))},
                   {rule(rsi, ">", num(p.number({"rsiUpper"}, 60))), rule(macd("line"), "<", num(0))}, "OR");
    }
    if (id == QLatin1String("ichimoku") && btp) {
        const QJsonObject n{{"tenkan", p.whole({"tenkanPeriod"}, 9)}, {"kijun", p.whole({"kijunPeriod"}, 26)}};
        const Operand tenkan = line("ICHIMOKU", n, "tenkan_sen"), kijun = line("ICHIMOKU", n, "kijun_sen");
        return set({rule(tenkan, "crosses_above", kijun)}, {rule(tenkan, "crosses_below", kijun)});
    }
    if (id == QLatin1String("mfi") && btp) {
        const Operand mfi = over("MFI", p.whole({"period"}, 14));
        return set({rule(mfi, "<", num(p.number({"oversold"}, 20)))},
                   {rule(mfi, ">", num(p.number({"overbought"}, 80)))});
    }
    return false;
}

TestedRules from_backtest(const backtest::BtSetup& setup) {
    TestedRules out;
    AlgoStrategy& s = out.strategy;
    const QString name = setup.strategy_name.isEmpty() ? setup.strategy_id : setup.strategy_name;
    if (!algo_timeframes().contains(setup.interval)) {
        out.why_not = QCoreApplication::translate("TestedRules", "Algo Trading has no %1 bars.").arg(setup.interval);
        return out;
    }
    if (!rules_of_tested(setup.engine, setup.strategy_id, setup.strategy_params, s)) {
        out.why_not =
            QCoreApplication::translate("TestedRules",
                                        "The rules of %1 on this engine cannot be written as Algo Trading rules, so it "
                                        "would not trade what was tested.")
                .arg(name);
        return out;
    }
    s.timeframe = setup.interval;
    s.stop_loss = setup.stop_loss_pct;
    s.take_profit = setup.take_profit_pct;
    s.position_size_pct = 100.0;
    if (setup.sizing == QLatin1String("percent"))
        s.position_size_pct = qBound(0.1, setup.sizing_value, 100.0);
    else
        out.notes << QCoreApplication::translate(
            "TestedRules", "An entry uses all of the capital: the size method of the backtest does not exist here.");
    if (setup.leverage > 1.0)
        out.notes << QCoreApplication::translate("TestedRules", "Without the leverage of the backtest.");
    if (setup.allow_short)
        out.notes << QCoreApplication::translate("TestedRules",
                                                 "Buys only: the short trades of the backtest are left out.");
    if (setup.interval == QLatin1String("1d"))
        out.notes << QCoreApplication::translate(
            "TestedRules", "Decided at the close of a day, filled at the first price of the next session.");

    double commission = setup.commission_pct / 100.0, slippage = setup.slippage_pct / 100.0;
    if (setup.cost_preset != QLatin1String("custom"))
        backtest::cost_preset_fractions(setup.cost_preset, &commission, &slippage);
    fincept::algo::CostModel costs;
    costs.preset = QStringLiteral("custom");
    costs.commission_pct = commission * 100.0;
    costs.slippage_bps = slippage * 10000.0;
    s.cost_model = costs.to_json();
    s.risk_free_pct = setup.risk_free_pct;

    QStringList figures;
    for (auto it = setup.strategy_params.begin(); it != setup.strategy_params.end(); ++it)
        if (it.value().isDouble())
            figures << QStringLiteral("%1 %2").arg(it.key(), QString::number(it.value().toDouble()));
    s.name = figures.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, figures.join(QStringLiteral(", ")));
    s.description = QCoreApplication::translate("TestedRules", "From the Backtesting tab.");
    // The same setup is the same strategy, however often it is deployed.
    const QJsonArray identity{setup.engine, setup.strategy_id, setup.strategy_params, setup.interval,
                              s.stop_loss,  s.take_profit,     s.position_size_pct,   s.cost_model};
    s.id = QStringLiteral("BT-") +
           QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                                        QCryptographicHash::Sha1)
                                   .toHex()
                                   .left(16));
    return out;
}

QJsonObject summary_of_run(const backtest::BtRun& run, const backtest::BtSetup& setup) {
    double sum = 0;
    int trades = 0, wins = 0;
    for (const auto& t : run.trades)
        if (!t.open && std::isfinite(t.pnl_pct)) {
            sum += t.pnl_pct * 100.0;
            ++trades;
            wins += t.pnl > 0;
        }
    if (trades == 0 || run.t.isEmpty() || run.equity.isEmpty())
        return {};
    const double average = sum / trades;
    double squares = 0;
    for (const auto& t : run.trades)
        if (!t.open && std::isfinite(t.pnl_pct))
            squares += (t.pnl_pct * 100.0 - average) * (t.pnl_pct * 100.0 - average);

    QJsonObject s{{"symbol", setup.symbols.join(QStringLiteral(", "))},
                  {"currency", run.currency},
                  {"timeframe", setup.interval},
                  {"side", "BUY"},
                  {"start_time", run.t.first()},
                  {"end_time", run.t.last()},
                  {"initial_capital", setup.capital},
                  {"final_value", run.equity.last()},
                  {"total_return", (run.equity.last() / setup.capital - 1.0) * 100.0},
                  {"total_trades", trades},
                  {"win_rate", 100.0 * wins / trades},
                  {"trade_avg_pct", average},
                  {"costs_applied", setup.cost_preset != QLatin1String("none")},
                  {"run_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    if (trades >= 2)
        s["trade_sd_pct"] = std::sqrt(squares / (trades - 1));
    double peak = run.equity.first(), deepest = 0;
    for (const double e : run.equity) {
        peak = std::max(peak, e);
        if (peak > 0)
            deepest = std::max(deepest, (1.0 - e / peak) * 100.0);
    }
    s["max_drawdown"] = deepest;
    if (const double sharpe = run.metric(QStringLiteral("performance.sharpeRatio")); std::isfinite(sharpe))
        s["sharpe_ratio"] = sharpe;
    return s;
}

} // namespace fincept::services::algo

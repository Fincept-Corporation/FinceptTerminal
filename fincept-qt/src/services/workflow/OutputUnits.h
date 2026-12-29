#pragma once
// OutputUnits — what each number in a node's output is, so that whoever prints it prints what it
// is: a backtest trade's "pnlPercent" is a fraction (0.0304), a quote's "change_percent" is in
// percent (3.04). The one list of it. A node that writes a number under a name the rules at the end
// of output_unit() would misread adds the name here.

#include "services/backtesting/BacktestingTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>

#include <cmath>
#include <initializer_list>
#include <limits>

namespace fincept::workflow {

enum class OutputUnit {
    Plain,    ///< no unit, or none that is known
    Fraction, ///< 0.0304 means 3.04 %
    Share,    ///< a part of a whole: 0.95, or 95 from a source that counts in percent
    Percent,  ///< 3.04 means 3.04 %
    Ratio,
    Price,       ///< in the currency and with the decimals of the row's instrument
    PriceChange, ///< the difference of two such prices
    Money,
    Volume,
    Count,
    Time, ///< seconds or milliseconds since 1970
};

namespace output_units_detail {

/// "change_percent" and "changePercent" -> "changepercent"
inline QString flat(const QString& key) {
    QString k = key.toLower();
    k.remove(QLatin1Char('_'));
    return k;
}

/// The names written by our own nodes and by the scripts they run, exactly as spelled there: the
/// screener's "gross_margin" is in percent, the company profile's "gross_margins" a fraction.
inline const QHash<QString, OutputUnit>& names() {
    static const QHash<QString, OutputUnit> known = [] {
        QHash<QString, OutputUnit> m;
        const auto put = [&m](OutputUnit unit, const QStringList& keys) {
            for (const QString& key : keys)
                m.insert(key, unit);
        };
        // Backtest: the engine's result, whose units the Backtesting screen knows.
        namespace bt = services::backtest;
        put(OutputUnit::Count, bt::count_metric_keys());
        put(OutputUnit::Money, bt::currency_metric_keys());
        put(OutputUnit::Price, bt::price_metric_keys());
        put(OutputUnit::Ratio, bt::ratio_metric_keys());
        put(OutputUnit::Fraction, bt::pct_metric_keys());
        // The node runs vectorbt, which measures these two against the starting capital.
        put(OutputUnit::Fraction, {"averageTradeReturn", "expectancy"});
        // No node writes this spelling; in the terminal's database and elsewhere it is in percent.
        put(OutputUnit::Percent, {"pnl_percent"});

        put(OutputUnit::Share, {"confidence", "win_rate", "winRate", "loss_rate", "lossRate", "prob_profit"});
        put(OutputUnit::Fraction,
            {// Performance Metrics, Risk Analysis, Sharpe Ratio, Drawdown, Market Regime
             "mean_daily_return", "avg_daily_return", "annualized_volatility", "current_drawdown", "drawdown", "var",
             "cvar",
             // Portfolio Optimization
             "expected_annual_return", "annual_volatility", "risk_free_rate", "return", "weight", "max_weight",
             "min_weight", "target_return", "best_return",
             // Options Chain
             "implied_volatility",
             // Ticker Stats, Fundamentals
             "return_on_assets", "return_on_equity", "earnings_growth", "revenue_growth", "gross_margins",
             "operating_margins", "ebitda_margins", "profit_margins", "held_percent_insiders",
             "held_percent_institutions", "short_percent_of_float"});
        put(OutputUnit::Percent,
            {"iv30",
             // Ticker Stats and the screener
             "dividend_yield",
             // Stock Screener
             "short_pct_float", "short_pct_out", "roe", "roa", "rotc", "gross_margin", "ebitda_margin", "net_margin",
             "eps_growth", "diluted_eps_growth", "revenue_growth_q", "revenue_growth_1y", "net_income_growth_1y",
             "ebitda_growth_1y", "fcf_growth_1y", "cfo_growth_1y"});
        put(OutputUnit::Ratio,
            {"sharpe", "rel_volume", "forward_pe", "price_to_book", "enterprise_to_revenue", "enterprise_to_ebitda"});
        put(OutputUnit::Price, {"stop_loss",
                                "take_profit",
                                "trail",
                                "spread",
                                "rate",
                                "fast_ma",
                                "slow_ma",
                                "short_ma",
                                "long_ma",
                                "mean_final",
                                "median_final",
                                "p5",
                                "p25",
                                "p75",
                                "p95",
                                "fifty_two_week_high",
                                "fifty_two_week_low",
                                "week52_high",
                                "week52_low",
                                "fifty_day_average",
                                "two_hundred_day_average"});
        put(OutputUnit::PriceChange, {"change"});
        put(OutputUnit::Money, {"collateral"});
        put(OutputUnit::Count, {"horizon_days", "simulations", "data_points", "observations"});
        put(OutputUnit::Plain, {"value"}); // whatever was measured: an index, a rate, a count
        return m;
    }();
    return known;
}

/// Objects whose keys are symbols (or confidence levels): here it is the object that has the unit.
inline const QHash<QString, OutputUnit>& tables() {
    static const QHash<QString, OutputUnit> known = {
        {"weights", OutputUnit::Fraction},           {"implied_returns", OutputUnit::Fraction},
        {"posterior_returns", OutputUnit::Fraction}, {"asset_volatility", OutputUnit::Fraction},
        {"marginal_risk", OutputUnit::Fraction},     {"risk_contributions", OutputUnit::Percent},
        {"value_at_risk", OutputUnit::Price},
    };
    return known;
}

} // namespace output_units_detail

/// Whether `key` names a moment ("timestamp", "entryDate", "market_time").
inline bool is_time_key(const QString& key) {
    const auto known = output_units_detail::names().constFind(key);
    if (known != output_units_detail::names().cend())
        return *known == OutputUnit::Time;
    const QString k = output_units_detail::flat(key);
    return k == QLatin1String("timestamp") || k == QLatin1String("time") || k == QLatin1String("datetime") ||
           k == QLatin1String("published") || k.endsWith(QLatin1String("date")) || key.endsWith(QLatin1String("_time"));
}

/// The unit of the number under `key`. `table` is the name of the object it lies in: in
/// "weights": {"AAPL": 0.4} the unit is that of the weights.
inline OutputUnit output_unit(const QString& key, const QString& table = {}) {
    if (const auto it = output_units_detail::tables().constFind(table); it != output_units_detail::tables().cend())
        return *it;
    if (const auto it = output_units_detail::names().constFind(key); it != output_units_detail::names().cend())
        return *it;

    // A name nobody listed: what it says about itself.
    const QString k = output_units_detail::flat(key);
    const auto ends = [&k](const char* tail) { return k.endsWith(QLatin1String(tail)); };
    const auto has = [&k](const char* part) { return k.contains(QLatin1String(part)); };
    const auto is_one_of = [&k](std::initializer_list<const char*> words) {
        for (const char* word : words) {
            if (k == QLatin1String(word))
                return true;
        }
        return false;
    };
    if (ends("pct") || ends("percent") || ends("percentage"))
        return OutputUnit::Percent;
    if (has("sharpe") || has("sortino") || has("calmar") || ends("ratio") || has("zscore") || has("correlation"))
        return OutputUnit::Ratio;
    if (has("volume"))
        return OutputUnit::Volume;
    if (is_time_key(key))
        return OutputUnit::Time;
    if (ends("count") || ends("trades") || k.startsWith(QLatin1String("trades")) ||
        is_one_of({"quantity", "qty", "shares"}))
        return OutputUnit::Count;
    if (ends("price") || ends("close") || is_one_of({"ltp", "last", "bid", "ask", "mid"}))
        return OutputUnit::Price;
    if (has("pnl") || has("balance") || has("capital") || ends("value") || ends("marginused") || ends("usedmargin"))
        return OutputUnit::Money;
    return OutputUnit::Plain;
}

/// Epoch milliseconds of the number under a time key. NaN when it is no moment: a "recovery_time" of
/// 12 is a duration, but a "timestamp" is one however old it is.
inline double output_time_ms(const QString& key, double v) {
    if (!std::isfinite(v))
        return v;
    if (key.endsWith(QLatin1String("_time")) && std::fabs(v) < 1e8)
        return std::numeric_limits<double>::quiet_NaN();
    return std::fabs(v) < 1e11 ? v * 1000.0 : v;
}

} // namespace fincept::workflow

// src/algo_engine/OrderSizing.h
#pragma once
// How large each entry of a deployment is.
//
// The backtest puts a percentage of the capital into every trade and carries profits and losses
// forward. A deployment could only trade a fixed number of units, so it never did what had been
// tested. `Capital` is the backtest's own rule (BacktestEngine: cash × position size, with the
// same costs and lot rounding); the others are the usual alternatives.
//
// All money is in the instrument's quote currency. Header-only, Qt Core only:
// tests/tst_algo_order_sizing.cpp.

#include "algo_engine/ExecutionModel.h"

#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <cmath>

namespace fincept::algo {

enum class SizeMode {
    Quantity, ///< the deployment's fixed quantity
    Amount,   ///< as many units as `value` buys
    Capital,  ///< `value` percent of the capital, profits and losses included
    Risk,     ///< so many units that the stop-loss costs `value` percent of the capital
};

struct OrderSizing {
    SizeMode mode = SizeMode::Quantity;
    double value = 0;   ///< Amount: money; Capital, Risk: percent
    double capital = 0; ///< Capital, Risk: what the deployment started with

    /// Key of the sizing inside AlgoDeployment::risk_limits.
    static QString json_key() { return QStringLiteral("sizing"); }

    bool is_fixed() const { return mode == SizeMode::Quantity; }
    bool uses_capital() const { return mode == SizeMode::Capital || mode == SizeMode::Risk; }

    /// Can it size an order at all? `stop_pct` = the strategy's stop-loss (or trailing stop) in percent.
    bool valid(double stop_pct) const {
        if (is_fixed())
            return true;
        if (!(value > 0) || !std::isfinite(value))
            return false;
        if (!uses_capital())
            return true;
        return value <= 100.0 && capital > 0 && std::isfinite(capital) && (mode != SizeMode::Risk || stop_pct > 0);
    }

    /// Units of the next entry at `price`, whole lots; 0 when not even one lot fits (or, for
    /// a fixed quantity, which this does not know). `realized` = net P&L of the closed trades.
    double units(const CostModel& costs, FillSide side, double price, double realized, double stop_pct) const {
        if (is_fixed() || !valid(stop_pct) || !(price > 0) || !std::isfinite(price))
            return 0;
        const double equity = uses_capital() ? std::max(0.0, capital + (std::isfinite(realized) ? realized : 0.0)) : 0;
        switch (mode) {
            case SizeMode::Amount:
                return execution::max_affordable_qty(costs, side, value, price);
            case SizeMode::Capital:
                return execution::max_affordable_qty(costs, side, equity * value / 100.0, price);
            case SizeMode::Risk: {
                const double loss_per_unit = price * stop_pct / 100.0;
                const double by_risk = execution::round_quantity(costs, equity * value / 100.0 / loss_per_unit);
                // A tight stop would ask for more than the capital can pay for.
                return std::min(by_risk, execution::max_affordable_qty(costs, side, equity, price));
            }
            case SizeMode::Quantity:
                break;
        }
        return 0;
    }

    static QString mode_id(SizeMode m) {
        switch (m) {
            case SizeMode::Amount:
                return QStringLiteral("amount");
            case SizeMode::Capital:
                return QStringLiteral("capital");
            case SizeMode::Risk:
                return QStringLiteral("risk");
            case SizeMode::Quantity:
                break;
        }
        return QStringLiteral("quantity");
    }
    static SizeMode mode_from_id(const QString& id) {
        for (const SizeMode m : {SizeMode::Amount, SizeMode::Capital, SizeMode::Risk})
            if (id == mode_id(m))
                return m;
        return SizeMode::Quantity;
    }

    QJsonObject to_json() const { return QJsonObject{{"mode", mode_id(mode)}, {"value", value}, {"capital", capital}}; }
    static OrderSizing from_json(const QJsonObject& o) {
        OrderSizing s;
        s.mode = mode_from_id(o.value(QStringLiteral("mode")).toString());
        s.value = std::max(0.0, o.value(QStringLiteral("value")).toDouble(0));
        s.capital = std::max(0.0, o.value(QStringLiteral("capital")).toDouble(0));
        return s;
    }
    /// The sizing stored with a deployment's risk limits; a fixed quantity when there is none.
    static OrderSizing from_risk_limits(const QJsonObject& risk_limits) {
        return from_json(risk_limits.value(json_key()).toObject());
    }
};

/// Coins are traded in fractions. A cost model that does not say so counts whole units, and one
/// bitcoin is more than most deployments may spend.
inline CostModel with_tradable_lot(CostModel costs, bool fractional) {
    if (fractional && costs.lot_size == 1.0)
        costs.lot_size = 0.0001;
    return costs;
}

} // namespace fincept::algo

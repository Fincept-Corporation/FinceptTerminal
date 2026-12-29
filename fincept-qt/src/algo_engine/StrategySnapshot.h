// src/algo_engine/StrategySnapshot.h
#pragma once
// The strategy a deployment was started with, as stored JSON. A deployment keeps trading these
// rules after a restart, whatever has been changed in the strategy since: an edit reaches the
// deployments started after it, never a running one behind the user's back.
// Header-only.

#include "services/algo_trading/AlgoTradingTypes.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace fincept::algo {

inline QJsonObject strategy_to_json(const fincept::services::algo::AlgoStrategy& s) {
    QJsonObject o;
    o["v"] = 1;
    o["id"] = s.id;
    o["name"] = s.name;
    o["description"] = s.description;
    o["timeframe"] = s.timeframe;
    o["instrument_type"] = s.instrument_type;
    o["entry_conditions"] = s.entry_conditions;
    o["exit_conditions"] = s.exit_conditions;
    o["entry_logic"] = s.entry_logic;
    o["exit_logic"] = s.exit_logic;
    o["legs"] = s.legs;
    o["stop_loss"] = s.stop_loss;
    o["take_profit"] = s.take_profit;
    o["trailing_stop"] = s.trailing_stop;
    o["position_size_pct"] = s.position_size_pct;
    o["cost_model"] = s.cost_model;
    o["entry_side"] = s.entry_side;
    o["risk_free_pct"] = s.risk_free_pct;
    return o;
}

/// The strategy of a stored snapshot; its id is empty when `text` holds none.
inline fincept::services::algo::AlgoStrategy strategy_from_json(const QString& text) {
    fincept::services::algo::AlgoStrategy s;
    const QJsonObject o = QJsonDocument::fromJson(text.toUtf8()).object();
    s.id = o.value(QStringLiteral("id")).toString();
    if (s.id.isEmpty())
        return s;
    s.name = o.value(QStringLiteral("name")).toString();
    s.description = o.value(QStringLiteral("description")).toString();
    s.timeframe = o.value(QStringLiteral("timeframe")).toString();
    s.instrument_type = o.value(QStringLiteral("instrument_type")).toString(s.instrument_type);
    s.entry_conditions = o.value(QStringLiteral("entry_conditions")).toArray();
    s.exit_conditions = o.value(QStringLiteral("exit_conditions")).toArray();
    s.entry_logic = o.value(QStringLiteral("entry_logic")).toString(s.entry_logic);
    s.exit_logic = o.value(QStringLiteral("exit_logic")).toString(s.exit_logic);
    s.legs = o.value(QStringLiteral("legs")).toArray();
    s.stop_loss = o.value(QStringLiteral("stop_loss")).toDouble();
    s.take_profit = o.value(QStringLiteral("take_profit")).toDouble();
    s.trailing_stop = o.value(QStringLiteral("trailing_stop")).toDouble();
    s.position_size_pct = o.value(QStringLiteral("position_size_pct")).toDouble(s.position_size_pct);
    s.cost_model = o.value(QStringLiteral("cost_model")).toObject();
    s.entry_side = o.value(QStringLiteral("entry_side")).toString(s.entry_side);
    s.risk_free_pct = o.value(QStringLiteral("risk_free_pct")).toDouble();
    return s;
}

} // namespace fincept::algo

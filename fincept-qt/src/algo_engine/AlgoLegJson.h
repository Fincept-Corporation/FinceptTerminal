// src/algo_engine/AlgoLegJson.h
#pragma once
// Stored form of one open F&O leg: on the deployment row (resolved_legs_json) and in the
// deployment's saved state. `mark` is the last price seen, so that a restarted basket starts
// from its last value instead of from zero P&L. Older rows have no `mark`: they start at the
// entry price until the first new one.

#include "algo_engine/AlgoEngineTypes.h"

#include <QJsonArray>
#include <QJsonObject>

namespace fincept::algo {

inline QJsonObject algo_leg_to_json(const AlgoLegPosition& leg) {
    QJsonObject o;
    o["symbol"] = leg.symbol;
    o["token"] = static_cast<double>(leg.instrument_token);
    o["is_call"] = leg.is_call;
    o["strike"] = leg.strike;
    o["side_sign"] = leg.side_sign;
    o["quantity"] = leg.quantity;
    o["entry_price"] = leg.entry_price;
    o["mark"] = leg.current_price;
    o["fees"] = leg.entry_fees;
    return o;
}

inline AlgoLegPosition algo_leg_from_json(const QJsonObject& o) {
    AlgoLegPosition leg;
    leg.symbol = o.value(QStringLiteral("symbol")).toString();
    leg.instrument_token = static_cast<qint64>(o.value(QStringLiteral("token")).toDouble());
    leg.is_call = o.value(QStringLiteral("is_call")).toBool();
    leg.strike = o.value(QStringLiteral("strike")).toDouble();
    leg.side_sign = o.value(QStringLiteral("side_sign")).toInt();
    leg.quantity = o.value(QStringLiteral("quantity")).toDouble();
    leg.entry_price = o.value(QStringLiteral("entry_price")).toDouble();
    const double mark = o.value(QStringLiteral("mark")).toDouble();
    leg.current_price = mark > 0 ? mark : leg.entry_price;
    leg.unrealized_pnl = (leg.current_price - leg.entry_price) * leg.quantity * leg.side_sign;
    leg.entry_fees = o.value(QStringLiteral("fees")).toDouble();
    return leg;
}

inline QJsonArray algo_legs_to_json(const QVector<AlgoLegPosition>& legs) {
    QJsonArray arr;
    for (const auto& leg : legs)
        arr.append(algo_leg_to_json(leg));
    return arr;
}

inline QVector<AlgoLegPosition> algo_legs_from_json(const QJsonArray& arr) {
    QVector<AlgoLegPosition> legs;
    legs.reserve(arr.size());
    for (const auto& v : arr)
        legs.append(algo_leg_from_json(v.toObject()));
    return legs;
}

} // namespace fincept::algo

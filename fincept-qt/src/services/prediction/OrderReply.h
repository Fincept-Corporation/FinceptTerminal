#pragma once
// OrderReply — what the trading bridges (scripts/prediction_kalshi.py, prediction_polymarket.py) say
// about orders. Pure functions of their JSON.

#include "services/prediction/PredictionTypes.h"

#include <QJsonObject>

namespace fincept::services::prediction {

/// What became of an order. `reply`: the bridge's last JSON object, empty when it printed none.
/// `sending`: it had said before that the order leaves now. Where the reply holds no verdict that decides:
/// a bridge that ended earlier sent nothing, one that ended later may have.
inline OrderResult order_result(const QJsonObject& reply, bool sending) {
    OrderResult r;
    const QString outcome = reply.value(QLatin1String("outcome")).toString();
    if (outcome == QLatin1String("accepted"))
        r.outcome = OrderOutcome::Accepted;
    else if (outcome == QLatin1String("unknown") || (sending && outcome != QLatin1String("rejected")))
        r.outcome = OrderOutcome::Unknown;
    r.order_id = reply.value(QLatin1String("order_id")).toString();
    r.client_order_id = reply.value(QLatin1String("client_order_id")).toString();
    r.status = reply.value(QLatin1String("status")).toVariant().toString();
    r.error_message = reply.value(QLatin1String("error")).toString();
    r.filled = reply.value(QLatin1String("filled")).toDouble(r.filled);
    r.remaining = reply.value(QLatin1String("remaining")).toDouble(r.remaining);
    r.avg_price = reply.value(QLatin1String("avg_price")).toDouble(r.avg_price);
    r.fees = reply.value(QLatin1String("fees")).toDouble(r.fees);
    return r;
}

/// The answer of a bridge's find_order.
inline OrderLookup order_lookup(const QJsonObject& reply) {
    OrderLookup got;
    if (!reply.value(QLatin1String("ok")).toBool()) {
        got.error = reply.value(QLatin1String("error")).toString();
        return got;
    }
    got.state = reply.value(QLatin1String("found")).toBool() ? OrderLookup::State::Found : OrderLookup::State::NotThere;
    const QJsonObject o = reply.value(QLatin1String("order")).toObject();
    got.order_id = o.value(QLatin1String("order_id")).toString();
    got.status = o.value(QLatin1String("status")).toString();
    got.filled = o.value(QLatin1String("filled")).toDouble(got.filled);
    got.remaining = o.value(QLatin1String("remaining")).toDouble(got.remaining);
    return got;
}

/// One order of a bridge's lists.
inline OpenOrder open_order(const QJsonObject& row) {
    OpenOrder o;
    o.order_id = row.value(QLatin1String("order_id")).toString();
    o.asset_id = row.value(QLatin1String("asset_id")).toString();
    o.market_id = row.value(QLatin1String("market_id")).toString();
    o.title = row.value(QLatin1String("title")).toString();
    o.outcome = row.value(QLatin1String("outcome")).toString();
    o.side = row.value(QLatin1String("side")).toString();
    o.order_type = row.value(QLatin1String("order_type")).toString();
    o.price = row.value(QLatin1String("price")).toDouble();
    o.size = row.value(QLatin1String("size")).toDouble();
    o.filled = row.value(QLatin1String("filled")).toDouble();
    o.status = row.value(QLatin1String("status")).toString();
    o.created_ms = qint64(row.value(QLatin1String("created_ms")).toDouble());
    o.expires_ms = qint64(row.value(QLatin1String("expires_ms")).toDouble());
    return o;
}

/// The positions of a bridge's "positions" reply.
inline QVector<PredictionPosition> read_positions(const QJsonObject& reply) {
    constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();
    QVector<PredictionPosition> out;
    for (const auto& v : reply.value(QLatin1String("positions")).toArray()) {
        const QJsonObject row = v.toObject();
        PredictionPosition p;
        p.asset_id = row.value(QLatin1String("asset_id")).toString();
        p.market_id = row.value(QLatin1String("market_id")).toString();
        p.title = row.value(QLatin1String("title")).toString();
        p.outcome = row.value(QLatin1String("outcome")).toString();
        p.size = row.value(QLatin1String("size")).toDouble();
        p.avg_price = row.value(QLatin1String("avg_price")).toDouble();
        p.price = row.value(QLatin1String("price")).toDouble(kUnknown);
        p.realized_pnl = row.value(QLatin1String("realized_pnl")).toDouble();
        p.unrealized_pnl = row.value(QLatin1String("unrealized_pnl")).toDouble(kUnknown);
        p.current_value = row.value(QLatin1String("current_value")).toDouble(kUnknown);
        p.fees = row.value(QLatin1String("fees")).toDouble();
        p.ends_ms = qint64(row.value(QLatin1String("ends_ms")).toDouble());
        p.decided = row.value(QLatin1String("decided")).toBool();
        out.append(p);
    }
    return out;
}

/// What the positions together are worth; those without a price are counted apart.
struct PositionTotals {
    double value = 0;
    double profit = 0; ///< not realised yet
    int unpriced = 0;
};

inline PositionTotals position_totals(const QVector<PredictionPosition>& positions) {
    PositionTotals t;
    for (const PredictionPosition& p : positions) {
        if (std::isfinite(p.current_value) && std::isfinite(p.unrealized_pnl)) {
            t.value += p.current_value;
            t.profit += p.unrealized_pnl;
        } else {
            ++t.unpriced;
        }
    }
    return t;
}

} // namespace fincept::services::prediction

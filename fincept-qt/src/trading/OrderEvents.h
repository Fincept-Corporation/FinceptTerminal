#pragma once
// OrderEvents — what happened to orders between two looks at a broker's order book.
// Header-only, Qt Core only; covered by tests/tst_order_events.cpp.

#include "trading/TradingTypes.h"

#include <QHash>
#include <QVector>

#include <optional>

namespace fincept::trading {

/// The request may have reached the broker although no answer came back (BrokerHttp words it so).
inline bool outcome_unknown(const QString& error) {
    return error.contains(QLatin1String("outcome unknown"), Qt::CaseInsensitive) ||
           error.contains(QLatin1String("timed out"), Qt::CaseInsensitive);
}

enum class OrderEventKind { Filled, PartlyFilled, Refused, Cancelled, Expired, Triggered };

struct OrderEvent {
    OrderEventKind kind = OrderEventKind::Filled;
    BrokerOrderInfo order; // as it is now
    double filled_now = 0; // since the last look; 0 when the broker does not count fills
};

/// What `now` tells that `before` did not. Without a `before` the order is new since the last look.
inline std::optional<OrderEvent> order_event(const BrokerOrderInfo* before, const BrokerOrderInfo& now) {
    const QString was = before ? order_state(before->status) : QStringLiteral("pending");
    const QString is = order_state(now.status);
    const double filled = std::max(0.0, now.filled_qty - (before ? before->filled_qty : 0.0));
    if (is == QLatin1String("filled") && was != is)
        return OrderEvent{OrderEventKind::Filled, now, filled};
    if (is == QLatin1String("rejected") && was != is)
        return OrderEvent{OrderEventKind::Refused, now, 0};
    if (is == QLatin1String("cancelled") && was != is)
        return OrderEvent{OrderEventKind::Cancelled, now, filled};
    if (is == QLatin1String("expired") && was != is)
        return OrderEvent{OrderEventKind::Expired, now, filled};
    if (filled > 0 && !order_is_done(now.status))
        return OrderEvent{OrderEventKind::PartlyFilled, now, filled};
    if (was == QLatin1String("trigger_pending") && is == QLatin1String("open"))
        return OrderEvent{OrderEventKind::Triggered, now, 0};
    return std::nullopt;
}

/// The same for whole books. An order that is no longer listed says nothing: brokers drop
/// yesterday's.
inline QVector<OrderEvent> order_events(const QVector<BrokerOrderInfo>& before, const QVector<BrokerOrderInfo>& now) {
    QHash<QString, const BrokerOrderInfo*> known;
    for (const BrokerOrderInfo& order : before)
        known.insert(order.order_id, &order);
    QVector<OrderEvent> events;
    for (const BrokerOrderInfo& order : now) {
        if (const auto event = order_event(known.value(order.order_id), order))
            events.append(*event);
    }
    return events;
}

} // namespace fincept::trading

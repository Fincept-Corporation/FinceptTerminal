// src/algo_engine/UnansweredOrder.h
#pragma once
// An order was sent and no usable answer came back: the request timed out, the connection
// broke, the reply carried no order id, the terminal closed at that moment. The broker may have
// the order or not. Sending it again could buy twice; writing it off could leave a position
// that nobody watches.
//
// The broker's order book settles it in one direction only. An accepted order is listed there,
// so a book that shows nothing it could be, in several readings, means that it was never
// accepted. An order that could be it proves nothing - the user may have placed that one by
// hand - so it is the user who decides then.
//
// Pure rules, header-only, Qt Core only: tests/tst_algo_unanswered_order.cpp. The engine does
// the reading (AlgoEngine.cpp).

#include "trading/TradingTypes.h"

#include <QSet>
#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>

namespace fincept::algo {

/// Is an order of this status, in any broker's words, completely filled?
inline bool order_status_filled(const QString& status) {
    return fincept::trading::order_state(status) == QLatin1String("filled");
}

/// ... or over, without filling any further?
inline bool order_status_dead(const QString& status) {
    const QString s = status.trimmed().toLower();
    return (fincept::trading::order_is_done(status) && !order_status_filled(status)) ||
           s.startsWith(QLatin1String("cancelled")) || // "CANCELLED AMO", "cancelled after market order"
           s == QLatin1String("failed");
}

namespace unanswered {

/// Does this failure of an order leave open whether the broker has it? Every other failure is
/// the broker's answer: a refusal.
inline bool no_answer(const QString& error) {
    static const char* const kSigns[] = {
        "outcome unknown",
        "timed out",
        "timeout",
        "time-out",
        "connection closed",
        "connection reset",
        "remote host closed",
        "http 502",
        "http 504",
        // An answer without an order id: accepted perhaps, but not said so.
        "malformed json",
        "invalid response",
        "empty response",
        " in response",
        "no order id",
        "no ticket",
        // ActionCenter, for an approved order that ended in an exception.
        "check the broker order book",
    };
    for (const char* sign : kSigns)
        if (error.contains(QLatin1String(sign), Qt::CaseInsensitive))
            return true;
    return false;
}

/// The first order of the broker's book that could be the lost one, or null. Left out are only
/// orders that certainly are not it: known here already, refused without a fill, on the other
/// side, or of another contract according to `other_contract`. Quantity and time are not
/// compared: brokers write both in their own way, and a wrong "not there" sends the order twice.
inline const fincept::trading::BrokerOrderInfo*
candidate(const QVector<fincept::trading::BrokerOrderInfo>& book, const QString& side, const QSet<QString>& known,
          const std::function<bool(const fincept::trading::BrokerOrderInfo&)>& other_contract) {
    const auto wanted = fincept::trading::order_side_from_str(side);
    for (const auto& order : book) {
        if (known.contains(order.order_id) ||
            (!order.exchange_order_id.isEmpty() && known.contains(order.exchange_order_id)))
            continue;
        if (order_status_dead(order.status) && !(order.filled_qty > 0))
            continue;
        const auto listed = fincept::trading::order_side_from_str(order.side);
        if (wanted && listed && *wanted != *listed)
            continue;
        if (other_contract(order))
            continue;
        return &order;
    }
    return nullptr;
}

/// Readings of the order book that must agree before the order counts as never accepted, ...
inline constexpr int kReadings = 3;
/// ... the last of them at least this long after it was sent: a congested broker lists an order
/// some seconds after taking it.
inline constexpr int64_t kSettleMs = 25000;

inline bool never_accepted(int clean_readings, int64_t since_sent_ms) {
    return clean_readings >= kReadings && since_sent_ms >= kSettleMs;
}

} // namespace unanswered
} // namespace fincept::algo

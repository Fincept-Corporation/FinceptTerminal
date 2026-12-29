#pragma once
// WorkingOrderPrice — which price a working order waits for, read from what its broker reports.
// Pure (Qt Core): tests/tst_working_order_price.cpp.

#include "trading/TradingTypes.h"

namespace fincept::screens::widgets {

struct WorkingOrderPrice {
    double stop = 0;     ///< > 0: nothing happens before the market reaches this price
    double limit = 0;    ///< > 0: the worst price it may fill at
    bool market = false; ///< fills at the market (once `stop` is reached, when there is one)

    /// The broker names no price, and the order is none that goes without one.
    bool unknown() const { return stop <= 0 && limit <= 0 && !market; }
};

/// Brokers fill the price fields of a stop order in different ways: the trigger in trigger_price, in
/// stop_price or, where there is no limit, in `price`; TickerAll repeats a limit order's price as a
/// trigger. So the order's type decides what each of them means.
inline WorkingOrderPrice working_order_price(const trading::BrokerOrderInfo& order) {
    using trading::OrderType;
    const auto positive = [](double v) { return v > 0 ? v : 0.0; };
    const double price = positive(order.price);
    const double trigger = order.trigger_price > 0 ? order.trigger_price : positive(order.stop_price);

    std::optional<OrderType> type = trading::order_type_from_str(order.order_type);
    // A plain type on an order that waits for its trigger describes what follows the trigger.
    if (trigger > 0 && trading::order_state(order.status) == QLatin1String("trigger_pending")) {
        if (type == OrderType::Market)
            type = OrderType::StopLoss;
        else if (type == OrderType::Limit)
            type = OrderType::StopLossLimit;
    }

    WorkingOrderPrice out;
    if (!type) { // a kind this app has no form for (a trailing stop, at the open, ...)
        out.stop = trigger;
        out.limit = price != trigger ? price : 0.0;
        return out;
    }
    switch (*type) {
        case OrderType::Market:
            out.market = true;
            break;
        case OrderType::Limit:
            out.limit = price;
            break;
        case OrderType::StopLoss:
            out.stop = trigger > 0 ? trigger : price;
            out.market = out.stop > 0;
            break;
        case OrderType::StopLossLimit:
            out.stop = trigger;
            out.limit = price;
            break;
    }
    return out;
}

} // namespace fincept::screens::widgets

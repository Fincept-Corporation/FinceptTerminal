#pragma once
// TriggerLegs — the prices of a trigger order at brokers that have no such orders, but stop and
// limit orders that rest until they are cancelled.
//
// Header-only; covered by the tests of the adapters that use it (tests/tst_broker_alpaca.cpp).

#include "trading/TradingTypes.h"

#include <algorithm>

namespace fincept::trading {

/// Is `leg` the stop? Then the price has to go against the position to reach it: down for a sell, up
/// for a buy. On the other side a limit order does the same. `price` is the last one, or that of the
/// other leg.
inline bool trigger_is_stop(const GttTrigger& leg, double price) {
    return leg.side == OrderSide::Sell ? leg.trigger_price < price : leg.trigger_price > price;
}

/// Is what a stop sends off to be a limit order?
inline bool trigger_wants_limit(const GttTrigger& leg) {
    return leg.order_type != OrderType::Market && leg.limit_price > 0;
}

/// The price of the limit order that stands for the target: short of the trigger it would fill
/// before that is reached.
inline double trigger_target_price(const GttTrigger& leg) {
    if (leg.limit_price <= 0)
        return leg.trigger_price;
    return leg.side == OrderSide::Sell ? std::max(leg.limit_price, leg.trigger_price)
                                       : std::min(leg.limit_price, leg.trigger_price);
}

} // namespace fincept::trading

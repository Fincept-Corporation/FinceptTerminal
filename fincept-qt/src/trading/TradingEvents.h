#pragma once
// "Something went out to this account's broker or simulator": its orders, positions and funds are
// worth reading again. Published on the EventBus by UnifiedTrading for every order, change, cancel
// and close, on the thread that sent it.

#include "core/events/EventBus.h"

#include <QString>

namespace fincept::trading {

inline constexpr const char* kOrdersSentEvent = "trading.orders_sent"; // {account_id}

inline void publish_orders_sent(const QString& account_id) {
    EventBus::instance().publish(QString::fromLatin1(kOrdersSentEvent), {{"account_id", account_id}});
}

} // namespace fincept::trading

#pragma once
// ClosingSources — which orders only ever close a position. Where nothing is held such an order must
// not go out: at brokers that take short sales it would open one.
//
// Header-only; covered by the tests of the adapters that use it (tests/tst_broker_tradier.cpp).

#include "trading/TradingTypes.h"

#include <QSet>

namespace fincept::trading {

inline bool order_only_closes(const UnifiedOrder& order) {
    static const QSet<QString> kSources{"exit_plan",       "algo_exit",     "workflow_exit",
                                        "auto_square_off", "session_close", "kill_switch"};
    return kSources.contains(order_source_kind(order.source));
}

} // namespace fincept::trading

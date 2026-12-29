#pragma once
// ContractWorth — what one unit of quantity gains when the price rises by 1.00, at this broker: 1 for a
// share, 100 for a US option, 100 for crude oil where the broker counts lots (and 1 where it counts
// barrels).

#include "trading/charges/TradeCharges.h"
#include "trading/instruments/InstrumentService.h"

#include <optional>

namespace fincept::trading {

/// Nothing when the contract's size is not known: say so, never take 1. The broker's instrument list
/// must be loaded (it is while an account is in use).
inline std::optional<double> contract_worth(const QString& broker_id, const QString& exchange, const QString& symbol) {
    const auto listing = InstrumentService::instance().find(symbol, exchange, broker_id);
    return charges::point_value(exchange, symbol, listing ? listing->lot_size : 0);
}

} // namespace fincept::trading

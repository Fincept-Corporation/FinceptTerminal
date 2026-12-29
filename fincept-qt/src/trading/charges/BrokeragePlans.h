#pragma once
// BrokeragePlans — what each broker takes, as the user entered it (Trade Journal > BROKERAGE), kept
// in the settings under trade_charges/plan/<broker id>.
//
// GUI thread only (settings database).

#include "core/result/Result.h"
#include "trading/charges/TradeCharges.h"

#include <QString>

#include <optional>

namespace fincept::trading::charges {

/// The plan the user entered for this broker.
std::optional<BrokeragePlan> own_brokerage_plan(const QString& broker_id);

/// The plan orders of this broker on `exchange` are charged by: the user's own, else indian_plan() on
/// India's exchanges and an empty one elsewhere.
BrokeragePlan brokerage_plan(const QString& broker_id, const QString& exchange);

/// Nothing = back to the usual one.
Result<void> save_brokerage_plan(const QString& broker_id, const std::optional<BrokeragePlan>& plan);

} // namespace fincept::trading::charges

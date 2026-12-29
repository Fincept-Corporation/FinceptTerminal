#pragma once
// QuantLibMarketData.h — reads what the market knows about a symbol for the fields of a QuantLib endpoint
// (QuantLibMarketFields.h): its last price and a year of daily closes from the data hub, and the government
// yield of its currency from EquityResearchService.

#include "services/quantlib/QuantLibMarketFields.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

namespace fincept::services {

/// Asks for what `fields` need and answers once, on the GUI thread, never from inside this call, and after some
/// seconds at the latest: what has not arrived by then is left out, with the reason. Nothing is answered once
/// `ctx` is gone.
void load_market_inputs(const QString& symbol, const QVector<MarketField>& fields, QObject* ctx,
                        std::function<void(const MarketInputs&)> done);

} // namespace fincept::services

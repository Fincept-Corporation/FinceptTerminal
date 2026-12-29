#pragma once
// TEST STUB for tst_watchlist_alert_service: the alert service only asks for the topic's name.

#include "services/markets/MarketDataTypes.h"

namespace fincept::services {

class MarketDataService {
  public:
    static QString quote_topic(const QString& symbol) { return QStringLiteral("market:quote:") + symbol; }
};

} // namespace fincept::services

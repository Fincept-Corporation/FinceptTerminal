#pragma once
// TEST STUB — shadows src/services/markets/MarketDataService.h for tst_market_panel_store: only
// the built-in panels, a few of each kind.

#include "core/market/MarketProfile.h"
#include "services/markets/MarketDataTypes.h"

namespace fincept::services {

class MarketDataService {
  public:
    static QVector<MarketCategory> default_global_markets(const core::market::MarketProfile* region = nullptr) {
        const auto& home = region ? *region : core::market::MarketProfileStore::instance().current();
        if (home.id == QLatin1String("ID"))
            return {{QStringLiteral("Stock Indices"), {QStringLiteral("^JKSE"), QStringLiteral("^GSPC")}}};
        return {{QStringLiteral("Stock Indices"), {QStringLiteral("^GSPC"), QStringLiteral("^DJI")}},
                {QStringLiteral("Forex"), {QStringLiteral("EURUSD=X"), QStringLiteral("USDJPY=X")}}};
    }
    static QVector<RegionalMarket> default_regional_markets(const core::market::MarketProfile* = nullptr) {
        return {{QStringLiteral("India"), {{QStringLiteral("RELIANCE.NS"), QStringLiteral("Reliance")}}},
                {QStringLiteral("United States"), {{QStringLiteral("AAPL"), QStringLiteral("Apple")}}}};
    }
};

} // namespace fincept::services

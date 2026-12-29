#pragma once
// Stand-in for tst_account_data_stream: chart history has a suite of its own.
#include "trading/TradingTypes.h"

#include <functional>

namespace fincept::trading {

class HistoricalDataService {
  public:
    static HistoricalDataService& instance() {
        static HistoricalDataService service;
        return service;
    }
    void fetch(const QString& symbol, const QString&, int, const QString&, const QString&,
               const std::function<void(bool, const QVector<BrokerCandle>&, const QString&)>&) {
        asked.append(symbol);
    }

    QStringList asked;
};

} // namespace fincept::trading

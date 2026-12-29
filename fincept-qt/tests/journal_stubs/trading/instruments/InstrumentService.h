#pragma once
// Stand-in: every commodity has the lot size the test gives it.
#include "trading/instruments/InstrumentTypes.h"

#include <QString>

#include <optional>

namespace fincept::trading {

class InstrumentService {
  public:
    static InstrumentService& instance() {
        static InstrumentService service;
        return service;
    }
    bool has_list(const QString&) const { return true; }
    void load_from_db_worker(const QString&) {}
    std::optional<Instrument> find(const QString& symbol, const QString& exchange, const QString&) const {
        if (commodity_lot <= 0)
            return std::nullopt;
        Instrument i;
        i.symbol = symbol;
        i.exchange = exchange;
        i.lot_size = commodity_lot;
        return i;
    }
    int commodity_lot = 1; ///< 0: the list is not there yet
};

} // namespace fincept::trading

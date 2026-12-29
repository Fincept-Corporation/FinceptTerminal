#pragma once
// TEST STUB — shadows src/core/market/MarketProfile.h for tst_dashboard_screen.

#include <QString>

namespace fincept::core::market {

class MarketProfileStore {
  public:
    static MarketProfileStore& instance() {
        static MarketProfileStore s;
        return s;
    }
    QString current_id() const { return QStringLiteral("us"); }
};

} // namespace fincept::core::market

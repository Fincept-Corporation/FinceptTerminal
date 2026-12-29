#pragma once
// TEST STUB — shadows src/services/markets/MarketDataService.h for tst_dashboard_screen.

#include <QMetaType>
#include <QString>

namespace fincept::services {

struct QuoteData {
    QString symbol;
    double price = 0;
    double change = 0;
    double change_pct = 0;
    bool stale = false;
};

class MarketDataService {
  public:
    static QString quote_topic(const QString& symbol) { return QStringLiteral("market:quote:") + symbol; }
};

} // namespace fincept::services

Q_DECLARE_METATYPE(fincept::services::QuoteData)

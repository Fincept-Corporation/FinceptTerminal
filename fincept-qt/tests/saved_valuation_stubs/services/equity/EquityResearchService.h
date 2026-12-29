#pragma once
// TEST STUB for tst_saved_valuations_panel: the test answers for the source of splits.

#include "services/equity/EquityResearchModels.h"

#include <QObject>
#include <QStringList>

namespace fincept::services::equity {

struct LoadFailure {
    QString symbol, leg, period, message, code;
};

class EquityResearchService : public QObject {
    Q_OBJECT
  public:
    static EquityResearchService& instance() {
        static EquityResearchService s;
        return s;
    }
    void fetch_events(const QString& symbol, bool = false) { asked << symbol; }

    QStringList asked;

  signals:
    void events_loaded(fincept::services::equity::EquityEvents events);
    void load_failed(fincept::services::equity::LoadFailure failure);
};

} // namespace fincept::services::equity

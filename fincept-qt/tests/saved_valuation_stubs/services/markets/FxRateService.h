#pragma once
// TEST STUB for tst_saved_valuations_panel: EquityResearchFormat.h names it, nothing here asks for a rate.

#include <QPair>
#include <QString>
#include <QVector>

#include <optional>

namespace fincept::services {

class FxRateService {
  public:
    static FxRateService& instance() {
        static FxRateService s;
        return s;
    }
    std::optional<double> rate(const QString&, const QString&) const { return std::nullopt; }
    void ensure(const QVector<QPair<QString, QString>>&) {}
};

} // namespace fincept::services

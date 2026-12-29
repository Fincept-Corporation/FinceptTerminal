#pragma once
// ExitPlanRepository — the stops and targets the terminal keeps for its orders (table exit_plans,
// migration v075). Any thread (Database gives each its own connection).

#include "storage/repositories/BaseRepository.h"
#include "trading/ExitPlan.h"

namespace fincept {

class ExitPlanRepository : public BaseRepository<trading::ExitPlan> {
  public:
    static ExitPlanRepository& instance();

    /// The plans that still have something to do.
    Result<QVector<trading::ExitPlan>> open_plans() const;
    /// The new plan's id.
    Result<qint64> insert(const trading::ExitPlan& plan);
    Result<void> update(const trading::ExitPlan& plan);

  private:
    ExitPlanRepository() = default;
};

} // namespace fincept

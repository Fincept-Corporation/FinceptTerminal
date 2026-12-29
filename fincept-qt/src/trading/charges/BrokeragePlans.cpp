#include "trading/charges/BrokeragePlans.h"

#include "storage/repositories/SettingsRepository.h"

namespace fincept::trading::charges {

namespace {
QString bplan_key(const QString& broker_id) {
    return QStringLiteral("trade_charges/plan/") + broker_id;
}
} // namespace

std::optional<BrokeragePlan> own_brokerage_plan(const QString& broker_id) {
    const auto stored = SettingsRepository::instance().get(bplan_key(broker_id));
    if (stored.is_err() || stored.value().isEmpty())
        return std::nullopt;
    return plan_from_json(stored.value());
}

BrokeragePlan brokerage_plan(const QString& broker_id, const QString& exchange) {
    if (const auto own = own_brokerage_plan(broker_id))
        return *own;
    return is_indian_exchange(exchange) ? indian_plan() : BrokeragePlan{};
}

Result<void> save_brokerage_plan(const QString& broker_id, const std::optional<BrokeragePlan>& plan) {
    if (!plan)
        return SettingsRepository::instance().remove(bplan_key(broker_id));
    return SettingsRepository::instance().set(bplan_key(broker_id), plan_to_json(*plan),
                                              QStringLiteral("trade_charges"));
}

} // namespace fincept::trading::charges

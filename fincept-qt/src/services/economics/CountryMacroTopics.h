#pragma once
// The hub topics of scripts/country_macro.py (EconomicsService is the producer). Both carry an EconomicsResult;
// CountryMacro.h reads its data.

#include "services/economics/EconomicsService.h"

namespace fincept::services::country_macro {

inline constexpr const char* kCountryMacroScript = "country_macro.py";

/// `econ:country:snapshot_ID`
inline QString snapshot_topic(const QString& iso2) {
    auto& svc = EconomicsService::instance();
    svc.ensure_registered_with_hub(); // a restored tile may come before main.cpp's own registration
    return svc.remember_topic(QStringLiteral("country"), QLatin1String(kCountryMacroScript), QStringLiteral("snapshot"),
                              {iso2}, QStringLiteral("snapshot_") + iso2);
}

/// `econ:country:curve_ID`
inline QString curve_topic(const QString& iso2) {
    auto& svc = EconomicsService::instance();
    svc.ensure_registered_with_hub();
    return svc.remember_topic(QStringLiteral("country"), QLatin1String(kCountryMacroScript), QStringLiteral("curve"),
                              {iso2}, QStringLiteral("curve_") + iso2);
}

} // namespace fincept::services::country_macro

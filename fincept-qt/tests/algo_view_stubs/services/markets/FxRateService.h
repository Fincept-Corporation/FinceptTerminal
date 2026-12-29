#pragma once
// TEST STUB for tst_algo_deployments_view: no exchange rate is known.

#include <QString>

namespace fincept::services::fx {

struct NoRate {
    double amount = 0;
    bool ok() const { return false; }
};

inline NoRate convert_for_display(double, const QString&, const QString&) {
    return {};
}

} // namespace fincept::services::fx

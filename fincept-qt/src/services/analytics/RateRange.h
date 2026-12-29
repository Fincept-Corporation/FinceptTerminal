// src/services/analytics/RateRange.h
//
// How far a share counted on a few cases can be from the true one: 9 of 10 may stand for anything
// between 60 % and 98 %. Header-only and pure; unit-tested by tests/tst_decision_facts.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::services::analytics {

/// Fractions; NaN where nothing was counted.
struct RateRange {
    double low = std::numeric_limits<double>::quiet_NaN();
    double high = std::numeric_limits<double>::quiet_NaN();
};

/// The range the true rate lies in with 95 % confidence after `hits` of `n` (Wilson).
inline RateRange rate_range(int hits, int n) {
    RateRange r;
    if (n <= 0 || hits < 0 || hits > n)
        return r;
    constexpr double z = 1.959963984540054;
    const double p = double(hits) / n;
    const double scale = 1 + z * z / n;
    const double mid = (p + z * z / (2.0 * n)) / scale;
    const double half = z / scale * std::sqrt(p * (1 - p) / n + z * z / (4.0 * n * n));
    r.low = std::max(0.0, mid - half);
    r.high = std::min(1.0, mid + half);
    return r;
}

} // namespace fincept::services::analytics

#pragma once
// GrowthSplit — how much each factor of a product added to its growth.
//
// Earnings per share are revenue × net margin ÷ shares; a price is earnings per share × what is
// paid for them. The percent changes of the factors do not add up to the percent change of the
// product (+10 % and +10 % make +21 %), so each factor gets the part of the growth that its
// logarithm has in the logarithm of the whole:
//
//     part_i = growth × ln(ratio_i) ÷ ln(ratio_1 × ratio_2 × …)
//
// The parts add up to the growth exactly, do not depend on the order of the factors, and are the
// percent changes themselves while the changes are small.
//
// Pure (Qt Core only), unit-tested by tests/tst_growth_split.cpp. Ratios are new ÷ old, results are
// FRACTIONS (0.12 = 12 points of growth). A ratio has to be positive: a loss has no logarithm, so
// growth out of, into or between losses cannot be split and the answer is empty.

#include <QVector>

#include <cmath>

namespace fincept::services::equity {

/// The part of every factor; empty when a ratio is missing or not positive.
inline QVector<double> split_growth(const QVector<double>& ratios) {
    double total = 0;
    for (const double r : ratios) {
        if (!std::isfinite(r) || r <= 0)
            return {};
        total += std::log(r);
    }
    // growth ÷ ln(1 + growth) tends to 1 as the two cancel out: factors that offset each other keep
    // their own size instead of dividing by zero.
    const double scale = std::abs(total) < 1e-9 ? 1.0 + total / 2 : std::expm1(total) / total;
    QVector<double> out;
    out.reserve(ratios.size());
    for (const double r : ratios)
        out.append(std::log(r) * scale);
    return out;
}

/// Whether a change of the share count looks like a stock split (or a reverse one) that the older
/// accounts do not reflect: within 5 % of a usual split ratio. Buybacks and new shares of the same
/// year are the 5 %. A merger paid with shares can look the same, so say "looks like".
inline bool looks_like_split(double share_ratio) {
    if (!std::isfinite(share_ratio) || share_ratio <= 0)
        return false;
    const double up = share_ratio >= 1 ? share_ratio : 1 / share_ratio;
    for (const double usual :
         {1.5, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 10.0, 12.0, 15.0, 20.0, 25.0, 30.0, 40.0, 50.0, 100.0}) {
        if (std::abs(up / usual - 1) <= 0.05)
            return true;
    }
    return up > 12; // no buyback or issue does that in a year
}

} // namespace fincept::services::equity

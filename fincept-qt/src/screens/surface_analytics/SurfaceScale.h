#pragma once
// SurfaceScale — how the values of a surface become colours and labels, the same in the 3D, table and
// line views. Pure: tests/tst_surface_scale.cpp.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace fincept::surface {

/// Where `value` sits on the colour scale of a surface with the range [min, max]: 0 … 1. A diverging scale has
/// zero in its middle whatever the range, so values that are all negative stay on the negative side.
inline float surface_scale_pos(float value, float min, float max, bool diverging) {
    if (diverging) {
        const float largest = std::max(std::fabs(min), std::fabs(max));
        return largest > 0 ? 0.5f + 0.5f * value / largest : 0.5f;
    }
    return max > min ? (value - min) / (max - min) : 0.5f;
}

/// Decimals that show `step` with two significant digits, never fewer than `fewest`: a SPY gamma of 0.021 is
/// not "0.0".
inline int surface_decimals(double step, int fewest) {
    if (!(step > 0) || !std::isfinite(step))
        return fewest;
    return std::clamp(1 - static_cast<int>(std::floor(std::log10(step))), fewest, 9);
}

/// Labels of a strike axis, each told apart from its neighbour: whole numbers from a step of 5 up, else up to
/// two decimals ("97.5").
inline std::vector<std::string> surface_strike_labels(const std::vector<float>& strikes, const char* prefix) {
    bool whole = true;
    for (size_t i = 1; i < strikes.size(); ++i)
        whole = whole && strikes[i] - strikes[i - 1] >= 5.0f;
    std::vector<std::string> labels;
    for (const float strike : strikes) {
        char text[32];
        std::snprintf(text, sizeof text, "%.*f", whole ? 0 : 2, double(strike));
        std::string label = text;
        if (label.find('.') != std::string::npos) {
            label.erase(label.find_last_not_of('0') + 1);
            if (label.back() == '.')
                label.pop_back();
        }
        labels.push_back(prefix + label);
    }
    return labels;
}

} // namespace fincept::surface

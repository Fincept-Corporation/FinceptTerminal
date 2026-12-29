#pragma once
// FleetSpeed — the average speed of the ships, or of one ship's position reports, that are under way.
// One rule for the region tiles, a corridor and a voyage history: reports from the berth or an anchorage
// are counted but left out of the average, which otherwise says how long ships lay still, not how fast
// they sail.

#include <algorithm>
#include <cmath>

namespace fincept::services::maritime {

/// Faster than this is under way; slower is drift and position noise of a ship lying still.
inline constexpr double kUnderWayKnots = 0.5;

struct FleetSpeed {
    int reports = 0;
    int under_way = 0;
    double sum = 0;
    double fastest = 0;

    void add(double knots) {
        if (!std::isfinite(knots))
            return;
        ++reports;
        fastest = std::max(fastest, knots);
        if (knots > kUnderWayKnots) {
            ++under_way;
            sum += knots;
        }
    }
    bool any_under_way() const { return under_way > 0; }
    /// Of the reports under way; 0 when there is none (ask any_under_way() first).
    double average() const { return under_way > 0 ? sum / under_way : 0.0; }
};

} // namespace fincept::services::maritime

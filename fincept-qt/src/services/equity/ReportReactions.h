// src/services/equity/ReportReactions.h
//
// How far a share moves around its earnings reports, on average. Pure (Qt Core); unit-tested in
// tests/tst_profile_readings.cpp.
#pragma once

#include <QVector>

#include <cmath>
#include <limits>

namespace fincept::services::equity {

/// Moves around one report, as fractions; NaN = the prices do not reach that far.
struct ReportReaction {
    double day = std::numeric_limits<double>::quiet_NaN();            ///< from the day before to the day after
    double day_less_index = std::numeric_limits<double>::quiet_NaN(); ///< less the index's move
    double week = std::numeric_limits<double>::quiet_NaN();           ///< from five days before to five after
    /// The report day is not on file: it was taken from the volume, the most unusual session after
    /// the quarter's end.
    bool inferred_day = false;
};

struct ReactionMean {
    double mean = std::numeric_limits<double>::quiet_NaN();
    double mean_size = std::numeric_limits<double>::quiet_NaN(); ///< whatever the direction
    int count = 0;
};

struct ReactionAverages {
    ReactionMean day, day_less_index, week;
    int left_out = 0; ///< moves around an inferred day
};

/// Reports whose day was picked for its unusual trading are left out: with them every report would
/// look like a big one.
inline ReactionAverages average_reactions(const QVector<ReportReaction>& reports) {
    const auto mean_of = [&reports](double ReportReaction::*move) {
        double sum = 0.0, size = 0.0;
        ReactionMean m;
        for (const ReportReaction& r : reports)
            if (!r.inferred_day && !std::isnan(r.*move)) {
                sum += r.*move;
                size += std::fabs(r.*move);
                ++m.count;
            }
        if (m.count > 0) {
            m.mean = sum / m.count;
            m.mean_size = size / m.count;
        }
        return m;
    };
    ReactionAverages out;
    out.day = mean_of(&ReportReaction::day);
    out.day_less_index = mean_of(&ReportReaction::day_less_index);
    out.week = mean_of(&ReportReaction::week);
    for (const ReportReaction& r : reports)
        out.left_out += r.inferred_day && !std::isnan(r.day) ? 1 : 0;
    return out;
}

} // namespace fincept::services::equity

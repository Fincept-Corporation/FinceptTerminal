#include "ui/charts/layers/PivotLayer.h"

namespace fincept::ui {

PivotLayer::PivotLayer(PivotType type, QObject* parent)
    : HorizontalLineLayer("pivot_std", "Pivot Points", parent), type_(type) {}

void PivotLayer::compute(const QVector<CandleData>& candles) {
    // Of the day before (days change at 00:00 UTC, as a coin's do): the levels stand still all day.
    constexpr int64_t kDayMs = 86400000LL;
    QVector<int64_t> days;
    QVector<double> highs, lows, closes;
    for (const auto& c : candles) {
        days.append(c.opened() / kDayMs);
        highs.append(c.high);
        lows.append(c.low);
        closes.append(c.close);
    }
    const auto day = indicators::previous_day(days, highs, lows, closes);
    if (!day) {
        set_levels({}); // the chart does not reach back to a day before
        return;
    }

    const auto r = indicators::pivot_points(day->high, day->low, day->close, type_);

    QVector<HorizontalLevel> levels;
    // Theme tones (resolved at draw time): resistance above in the "up"
    // colour, support below in the "down" colour of the direction palette.
    auto add = [&](double price, const QString& label, HorizontalLevelTone tone) {
        levels.append({price, label, QColor(), Qt::DotLine, tone});
    };

    add(r.pp, "PP", HorizontalLevelTone::Neutral);
    add(r.r1, "R1", HorizontalLevelTone::Up);
    add(r.r2, "R2", HorizontalLevelTone::Up);
    add(r.r3, "R3", HorizontalLevelTone::Up);
    add(r.s1, "S1", HorizontalLevelTone::Down);
    add(r.s2, "S2", HorizontalLevelTone::Down);
    add(r.s3, "S3", HorizontalLevelTone::Down);

    set_levels(levels);
}

void PivotLayer::set_pivot_type(PivotType t) {
    type_ = t;
}

} // namespace fincept::ui

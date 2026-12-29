#pragma once
// EconSeriesContext — the lines of an economics result as the series SeriesInsightView takes.
//
// Header-only, Qt Core only; unit-tested by tests/tst_econ_series_context.cpp. Units, percentages,
// seasonal adjustment and the first projected period come from the result's own description
// (econ_table::Meta), never from the numbers.

#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/analytics/SeriesContext.h"

namespace fincept::screens::econ_table {

/// Empty for a result that is no dated series (Analysis::lines is empty then).
inline QVector<services::analytics::ContextSeries> context_series(const Analysis& a) {
    using services::analytics::SeriesKind;
    QVector<services::analytics::ContextSeries> out;
    out.reserve(a.lines.size());
    for (const Line& line : a.lines) {
        services::analytics::ContextSeries s;
        s.id = line.name;
        s.name = line.name;
        if (a.lines.size() == 1) {
            // "value" says nothing; the panel's own words or the title of the result do.
            const QString label = a.meta.value_label.trimmed();
            if (!label.isEmpty())
                s.name = label;
            else if (value_keys().contains(line.name) && !a.title.trimmed().isEmpty())
                s.name = a.title.trimmed();
        }
        s.points = line.points;
        if (a.meta.mixed_units) {
            // The description fits none of the columns; only their own names are left.
            s.kind = text_says_percent(line.name) ? SeriesKind::Percent : SeriesKind::Level;
        } else {
            s.unit = a.meta.units.trimmed();
            s.kind = a.chart_pct           ? SeriesKind::Percent
                     : a.chart_bp          ? SeriesKind::BasisPoints
                     : a.meta.percent == 2 ? SeriesKind::Points // a purchasing managers' index
                                           : SeriesKind::Level;
        }
        s.adjustment = services::analytics::adjustment_from_text(a.meta.seasonal_adj);
        if (a.meta.stats_cutoff.isValid())
            s.projected_from = services::analytics::series_ms(a.meta.stats_cutoff.addDays(1));
        out.append(s);
    }
    return out;
}

} // namespace fincept::screens::econ_table

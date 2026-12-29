#pragma once
// DbnSeriesContext — DBnomics series as SeriesInsightView takes them.
//
// Header-only, Qt Core only; unit-tested by tests/tst_dbn_series_context.cpp. What a series measures
// comes from its own labels; where the provider gives none, from its name.

#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/analytics/SeriesContext.h"
#include "services/dbnomics/DBnomicsModels.h"

#include <QDate>
#include <QRegularExpression>

namespace fincept::screens::dbn {

/// First year of an IMF World Economic Outlook series that is projected rather than reported; 0 for
/// anything else. A vintage ("WEO:2024-10") projects from its own year on, the current one from the
/// year econ_table::weo_first_projection_year() knows.
inline int first_projected_year(const QString& series_id, const QDate& today) {
    static const QRegularExpression kWeo(QStringLiteral("^IMF/WEO(?:AGG)?(?::(?:(\\d{4})-\\d{2}|latest))?/"));
    const QRegularExpressionMatch m = kWeo.match(series_id);
    if (!m.hasMatch())
        return 0;
    const int vintage = m.captured(1).toInt();
    return vintage > 0 ? vintage : econ_table::weo_first_projection_year(today);
}

inline QVector<services::analytics::ContextSeries> context_series(const QVector<services::DbnDataPoint>& series,
                                                                  const QDate& today) {
    namespace an = services::analytics;
    QVector<an::ContextSeries> out;
    out.reserve(series.size());
    for (const services::DbnDataPoint& d : series) {
        an::ContextSeries s;
        s.id = d.series_id;
        s.name = d.series_name.isEmpty() ? d.series_id : d.series_name;
        s.unit = d.unit;
        s.points.reserve(d.observations.size());
        for (const services::DbnObservation& o : d.observations) {
            if (o.valid && o.start.isValid())
                s.points.append({an::series_ms(o.start), o.value});
        }
        const QString words = d.unit.trimmed().isEmpty() ? s.name : d.unit;
        s.kind = econ_table::text_says_bp(d.unit)       ? an::SeriesKind::BasisPoints
                 : econ_table::text_says_percent(words) ? an::SeriesKind::Percent
                                                        : an::SeriesKind::Level;
        s.adjustment = an::adjustment_from_text(d.seasonal.trimmed().isEmpty() ? s.name : d.seasonal);
        // The edition that answered knows best: DBnomics can be years behind the current outlook.
        if (d.projected_from.isValid())
            s.projected_from = an::series_ms(d.projected_from);
        else if (const int year = first_projected_year(d.series_id, today); year > 0)
            s.projected_from = an::series_ms(QDate(year, 1, 1));
        out.append(s);
    }
    return out;
}

} // namespace fincept::screens::dbn

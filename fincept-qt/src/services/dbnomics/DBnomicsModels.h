// src/services/dbnomics/DBnomicsModels.h
#pragma once
#include <QColor>
#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services {

// ── Core domain objects ──────────────────────────────────────────────────────

struct DbnProvider {
    QString code; // "BLS"
    QString name; // "Bureau of Labor Statistics"
};

struct DbnDataset {
    QString code; // "ln"
    QString name; // "Labor Force Statistics"
};

struct DbnSeriesInfo {
    QString code; // "LNS14000000"
    QString name; // "Civilian Unemployment Rate"
};

struct DbnObservation {
    QString period;     // "2024-01", "2024-Q1", "2024-01-01"
    double value = 0.0; // 3.5
    bool valid = true;  // false if the API returned NA/null
    QDate start;        // first day of the period (DBnomics period_start_day) — the time axis / sort key
};

// A fully loaded series ready to plot
struct DbnDataPoint {
    QString series_id; // "BLS/ln/LNS14000000"
    QString series_name;
    QVector<DbnObservation> observations; // ascending by period start
    QColor color; // series colour: the screen assigns ui::colors::chart_color(index) before drawing
    // What the numbers are, from the series' own metadata (empty when the provider does not say).
    QString frequency;     // "monthly", "quarterly", … (DBnomics @frequency)
    QString unit;          // label of the series' unit dimension, e.g. "Annual rate of change"
    QString seasonal;      // label of its seasonal-adjustment dimension, e.g. "Seasonally Adjusted"
    QString provider_name; // "U.S. Bureau of Labor Statistics"
    QString indexed_at;    // when DBnomics last indexed the series (ISO timestamp) — its vintage
    QString dataset_code;  // the dataset that answered: "WEO:latest" stands for an edition, "WEO:2025-04"
    QDate projected_from;  // first period that is projected, not reported (invalid: all of it is reported)
};

/// The distinct units of `series` in the order they first appear; "" stands for a series whose provider
/// names none. More than one: the figures do not belong on one axis.
inline QStringList dbn_units(const QVector<DbnDataPoint>& series) {
    QStringList units;
    for (const auto& s : series)
        if (const QString unit = s.unit.simplified(); !units.contains(unit, Qt::CaseInsensitive))
            units << unit;
    return units;
}

// ── Search ───────────────────────────────────────────────────────────────────

struct DbnSearchResult {
    QString provider_code;
    QString provider_name;
    QString dataset_code;
    QString dataset_name;
    int nb_series = 0;
};

// ── Pagination ───────────────────────────────────────────────────────────────

struct DbnPagination {
    int offset = 0;
    int limit = 50;
    int total = 0;
    [[nodiscard]] bool has_more() const { return offset + limit < total; }
};

// ── UI enumerations ──────────────────────────────────────────────────────────

enum class DbnChartType { Line, Area, Bar, Scatter };

enum class DbnViewMode { Single, Comparison };

// A comparison slot holds multiple series for one chart panel
struct DbnSlot {
    QVector<DbnDataPoint> series;
    DbnChartType chart_type = DbnChartType::Line;
};

} // namespace fincept::services

#include <QMetaType>
Q_DECLARE_METATYPE(fincept::services::DbnDataPoint)

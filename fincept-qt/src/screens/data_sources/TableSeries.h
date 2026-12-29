#pragma once
// TableSeries — the dated series of a result table, as the IN CONTEXT page takes them.
//
// Which rows belong to one series is TableChart's rule, so this page and the chart always show the same
// ones. Header-only, no widgets: unit-tested by tests/tst_table_series.cpp.

#include "screens/data_sources/TableChart.h"
#include "services/analytics/SeriesContext.h"

#include <QDate>
#include <QDateTime>
#include <QMap>

namespace fincept::screens::datasources::table_series {

namespace ds = fincept::services::datasources;

constexpr int kMostSeries = 24;  ///< in the picker
constexpr int kMostColumns = 12; ///< looked at, in table order

struct Found {
    QVector<services::analytics::ContextSeries> series; ///< the column the chart opens with comes first
    int left_out = 0;                                   ///< series beyond kMostSeries
    bool several_a_day = false;                         ///< a column has more than one value a day
    bool ambiguous = false;                             ///< a column has two figures for a date and nothing says why
};

/// `rows`: the rows of `t` to look at.
inline Found find(const ds::DataTable& t, const QVector<int>& rows) {
    namespace an = fincept::services::analytics;
    Found out;
    const int time_col = table_chart::time_column(t);
    if (time_col < 0)
        return out;
    QVector<int> columns = table_chart::value_columns(t, time_col);
    const auto named = [&](const char* name) {
        for (const int c : columns)
            if (t.columns.at(c).compare(QLatin1String(name), Qt::CaseInsensitive) == 0)
                return c;
        return -1;
    };
    const int close = named("close");
    if (close >= 0 && named("open") >= 0 && named("high") >= 0 && named("low") >= 0) {
        // Open, high and low say little beside the close; the volume is a series of its own.
        const int volume = named("volume");
        columns = volume >= 0 ? QVector<int>{close, volume} : QVector<int>{close};
    }
    columns.removeIf([&t](int c) { return econ_table::is_id_like(t.columns.at(c)); });
    if (const int first = table_chart::default_value_column(t, columns); columns.contains(first))
        columns.move(columns.indexOf(first), 0);
    if (columns.size() > kMostColumns)
        columns.resize(kMostColumns);

    for (const int c : std::as_const(columns)) {
        const table_chart::Grouping found = table_chart::group_rows(t, rows, time_col, c);
        if (found.ambiguous) {
            out.ambiguous = true;
            continue;
        }
        for (const table_chart::Group& g : found.groups) {
            // TableChart's dates begin at local midnight, a series counts calendar days.
            QMap<QDate, double> days;
            for (const QPointF& p : g.points)
                days.insert(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(p.x())).date(), p.y());
            if (days.size() < 2 || days.size() * 2 <= g.points.size()) {
                out.several_a_day = out.several_a_day || g.points.size() >= 2 * days.size();
                continue;
            }
            if (out.series.size() >= kMostSeries) {
                ++out.left_out;
                continue;
            }
            const QString& column = t.columns.at(c);
            an::ContextSeries s;
            s.id = column + QLatin1Char('|') + g.name;
            s.name = g.name.isEmpty() ? column : columns.size() == 1 ? g.name : g.name + QStringLiteral(" · ") + column;
            s.unit = g.unit;
            const QString words = g.unit.isEmpty() ? column : g.unit;
            s.kind = econ_table::text_says_bp(words)        ? an::SeriesKind::BasisPoints
                     : econ_table::text_says_percent(words) ? an::SeriesKind::Percent
                                                            : an::SeriesKind::Level;
            s.adjustment = an::adjustment_from_text(s.name);
            s.points.reserve(days.size());
            for (auto it = days.constBegin(); it != days.constEnd(); ++it)
                s.points.append({an::series_ms(it.key()), it.value()});
            out.series.append(s);
        }
    }
    return out;
}

} // namespace fincept::screens::datasources::table_series

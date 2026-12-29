#pragma once
// AsiaDatedSeries — the histories inside an AkShare result: one date per row and the columns of
// figures beside it, ready for SeriesContextPanel. A table of names with a listing or founding date
// is no history, nor is one with several rows a day.
//
// Pure (Qt Core only), unit-tested by tests/tst_asia_dated_series.cpp.

#include "services/analytics/SeriesContext.h"

#include <QDate>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens::asia_links {

/// The day a cell names, the first of a longer period: "2026-01-05", 20260105, "202601", "2026-01",
/// "2026年01月份", "2026年第1季度", 2026, epoch milliseconds. Invalid for anything else.
QDate table_date(const QJsonValue& cell);

/// How a column's changes are told: "同比增长" and "利率" in percentage points, a PMI in points of its own.
services::analytics::SeriesKind series_kind(const QString& text);

/// At most 12 series, the one the table is about first; empty when the table is no history (fewer than
/// 8 dates, or dates that repeat).
QVector<services::analytics::ContextSeries> dated_series(const QJsonArray& rows, const QStringList& columns);

} // namespace fincept::screens::asia_links

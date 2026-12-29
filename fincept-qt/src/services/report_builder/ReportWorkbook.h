// src/services/report_builder/ReportWorkbook.h
//
// A Report Builder report as an Excel workbook, for the numbers: the first sheet is the report in its
// reading order (headings, texts, key figures, sources), and every table and the numbers behind every
// chart have a sheet of their own. A figure is a number there, not a text, in a format that prints it
// the way the page does; a table has all its rows, not only the 200 a page takes. The report's
// confidentiality line and watermark stand on every sheet.
//
// sheets() lays the cells out (no Excel needed, so tests/tst_report_workbook.cpp can read them);
// xlsx() makes the file. Both run on a WORKER thread; the chart pictures come in `assets`.
#pragma once

#include "core/report/ReportDocument.h"
#include "core/report/ReportExportAssets.h"

#include <QByteArray>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <functional>
#include <limits>

namespace fincept::services::report_workbook {

enum class Look { Plain, Title, Heading, Note, Mark, Header };

struct Cell {
    QString text; ///< of a text cell
    double number = std::numeric_limits<double>::quiet_NaN();
    QString format; ///< Excel's number format; empty = General
    Look look = Look::Plain;
    bool strong = false;
    QString align; ///< "" (Excel's own) | left | center | right
    QString fill;  ///< "#rrggbb", from a colour scale
};

struct Sheet {
    QString name;
    QVector<QVector<Cell>> rows;
    QVector<double> widths; ///< characters, of columns A, B, …
    QByteArray picture;     ///< of the chart, to the right of its numbers
    QSizeF picture_px;      ///< its size at 96 dpi
};

/// The workbook of `doc`; empty when `cancelled` (may be empty) said so.
QVector<Sheet> sheets(const report::ReportDocument& doc, const report::exportfmt::ExportAssets& assets,
                      const std::function<bool()>& cancelled);

/// A cell that prints as `printed` and holds the number behind it: "$1.2B" is 1200000000 in the format
/// "$"0.0,,,"B", "12.5%" is 0.125. `value` is the number as printed (12.5). Text when it is not one.
Cell number_cell(const QString& printed, double value);

/// The sheets as an .xlsx file. Empty with *error set when this build cannot write one.
QByteArray xlsx(const QVector<Sheet>& sheets, const report::ReportMetadata& metadata, QString* error);

} // namespace fincept::services::report_workbook

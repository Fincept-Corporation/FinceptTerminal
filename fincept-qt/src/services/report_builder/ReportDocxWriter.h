// src/services/report_builder/ReportDocxWriter.h
//
// A Report Builder report as a Word document (.docx, Office Open XML). Runs on a WORKER thread:
// everything the GUI thread must prepare (chart pictures, image bytes, tables in the terminal's
// number style) comes in `assets`, as for the .odt (core/report/ReportOdtWriter.h).
//
// The document mirrors the printed page: paper, ink, typeface and sizes of the report, page size and
// margins, the running header and footer with live page numbers (none on a cover page), the diagonal
// watermark and the confidentiality line on every page, heading numbers, and the rule that blocks
// without content are left out. Headings, captions, lists and table headers use Word's own styles, so
// the result can be edited, and the table of contents is a real one: "Update field" adds the page
// numbers, which only Word knows.
#pragma once

#include "core/report/ReportDocument.h"
#include "core/report/ReportExportAssets.h"

#include <QByteArray>
#include <QDateTime>
#include <QPair>
#include <QString>
#include <QVector>

#include <functional>

namespace fincept::services::report_docx {

struct Options {
    QString generator = QStringLiteral("Fincept Terminal");
    QDateTime created; ///< invalid = now (a fixed one gives the same bytes every time)
};

/// The files inside the package, in the order they are stored. `cancelled` (may be empty) is asked
/// between blocks: when it returns true the result is empty and *error = "cancelled". Other failures:
/// empty, *error = a short reason. `error` may be null.
QVector<QPair<QString, QByteArray>> parts(const report::ReportDocument& doc,
                                          const report::exportfmt::ExportAssets& assets, const Options& opt,
                                          const std::function<bool()>& cancelled, QString* error);

/// The .docx file: parts() in a ZIP archive.
QByteArray write(const report::ReportDocument& doc, const report::exportfmt::ExportAssets& assets, const Options& opt,
                 const std::function<bool()>& cancelled, QString* error);

} // namespace fincept::services::report_docx

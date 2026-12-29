// src/services/equity/ValuationWorkbook.h
//
// A saved valuation as a spreadsheet whose formulas are live: change a yellow cell in Excel and
// the projection, the value per share and the sensitivity grid follow. The sheets are built here
// as plain cells (Qt Core only, so tests/tst_saved_valuation.cpp can calculate them and compare
// with the models); write_xlsx() puts them into a file.
#pragma once

#include "core/result/Result.h"
#include "services/equity/SavedValuation.h"

#include <QString>
#include <QVector>

namespace fincept::services::equity::valuation {

enum class CellStyle {
    Text,
    Title,
    Note,
    Heading,
    Amount,   ///< 1,234.5 (millions)
    PerShare, ///< 1,234.56
    Percent,
    Number, ///< 1.23
    Factor, ///< 0.9091
    Whole,
};

struct WorkbookCell {
    int row = 1; ///< 1-based, as Excel counts
    int column = 1;
    QString text;    ///< of a text cell
    QString formula; ///< "=B4*2"; `number` is then its result, for programs that do not calculate
    double number = Assumptions::kUnknown;
    CellStyle style = CellStyle::Text;
    bool input = false; ///< meant to be changed
    bool strong = false;
};

struct WorkbookSheet {
    QString name;
    QVector<WorkbookCell> cells;
    QVector<double> widths; ///< of columns A, B, …
};

/// What stands at the top of the sheet.
struct ValuationTitle {
    QString symbol;
    QString company;
    QString name; ///< the user's name for it
    QString note;
    QString saved; ///< date and time, as shown
};

/// The sheet of one valuation: assumptions, projection, result and, for the models that have a
/// discount rate and a terminal growth to vary, a grid of values.
WorkbookSheet valuation_sheet(const Assumptions& a, const ValuationTitle& title, const QString& sheet_name);

/// Excel's rules for a sheet name (31 characters, none of []:*?/\), unique among `taken`.
QString sheet_name_for(const QString& wanted, const QVector<WorkbookSheet>& taken);

/// Write the sheets to `path`, replacing the file. An error is worded for the user.
Result<void> write_xlsx(const QString& path, const QVector<WorkbookSheet>& sheets);

} // namespace fincept::services::equity::valuation

// src/screens/excel/XlsxPatch.h
// Saves the grid back into the workbook file it came from by changing only the
// cells that differ. Everything else in the file - formatting, charts, comments,
// merged cells, rows that were never loaded - keeps its original bytes. When a
// change cannot be made that way, nothing is written and the result says why.
// A new workbook is made the same way, from an empty one.
// Plain values in and out, so it can run on a worker thread.
#pragma once

#include "screens/excel/FormulaEngine.h"
#include "screens/excel/XlsxReader.h"

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens::xlsx {

/// One sheet as the grid holds it now.
struct GridSheet {
    QString name;
    int source = -1;            ///< which sheet of the file it shows (ReadBook::sheets), -1 = added in the grid
    bool moved = false;         ///< rows or columns were inserted or deleted: cells are not where the file has them
    bool columns_moved = false; ///< columns were (a CSV file only cares about those)
    QVector<QVector<QString>> cells; ///< grid text of every used cell
    // Formula cells, by sheet_cell_key:
    QHash<qint64, formula::Value> results; ///< what the grid calculated itself
    QHash<qint64, QString> stand_ins;      ///< the value the file stored, shown because the grid cannot calculate it
    QSet<qint64> stored_only;              ///< would mean something else as an ordinary formula (SheetImportNotes)
    QSet<qint64> dates;                    ///< results the grid shows as a date
};

/// A workbook file as it was last read or written, with the grid text it gave.
struct WorkbookFile {
    QByteArray bytes; ///< empty = this workbook has no file yet
    ReadLimits limits;
    QVector<QVector<QVector<QString>>> text; ///< by sheet, row, column
    QVector<bool> truncated;
};

enum class PatchProblem {
    SheetTooLarge, ///< more rows or columns than any workbook can hold
    TextTooLong,   ///< more text in one cell than any workbook can hold
    SheetRemoved,
    SheetRenamed,
    SheetsReordered,
    CellsMoved,   ///< rows or columns were inserted or deleted
    ArrayFormula, ///< one cell of an array formula or data table that fills several
    TableHeading, ///< a table's heading or total, which the file keeps in a second place
    PivotTable,
    MergedCell,   ///< would be hidden under a merged cell
    BeyondLoaded, ///< in a part of the sheet that was not loaded
    Signed,       ///< a digital signature a change would break
    Layout,       ///< a part is laid out in a way that cannot be changed safely
    ReadBack,     ///< the changed file did not read back as the grid
};

struct CellAddress {
    QString sheet;
    int row = -1; ///< -1 = the whole sheet
    int col = -1;
};

struct PatchIssue {
    PatchProblem problem = PatchProblem::Layout;
    CellAddress where;
};

struct PatchResult {
    bool changed = false; ///< false: the file already says what the grid says
    QByteArray bytes;     ///< the new file; empty when nothing changed or `issues` is not
    QVector<PatchIssue> issues;
    QVector<CellAddress> formulas_as_text;   ///< Excel could not read these, so their text was stored
    QVector<CellAddress> formulas_as_values; ///< the file has not got what these need: their last value was stored
    int left_to_excel = 0; ///< formulas whose new result the grid cannot tell: Excel fills it in on opening
    QVector<QVector<QVector<QString>>> text; ///< what the new file reads as: WorkbookFile::text for the next save
};

PatchResult patch_workbook(const WorkbookFile& file, const QVector<GridSheet>& sheets);

/// A new workbook with these sheets: a highlighted heading row, bold labels in the
/// first column, columns as wide as their contents. `stand_ins_hold`: nothing has
/// changed since the file the stand-ins come from was read, so they are still right.
PatchResult new_workbook(const QVector<GridSheet>& sheets, bool stand_ins_hold);

/// Excel's rules for a sheet name: 1-31 characters, none of []:*?/\, no apostrophe at
/// either end.
bool is_legal_sheet_name(const QString& name);
/// `wanted` made legal, and different from every name in `taken`.
QString legal_sheet_name(const QString& wanted, const QStringList& taken);

/// Cells whose text is longer than any workbook can hold.
QVector<CellAddress> cells_too_long(const QVector<GridSheet>& sheets);

/// True when `bytes` reads back as exactly what `sheets` hold.
bool reads_back_as(const QByteArray& bytes, const QVector<GridSheet>& sheets, const ReadLimits& limits, QString* why);

/// Whether Excel can read what was typed as a formula. A formula it cannot read
/// would make it "repair" the workbook, so such text is stored as text.
bool excel_reads_formula(const QString& typed, const QStringList& sheet_names);

} // namespace fincept::screens::xlsx

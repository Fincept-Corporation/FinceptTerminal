// src/screens/excel/SpreadsheetFile.h
// The file behind the spreadsheet: opening it, and working out what a save would write -
// and what it would leave out - before anything is written. Plain values in and out, so
// it can run on a worker thread. QtCore only.
#pragma once

#include "screens/excel/CsvText.h"
#include "screens/excel/FilePlaces.h"
#include "screens/excel/SheetImportNotes.h"
#include "screens/excel/XlsxPatch.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens {

/// One sheet as the grid holds it.
struct SheetState {
    QString name;
    QVector<QVector<QString>> cells; ///< grid text; rows may end early
    SheetImportNotes notes;
    int source = -1; ///< which sheet of the open file it is, -1 = it is not in there
    FilePlaces rows;
    FilePlaces cols;
};

/// The file the spreadsheet was opened from or last saved to.
struct SpreadsheetFile {
    enum class Kind { None, Workbook, Csv };
    Kind kind = Kind::None;
    QString path;
    xlsx::WorkbookFile base;         ///< its bytes, and the grid text they give (a CSV has one sheet)
    xlsx::WorkbookContents contents; ///< workbooks: what the grid does not show
    CsvFile csv;
    bool whole = true; ///< false: a very large CSV, of which only the beginning was read
    /// Nothing has been saved into it since it was opened, so the values it stores for formulas
    /// the grid cannot calculate are current as long as the grid is unchanged.
    bool stand_ins_hold = true;

    /// The file holds rows or columns that are not in the grid.
    bool partly_loaded() const { return !whole || base.truncated.contains(true); }
};

enum class OpenProblem {
    None,
    Missing,
    Unreadable,
    TooLarge,
    LegacyOrPassword, ///< .xls, or a workbook protected with a password
    BinaryWorkbook,   ///< .xlsb
    OpenDocument,     ///< .ods
    NotSpreadsheet,
    Damaged,
    NoSheets,
};

struct OpenedSpreadsheet {
    OpenProblem problem = OpenProblem::None;
    QString detail; ///< for the log
    SpreadsheetFile file;
    QVector<SheetState> sheets;
};

/// Where the rows and columns of sheet `source` are right after the file was read or written.
FilePlaces rows_in_file(const SpreadsheetFile& file, int source);
FilePlaces columns_in_file(const SpreadsheetFile& file, int source);

OpenedSpreadsheet open_spreadsheet(const QString& path);
/// The same for bytes already in memory; `path` tells the format and gives a CSV its sheet name.
OpenedSpreadsheet read_spreadsheet(const QString& path, const QByteArray& bytes, bool whole = true);

/// What a save would write.
struct SavePlan {
    QByteArray bytes;                    ///< empty = it cannot be done, `obstacles` say why
    bool unchanged = false;              ///< the open file already holds exactly this
    bool plain = false;                  ///< a file made anew: it has nothing the grid does not show
    QVector<xlsx::PatchIssue> obstacles; ///< why the changes cannot be put into the open file itself
    QVector<xlsx::CellAddress> formulas_as_text;
    QVector<xlsx::CellAddress> formulas_as_values;
    int left_to_excel = 0;
    bool rows_missing = false; ///< the open file has rows or columns that were not loaded; this one lacks them
    QStringList other_sheets;  ///< CSV: sheets with content that have no place in it
    bool as_utf8 = false;      ///< CSV: its character set lacks some of the characters, so it becomes UTF-8
    QStringList names;         ///< workbooks: the sheets' names in the new file
    SpreadsheetFile after;     ///< the open file once `bytes` are at `path`

    /// The new file lacks something `file` has.
    bool loses_from(const SpreadsheetFile& file) const { return plain && (file.contents.any() || rows_missing); }
};

/// True when saving to `path` can keep everything the open file holds: same format, same suffix.
bool can_keep(const SpreadsheetFile& file, const QString& path);

/// `sheets` in tab order.
SavePlan plan_workbook(const SpreadsheetFile& file, const QVector<xlsx::GridSheet>& sheets, const QString& path);
/// The values of sheet `which`. In the open CSV file itself, unchanged records keep their exact text.
SavePlan plan_csv(const SpreadsheetFile& file, const QVector<xlsx::GridSheet>& sheets, int which, const QString& path);

} // namespace fincept::screens

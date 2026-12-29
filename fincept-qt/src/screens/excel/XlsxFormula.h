// src/screens/excel/XlsxFormula.h
// Formula text as a workbook file stores it, versus as a person types it.
// Works on the text alone, so it also handles what the built-in engine cannot
// evaluate (structured references, 3-D ranges, array constants).
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens::xlsx {

struct FormulaWord {
    enum class Kind {
        Cell,     ///< A1, $B$2
        Column,   ///< one side of A:C
        Row,      ///< one side of 1:3
        Function, ///< followed by '('
        Sheet,    ///< followed by '!' (with its quotes, if any), or the first half of Sheet1:Sheet3!
        Name,     ///< anything else that is not a number: defined names, tables, TRUE
    };
    Kind kind = Kind::Name;
    qsizetype pos = 0;
    qsizetype len = 0;
};

/// The words of a formula (without its '='), skipping text literals, numbers,
/// error codes and everything inside [brackets].
QVector<FormulaWord> formula_words(const QString& formula);

/// A shared formula as it reads `rows` down and `cols` right of the cell that
/// holds its text. References wrap at the edge of the sheet, as in Excel.
QString shift_shared_formula(const QString& formula, int rows, int cols);

/// File text → what a person types: "_xlfn.XLOOKUP(" → "XLOOKUP(". No '='.
QString formula_from_file(const QString& stored);

/// What a person typed (with or without '=') → text Excel reads: function names
/// it knows, a comma between arguments, the prefix it expects on functions added
/// after 2007, and the arguments it insists on. No '='.
QString formula_for_file(const QString& typed);

/// What the result of a formula depends on.
struct FormulaReads {
    struct Area {
        QString sheet;      ///< empty = the sheet the formula is on
        QString last_sheet; ///< Sheet1:Sheet3!A1 reads every sheet between the two
        int row1 = 0;       ///< 0-based, inclusive
        int col1 = 0;
        int row2 = 0;
        int col2 = 0;
    };
    QVector<Area> areas;
    QStringList names;     ///< defined names and tables, as written
    bool anything = false; ///< it works out references while it runs (INDIRECT, OFFSET, A1:INDEX(…))
};

/// Other workbooks are left out: nothing in this one changes them.
FormulaReads formula_reads(const QString& formula);

/// The name inside 'It''s here'!, or the text itself when it has no quotes.
QString unquoted_sheet_name(const QString& text);

/// Characters in the longest "text" of a formula.
qsizetype longest_text_literal(const QString& formula);

} // namespace fincept::screens::xlsx

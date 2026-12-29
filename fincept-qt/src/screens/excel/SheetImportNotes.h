// src/screens/excel/SheetImportNotes.h
// What an opened workbook says about its cells beyond the text the grid holds.
#pragma once

#include <QHash>
#include <QSet>
#include <QString>

namespace fincept::screens {

/// Key of a 0-based (row, column) in the maps below.
inline qint64 sheet_cell_key(int row, int col) {
    return (static_cast<qint64>(row) << 20) | col;
}
inline int sheet_key_row(qint64 key) {
    return static_cast<int>(key >> 20);
}
inline int sheet_key_col(qint64 key) {
    return static_cast<int>(key & 0xFFFFF);
}

struct SheetImportNotes {
    /// Formula cells: the value the file stored, written the way a person would
    /// type it (a leading apostrophe marks text). Present but empty = the formula
    /// gave an empty text.
    QHash<qint64, QString> cached;
    /// Numbers whose full value is longer than what the file's own format shows:
    /// the shorter text to display. The cell keeps the full value.
    QHash<qint64, QString> shown;
    /// Formulas the grid must not evaluate itself (array formulas, data tables,
    /// syntax it does not know, ranges that reach past the loaded part): their
    /// stored value is shown instead.
    QSet<qint64> stored_only;
};

} // namespace fincept::screens

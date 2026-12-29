// src/screens/excel/XlsxFormat.h
// Between the text of a grid cell and the typed value of a workbook cell: number
// formats, dates, and what a person meant by what they typed. QtCore only.
#pragma once

#include <QString>

namespace fincept::screens::xlsx {

enum class NumberKind { General, Number, Percent, Currency, DateTime, Text };

struct NumberFormatInfo {
    NumberKind kind = NumberKind::General;
    int decimals = -1;    ///< digits the format shows after the point; -1 = as many as there are
    int zeros = 0;        ///< whole numbers get zeros in front up to this many digits ("00000")
    bool grouped = false; ///< thousands separators
    bool parens = false;  ///< negatives in parentheses
    bool scaled = false;  ///< a trailing comma: shown in thousands or millions
    QString symbol;       ///< currency sign, only one the grid can read back
    bool has_date = false;
    bool has_time = false;
    bool elapsed = false;  ///< [h]:mm - a duration, not a time of day
    bool fraction = false; ///< shows parts of a second
};

/// `code` may be empty for a built-in format, which is then known by its id.
NumberFormatInfo describe_number_format(int id, const QString& code);

struct CellText {
    QString text;  ///< what the grid cell holds: the full value
    QString shown; ///< what the file's format shows when that is shorter, else empty
};

/// A stored number as grid text: "12.5%", "$1,234.50", "2024-01-15", "0.1".
CellText number_cell_text(double value, const NumberFormatInfo& format, bool date1904);

/// Stored text as grid text: an apostrophe in front when it would otherwise read
/// as a number, a date, TRUE/FALSE, an error or a formula.
QString text_cell_text(const QString& stored);

/// What the text of a grid cell means in a workbook file.
struct TypedCell {
    enum class Kind { Empty, Number, Bool, Error, Text, Formula };
    Kind kind = Kind::Empty;
    double number = 0.0; ///< dates: days since 1899-12-30
    bool boolean = false;
    QString text; ///< text, error code, or formula text as Excel reads it (no '=')
    /// Number format that shows the number the way it was typed; empty = plain.
    QString format;
    NumberKind format_kind = NumberKind::General;
    bool counts_days = false; ///< a date (not a bare time): shifts in 1904 workbooks
};

TypedCell read_typed_cell(const QString& raw);

/// Days between the two date systems a workbook can use.
inline constexpr int k1904Offset = 1462;

/// Shortest text that reads back as exactly the same number ("0.1", "1E+20").
QString exact_number(double value);

/// Longest text a workbook cell can hold.
inline constexpr int kMaxCellText = 32767;

} // namespace fincept::screens::xlsx

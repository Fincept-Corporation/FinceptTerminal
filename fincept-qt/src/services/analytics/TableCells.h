#pragma once
// TableCells — reads one cell of somebody's table: a number the way people write them, a date, yes or
// no, or a word that stands for "no value".
//
// Pure (Qt Core only), unit-tested by tests/tst_table_cells.cpp. What a cell cannot decide alone it
// hands back both ways and leaves to its column (TableProfile.h): "1,234" is 1234 in one half of the
// world and 1.234 in the other, "03/04/2026" is in April or in March. An amount the user TYPES is
// another matter: ui/formatting/ParseAmount.h reads that under his own settings.

#include <QString>
#include <QStringView>
#include <QVariant>

#include <limits>

namespace fincept::services::analytics {

struct CellReading {
    enum class Kind : quint8 {
        Empty,  ///< nothing in it
        Blank,  ///< a word or sign that usually says so: "N/A", "-", "null", ".."
        Error,  ///< a spreadsheet's error code: "#DIV/0!"
        Number, ///< `value`: with a decimal point, `other`: with a decimal comma
        Date,   ///< ms since 1970 UTC; `value`: the day written first, `other`: the month first
        YesNo,  ///< `value` 1 or 0
        Text,
    };
    Kind kind = Kind::Empty;
    /// Blank: it can hardly be anything else ("N/A", "null"); "NA" or "none" may be a name in a text column.
    bool surely = false;
    bool percent = false;   ///< Number with a percent sign; the value is the figure as written
    bool with_time = false; ///< Date with a time of day
    quint32 currency = 0;   ///< Number: the sign or code written with it, see currency_text(); 0 = none
    double value = std::numeric_limits<double>::quiet_NaN(); ///< NaN when it cannot be read this way
    double other = std::numeric_limits<double>::quiet_NaN();

    bool fits_first() const { return value == value; }
    bool fits_second() const { return other == other; }
    /// Both readings are possible and say different things.
    bool unclear() const { return fits_first() && fits_second() && value != other; }
};

/// Numbers, dates and booleans are taken as they are, text is read.
CellReading read_cell(const QVariant& cell);
CellReading read_cell_text(QStringView text);
/// "$", "R$", "USD" for CellReading::currency; empty for 0.
QString currency_text(quint32 currency);

/// ms since 1970 UTC at the start of a day; NaN when there is no such day.
double day_start_ms(int year, int month, int day);

} // namespace fincept::services::analytics

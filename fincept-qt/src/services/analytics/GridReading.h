#pragma once
// GridReading — what a grid of values says, whatever it holds: where it is highest and lowest, where it
// changes most from one cell to the next, whether it rises, falls, bulges or dips along an axis, which of
// the two axes matters more, and whether one cell sticks out of its surroundings like a wrong number.
//
// An axis has a direction only when its names count something ("7D", "$430", "M3", "2026-12-24"). Names of
// things ("EURUSD", "AAA") have none: nothing is said along them, and no step is taken between them.
//
// Pure (Qt Core only), unit-tested by tests/tst_grid_reading.cpp. Values keep the unit of the grid;
// NaN = no value.

#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::services::analytics::grid {

inline constexpr double kNoCell = std::numeric_limits<double>::quiet_NaN();

struct Grid {
    QVector<QVector<double>> z{}; ///< z[row][column]; short rows end in missing values
    QStringList rows{};           ///< names; empty = none
    QStringList columns{};
    int row_count() const { return static_cast<int>(z.size()); }
    int column_count() const;
    /// NaN where there is no finite value.
    double at(int row, int column) const;
};

/// What a name counts: "7D" 7, "3M" 91.3 and "10Y" 3652.5 (days), "$430" 430, "M3" 3, "99.5%" 99.5, and the
/// day number of "2026-12-24" and "Oct 26". NaN for the name of a thing.
double name_value(const QString& name);

struct Axis {
    QStringList names{};     ///< as given; numbered from 1 when the grid has none
    bool ordered = false;    ///< every name counts, strictly up or strictly down
    bool descending = false; ///< the first name is the largest
    int size() const { return static_cast<int>(names.size()); }
    /// Position in the grid of the k-th name in rising order.
    int rising(int k) const { return descending ? size() - 1 - k : k; }
};
Axis axis_of(const QStringList& names, int size);

/// How a line of values runs.
enum class Shape { Unknown, Flat, Rises, Falls, Hump, Dip, Uneven };
/// Missing values are left out; Unknown with fewer than two. A move back of up to 15 % of the line's range is
/// no turn; a line whose range is within 1 % of its largest value is flat.
Shape shape_of(const QVector<double>& line);

/// Every line of the grid read along one axis, from its smallest name to its largest.
struct Along {
    QVector<Shape> shapes{};       ///< one per line; empty when the axis has no direction
    int lines = 0;                 ///< those with a shape
    Shape common = Shape::Unknown; ///< what most of them do
    int with_common = 0;
    int turn = -1; ///< a hump or a dip: position on the axis where the middle one of them turns
};

struct Cell {
    int row = -1;
    int column = -1;
    double value = kNoCell;
    bool valid() const { return row >= 0; }
};

/// From one cell to its neighbour, in rising order of the axis.
struct Step {
    Cell from{};
    Cell to{};
    bool valid() const { return from.valid(); }
    double change() const { return to.value - from.value; }
};

struct Reading {
    Axis rows{};
    Axis columns{};
    int cells = 0;
    int filled = 0; ///< with a finite value
    double median = kNoCell;
    Cell highest{}; ///< the first one; see at_highest
    Cell lowest{};
    int at_highest = 0; ///< cells with that same value
    int at_lowest = 0;
    Step step{};    ///< the largest change between two neighbours along an axis with a direction
    Along across{}; ///< the rows, read along the columns
    Along down{};   ///< the columns, read along the rows
    /// Share of all differences in the grid that the columns alone (the rows alone) explain, 0..1. Only for
    /// grids of 3 by 3 and more without a missing value.
    double by_columns = kNoCell;
    double by_rows = kNoCell;
    /// A cell that stands out from both its neighbours along both axes, by more than a quarter of the grid's
    /// range and far more than cells usually do; and what its neighbours suggest instead.
    Cell odd{};
    double odd_expected = kNoCell;
};
Reading read_grid(const Grid& g);

/// The middle of the rows, column by column; and of the columns, row by row.
QVector<double> median_row(const Grid& g);
QVector<double> median_column(const Grid& g);

} // namespace fincept::services::analytics::grid

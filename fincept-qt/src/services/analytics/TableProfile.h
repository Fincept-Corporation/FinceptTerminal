#pragma once
// TableProfile — what a table somebody brought along holds, before anybody relies on it: what each
// column is, how complete it is, which cells do not belong, what identifies a row, which columns say
// the same and which grow with time.
//
// Pure (Qt Core only), unit-tested by tests/tst_table_profile.cpp. How it judges:
//   * a column is a number, date or yes / no column when at least 80 % of its filled cells are; the
//     others are "misfits". Everything else is text;
//   * nothing is guessed silently. Whether "1,234" means 1234 or 1.234, and "03/04/2026" April or
//     March, is decided by the cells of the column that allow only one reading, else by the other
//     columns of the table, and otherwise it is `unclear` and says which reading was used;
//   * an outlier lies farther from the median than the farthest value of a bell-shaped column of this
//     length does in 19 of 20 cases, measured in median distances (MAD), which outliers themselves
//     cannot stretch. A column spread over magnitudes (prices, market values) is judged by ratios.
//     Zeros and negatives that stand alone in a column well above zero are named for that; the rest is
//     judged without them, or one stray 0 would rule out ratios for all the others;
//   * a spike jumps at least 20 usual steps away from its neighbours and comes back: a misplaced decimal
//     point in a price column, invisible among all prices of ten years;
//   * columns that move together: Spearman's rank correlation of at least 0.5 that luck alone would
//     give one of all the pairs compared in fewer than 1 of 20 tables. In a table that runs through
//     time the CHANGES from row to row are compared: two growing columns always "correlate";
//   * a trend along the time column has to beat what a column with steps of this size, or with this
//     much echo from row to row, does by luck in 1 of 20 tables, all number columns taken together.
//
// Tables above the limits of ProfileOptions are read in stretches of neighbouring rows spread evenly from
// the first to the last row; counts are then those of the rows read.

#include "services/analytics/SeriesStats.h"

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <functional>

namespace fincept::services::analytics {

/// Shortest column in which a value can be called an outlier.
inline constexpr int kFewestForOutliers = 12;
/// Fewest rows two columns need in common before they are compared.
inline constexpr int kFewestForPairs = 20;
/// Doubtful cells listed of one column.
inline constexpr int kMostDoubts = 60;
/// Bars of ColumnProfile::bars.
inline constexpr int kProfileBars = 24;

/// Why a cell deserves a look.
enum class CellDoubt {
    NotTheKind,   ///< a text among numbers, a number among dates ...
    SheetError,   ///< "#DIV/0!"
    OtherReading, ///< only fits the other decimal sign, or the other order of day and month
    OtherUnit,    ///< another currency or percent sign than the rest of the column
    Outlier,      ///< `how_far` = median distances from the median
    Spike,        ///< `how_far` = usual steps, there and back
    LoneZero,     ///< 0 in a column whose other values are nowhere near it
    LoneNegative, ///< the few values below 0 of a column that is otherwise above
    Repeated,     ///< the same key as an earlier row
    AfterGap,     ///< the first date after a hole
};
struct DoubtfulCell {
    int row = -1; ///< of the table, from 0
    int column = -1;
    CellDoubt why = CellDoubt::NotTheKind;
    QString shown{}; ///< as it stands in the table
    double how_far = kNoStat;
};

struct ColumnProfile {
    enum class Kind { Empty, Number, Date, YesNo, Text };
    enum class Reading {
        Plain,   ///< no cell needed a decision
        Point,   ///< numbers: 1,234.56 · dates: the day first
        Comma,   ///< numbers: 1.234,56 · dates: the month first
        Unclear, ///< every cell fits both; read like Point, `example` is one of them
    };
    enum class DateForm { Written, Compact, Seconds, Milliseconds, Years }; ///< 20260304, Unix time, 2026
    enum class Step { None, Shorter, Day, Weekday, Week, Month, Quarter, Year, Other };
    enum class Order { None, Up, Down, Mixed };

    QString name{};
    Kind kind = Kind::Empty;

    int filled = 0;        ///< cells with a value
    int missing = 0;       ///< empty, or a word that says so
    int missing_words = 0; ///< of these: "N/A", "-" ...
    QString missing_word{};
    int misfits = 0; ///< filled, but not of `kind`
    int errors = 0;  ///< of these: spreadsheet errors
    int distinct = 0;
    Reading reading = Reading::Plain;
    bool settled_by_others = false; ///< the column alone was unclear, the rest of the table is not
    QString example{};
    QString unit{};     ///< "%", "$", "USD": written with most of the numbers
    int other_unit = 0; ///< numbers with another one, or without
    bool mixed = false; ///< text, but a fifth or more of it reads as numbers or dates
    double fit() const { return filled > 0 ? 100.0 * (filled - misfits) / filled : kNoStat; }
    double present(int rows) const { return rows > 0 ? 100.0 * filled / rows : kNoStat; }
    bool constant() const { return filled > 0 && distinct == 1; }

    // Numbers
    bool whole = false;
    double low = kNoStat;
    double q1 = kNoStat;
    double median = kNoStat;
    double q3 = kNoStat;
    double high = kNoStat;
    /// Median distance from the median, of the logarithms when `by_ratio`; lone zeros and negatives left out.
    double mad = kNoStat;
    bool by_ratio = false;      ///< spread over magnitudes: judged on logarithms
    double limit = kNoStat;     ///< median distances beyond which a value is an outlier; NaN = not judged
    double fence_low = kNoStat; ///< the same as values
    double fence_high = kNoStat;
    int outliers = 0; ///< without the lone zeros and negatives
    int spikes = 0;
    int lone_zeros = 0;
    int lone_negatives = 0;
    double stand_in = kNoStat; ///< an outlier that keeps coming back (9999): perhaps "no value"
    int stand_ins = 0;
    QVector<double> values{}; ///< every number read, in row order

    // Dates, ms since 1970 UTC
    DateForm form = DateForm::Written;
    bool with_time = false;
    double first = kNoStat;
    double last = kNoStat;
    Step step = Step::None;
    double step_ms = kNoStat; ///< the usual one; NaN when fewer than half of the steps are alike
    Order order = Order::None;
    int skipped = 0; ///< days, weeks, months ... without a row between the first and the last; holidays too
    int gaps = 0;    ///< holes of at least two of them, or steps half as long again as the usual one
    double longest_gap = kNoStat; ///< ms from the date before the hole to the one after
    double after_gap = kNoStat;   ///< the date after it

    // Text (and yes / no)
    struct Value {
        QString text{};
        int count = 0;
    };
    QVector<Value> top{}; ///< the most frequent, at most 8
    int spellings = 0;    ///< values that differ from another one only in capitals or spaces
    QString spelled{};    ///< one such pair
    QString spelled_too{};

    /// How the values are spread between bars_from and bars_to (numbers, dates; logarithms when
    /// `by_ratio`): the range without outliers, which are counted at the ends.
    QVector<int> bars{};
    double bars_from = kNoStat;
    double bars_to = kNoStat;
};

/// Two number columns that move together.
struct ColumnPair {
    int a = -1;
    int b = -1;
    int rows = 0;             ///< compared
    double rank = kNoStat;    ///< -1..1
    double by_luck = kNoStat; ///< 0..1: how often luck alone does as much in one of all pairs compared
};
struct ColumnTrend {
    int column = -1;
    double rank = kNoStat; ///< with time, -1..1; the sign is the direction
    double by_luck = kNoStat;
};

struct TableProfile {
    int rows = 0;
    int rows_read = 0;
    int stretches = 1;
    bool sampled() const { return rows_read < rows; }

    QVector<ColumnProfile> columns{};
    double complete = kNoStat; ///< filled cells in percent of all read
    int empty_rows = 0;
    int duplicate_rows = 0;   ///< rows equal to an earlier one, without the empty ones
    int duplicate_first = -1; ///< one such row and the one it repeats
    int duplicate_of = -1;

    /// The column that identifies a row, or two that do together; empty = none.
    QVector<int> key{};
    int key_repeats = 0;             ///< rows that repeat it although it looks like the key
    QVector<QPair<int, int>> same{}; ///< columns that hold the same in every row: the later, the earlier

    int time_column = -1;          ///< dates of which (nearly) every row has its own
    QVector<ColumnTrend> trends{}; ///< beyond luck only, clearest first
    int trends_tested = 0;
    bool on_changes = false;
    QVector<ColumnPair> pairs{}; ///< beyond luck only, closest first, at most 24
    int pairs_found = 0;
    int pairs_tested = 0;
    QVector<QVector<int>> as_one{}; ///< columns linked at 0.95 or more: one figure under several names

    QVector<DoubtfulCell> doubts{}; ///< column by column, the most telling first, at most kMostDoubts of each
    int doubts_found = 0;

    int count(ColumnProfile::Kind kind) const;
};

struct ProfileOptions {
    int max_rows = 50000;
    int max_cells = 1000000; ///< a wide table is read in fewer rows, so that it takes no longer than a long one
    int stretch = 1000;      ///< neighbouring rows read together above that
};

using CellSource = std::function<QVariant(int row, int column)>;

/// `cell` is only asked while this runs. Cells may be numbers, dates, booleans or text as written.
TableProfile profile_table(const QStringList& columns, int rows, const CellSource& cell,
                           const ProfileOptions& options = {});

/// Whether the first row of a block of cells names its columns: texts without repetition, over at least
/// one column that holds something else, or over texts none of which it repeats.
bool first_row_is_heading(int rows, int columns, const CellSource& cell);

} // namespace fincept::services::analytics

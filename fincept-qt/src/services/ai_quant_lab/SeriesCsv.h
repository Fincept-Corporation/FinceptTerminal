#pragma once
// SeriesCsv.h — a CSV file of the user's as dated number series for the Quant Lab.
//
// Files come from brokers, banks and spreadsheets of many countries: comma, semicolon or tab,
// decimal point or comma, dates day first or month first. What the file itself settles is settled;
// what it leaves open (1/2/2026 …) is an error that says what to change, never a guess. Every
// message names the line.
//
// Pure (Qt Core); covered by tests/tst_series_csv.cpp.

#include <QByteArray>
#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::services::quant {

struct CsvColumn {
    QString name;
    QVector<double> values; ///< one per row; NaN = empty cell
    bool percent = false;   ///< its cells carry a % sign
    QString error;          ///< its first cell that is no number, in words; empty when all are fine
};

struct CsvSeries {
    QString error;        ///< why nothing can be read from the file, for the user
    QVector<QDate> dates; ///< oldest first, one row a day; empty when the file has no dates
    int rows = 0;
    QVector<CsvColumn> columns; ///< its number columns
    QStringList notes;          ///< what was left out or decided, for the user

    bool ok() const { return error.isEmpty(); }
    QStringList names() const;
    int find(const QString& name) const; ///< by name, whatever the case; -1 = none
};

constexpr qint64 kSeriesCsvMaxBytes = 20 * 1024 * 1024;

CsvSeries parse_series_csv(const QByteArray& raw);

/// What a column holds.
enum class CsvValues { Prices, Returns, ReturnsPercent };

/// The likely kind of a column: with a value at or below zero it holds no prices.
CsvValues guess_values(const CsvColumn& column);
/// The column an analysis of one series most likely wants: the adjusted close, the close, a price or
/// value, else the first that is not open, high, low or volume. -1 without a column.
int default_column(const CsvSeries& file);

/// Rows of a file as price-like series: what every analysis of the lab starts from.
struct CsvPick {
    QString error; ///< for the user
    QStringList names;
    QVector<QDate> dates;           ///< empty when the file has none
    QVector<QVector<double>> close; ///< per name; returns are chained to an index that starts at 100
    /// Of the first name, when the file has them; empty otherwise. Scaled along with an adjusted close.
    QVector<double> open, high, low, volume;
    QStringList notes;
};

/// The columns `names`, on the rows that have a value in each of them. At least `min_rows` of those.
CsvPick pick_series(const CsvSeries& file, const QStringList& names, CsvValues kind, int min_rows);

} // namespace fincept::services::quant

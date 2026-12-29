#include "services/analytics/GridReading.h"

#include "services/analytics/SeriesStats.h"

#include <QDate>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace fincept::services::analytics::grid {

namespace {

constexpr double kGrdTurn = 0.15; // of the line's range
constexpr double kGrdFlat = 0.01; // of its largest value
constexpr double kGrdOdd = 0.25;  // of the grid's range
constexpr double kGrdOddTimes = 10;

/// "Oct 26": the first day of that month.
double grd_month(const QString& name) {
    static const QStringList kGrdMonths = {QStringLiteral("Jan"), QStringLiteral("Feb"), QStringLiteral("Mar"),
                                           QStringLiteral("Apr"), QStringLiteral("May"), QStringLiteral("Jun"),
                                           QStringLiteral("Jul"), QStringLiteral("Aug"), QStringLiteral("Sep"),
                                           QStringLiteral("Oct"), QStringLiteral("Nov"), QStringLiteral("Dec")};
    const QStringList parts = name.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() != 2)
        return kNoCell;
    const qsizetype month = kGrdMonths.indexOf(parts.first());
    bool ok = false;
    const int year = parts.last().toInt(&ok);
    if (month < 0 || !ok || year < 0)
        return kNoCell;
    const QDate day(year < 100 ? 2000 + year : year, static_cast<int>(month) + 1, 1);
    return day.isValid() ? double(day.toJulianDay()) : kNoCell;
}

/// One line of the grid along `axis`, in rising order.
QVector<double> grd_line(const Grid& g, const Axis& axis, bool across, int line) {
    QVector<double> v;
    v.reserve(axis.size());
    for (int k = 0; k < axis.size(); ++k)
        v.append(across ? g.at(line, axis.rising(k)) : g.at(axis.rising(k), line));
    return v;
}

Along grd_along(const Grid& g, const Axis& axis, bool across, int lines) {
    Along a;
    if (!axis.ordered)
        return a;
    std::array<int, 7> count{};
    for (int i = 0; i < lines; ++i) {
        const Shape s = shape_of(grd_line(g, axis, across, i));
        a.shapes.append(s);
        if (s != Shape::Unknown) {
            ++a.lines;
            ++count[static_cast<size_t>(s)];
        }
    }
    if (a.lines == 0)
        return a;
    const auto most = std::max_element(count.cbegin(), count.cend());
    a.common = static_cast<Shape>(most - count.cbegin());
    a.with_common = *most;
    if (a.common != Shape::Hump && a.common != Shape::Dip)
        return a;
    QVector<int> turns;
    for (int i = 0; i < lines; ++i) {
        if (a.shapes.at(i) != a.common)
            continue;
        const QVector<double> v = grd_line(g, axis, across, i);
        int at = -1;
        for (int k = 0; k < v.size(); ++k) {
            if (std::isfinite(v.at(k)) &&
                (at < 0 || (a.common == Shape::Hump ? v.at(k) > v.at(at) : v.at(k) < v.at(at))))
                at = k;
        }
        turns.append(at);
    }
    std::sort(turns.begin(), turns.end());
    a.turn = axis.rising(turns.at((turns.size() - 1) / 2));
    return a;
}

/// Looks at every step along `axis` and keeps the largest.
void grd_steps(const Grid& g, const Axis& axis, bool across, int lines, Step* best) {
    if (!axis.ordered)
        return;
    const auto cell = [&](int line, int k) {
        const int at = axis.rising(k);
        return across ? Cell{line, at, g.at(line, at)} : Cell{at, line, g.at(at, line)};
    };
    for (int i = 0; i < lines; ++i) {
        for (int k = 1; k < axis.size(); ++k) {
            const Step s{cell(i, k - 1), cell(i, k)};
            if (std::isfinite(s.change()) && (!best->valid() || std::abs(s.change()) > std::abs(best->change())))
                *best = s;
        }
    }
}

/// Two-way split of the differences: only right when every cell is there.
void grd_split(const Grid& g, Reading* r) {
    const int rows = g.row_count();
    const int columns = g.column_count();
    if (rows < 3 || columns < 3 || r->filled < r->cells)
        return;
    QVector<double> row_mean(rows, 0);
    QVector<double> column_mean(columns, 0);
    double mean = 0;
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < columns; ++j) {
            const double v = g.at(i, j);
            row_mean[i] += v / columns;
            column_mean[j] += v / rows;
            mean += v / r->cells;
        }
    }
    double all = 0;
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < columns; ++j)
            all += std::pow(g.at(i, j) - mean, 2);
    }
    // Rounding leaves something even where nothing varies.
    if (!(all > 1e-18 * mean * mean * r->cells) || !(all > 0))
        return;
    double by_rows = 0;
    double by_columns = 0;
    for (const double m : std::as_const(row_mean))
        by_rows += columns * std::pow(m - mean, 2);
    for (const double m : std::as_const(column_mean))
        by_columns += rows * std::pow(m - mean, 2);
    r->by_rows = by_rows / all;
    r->by_columns = by_columns / all;
}

void grd_odd(const Grid& g, Reading* r) {
    if (!r->rows.ordered || !r->columns.ordered)
        return;
    QVector<double> usual;
    double largest = 0;
    for (int i = 1; i + 1 < g.row_count(); ++i) {
        for (int j = 1; j + 1 < g.column_count(); ++j) {
            const double v = g.at(i, j);
            const double beside = (g.at(i, j - 1) + g.at(i, j + 1)) / 2;
            const double above = (g.at(i - 1, j) + g.at(i + 1, j)) / 2;
            if (!std::isfinite(v) || !std::isfinite(beside) || !std::isfinite(above))
                continue;
            // By as much as it leaves both lines, and to the same side.
            const double out = (v - beside) * (v - above) > 0 ? std::min(std::abs(v - beside), std::abs(v - above)) : 0;
            usual.append(out);
            if (out > largest) {
                largest = out;
                r->odd = {i, j, v};
                r->odd_expected = (beside + above) / 2;
            }
        }
    }
    const double range = r->highest.value - r->lowest.value;
    if (!(largest > kGrdOdd * range) || !(largest > kGrdOddTimes * median(usual))) {
        r->odd = {};
        r->odd_expected = kNoCell;
    }
}

} // namespace

int Grid::column_count() const {
    qsizetype n = 0;
    for (const QVector<double>& row : z)
        n = std::max(n, row.size());
    return static_cast<int>(n);
}

double Grid::at(int row, int column) const {
    if (row < 0 || row >= z.size() || column < 0 || column >= z.at(row).size())
        return kNoCell;
    const double v = z.at(row).at(column);
    return std::isfinite(v) ? v : kNoCell;
}

double name_value(const QString& name) {
    const QString s = name.trimmed();
    const QDate day = QDate::fromString(s, Qt::ISODate);
    if (day.isValid())
        return double(day.toJulianDay());
    static const QRegularExpression kGrdCount(
        QStringLiteral("^(?:\\$|M|C\\+?|PC|Mtg|\\+)?(-?\\d+(?:\\.\\d+)?)(D|W|M|Y|%|bp)?$"));
    const QRegularExpressionMatch m = kGrdCount.match(s);
    if (!m.hasMatch())
        return grd_month(s);
    const QString unit = m.captured(2);
    const double each = unit == QLatin1String("W")   ? 7
                        : unit == QLatin1String("M") ? 365.25 / 12
                        : unit == QLatin1String("Y") ? 365.25
                                                     : 1;
    return m.captured(1).toDouble() * each;
}

Axis axis_of(const QStringList& names, int size) {
    Axis a;
    for (int i = 0; i < size; ++i)
        a.names.append(i < names.size() && !names.at(i).isEmpty() ? names.at(i) : QString::number(i + 1));
    if (size < 2 || names.size() < size)
        return a;
    int way = 0;
    double before = name_value(names.first());
    for (int i = 1; i < size; ++i) {
        const double v = name_value(names.at(i));
        const int next = v > before ? 1 : v < before ? -1 : 0; // NaN on either side: 0
        if (next == 0 || (way != 0 && next != way))
            return a;
        way = next;
        before = v;
    }
    a.ordered = true;
    a.descending = way < 0;
    return a;
}

Shape shape_of(const QVector<double>& line) {
    const QVector<double> v = finite_only(line);
    if (v.size() < 2)
        return Shape::Unknown;
    double low = *std::min_element(v.cbegin(), v.cend());
    double high = *std::max_element(v.cbegin(), v.cend());
    const double range = high - low;
    if (range <= kGrdFlat * std::max(std::abs(low), std::abs(high)))
        return Shape::Flat;
    // A leg begins where the line has come back from its last extreme by more than `turn`.
    const double turn = kGrdTurn * range;
    low = high = v.first();
    int way = 0;
    int first = 0;
    int legs = 0;
    for (const double x : v) {
        low = std::min(low, x);
        high = std::max(high, x);
        const int next = way <= 0 && x - low > turn ? 1 : way >= 0 && high - x > turn ? -1 : 0;
        if (next == 0)
            continue;
        first = legs == 0 ? next : first;
        ++legs;
        way = next;
        low = high = x;
    }
    if (legs == 1)
        return first > 0 ? Shape::Rises : Shape::Falls;
    if (legs == 2)
        return first > 0 ? Shape::Hump : Shape::Dip;
    return Shape::Uneven;
}

Reading read_grid(const Grid& g) {
    Reading r;
    const int rows = g.row_count();
    const int columns = g.column_count();
    r.rows = axis_of(g.rows, rows);
    r.columns = axis_of(g.columns, columns);
    r.cells = rows * columns;
    QVector<double> values;
    for (int i = 0; i < rows; ++i) {
        for (int j = 0; j < columns; ++j) {
            const double v = g.at(i, j);
            if (!std::isfinite(v))
                continue;
            values.append(v);
            if (!r.highest.valid() || v > r.highest.value)
                r.highest = {i, j, v};
            if (!r.lowest.valid() || v < r.lowest.value)
                r.lowest = {i, j, v};
        }
    }
    r.filled = static_cast<int>(values.size());
    if (r.filled == 0)
        return r;
    r.median = median(values);
    r.at_highest = static_cast<int>(std::count(values.cbegin(), values.cend(), r.highest.value));
    r.at_lowest = static_cast<int>(std::count(values.cbegin(), values.cend(), r.lowest.value));
    grd_steps(g, r.columns, true, rows, &r.step);
    grd_steps(g, r.rows, false, columns, &r.step);
    r.across = grd_along(g, r.columns, true, rows);
    r.down = grd_along(g, r.rows, false, columns);
    grd_split(g, &r);
    grd_odd(g, &r);
    return r;
}

QVector<double> median_row(const Grid& g) {
    QVector<double> out;
    for (int j = 0; j < g.column_count(); ++j) {
        QVector<double> v;
        for (int i = 0; i < g.row_count(); ++i)
            v.append(g.at(i, j));
        out.append(median(v));
    }
    return out;
}

QVector<double> median_column(const Grid& g) {
    QVector<double> out;
    for (const QVector<double>& row : g.z)
        out.append(median(row));
    return out;
}

} // namespace fincept::services::analytics::grid

#pragma once
// TableChart — which rows of a result belong to one line of a chart.
//
// A result is charted from one date column and one value column. A table often holds several series
// below each other (country, year, value): its rows are then grouped by the columns that tell the
// series apart, because one line through all of them would jump from country to country.
//
// Header-only, no widgets: unit-tested by tests/tst_macro_rules.cpp.

#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/data_sources/TabularData.h"

#include <QDateTime>
#include <QHash>
#include <QJsonValue>
#include <QPair>
#include <QPointF>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::screens::datasources::table_chart {

namespace ds = fincept::services::datasources;

/// The header names a date or a period, so a bare number below it is one: 2024, 202411, 20241105. In any
/// other column such a number is just a number.
inline bool names_a_period(const QString& column) {
    const QString name = column.trimmed();
    const QString l = name.toLower();
    return econ_table::is_date_key(name) || econ_table::is_date_key(l) || l.endsWith(QLatin1String("year")) ||
           l.endsWith(QLatin1String("date")) || l.endsWith(QLatin1String("period"));
}

/// The header says which period the row is about, not when it was released, updated or falls due.
inline bool names_the_reference_period(const QString& column) {
    static const QRegularExpression kName(
        QStringLiteral("^(?:(?:obs|observation|ref|reference|record|report|reporting|effective|trade|trading|price|"
                       "value|data)[_ ]?)?(?:date|period|time|day|week|month|quarter|year|timestamp|datetime)$|"
                       "^(?:time[_ ]?period|as_of|(?:period|week)_end(?:ing)?|report_date_as_yyyy_mm_dd|日期|时间|"
                       "月份|季度|年份|报告期)$"),
        QRegularExpression::CaseInsensitiveOption);
    return kName.match(column.trimmed()).hasMatch();
}

/// Epoch ms at which the date or period in `v` starts; NaN when it holds none. A day without a time
/// starts at local midnight, as the charts label local time.
inline double time_ms(const QJsonValue& v, bool period_column) {
    constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
    QString s;
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (!std::isfinite(d))
            return kNone;
        if (d >= 1e8) // epoch seconds or milliseconds
            return d < 1e11 ? d * 1000.0 : d;
        if (!period_column || d < 1500.0 || d != std::floor(d))
            return kNone;
        s = QString::number(static_cast<qint64>(d));
    } else {
        s = v.toString().trimmed();
    }
    const QDateTime exact = QDateTime::fromString(s, Qt::ISODate);
    if (exact.isValid())
        return static_cast<double>(exact.toMSecsSinceEpoch());
    if (period_column && (s.size() == 6 || s.size() == 8) &&
        std::all_of(s.cbegin(), s.cend(), [](QChar c) { return c.isDigit(); })) {
        if (s.size() == 8)
            s.insert(6, QLatin1Char('-'));
        s.insert(4, QLatin1Char('-'));
    }
    const econ_table::Period p = econ_table::parse_period(s);
    if (!p.date.isValid() || p.date.year() < 1500 || p.date.year() > 2200 ||
        (p.gran == econ_table::Gran::Year && !period_column))
        return kNone;
    return static_cast<double>(p.date.startOfDay().toMSecsSinceEpoch());
}

/// Up to `count` rows spread over the table; the first ones can all share one date or one country.
inline QVector<int> sample_rows(int rows, int count = 60) {
    QVector<int> out;
    const int take = std::min(rows, count);
    for (int i = 0; i < take; ++i)
        out.append(static_cast<int>(static_cast<qint64>(i) * rows / take));
    return out;
}

/// At least nine out of ten filled cells of the column pass `ok`.
template <class Pred>
bool mostly(const ds::DataTable& t, const QVector<int>& rows, int column, Pred ok) {
    int passed = 0, filled = 0;
    for (const int r : rows) {
        const QJsonValue v = t.cell(r, column);
        if (v.isNull() || v.isUndefined())
            continue;
        ++filled;
        if (ok(v))
            ++passed;
    }
    return filled > 0 && passed * 10 >= filled * 9;
}

/// The column to use as the time axis, -1 when there is none: the period a row is about before any other
/// date, and a column whose dates differ before one that repeats a single date.
inline int time_column(const ds::DataTable& t) {
    static const QRegularExpression kTimeName(QStringLiteral("date|time|period|^ts$|day|week|month|quarter|year"),
                                              QRegularExpression::CaseInsensitiveOption);
    const QVector<int> rows = sample_rows(t.row_count());
    int best = -1, best_rank = 0;
    for (int c = 0; c < t.column_count(); ++c) {
        const QString& name = t.columns.at(c);
        const bool reference = names_the_reference_period(name);
        const bool dated = t.types.value(c) == ds::ColumnType::Date || t.types.value(c) == ds::ColumnType::DateTime;
        if (!reference && !dated && !kTimeName.match(name).hasMatch())
            continue;
        const bool period = names_a_period(name);
        double first = std::numeric_limits<double>::quiet_NaN();
        bool differs = false;
        const bool readable = mostly(t, rows, c, [&](const QJsonValue& v) {
            const double ms = time_ms(v, period);
            if (!std::isfinite(ms))
                return false;
            if (std::isnan(first))
                first = ms;
            differs = differs || ms != first;
            return true;
        });
        if (!readable)
            continue;
        const int rank = (differs ? 10 : 0) + (reference ? 3 : dated ? 2 : 1);
        if (rank > best_rank) {
            best = c;
            best_rank = rank;
        }
    }
    return best;
}

/// The columns holding figures: numeric, and not dates written as numbers.
inline QVector<int> value_columns(const ds::DataTable& t, int time_col) {
    const QVector<int> rows = sample_rows(t.row_count());
    QVector<int> out;
    for (int c = 0; c < t.column_count(); ++c) {
        if (c == time_col || !mostly(t, rows, c, [](const QJsonValue& v) { return v.isDouble(); }))
            continue;
        if (names_a_period(t.columns.at(c)) &&
            mostly(t, rows, c, [](const QJsonValue& v) { return std::isfinite(time_ms(v, true)); }))
            continue;
        out.append(c);
    }
    return out;
}

/// The figure to chart first: a close, a column called "value", else the first one that is no identifier.
inline int default_value_column(const ds::DataTable& t, const QVector<int>& columns) {
    for (const int c : columns)
        if (t.columns.at(c).compare(QLatin1String("close"), Qt::CaseInsensitive) == 0)
            return c;
    for (const int c : columns)
        if (econ_table::value_keys().contains(t.columns.at(c)))
            return c;
    for (const int c : columns)
        if (!econ_table::is_id_like(t.columns.at(c)))
            return c;
    return columns.value(0, -1);
}

/// One line: the rows that belong to it, in table order.
struct Group {
    QString name; ///< "" when the table holds a single series
    QString unit; ///< from the table's unit column, "" when it has none
    QVector<int> rows;
    QVector<QPointF> points; ///< x = epoch ms
};

struct Grouping {
    QVector<Group> groups;  ///< in the order they first appear
    QStringList keys;       ///< headers of the columns that tell the groups apart
    bool ambiguous = false; ///< two figures for one date, and no column that says why

    int longest() const {
        qsizetype n = 0;
        for (const Group& g : groups)
            n = std::max(n, g.points.size());
        return static_cast<int>(n);
    }
};

/// `rows` of the table as lines of `value_col` over `time_col`. The rows are split when a date has more
/// than one figure, or when a column that names what is measured (country, symbol, indicator…) changes.
inline Grouping group_rows(const ds::DataTable& t, const QVector<int>& rows, int time_col, int value_col) {
    static const QRegularExpression kSubject(
        QStringLiteral("country|econom(?:y|ies)|iso_?[a23]|^geo|region|^area|entity|symbol|ticker|currency|indicator|"
                       "^series|partner|reporter|commodity|contract"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kUnit(QStringLiteral("^unit(?:s|_measure|_of_measure)?$"),
                                          QRegularExpression::CaseInsensitiveOption);
    Grouping out;

    QVector<int> used;
    QVector<QPointF> points;
    const bool period = names_a_period(t.columns.value(time_col));
    QHash<QString, double> read; // a long table repeats its dates: each is parsed once
    for (const int r : rows) {
        const QJsonValue figure = t.cell(r, value_col);
        if (!figure.isDouble())
            continue;
        const QJsonValue when = t.cell(r, time_col);
        double x = 0.0;
        if (when.isString()) {
            const QString text = when.toString();
            auto it = read.constFind(text);
            if (it == read.constEnd())
                it = read.insert(text, time_ms(when, period));
            x = it.value();
        } else {
            x = time_ms(when, period);
        }
        if (!std::isfinite(x))
            continue;
        used.append(r);
        points.append(QPointF(x, figure.toDouble()));
    }
    const qsizetype n = used.size();
    if (n == 0)
        return out;

    using Ids = QVector<int>; // per observation: a number standing for the text of a cell, or of several
    // The same figure given twice for a date is no contradiction.
    auto one_figure_per_date = [&points, n](const Ids& ids) {
        QHash<QPair<int, double>, double> seen;
        seen.reserve(n);
        for (qsizetype i = 0; i < n; ++i) {
            const QPair<int, double> key(ids.at(i), points.at(i).x());
            const auto it = seen.constFind(key);
            if (it == seen.constEnd())
                seen.insert(key, points.at(i).y());
            else if (it.value() != points.at(i).y())
                return false;
        }
        return true;
    };

    // The columns that could tell series apart: text, and codes written as numbers.
    struct Key {
        int column = -1;
        Ids ids;
        int distinct = 0;
        bool subject = false;
    };
    QVector<Key> keys;
    const QVector<int> sample = sample_rows(t.row_count());
    for (int c = 0; c < t.column_count(); ++c) {
        const QString& name = t.columns.at(c);
        if (c == time_col || c == value_col || t.types.value(c) == ds::ColumnType::Date ||
            t.types.value(c) == ds::ColumnType::DateTime)
            continue;
        const bool code = econ_table::is_id_like(name);
        if (!mostly(t, sample, c,
                    [code](const QJsonValue& v) { return v.isString() || v.isBool() || (code && v.isDouble()); }))
            continue;
        Key k;
        k.column = c;
        k.subject = kSubject.match(name).hasMatch();
        k.ids.reserve(n);
        QHash<QString, int> texts;
        for (const int r : std::as_const(used)) {
            const QString text = ds::cell_text(t.cell(r, c));
            auto it = texts.constFind(text);
            if (it == texts.constEnd())
                it = texts.insert(text, static_cast<int>(texts.size()));
            k.ids.append(it.value());
        }
        k.distinct = static_cast<int>(texts.size());
        if (k.distinct > 1)
            keys.append(k);
    }

    auto combined = [&keys, n](const QVector<int>& chosen) {
        Ids ids(n, 0);
        for (const int k : chosen) {
            QHash<QPair<int, int>, int> next;
            for (qsizetype i = 0; i < n; ++i) {
                const QPair<int, int> key(ids.at(i), keys.at(k).ids.at(i));
                auto it = next.constFind(key);
                if (it == next.constEnd())
                    it = next.insert(key, static_cast<int>(next.size()));
                ids[i] = it.value();
            }
        }
        return ids;
    };
    auto fits = [&](const Ids& ids) {
        for (const Key& k : std::as_const(keys)) {
            if (!k.subject)
                continue;
            QHash<int, int> subject_of;
            for (qsizetype i = 0; i < n; ++i) {
                const auto it = subject_of.constFind(ids.at(i));
                if (it == subject_of.constEnd())
                    subject_of.insert(ids.at(i), k.ids.at(i));
                else if (it.value() != k.ids.at(i))
                    return false; // one line would cover two countries, symbols, …
            }
        }
        return one_figure_per_date(ids);
    };

    QVector<int> chosen;
    Ids ids(n, 0);
    if (!fits(ids)) {
        // One column if one is enough: the one with the fewest different texts (an id tells every row
        // apart), and of two that split alike the one written in words ("country" before "iso3").
        auto better = [&](int a, int b) {
            const Key& ka = keys.at(a);
            const Key& kb = keys.at(b);
            if (ka.distinct != kb.distinct)
                return ka.distinct < kb.distinct;
            const auto length = [&](const Key& k) { return ds::cell_text(t.cell(used.first(), k.column)).size(); };
            return length(ka) > length(kb);
        };
        for (int k = 0; k < keys.size(); ++k)
            if ((chosen.isEmpty() || better(k, chosen.first())) && fits(keys.at(k).ids))
                chosen = {k};
        if (chosen.isEmpty()) {
            // Else all of them, less those that are not needed.
            for (int k = 0; k < keys.size(); ++k)
                chosen.append(k);
            if (!fits(combined(chosen))) {
                out.ambiguous = true;
                return out;
            }
            for (int at = static_cast<int>(chosen.size()) - 1; at >= 0 && chosen.size() > 1; --at) {
                QVector<int> fewer = chosen;
                fewer.remove(at);
                if (fits(combined(fewer)))
                    chosen = fewer;
            }
        }
        ids = combined(chosen);
    }

    int unit_col = -1;
    for (int c = 0; c < t.column_count() && unit_col < 0; ++c)
        if (kUnit.match(t.columns.at(c)).hasMatch())
            unit_col = c;
    for (const int k : std::as_const(chosen))
        out.keys << t.columns.at(keys.at(k).column);
    QHash<int, int> group_of;
    for (qsizetype i = 0; i < n; ++i) {
        auto it = group_of.constFind(ids.at(i));
        if (it == group_of.constEnd()) {
            it = group_of.insert(ids.at(i), static_cast<int>(out.groups.size()));
            Group g;
            QStringList words;
            for (const int k : std::as_const(chosen)) {
                const QString word = ds::cell_text(t.cell(used.at(i), keys.at(k).column)).trimmed();
                if (!word.isEmpty())
                    words << word;
            }
            g.name = words.join(QStringLiteral(" · "));
            if (unit_col >= 0)
                g.unit = ds::cell_text(t.cell(used.at(i), unit_col)).trimmed();
            out.groups.append(g);
        }
        Group& g = out.groups[it.value()];
        g.rows.append(used.at(i));
        g.points.append(points.at(i));
    }
    return out;
}

} // namespace fincept::screens::datasources::table_chart

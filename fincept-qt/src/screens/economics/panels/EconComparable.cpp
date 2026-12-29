// src/screens/economics/panels/EconComparable.cpp
#include "screens/economics/panels/EconComparable.h"

#include "services/economics/CountryGroups.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonValue>

#include <algorithm>
#include <climits>
#include <utility>

namespace fincept::screens::econ_table {

namespace {

namespace an = services::analytics;
namespace groups = services::country_groups;

/// The series of a result while its rows are read: in the order they first appear.
struct EcmpLists {
    QStringList ids;
    QVector<QVector<QPointF>> points;
    QHash<QString, int> at;

    int index_of(const QString& id) {
        const auto it = at.constFind(id);
        if (it != at.constEnd())
            return *it;
        const int i = static_cast<int>(ids.size());
        at.insert(id, i);
        ids.append(id);
        points.append(QVector<QPointF>());
        return i;
    }
};

/// The column that names the place of a row; empty = none.
QString ecmp_place_column(const QStringList& columns) {
    // A name before a code ("country_name" and "country"): people read it.
    for (const char* key : {"country_name", "country", "economy", "reporter", "partner", "area", "region", "geo",
                            "location", "entity", "state"}) {
        const QString k = QLatin1String(key);
        if (columns.contains(k))
            return k;
    }
    return {};
}

/// "2024", "2027 (proj.)" -> the period; a column of anything else has none.
QDate ecmp_period_of_column(const QString& column) {
    const qsizetype note = column.indexOf(QLatin1String(" ("));
    return parse_period(note > 0 ? column.left(note) : column).date;
}

/// {country, "2024", "2025", ...}: a column per period, at least three of them.
bool ecmp_read_period_columns(const Analysis& a, const QString& place, EcmpLists* out) {
    QVector<QPair<QString, double>> periods;
    for (const QString& column : a.columns) {
        const QDate d = column == place ? QDate() : ecmp_period_of_column(column);
        if (d.isValid())
            periods.append({column, an::series_ms(d)});
    }
    if (periods.size() < 3)
        return false;
    for (const QJsonValue& row : a.rows) {
        const QJsonObject o = row.toObject();
        const QString id = cell_text(o.value(place)).trimmed();
        if (id.isEmpty())
            continue;
        const int i = out->index_of(id);
        if (!out->points.at(i).isEmpty())
            return false; // a second row for a country: another indicator
        for (const auto& period : std::as_const(periods)) {
            double v = 0;
            if (to_number(o.value(period.first), &v))
                out->points[i].append({period.second, v});
        }
    }
    return true;
}

/// {country, year, value}: a row per country and period.
bool ecmp_read_rows(const Analysis& a, const QString& place, EcmpLists* out) {
    QString date;
    for (const QString& column : a.columns) {
        if (is_date_key(column)) {
            date = column;
            break;
        }
    }
    QString value = a.columns.contains(a.meta.value_column) ? a.meta.value_column : QString();
    for (const QString& key : value_keys()) {
        if (value.isEmpty() && a.columns.contains(key))
            value = key;
    }
    if (date.isEmpty() || value.isEmpty())
        return false;
    QHash<QString, double> ms; // thousands of rows, a few dozen periods
    QVector<QHash<double, bool>> seen;
    for (const QJsonValue& row : a.rows) {
        const QJsonObject o = row.toObject();
        const QString id = cell_text(o.value(place)).trimmed();
        double v = 0;
        if (id.isEmpty() || !to_number(o.value(value), &v))
            continue;
        const QString text = period_text(o.value(date));
        auto known = ms.constFind(text);
        if (known == ms.constEnd()) {
            const QDate d = parse_period(text).date;
            known = ms.insert(text, d.isValid() ? an::series_ms(d) : an::kNoStat);
        }
        const double x = *known;
        if (x != x)
            continue;
        const int i = out->index_of(id);
        if (seen.size() <= i)
            seen.resize(i + 1);
        if (seen.at(i).contains(x))
            return false; // two figures for one country and period
        seen[i].insert(x, true);
        out->points[i].append({x, v});
    }
    return true;
}

bool ecmp_read_history(const QJsonObject& history, EcmpLists* out) {
    const int from = history.value(QStringLiteral("from")).toInt();
    const QJsonObject values = history.value(QStringLiteral("values")).toObject();
    if (from <= 0 || values.isEmpty())
        return false;
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        const QJsonArray list = it.value().toArray();
        const int i = out->index_of(it.key());
        for (qsizetype k = 0; k < list.size(); ++k) {
            if (list.at(k).isDouble())
                out->points[i].append({an::series_ms(QDate(from + static_cast<int>(k), 1, 1)), list.at(k).toDouble()});
        }
    }
    return true;
}

/// The whole among the columns of a table: "Total", "All items", "All-items HICP".
bool ecmp_is_whole(const QString& column) {
    return groups::is_world(column) || column.startsWith(QLatin1String("total "), Qt::CaseInsensitive) ||
           column.startsWith(QLatin1String("all items"), Qt::CaseInsensitive) ||
           column.startsWith(QLatin1String("all-items"), Qt::CaseInsensitive);
}

} // namespace

Comparable comparable(const QJsonObject& table, const Analysis& a, const CountryOfCode& country_of_code) {
    Comparable out;
    if (a.meta.mixed_units)
        return out;
    const QString place = ecmp_place_column(a.columns);
    EcmpLists lists;
    if (!place.isEmpty()) {
        out.countries = ecmp_read_history(table.value(QStringLiteral("history")).toObject(), &lists);
        if (!out.countries) {
            lists = {};
            out.countries = ecmp_read_period_columns(a, place, &lists);
        }
        if (!out.countries) {
            lists = {};
            out.countries = ecmp_read_rows(a, place, &lists);
        }
    }
    if (!out.countries) {
        lists = {};
        for (const Line& line : a.lines) {
            const int i = lists.index_of(line.name);
            lists.points[i] = line.points;
        }
    }

    // Where the source writes codes, whatever is no country's code is a group of them, known or not.
    qsizetype codes = 0;
    for (const QString& id : std::as_const(lists.ids))
        codes += out.countries && !country_of_code(id).isEmpty() ? 1 : 0;
    const bool coded = codes * 5 >= lists.ids.size() * 3 && codes >= 3;
    int members = 0;
    for (int i = 0; i < lists.ids.size(); ++i) {
        const QString& id = lists.ids.at(i);
        if (lists.points.at(i).isEmpty())
            continue;
        an::PeerSeries s;
        s.name = id;
        s.points = lists.points.at(i);
        if (!out.countries) {
            s.group = ecmp_is_whole(id);
        } else if (coded) {
            const QString country = country_of_code(id);
            const QString group = groups::imf_group_name(id);
            s.group = country.isEmpty();
            s.name = !country.isEmpty() ? country : !group.isEmpty() ? group : id;
        } else {
            s.group = groups::is_country_group(id);
        }
        members += s.group ? 0 : 1;
        out.series.append(s);
        out.ids.append(id);
    }
    if (members < 3) {
        out.series.clear();
        out.ids.clear();
        return out;
    }

    const QString units = a.meta.units.trimmed();
    const bool bp = text_says_bp(units);
    const bool percent =
        a.meta.percent == 1 || (a.meta.percent == -1 && !bp && text_says_percent(units.isEmpty() ? a.title : units));
    out.unit = units;
    out.kind = percent               ? an::SeriesKind::Percent
               : bp                  ? an::SeriesKind::BasisPoints
               : a.meta.percent == 2 ? an::SeriesKind::Points
                                     : an::SeriesKind::Level;
    if (a.meta.stats_cutoff.isValid())
        out.projected_from = an::series_ms(a.meta.stats_cutoff.addDays(1));
    return out;
}

QJsonObject yearly_history(const QJsonObject& by_country) {
    int first = INT_MAX;
    int last = 0;
    for (const QJsonValue& country : by_country) {
        const QJsonObject years = country.toObject();
        for (auto it = years.constBegin(); it != years.constEnd(); ++it) {
            const int y = it.key().toInt();
            if (y < 1000 || !it.value().isDouble())
                continue;
            first = std::min(first, y);
            last = std::max(last, y);
        }
    }
    if (last == 0)
        return {};
    QJsonObject values;
    for (auto c = by_country.constBegin(); c != by_country.constEnd(); ++c) {
        const QJsonObject years = c.value().toObject();
        QJsonArray list;
        for (int y = first; y <= last; ++y) {
            const QJsonValue v = years.value(QString::number(y));
            list.append(v.isDouble() ? v : QJsonValue());
        }
        values.insert(c.key(), list);
    }
    return QJsonObject{{QStringLiteral("from"), first}, {QStringLiteral("values"), values}};
}

} // namespace fincept::screens::econ_table

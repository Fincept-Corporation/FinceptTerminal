#pragma once
// ResultTables.h — the JSON answer of an analysis as named figures and tables, for a CSV file or a
// report. Every number keeps its full precision; nothing of the answer is left out.
//
//   {"sharpe": 1.2, "risk": {"var": -0.02}}          figures "sharpe", "risk.var"
//   {"curve": [{"date": …, "value": …}, …]}          table "curve", a column per key
//   {"holdout": {"dates": […], "actual": […]}}       table "holdout": lists of one length side by side
//   {"models": {"ridge": {"mse": …}, "svr": {…}}}    table "models", a row per name
//   {"corr": [[…], […]]}                             table "corr", columns 1, 2, …
//
// Header-only (Qt Core); covered by tests/tst_result_tables.cpp.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::services::quant {

struct ResultTable {
    QString name;
    QStringList columns;
    QVector<QStringList> rows;
};

struct ResultTables {
    QVector<QPair<QString, QString>> figures;
    QVector<ResultTable> tables;
};

namespace result_tables_detail {

inline QString cell(const QJsonValue& v) {
    if (v.isDouble())
        return std::isfinite(v.toDouble()) ? QString::number(v.toDouble(), 'g', 15) : QString();
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isString())
        return v.toString();
    if (v.isObject())
        return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    if (v.isArray())
        return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    return {};
}

inline QString join(const QString& path, const QString& key) {
    return path.isEmpty() ? key : path + QLatin1Char('.') + key;
}

/// JSON objects come sorted by name: what identifies a row goes to the front.
inline void identify_first(QStringList& columns) {
    static const QStringList kFirst{QStringLiteral("date"),      QStringLiteral("dates"),    QStringLiteral("time"),
                                    QStringLiteral("timestamp"), QStringLiteral("step"),     QStringLiteral("index"),
                                    QStringLiteral("period"),    QStringLiteral("name"),     QStringLiteral("id"),
                                    QStringLiteral("symbol"),    QStringLiteral("model_id"), QStringLiteral("asset")};
    const auto rank = [](const QString& c) {
        const qsizetype i = kFirst.indexOf(c.toLower());
        return i < 0 ? kFirst.size() : i;
    };
    std::stable_sort(columns.begin(), columns.end(),
                     [&rank](const QString& a, const QString& b) { return rank(a) < rank(b); });
}

/// A record with nested objects as one flat row: {"metrics": {"mse": 1}} → "metrics.mse".
inline void flatten(const QJsonObject& o, const QString& path, QVector<QPair<QString, QString>>& out) {
    for (auto it = o.begin(); it != o.end(); ++it) {
        if (it.value().isObject() && !it.value().toObject().isEmpty())
            flatten(it.value().toObject(), join(path, it.key()), out);
        else
            out.append({join(path, it.key()), cell(it.value())});
    }
}

/// `names` (may be empty): a first column with the name of each record.
inline ResultTable record_table(const QString& name, const QStringList& names, const QVector<QJsonObject>& records) {
    ResultTable t;
    t.name = name;
    QVector<QVector<QPair<QString, QString>>> flat;
    for (const QJsonObject& r : records) {
        flat.append(QVector<QPair<QString, QString>>());
        flatten(r, {}, flat.last());
        for (const auto& [key, value] : std::as_const(flat.last()))
            if (!t.columns.contains(key))
                t.columns << key;
    }
    identify_first(t.columns);
    for (qsizetype i = 0; i < flat.size(); ++i) {
        QStringList row;
        row.fill(QString(), t.columns.size());
        for (const auto& [key, value] : std::as_const(flat[i]))
            row[t.columns.indexOf(key)] = value;
        if (!names.isEmpty())
            row.prepend(names[i]);
        t.rows << row;
    }
    if (!names.isEmpty())
        t.columns.prepend(QStringLiteral("name"));
    return t;
}

inline bool all_of(const QJsonArray& a, QJsonValue::Type type) {
    return std::all_of(a.begin(), a.end(), [type](const QJsonValue& v) { return v.type() == type; });
}

inline bool is_plain(const QJsonArray& a) {
    return std::none_of(a.begin(), a.end(), [](const QJsonValue& v) { return v.isObject() || v.isArray(); });
}

/// Several objects that share a key are records under a name ({"ridge": {"mse": …}, "svr": {"mse": …}}).
inline bool are_records(const QJsonObject& o) {
    if (o.size() < 2)
        return false;
    QStringList common;
    bool first = true;
    for (auto it = o.begin(); it != o.end(); ++it) {
        if (!it.value().isObject())
            return false;
        const QStringList keys = it.value().toObject().keys();
        if (first)
            common = keys;
        else
            common.removeIf([&keys](const QString& k) { return !keys.contains(k); });
        first = false;
    }
    return !common.isEmpty();
}

inline void add_array(const QString& name, const QJsonArray& a, ResultTables& out) {
    if (all_of(a, QJsonValue::Object)) {
        QVector<QJsonObject> records;
        for (const auto& v : a)
            records << v.toObject();
        out.tables << record_table(name, {}, records);
        return;
    }
    ResultTable t;
    t.name = name;
    if (all_of(a, QJsonValue::Array)) {
        qsizetype width = 0;
        for (const auto& v : a)
            width = std::max(width, v.toArray().size());
        for (qsizetype c = 1; c <= width; ++c)
            t.columns << QString::number(c);
        for (const auto& v : a) {
            QStringList row;
            const QJsonArray line = v.toArray();
            for (qsizetype c = 0; c < width; ++c)
                row << cell(line.at(c));
            t.rows << row;
        }
    } else {
        t.columns << name.section(QLatin1Char('.'), -1);
        for (const auto& v : a)
            t.rows << QStringList{cell(v)};
    }
    out.tables << t;
}

inline void walk(const QJsonObject& o, const QString& path, ResultTables& out) {
    QVector<QPair<QString, QJsonArray>> lists; // plain ones of this object
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QString name = join(path, it.key());
        const QJsonValue v = it.value();
        if (v.isObject()) {
            const QJsonObject child = v.toObject();
            if (!are_records(child)) {
                walk(child, name, out);
                continue;
            }
            QVector<QJsonObject> records;
            for (auto r = child.begin(); r != child.end(); ++r)
                records << r.value().toObject();
            out.tables << record_table(name, child.keys(), records);
        } else if (v.isArray()) {
            const QJsonArray a = v.toArray();
            if (a.isEmpty())
                continue;
            if (is_plain(a))
                lists.append({it.key(), a});
            else
                add_array(name, a, out);
        } else {
            out.figures.append({name, cell(v)});
        }
    }
    // Lists of one length belong together: dates and values, actual and predicted.
    while (!lists.isEmpty()) {
        const qsizetype length = lists.first().second.size();
        QVector<QPair<QString, QJsonArray>> together, rest;
        for (const auto& l : std::as_const(lists))
            (l.second.size() == length ? together : rest) << l;
        lists = rest;
        if (together.size() == 1) {
            add_array(join(path, together.first().first), together.first().second, out);
            continue;
        }
        ResultTable t;
        t.name = path.isEmpty() ? QStringLiteral("series") : path;
        for (const auto& l : std::as_const(together))
            t.columns << l.first;
        identify_first(t.columns);
        for (qsizetype r = 0; r < length; ++r) {
            QStringList row;
            for (const QString& c : std::as_const(t.columns))
                for (const auto& l : std::as_const(together))
                    if (l.first == c)
                        row << cell(l.second.at(r));
            t.rows << row;
        }
        out.tables << t;
    }
}

} // namespace result_tables_detail

inline ResultTables result_tables(const QJsonValue& result) {
    ResultTables out;
    if (result.isObject()) {
        QJsonObject o = result.toObject();
        o.remove(QStringLiteral("success"));
        result_tables_detail::walk(o, {}, out);
    } else if (result.isArray() && !result.toArray().isEmpty()) {
        result_tables_detail::add_array(QStringLiteral("result"), result.toArray(), out);
    } else if (!result.isNull() && !result.isUndefined()) {
        out.figures.append({QStringLiteral("result"), result_tables_detail::cell(result)});
    }
    return out;
}

/// All of it as the rows of one CSV file: `about` (what was computed, on which data), the figures, then
/// every table under its name, each part after an empty line.
inline QVector<QStringList> result_sheet(const QVector<QPair<QString, QString>>& about, const ResultTables& r) {
    QVector<QStringList> rows;
    for (const auto& [name, value] : about)
        rows << QStringList{name, value};
    if (!r.figures.isEmpty()) {
        rows << QStringList() << QStringList{QStringLiteral("figure"), QStringLiteral("value")};
        for (const auto& [name, value] : r.figures)
            rows << QStringList{name, value};
    }
    for (const ResultTable& t : r.tables) {
        rows << QStringList() << QStringList{t.name} << t.columns;
        rows += t.rows;
    }
    return rows;
}

} // namespace fincept::services::quant

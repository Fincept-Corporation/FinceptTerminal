// src/screens/economics/panels/CentralBankAnswer.h
// What a central bank connector's answer holds, as the Global Central Banks panel shows it: the rows,
// plain names instead of series codes, the unit of the figures and the parts that failed.
//
// Every script and command has its own shape; this is the one place that knows them. QtCore only and free
// of widgets, so the panel runs it on a worker and tst_central_bank_answer tests it without a window.
#pragma once

#include "screens/economics/panels/EconTableAnalysis.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <utility>

namespace fincept::screens::central_banks {

/// What the panel knows about the command it ran.
struct Wanted {
    QString value_column;                ///< code of the series the title promises; empty: the only one
    bool all_lines = false;              ///< draw every series in that one's unit (a corridor, a curve)
    QHash<QString, QString> field_names; ///< words for plain fields ("mid"), where the answer has none
};

struct Answer {
    QJsonArray rows;
    QStringList missing;       ///< parts that failed, in words
    QString value_column;      ///< as shown, i.e. renamed; empty: none stands out
    QStringList chart_columns; ///< as shown; at least two or empty
    QString units;
    QString frequency;
    QString note;
};

// ── Rows ────────────────────────────────────────────────────────────────────
// A series is an array of rows with a "date". Snapshots are objects: keyed by currency (tcmb "today" is
// {"USD": {..}, "EUR": {..}}), by part ("overview" is {"pribor": {"success": .., "data": {..}}, ..}), or
// one wrapper key around either (cnb "czeonia" is {"czeoniaDaily": {..}}).

/// The records one member of a snapshot describes. A date on the wrapper goes to a record without one.
inline QList<QJsonObject> records_of(QJsonValue v) {
    QString date;
    for (int depth = 0; depth < 6; ++depth) {
        if (v.isArray()) {
            QList<QJsonObject> out;
            const QJsonArray a = v.toArray();
            for (const auto& x : a)
                if (x.isObject())
                    out.append(x.toObject());
            return out;
        }
        QJsonObject m = v.toObject();
        if (const QString d = m.value("date").toString(); !d.isEmpty())
            date = d;
        const QJsonValue latest = m.value("latest");
        const QJsonValue data = m.value("data");
        if (latest.isObject()) {
            v = latest;
        } else if (data.isObject() || data.isArray()) {
            v = data;
        } else if (m.size() == 1 && (m.begin().value().isObject() || m.begin().value().isArray())) {
            v = QJsonValue(m.begin().value());
        } else {
            for (const char* field : {"success", "count", "error"})
                m.remove(QLatin1String(field));
            if (m.isEmpty())
                return {};
            if (!date.isEmpty())
                m.insert("date", date);
            return {m};
        }
    }
    return {};
}

/// The day a record is for, whatever its field is called.
inline QString record_date(const QJsonObject& record) {
    for (const char* key : {"date", "validFor", "tradeDate", "effective_date", "last_update"})
        if (const QString d = record.value(QLatin1String(key)).toString(); !d.isEmpty())
            return d.left(10);
    return {};
}

/// The words of a record that say what its numbers are about ("EUR_TO_CZK THREE_MONTH", "USD").
inline QString record_label(const QJsonObject& record) {
    QStringList words;
    for (auto it = record.constBegin(); it != record.constEnd(); ++it) {
        const QString text = it.value().toString().trimmed();
        if (!text.isEmpty() && !econ_table::parse_period(text).date.isValid())
            words << text;
    }
    return words.join(QLatin1Char(' '));
}

/// A snapshot of several members as rows. One per currency; else one per figure (series / field /
/// value), as one header over records of different shapes is a table of blanks.
inline QJsonArray rows_from_members(const QJsonObject& members) {
    static const QRegularExpression kCurrency(QStringLiteral("^[A-Z]{3}$"));
    QList<QPair<QString, QList<QJsonObject>>> parts;
    bool by_currency = true;
    for (auto it = members.constBegin(); it != members.constEnd(); ++it) {
        parts.append({it.key(), records_of(it.value())});
        by_currency = by_currency && kCurrency.match(it.key()).hasMatch() && parts.last().second.size() == 1;
    }

    QJsonArray rows;
    for (const auto& [name, records] : std::as_const(parts)) {
        for (const QJsonObject& record : records) {
            if (by_currency) {
                QJsonObject row = record;
                row.insert("currency", name);
                rows.append(row);
                continue;
            }
            QJsonObject row{{"series", name}};
            if (const QString date = record_date(record); !date.isEmpty())
                row.insert("date", date);
            QString label = records.size() > 1 ? record_label(record) : QString();
            if (!label.isEmpty())
                label += QLatin1Char(' ');
            for (auto f = record.constBegin(); f != record.constEnd(); ++f) {
                if (f.value().isDouble() && f.key() != QLatin1String("year")) { // the year is in the date
                    row.insert("field", label + f.key());
                    row.insert("value", f.value());
                    rows.append(row);
                } else if (f.value().isObject()) {
                    // One nested level: bnm kijang_emas {"one_oz": {"buying": .., "selling": ..}}.
                    const QJsonObject sub = f.value().toObject();
                    for (auto s = sub.constBegin(); s != sub.constEnd(); ++s) {
                        if (!s.value().isDouble())
                            continue;
                        row.insert("field", label + f.key() + QLatin1Char('.') + s.key());
                        row.insert("value", s.value());
                        rows.append(row);
                    }
                }
            }
        }
    }
    return rows;
}

/// The rows of an answer's "data", whatever its shape.
inline QJsonArray rows_of(const QJsonValue& payload) {
    if (payload.isArray())
        return payload.toArray();
    const QJsonObject obj = payload.toObject();
    int nested = 0;
    QJsonArray list;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        nested += (it.value().isObject() || it.value().isArray()) ? 1 : 0;
        if (list.isEmpty())
            list = it.value().toArray();
    }
    if (obj.isEmpty())
        return {};
    if (nested < obj.size()) // fields next to a list: the list holds the rows
        return list.isEmpty() ? QJsonArray{obj} : list;
    if (obj.size() > 1)
        return rows_from_members(obj);
    QJsonArray rows;
    const QList<QJsonObject> records = records_of(obj);
    for (const QJsonObject& record : records)
        rows.append(record);
    return rows;
}

/// The parts of the answer that failed: its own "errors" list and the members of a snapshot that say so.
inline QStringList failed_parts(const QJsonObject& data) {
    QStringList out;
    const QJsonArray errors = data.value("errors").toArray();
    for (const auto& e : errors)
        if (const QString text = e.toString().trimmed(); !text.isEmpty())
            out << text;
    const QJsonObject members = data.value("data").toObject();
    for (auto it = members.constBegin(); it != members.constEnd(); ++it) {
        const QJsonObject m = it.value().toObject();
        if (m.contains("success") && !m.value("success").toBool())
            out << QStringLiteral("%1: %2").arg(it.key(), m.value("error").toString());
    }
    return out;
}

// ── Words and units ─────────────────────────────────────────────────────────

/// "unit" or "frequency" of one series, whichever way its script passes it on.
inline QString series_fact(const QJsonObject& data, const QString& code, const QString& fact) {
    const QString own = data.value("series_metadata").toObject().value(code).toObject().value(fact).toString();
    if (!own.isEmpty())
        return own;
    const QJsonObject detail = data.value("detail").toObject().value(code).toObject(); // Bank of Canada
    return detail.value("metadata").toObject().value(fact).toString();
}

/// What the bank calls a column; empty when the answer does not say.
inline QString column_name(const QJsonObject& data, const QString& code) {
    QString name = data.value("series_names").toObject().value(code).toString();
    const QJsonObject meta = data.value("series_metadata").toObject().value(code).toObject();
    if (name.isEmpty())
        name = meta.value("title").toString();
    if (name.isEmpty())
        name = meta.value("name").toString();
    if (name.isEmpty())
        name = data.value("detail").toObject().value(code).toObject().value("label").toString();
    return name.simplified();
}

/// "USD per 1 EUR" at the start of "USD per 1 EUR, middle rate"; empty when the text starts otherwise.
inline QString quotation(const QString& text) {
    static const QRegularExpression kQuotation(QStringLiteral("^[A-Z]{3} per [^,;(]+"));
    return kQuotation.match(text).captured(0).trimmed();
}

/// Unit of one column: its own, the quotation in its name or in the note, else the answer's.
inline QString column_unit(const QJsonObject& data, const QString& code) {
    QString unit = series_fact(data, code, QStringLiteral("unit"));
    if (unit.isEmpty())
        unit = quotation(column_name(data, code));
    if (unit.isEmpty())
        unit = quotation(data.value("note").toString());
    return unit.isEmpty() ? data.value("unit").toString() : unit;
}

inline QString column_frequency(const QJsonObject& data, const QString& code) {
    QString text = series_fact(data, code, QStringLiteral("frequency"));
    if (text.isEmpty())
        text = data.value("frequency").toString();
    if (text.isEmpty() || text.contains(QLatin1Char('/')))
        return {}; // "daily/monthly" describes a table with both: the dates of the column decide
    return text.at(0).toUpper() + text.mid(1);
}

/// The note without a leading quotation, which the units already give.
inline QString note_rest(const QString& note) {
    static const QRegularExpression kSeparator(QStringLiteral("^[\\s,;]+"));
    const QString said = quotation(note);
    QString rest = note.mid(said.size());
    rest.remove(kSeparator);
    if (!said.isEmpty() && rest.startsWith(QLatin1Char('(')) && rest.indexOf(QLatin1Char(')')) == rest.size() - 1)
        rest = rest.mid(1, rest.size() - 2);
    return rest.trimmed();
}

// ── The answer ──────────────────────────────────────────────────────────────

inline Answer shape(const QJsonObject& data, const Wanted& wanted) {
    Answer out;
    out.missing = failed_parts(data);

    // Rows with a figure. Those of a snapshot that have no date get the answer's.
    const QString as_of = data.value("date").toString();
    QList<QJsonObject> rows;
    QStringList columns;       // columns with a figure
    QSet<QString> with_wanted; // those with a figure on a day the wanted one has, too
    QStringList keys;          // every column but the date
    const QJsonArray raw = rows_of(data.value("data"));
    for (const auto& rv : raw) {
        QJsonObject row = rv.toObject();
        const bool has_wanted = row.value(wanted.value_column).isDouble();
        QStringList figures;
        for (auto it = row.constBegin(); it != row.constEnd(); ++it) {
            if (it.key() == QLatin1String("date"))
                continue;
            if (!keys.contains(it.key()))
                keys << it.key();
            if (it.value().isDouble())
                figures << it.key();
        }
        if (figures.isEmpty())
            continue;
        for (const QString& c : std::as_const(figures)) {
            if (!columns.contains(c))
                columns << c;
            if (has_wanted)
                with_wanted.insert(c);
        }
        if (!as_of.isEmpty() && record_date(row).isEmpty())
            row.insert("date", as_of);
        rows.append(row);
    }

    // Plain names. Two series of one name keep their codes behind it, or one would overwrite the other.
    QHash<QString, QString> names;
    QHash<QString, int> uses;
    for (const QString& k : std::as_const(keys)) {
        const QString name = column_name(data, k);
        names.insert(k, name.isEmpty() ? wanted.field_names.value(k, k) : name);
        ++uses[names.value(k)];
    }
    for (const QString& k : std::as_const(keys))
        if (uses.value(names.value(k)) > 1 && names.value(k) != k)
            names[k] = QStringLiteral("%1 [%2]").arg(names.value(k), k);
    for (const QJsonObject& row : std::as_const(rows)) {
        QJsonObject named;
        for (auto it = row.constBegin(); it != row.constEnd(); ++it)
            named.insert(names.value(it.key(), it.key()), it.value());
        out.rows.append(named);
    }

    const QString value = columns.contains(wanted.value_column) ? wanted.value_column
                          : columns.size() == 1                 ? columns.first()
                                                                : QString();
    out.units = column_unit(data, value);
    out.frequency = column_frequency(data, value);
    out.note = note_rest(data.value("note").toString());
    if (value.isEmpty())
        return out;
    out.value_column = names.value(value);
    if (!wanted.all_lines)
        return out;
    // In the bank's own order when the answer has one (a curve by maturity).
    QStringList order{value};
    const QJsonArray listed = data.value("series").toArray();
    for (const auto& c : listed)
        order << c.toString();
    columns.sort();
    order += columns;
    order.removeDuplicates();
    for (const QString& c : std::as_const(order))
        if (with_wanted.contains(c) && column_unit(data, c) == out.units)
            out.chart_columns << names.value(c);
    if (out.chart_columns.size() < 2)
        out.chart_columns.clear();
    return out;
}

} // namespace fincept::screens::central_banks

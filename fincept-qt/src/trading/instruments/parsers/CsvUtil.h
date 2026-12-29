#pragma once
// CsvUtil — minimal CSV helpers for instrument-master parsing. Header-only.
//
// Several broker masters double-quote fields and embed commas inside names
// (Paytm fully-quoted, 5paisa FullName, etc.), so a plain split(',') corrupts
// rows. split_csv_line handles RFC-4180-style quoting. header_index builds a
// case-insensitive column-name → index map so parsers read by name rather than
// fragile positional offsets.

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <utility>

namespace fincept::trading::csv {

/// Split one CSV line, honouring double-quoted fields ("" = literal quote).
inline QStringList split_csv_line(QStringView line) {
    QStringList out;
    QString field;
    bool in_quotes = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line[i];
        if (in_quotes) {
            if (ch == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { // escaped quote
                    field += '"';
                    ++i;
                } else {
                    in_quotes = false;
                }
            } else {
                field += ch;
            }
        } else if (ch == '"') {
            in_quotes = true;
        } else if (ch == ',') {
            out.append(field);
            field.clear();
        } else {
            field += ch;
        }
    }
    out.append(field);
    return out;
}

/// Build a case-insensitive {column name (trimmed, upper) → index} map from a
/// header line.
inline QHash<QString, int> header_index(QStringView header_line) {
    QHash<QString, int> idx;
    const QStringList cols = split_csv_line(header_line);
    for (int i = 0; i < cols.size(); ++i)
        idx.insert(QString(cols[i]).remove(QLatin1Char(';')).trimmed().toUpper(), i); // Kotak: "dStrikePrice;"
    return idx;
}

/// Safe field read by header name. Returns "" if the column or row cell is absent.
inline QString field(const QStringList& row, const QHash<QString, int>& idx, const QString& name) {
    const auto it = idx.constFind(name.toUpper());
    if (it == idx.constEnd() || it.value() >= row.size())
        return {};
    return row[it.value()].trimmed();
}

/// One row, read by column name in any case.
class Row {
  public:
    Row(const QHash<QString, int>& columns, QStringList cells) : columns_(columns), cells_(std::move(cells)) {}

    /// The cell, trimmed. Empty when the list has no such column.
    QString text(const char* column) const { return field(cells_, columns_, QString::fromLatin1(column)); }
    double number(const char* column) const { return text(column).toDouble(); }

  private:
    const QHash<QString, int>& columns_;
    QStringList cells_;
};

/// Call `use` with every row of a document whose first line names the columns.
template <typename Use>
void for_each_row(const QByteArray& document, Use use) {
    QHash<QString, int> columns;
    qsizetype start = 0;
    while (start < document.size()) {
        qsizetype end = document.indexOf('\n', start);
        if (end < 0)
            end = document.size();
        const QString line = QString::fromUtf8(QByteArrayView(document).sliced(start, end - start)).trimmed();
        start = end + 1;
        if (line.isEmpty())
            continue;
        if (columns.isEmpty())
            columns = header_index(line);
        else
            use(Row(columns, split_csv_line(line)));
    }
}

/// The same for several documents in one payload, each after a line "<marker><section>":
/// calls `use(section, row)`.
template <typename Use>
void for_each_section_row(const QByteArray& payload, const QString& marker, Use use) {
    const QByteArray tag = marker.toUtf8();
    qsizetype at = payload.indexOf(tag);
    while (at >= 0) {
        const qsizetype name = at + tag.size();
        const qsizetype content = payload.indexOf('\n', at);
        const qsizetype next = payload.indexOf('\n' + tag, at);
        const qsizetype end = next < 0 ? payload.size() : next;
        if (content < 0)
            return;
        const QString section = QString::fromUtf8(payload.sliced(name, content - name)).trimmed();
        for_each_row(QByteArray::fromRawData(payload.constData() + content, end - content),
                     [&](const Row& row) { use(section, row); });
        at = next < 0 ? -1 : next + 1;
    }
}

} // namespace fincept::trading::csv

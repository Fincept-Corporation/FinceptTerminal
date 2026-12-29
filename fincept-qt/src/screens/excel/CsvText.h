// src/screens/excel/CsvText.h
// A .csv file as text records: read into fields, and written back so that every record
// whose fields did not change keeps its exact text, in the file's own encoding,
// separator and line ends. QtCore only.
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::screens {

struct CsvRecord {
    QVector<QString> fields;
    QString raw;      ///< as it stands in the file
    QString line_end; ///< empty at the end of a file without a final line break
};

struct CsvFile {
    enum class Encoding {
        Utf8,
        Utf8Bom, ///< UTF-8 with the mark Excel writes in front
        Utf16Le,
        Utf16Be,
        System, ///< the 8-bit character set of this Windows
        Windows1252,
    };
    Encoding encoding = Encoding::Utf8;
    QChar separator = QLatin1Char(',');
#ifdef Q_OS_WIN
    QString line_end = QStringLiteral("\r\n");
#else
    QString line_end = QStringLiteral("\n");
#endif
    bool final_line_end = true;
    QVector<CsvRecord> records;
    QString rest; ///< everything after the last record that was read
};

/// Reads up to `max_records` records, and stops earlier once they hold `max_fields` fields.
CsvFile read_csv(const QByteArray& bytes, int max_records,
                 qsizetype max_fields = std::numeric_limits<qsizetype>::max());

/// The file with `rows` in place of its records. `same_columns`: no column was inserted or deleted,
/// so a changed record keeps as many fields as it had.
CsvFile csv_with_rows(const CsvFile& like, const QVector<QVector<QString>>& rows, bool same_columns);

/// Everything the file holds, as text.
QString csv_text(const CsvFile& file);

/// False when the encoding has no way to write one of the characters.
bool encode_csv(CsvFile::Encoding encoding, const QString& text, QByteArray* bytes);

/// A field as grid text. It stays the text it is: a leading '=' does not start a formula, a leading
/// apostrophe is not the grid's own mark for text.
QString csv_field_to_cell(const QString& field);

} // namespace fincept::screens

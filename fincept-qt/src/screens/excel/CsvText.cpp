// src/screens/excel/CsvText.cpp
#include "screens/excel/CsvText.h"

#include <QHash>
#include <QStringConverter>

#include <algorithm>
#include <iterator>

namespace fincept::screens {

namespace {

// 0x80-0x9F of Windows-1252; the five unused places stand for themselves.
constexpr char16_t kWindows1252[32] = {0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                       0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
                                       0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                       0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

QString from_windows1252(const QByteArray& bytes) {
    QString out = QString::fromLatin1(bytes);
    for (QChar& ch : out)
        if (ch.unicode() >= 0x80 && ch.unicode() < 0xA0)
            ch = QChar(kWindows1252[ch.unicode() - 0x80]);
    return out;
}

bool to_windows1252(const QString& text, QByteArray* bytes) {
    bytes->clear();
    bytes->reserve(text.size());
    for (const QChar ch : text) {
        const char16_t u = ch.unicode();
        if (const auto* at = std::find(std::begin(kWindows1252), std::end(kWindows1252), u);
            at != std::end(kWindows1252))
            bytes->append(static_cast<char>(0x80 + (at - std::begin(kWindows1252))));
        else if (u < 0x80 || (u >= 0xA0 && u <= 0xFF))
            bytes->append(static_cast<char>(u));
        else
            return false;
    }
    return true;
}

bool encode_with(QStringConverter::Encoding encoding, const QString& text, QByteArray* bytes) {
    QStringEncoder encoder(encoding, QStringConverter::Flag::Stateless);
    *bytes = encoder.encode(text);
    return !encoder.hasError();
}

QString decode(const QByteArray& bytes, CsvFile::Encoding* encoding) {
    auto unicode = [&](CsvFile::Encoding kind, QStringConverter::Encoding with, qsizetype mark) {
        *encoding = kind;
        return QString(
            QStringDecoder(with, QStringConverter::Flag::Stateless).decode(QByteArrayView(bytes).sliced(mark)));
    };
    if (bytes.startsWith("\xEF\xBB\xBF"))
        return unicode(CsvFile::Encoding::Utf8Bom, QStringConverter::Utf8, 3);
    if (bytes.startsWith("\xFF\xFE"))
        return unicode(CsvFile::Encoding::Utf16Le, QStringConverter::Utf16LE, 2);
    if (bytes.startsWith("\xFE\xFF"))
        return unicode(CsvFile::Encoding::Utf16Be, QStringConverter::Utf16BE, 2);
    if (QByteArrayView(bytes).isValidUtf8())
        return unicode(CsvFile::Encoding::Utf8, QStringConverter::Utf8, 0);
#ifdef Q_OS_WIN
    // Excel's "CSV" is written in the character set of the computer it runs on.
    const QString local = QString::fromLocal8Bit(bytes);
    if (local.toLocal8Bit() == bytes) {
        *encoding = CsvFile::Encoding::System;
        return local;
    }
#endif
    *encoding = CsvFile::Encoding::Windows1252;
    return from_windows1252(bytes);
}

bool ends_line(QChar ch) {
    return ch == QLatin1Char('\n') || ch == QLatin1Char('\r');
}

/// Offset one past the closing quote of the field that opens at `pos`, -1 when it never closes.
qsizetype quoted_end(const QString& text, qsizetype pos) {
    for (qsizetype i = pos + 1; i < text.size(); ++i) {
        if (text[i] != QLatin1Char('"'))
            continue;
        if (i + 1 < text.size() && text[i + 1] == QLatin1Char('"'))
            ++i; // "" is one quote inside the field
        else
            return i + 1;
    }
    return -1;
}

/// One record starting at `pos`; returns the offset of the next one.
qsizetype read_record(const QString& text, qsizetype pos, QChar separator, CsvRecord* record) {
    const qsizetype begin = pos;
    for (;;) {
        QString field;
        // A quote only means something at the start of a field (5" pipe), and only when it is
        // closed again: a stray one must not swallow the rest of the file.
        if (pos < text.size() && text[pos] == QLatin1Char('"')) {
            const qsizetype end = quoted_end(text, pos);
            if (end > 0) {
                field = text.mid(pos + 1, end - pos - 2).replace(QLatin1String("\"\""), QLatin1String("\""));
                pos = end;
            }
        }
        const qsizetype plain = pos;
        while (pos < text.size() && text[pos] != separator && !ends_line(text[pos]))
            ++pos;
        field += QStringView(text).sliced(plain, pos - plain);
        record->fields.append(field);
        if (pos >= text.size() || text[pos] != separator)
            break;
        ++pos;
    }
    record->raw = text.mid(begin, pos - begin);
    const qsizetype line_end = pos;
    if (pos < text.size())
        pos += text[pos] == QLatin1Char('\r') && pos + 1 < text.size() && text[pos + 1] == QLatin1Char('\n') ? 2 : 1;
    record->line_end = text.mid(line_end, pos - line_end);
    return pos;
}

/// Comma, or the semicolon or tab that Excel writes in many countries: whichever splits the first
/// records most.
QChar find_separator(const QString& text) {
    QChar best = QLatin1Char(',');
    qsizetype most = 0;
    for (const QChar candidate : {QLatin1Char(','), QLatin1Char(';'), QLatin1Char('\t')}) {
        qsizetype fields = 0;
        qsizetype pos = 0;
        for (int n = 0; n < 10 && pos < text.size(); ++n) {
            CsvRecord record;
            pos = read_record(text, pos, candidate, &record);
            fields += record.fields.size();
        }
        if (fields > most) {
            most = fields;
            best = candidate;
        }
    }
    return best;
}

qsizetype filled(const QVector<QString>& fields) {
    qsizetype n = fields.size();
    while (n > 0 && fields[n - 1].isEmpty())
        --n;
    return n;
}

/// Two records with the same fields have the same key; empty fields at the end do not count.
QString record_key(const QVector<QString>& fields) {
    QString key;
    for (qsizetype i = 0; i < filled(fields); ++i)
        key += QString::number(fields[i].size()) + QLatin1Char(':') + fields[i];
    return key;
}

} // namespace

CsvFile read_csv(const QByteArray& bytes, int max_records, qsizetype max_fields) {
    CsvFile file;
    const QString text = decode(bytes, &file.encoding);
    file.separator = find_separator(text);
    qsizetype pos = 0;
    qsizetype fields = 0;
    while (pos < text.size() && file.records.size() < max_records && fields < max_fields) {
        CsvRecord record;
        pos = read_record(text, pos, file.separator, &record);
        fields += record.fields.size();
        if (file.records.isEmpty() && !record.line_end.isEmpty())
            file.line_end = record.line_end;
        file.records.append(record);
    }
    file.rest = text.mid(pos);
    file.final_line_end = text.isEmpty() || ends_line(text.back());
    return file;
}

CsvFile csv_with_rows(const CsvFile& like, const QVector<QVector<QString>>& used, bool same_columns) {
    // Blank lines at the end of the file are no content, but not ours to remove either.
    QVector<QVector<QString>> rows = used;
    if (std::all_of(like.records.cbegin() + std::min(rows.size(), like.records.size()), like.records.cend(),
                    [](const CsvRecord& r) { return filled(r.fields) == 0; }))
        rows.resize(std::max(rows.size(), like.records.size()));

    QHash<QString, qsizetype> by_fields;
    for (qsizetype i = like.records.size() - 1; i >= 0; --i)
        by_fields.insert(record_key(like.records[i].fields), i);
    qsizetype widest = 0;
    for (const QVector<QString>& row : rows)
        widest = std::max(widest, filled(row));

    CsvFile file = like;
    file.records.clear();
    file.records.reserve(rows.size());
    for (qsizetype r = 0; r < rows.size(); ++r) {
        const CsvRecord* was = r < like.records.size() ? &like.records[r] : nullptr;
        const QString key = record_key(rows[r]);
        const CsvRecord* same = nullptr;
        if (was && record_key(was->fields) == key)
            same = was;
        else if (const auto moved = by_fields.constFind(key); moved != by_fields.constEnd())
            same = &like.records[*moved];
        CsvRecord record;
        if (same) {
            record = *same;
        } else {
            qsizetype fields = widest;
            if (same_columns && !like.records.isEmpty())
                fields = std::max(filled(rows[r]), (was ? was : &like.records.first())->fields.size());
            record.fields = rows[r].mid(0, fields);
            record.fields.resize(std::max<qsizetype>(fields, 1));
            for (qsizetype c = 0; c < fields; ++c) {
                if (c > 0)
                    record.raw += like.separator;
                QString field = record.fields[c];
                if (field.contains(like.separator) || field.contains(QLatin1Char('"')) ||
                    std::any_of(field.cbegin(), field.cend(), ends_line))
                    field =
                        QLatin1Char('"') + field.replace(QLatin1String("\""), QLatin1String("\"\"")) + QLatin1Char('"');
                record.raw += field;
            }
        }
        if (r + 1 == rows.size() && like.rest.isEmpty() && !like.final_line_end)
            record.line_end.clear();
        else if (record.line_end.isEmpty())
            record.line_end = like.line_end;
        file.records.append(record);
    }
    return file;
}

QString csv_text(const CsvFile& file) {
    QString out;
    for (const CsvRecord& record : file.records)
        out += record.raw + record.line_end;
    return out + file.rest;
}

bool encode_csv(CsvFile::Encoding encoding, const QString& text, QByteArray* bytes) {
    bool ok = false;
    switch (encoding) {
        case CsvFile::Encoding::Utf8:
            return encode_with(QStringConverter::Utf8, text, bytes);
        case CsvFile::Encoding::Utf8Bom:
            ok = encode_with(QStringConverter::Utf8, text, bytes);
            bytes->prepend("\xEF\xBB\xBF");
            return ok;
        case CsvFile::Encoding::Utf16Le:
            ok = encode_with(QStringConverter::Utf16LE, text, bytes);
            bytes->prepend("\xFF\xFE");
            return ok;
        case CsvFile::Encoding::Utf16Be:
            ok = encode_with(QStringConverter::Utf16BE, text, bytes);
            bytes->prepend("\xFE\xFF");
            return ok;
        case CsvFile::Encoding::System:
            *bytes = text.toLocal8Bit();
            return QString::fromLocal8Bit(*bytes) == text;
        case CsvFile::Encoding::Windows1252:
            return to_windows1252(text, bytes);
    }
    return false;
}

QString csv_field_to_cell(const QString& field) {
    return field.startsWith(QLatin1Char('=')) || field.startsWith(QLatin1Char('\'')) ? QLatin1Char('\'') + field
                                                                                     : field;
}

} // namespace fincept::screens

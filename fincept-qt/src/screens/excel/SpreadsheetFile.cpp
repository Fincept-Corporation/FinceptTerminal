// src/screens/excel/SpreadsheetFile.cpp
#include "screens/excel/SpreadsheetFile.h"

#include "screens/excel/FormulaEngine.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace fincept::screens {

namespace {

constexpr qint64 kMaxCsvBytes = 64LL * 1024 * 1024; // of a larger one only the beginning is read
constexpr qint64 kMaxWorkbookBytes = 512LL * 1024 * 1024;
constexpr qsizetype kMaxCsvFields = 5'000'000;

QString suffix_of(const QString& path) {
    return QFileInfo(path).suffix().toLower();
}

bool is_zip(const QByteArray& bytes) {
    return bytes.startsWith("PK\x03\x04");
}

bool is_csv_name(const QString& path) {
    const QString suffix = suffix_of(path);
    return suffix == QLatin1String("csv") || suffix == QLatin1String("tsv") || suffix == QLatin1String("txt");
}

/// Cuts the text behind its last line break, so that it ends with a whole record.
QByteArray up_to_last_line(QByteArray bytes) {
    const QByteArray line_end = bytes.startsWith("\xFF\xFE")   ? QByteArray("\n\0", 2) // UTF-16
                                : bytes.startsWith("\xFE\xFF") ? QByteArray("\0\n", 2)
                                                               : QByteArray("\n");
    qsizetype at = bytes.lastIndexOf(line_end);
    while (at > 0 && at % line_end.size() != 0)
        at = bytes.lastIndexOf(line_end, at - 1);
    if (at >= 0)
        bytes.truncate(at + line_end.size());
    return bytes;
}

OpenProblem from_read(xlsx::ReadError e) {
    switch (e) {
        case xlsx::ReadError::None:
            return OpenProblem::None;
        case xlsx::ReadError::NotWorkbook:
            return OpenProblem::NotSpreadsheet;
        case xlsx::ReadError::LegacyOrPassword:
            return OpenProblem::LegacyOrPassword;
        case xlsx::ReadError::BinaryWorkbook:
            return OpenProblem::BinaryWorkbook;
        case xlsx::ReadError::OpenDocument:
            return OpenProblem::OpenDocument;
        case xlsx::ReadError::Damaged:
            return OpenProblem::Damaged;
        case xlsx::ReadError::TooLarge:
            return OpenProblem::TooLarge;
        case xlsx::ReadError::NoSheets:
            return OpenProblem::NoSheets;
    }
    return OpenProblem::Damaged;
}

int widest(const QVector<QVector<QString>>& cells) {
    qsizetype cols = 0;
    for (const QVector<QString>& row : cells)
        cols = std::max(cols, row.size());
    return static_cast<int>(cols);
}

bool has_content(const QVector<QVector<QString>>& cells) {
    return std::any_of(cells.cbegin(), cells.cend(), [](const QVector<QString>& row) {
        return std::any_of(row.cbegin(), row.cend(), [](const QString& text) { return !text.trimmed().isEmpty(); });
    });
}

/// Same text in every cell, whatever the rows are padded to.
bool same_cells(const QVector<QVector<QString>>& a, const QVector<QVector<QString>>& b) {
    for (qsizetype r = 0; r < std::max(a.size(), b.size()); ++r) {
        const QVector<QString> x = a.value(r);
        const QVector<QString> y = b.value(r);
        for (qsizetype c = 0; c < std::max(x.size(), y.size()); ++c)
            if (x.value(c) != y.value(c))
                return false;
    }
    return true;
}

/// The grid is still exactly what was read from the file.
bool untouched(const SpreadsheetFile& file, const QVector<xlsx::GridSheet>& sheets) {
    if (sheets.size() != file.base.text.size())
        return false;
    for (qsizetype i = 0; i < sheets.size(); ++i)
        if (sheets[i].source != i || sheets[i].moved || !same_cells(sheets[i].cells, file.base.text[i]))
            return false;
    return true;
}

/// Legal, distinct names; the formulas follow. A file from another program can have others.
QVector<xlsx::GridSheet> with_legal_names(QVector<xlsx::GridSheet> sheets, QStringList* names) {
    for (const xlsx::GridSheet& s : sheets)
        names->append(s.name);
    QStringList taken = *names; // a new name is none of the old ones, so no formula is changed twice
    for (qsizetype i = 0; i < sheets.size(); ++i) {
        const QString old = names->at(i);
        if (xlsx::is_legal_sheet_name(old) && !names->mid(0, i).contains(old, Qt::CaseInsensitive))
            continue;
        const QString legal = xlsx::legal_sheet_name(old, taken);
        taken << legal;
        (*names)[i] = legal;
        sheets[i].name = legal;
        for (xlsx::GridSheet& s : sheets)
            for (QVector<QString>& row : s.cells)
                for (QString& text : row)
                    if (text.startsWith(QLatin1Char('=')))
                        text = formula::rename_sheet_references(text, old, legal);
    }
    return sheets;
}

/// What a cell shows, as other programs read it from a CSV.
QString csv_value(const xlsx::GridSheet& s, int row, int col) {
    const QString& text = s.cells[row][col];
    if (!text.startsWith(QLatin1Char('=')))
        return text.startsWith(QLatin1Char('\'')) ? text.mid(1) : text;
    const qint64 key = sheet_cell_key(row, col);
    if (const auto it = s.results.constFind(key); it != s.results.constEnd())
        return it->is_number() && s.dates.contains(key) ? formula::serial_date_text(it->number)
                                                        : formula::export_text(*it);
    if (const auto it = s.stand_ins.constFind(key); it != s.stand_ins.constEnd())
        return formula::export_text(formula::literal_value(*it));
    return formula::errors::name();
}

} // namespace

FilePlaces rows_in_file(const SpreadsheetFile& file, int source) {
    const int used = static_cast<int>(file.base.text.value(source).size());
    if (file.kind == SpreadsheetFile::Kind::Csv || !file.base.truncated.value(source))
        return FilePlaces(used); // the rest of a CSV simply follows, wherever the loaded part ends
    return FilePlaces(file.base.limits.rows, true);
}

FilePlaces columns_in_file(const SpreadsheetFile& file, int source) {
    const bool cut = file.base.truncated.value(source);
    if (file.kind == SpreadsheetFile::Kind::Csv || !cut)
        return FilePlaces(widest(file.base.text.value(source)), cut);
    return FilePlaces(file.base.limits.cols, true);
}

OpenedSpreadsheet read_spreadsheet(const QString& path, const QByteArray& bytes, bool whole) {
    OpenedSpreadsheet out;
    SpreadsheetFile& file = out.file;
    file.path = path;
    file.whole = whole;
    file.base.bytes = bytes;

    if (is_csv_name(path) && !is_zip(bytes)) {
        file.kind = SpreadsheetFile::Kind::Csv;
        file.csv = read_csv(bytes, file.base.limits.rows, kMaxCsvFields);
        const bool cut = !file.csv.rest.isEmpty() || !whole;
        SheetState sheet;
        sheet.name = xlsx::legal_sheet_name(QFileInfo(path).completeBaseName(), {});
        sheet.source = 0;
        sheet.cells.reserve(file.csv.records.size());
        for (const CsvRecord& record : file.csv.records) {
            QVector<QString> row = record.fields;
            for (QString& field : row)
                field = csv_field_to_cell(field);
            sheet.cells.append(row);
        }
        file.base.text.append(sheet.cells);
        file.base.truncated.append(cut);
        sheet.rows = rows_in_file(file, 0);
        sheet.cols = columns_in_file(file, 0);
        out.sheets.append(sheet);
        return out;
    }

    const xlsx::ReadBook book = xlsx::read_workbook(bytes, file.base.limits);
    out.problem = from_read(book.error);
    out.detail = book.detail;
    if (out.problem != OpenProblem::None)
        return out;
    file.kind = SpreadsheetFile::Kind::Workbook;
    file.contents = book.contents;
    for (const xlsx::ReadSheet& s : book.sheets) {
        SheetState sheet;
        sheet.name = s.name;
        sheet.source = static_cast<int>(out.sheets.size());
        sheet.cells = s.cells;
        sheet.notes = s.notes;
        file.base.text.append(s.cells);
        file.base.truncated.append(s.truncated);
        sheet.rows = rows_in_file(file, sheet.source);
        sheet.cols = columns_in_file(file, sheet.source);
        out.sheets.append(sheet);
    }
    return out;
}

OpenedSpreadsheet open_spreadsheet(const QString& path) {
    OpenedSpreadsheet out;
    auto fail = [&out](OpenProblem problem, const QString& detail) {
        out.problem = problem;
        out.detail = detail;
        return out;
    };
    QFile f(path);
    if (!f.exists())
        return fail(OpenProblem::Missing, QStringLiteral("no such file"));
    if (!f.open(QIODevice::ReadOnly))
        return fail(OpenProblem::Unreadable, f.errorString());
    const qint64 size = f.size();
    const bool csv = is_csv_name(path) && !is_zip(f.peek(4));
    if (!csv && size > kMaxWorkbookBytes)
        return fail(OpenProblem::TooLarge, QStringLiteral("%1 bytes").arg(size));
    const bool whole = !csv || size <= kMaxCsvBytes;
    const qint64 wanted = whole ? size : kMaxCsvBytes;
    const QByteArray bytes = f.read(wanted);
    if (bytes.size() != wanted)
        return fail(OpenProblem::Unreadable,
                    f.error() == QFileDevice::NoError ? QStringLiteral("the file ends early") : f.errorString());
    return read_spreadsheet(path, whole ? bytes : up_to_last_line(bytes), whole);
}

bool can_keep(const SpreadsheetFile& file, const QString& path) {
    return file.kind == SpreadsheetFile::Kind::Workbook && suffix_of(path) == suffix_of(file.path);
}

SavePlan plan_workbook(const SpreadsheetFile& file, const QVector<xlsx::GridSheet>& sheets, const QString& path) {
    SavePlan plan;
    plan.after.kind = SpreadsheetFile::Kind::Workbook;
    plan.after.path = path;
    plan.after.base.limits = file.base.limits;
    const bool same = untouched(file, sheets);
    plan.after.stand_ins_hold = file.stand_ins_hold && same;

    auto take = [&plan](const xlsx::PatchResult& r) {
        plan.bytes = r.bytes;
        plan.formulas_as_text = r.formulas_as_text;
        plan.formulas_as_values = r.formulas_as_values;
        plan.left_to_excel = r.left_to_excel;
        plan.after.base.bytes = r.bytes;
        plan.after.base.text = r.text;
    };
    if (can_keep(file, path)) {
        for (const xlsx::GridSheet& s : sheets)
            plan.names << s.name;
        plan.after.contents = file.contents;
        plan.after.base.truncated = file.base.truncated;
        plan.after.base.truncated.resize(sheets.size()); // the added ones are all there
        const xlsx::PatchResult r = xlsx::patch_workbook(file.base, sheets);
        if (!r.changed) {
            plan.unchanged = true;
            plan.bytes = file.base.bytes;
            plan.after.base = file.base;
            return plan;
        }
        if (r.issues.isEmpty()) {
            take(r);
            return plan;
        }
        plan.obstacles = r.issues;
        plan.names.clear();
    }

    plan.plain = true;
    plan.rows_missing = file.partly_loaded();
    plan.after.contents = {};
    plan.after.base.truncated = QVector<bool>(sheets.size(), false);
    const QVector<xlsx::GridSheet> named = with_legal_names(sheets, &plan.names);
    const xlsx::PatchResult r = xlsx::new_workbook(named, file.stand_ins_hold && same);
    if (!r.issues.isEmpty())
        plan.obstacles = r.issues; // no workbook can hold this
    else
        take(r);
    return plan;
}

SavePlan plan_csv(const SpreadsheetFile& file, const QVector<xlsx::GridSheet>& sheets, int which, const QString& path) {
    SavePlan plan;
    const xlsx::GridSheet& sheet = sheets[which];
    const bool own = file.kind == SpreadsheetFile::Kind::Csv && sheet.source == 0; // the sheet of the open CSV
    const bool in_place = own && path == file.path;

    for (qsizetype i = 0; i < sheets.size(); ++i)
        if (i != which && has_content(sheets[i].cells))
            plan.other_sheets << sheets[i].name;

    CsvFile like = own ? file.csv : CsvFile();
    if (own && !file.whole) {
        plan.rows_missing = true;
        if (in_place) {
            plan.obstacles.append({xlsx::PatchProblem::BeyondLoaded, {sheet.name, -1, -1}});
            return plan;
        }
        like.rest.clear();
    } else if (file.partly_loaded() && !own) {
        plan.rows_missing = sheet.source >= 0 && file.base.truncated.value(sheet.source);
    }
    if (own && sheet.columns_moved && !like.rest.isEmpty()) { // the records that follow keep the old columns
        if (in_place) {
            plan.obstacles.append({xlsx::PatchProblem::CellsMoved, {sheet.name, -1, -1}});
            return plan;
        }
        plan.rows_missing = true;
        like.rest.clear();
    }

    QVector<QVector<QString>> values(sheet.cells.size());
    for (int r = 0; r < sheet.cells.size(); ++r) {
        values[r].resize(sheet.cells[r].size());
        for (int c = 0; c < sheet.cells[r].size(); ++c) {
            values[r][c] = csv_value(sheet, r, c);
            if (sheet.cells[r][c].startsWith(QLatin1Char('=')))
                plan.formulas_as_values.append({sheet.name, r, c});
        }
    }
    CsvFile now = csv_with_rows(like, values, !sheet.columns_moved);
    const QString text = csv_text(now);
    if (!encode_csv(now.encoding, text, &plan.bytes)) {
        plan.as_utf8 = true;
        now.encoding = CsvFile::Encoding::Utf8Bom; // the mark tells Excel which character set this is
        encode_csv(now.encoding, text, &plan.bytes);
    }
    plan.unchanged = in_place && plan.bytes == file.base.bytes;
    plan.plain = !own;

    plan.after.kind = SpreadsheetFile::Kind::Csv;
    plan.after.path = path;
    plan.after.csv = now;
    plan.after.base.bytes = plan.bytes;
    plan.after.base.limits = file.base.limits;
    for (QVector<QString>& row : values)
        for (QString& value : row)
            value = csv_field_to_cell(value);
    plan.after.base.text = {values};
    plan.after.base.truncated = {!now.rest.isEmpty()};
    return plan;
}

} // namespace fincept::screens

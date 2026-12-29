// src/screens/excel/XlsxReader.cpp
#include "screens/excel/XlsxReader.h"

#include "screens/excel/FormulaEngine.h"
#include "screens/excel/XlsxFormula.h"
#include "screens/excel/XlsxSheetXml.h"

#include <QDateTime>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>

namespace fincept::screens::xlsx {

namespace {

ReadError from_zip(ZipError e) {
    switch (e) {
        case ZipError::None:
            return ReadError::None;
        case ZipError::NotZip:
            return ReadError::NotWorkbook;
        case ZipError::CompoundFile:
        case ZipError::Encrypted:
            return ReadError::LegacyOrPassword;
        case ZipError::TooLarge:
            return ReadError::TooLarge;
        case ZipError::Damaged:
        case ZipError::Unsupported:
            break;
    }
    return ReadError::Damaged;
}

/// A part's XML as UTF-8; null when it is missing, damaged or in an encoding that cannot be read.
QByteArray xml_part(const ZipPackage& zip, const QString& name) {
    return name.isEmpty() ? QByteArray() : xml_as_utf8(zip.part(name));
}

QString resolve_target(const QString& source_part, const QString& raw) {
    QString target = QUrl::fromPercentEncoding(raw.toUtf8());
    target.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (target.startsWith(QLatin1Char('/')))
        return target.mid(1);
    QStringList path = source_part.split(QLatin1Char('/'));
    path.removeLast(); // the folder of the part that points there
    for (const QString& step : target.split(QLatin1Char('/'))) {
        if (step == QLatin1String("..")) {
            if (!path.isEmpty())
                path.removeLast();
        } else if (!step.isEmpty() && step != QLatin1String(".")) {
            path << step;
        }
    }
    return path.join(QLatin1Char('/'));
}

/// Text of a string item: its runs joined, without the reading aids (phonetic runs).
QString string_item(const QByteArray& xml, qsizetype from, qsizetype to) {
    QString out;
    XmlScan scan(xml, from);
    XmlTag t;
    while (scan.next(&t) && t.begin < to) {
        if (t.closing || t.empty)
            continue;
        if (scan.is(t, "rPh")) {
            scan.skip(t);
        } else if (scan.is(t, "t")) {
            const qsizetype close = scan.skip(t);
            if (close < 0)
                break;
            out += xml_text(xml, t.end, close);
        }
    }
    return decode_office_escapes(out);
}

QVector<QString> read_strings(const QByteArray& xml) {
    QVector<QString> out;
    XmlScan scan(xml);
    XmlTag t;
    while (scan.next(&t)) {
        if (t.closing || !scan.is(t, "si"))
            continue;
        const qsizetype close = scan.skip(t);
        if (close < 0)
            break;
        out.append(text_cell_text(string_item(xml, t.end, close)));
    }
    return out;
}

bool flag(QByteArrayView v) {
    return v == "1" || v == "true" || v == "on";
}
bool off(QByteArrayView v) {
    return v == "0" || v == "false" || v == "off";
}

class CellReader final : public SheetHandler {
  public:
    CellReader(ReadSheet& sheet, WorkbookContents& contents, const ReadLimits& limits, const QVector<QString>& strings,
               const StyleFormats& styles, bool date1904)
        : sheet_(sheet),
          contents_(contents),
          limits_(limits),
          strings_(strings),
          styles_(styles),
          date1904_(date1904) {}

    /// Formulas whose references pass the loaded part of some sheet: key → sheets they name.
    struct Reach {
        qint64 key;
        QStringList sheets; // empty name = this sheet
    };
    QVector<Reach> reaches;

    void outside(const XmlScan& scan, const XmlTag& t) override {
        if (t.closing)
            return;
        auto is_any = [&scan, &t](std::initializer_list<const char*> names) {
            return std::any_of(names.begin(), names.end(), [&](const char* n) { return scan.is(t, n); });
        };
        if (scan.is(t, "mergeCell"))
            contents_.merged = true;
        else if (scan.is(t, "conditionalFormatting"))
            contents_.conditional = true;
        else if (scan.is(t, "dataValidation"))
            contents_.validation = true;
        else if (scan.is(t, "pane"))
            contents_.frozen = true;
        else if (scan.is(t, "autoFilter"))
            contents_.filters = true;
        else if (scan.is(t, "sheetProtection"))
            contents_.protection = contents_.protection || flag(scan.attr(t, "sheet"));
        else if (scan.is(t, "protectedRange"))
            contents_.protection = true;
        else if (scan.is(t, "hyperlink"))
            contents_.links = true;
        else if (scan.is(t, "tabColor"))
            contents_.formatting = true;
        else if (scan.is(t, "sheetView"))
            contents_.formatting = contents_.formatting || off(scan.attr(t, "showGridLines"));
        else if (scan.is(t, "col")) {
            contents_.formatting = true;
            contents_.hidden = contents_.hidden || flag(scan.attr(t, "hidden"));
        } else if (is_any({"pageSetup", "printOptions", "rowBreaks", "colBreaks"}))
            contents_.printing = true;
        else if (scan.is(t, "headerFooter"))
            contents_.printing = contents_.printing || !t.empty;
        else if (is_any({"oleObject", "control"}))
            contents_.objects = true;
        else if (scan.is(t, "picture"))
            ++contents_.images;
        else if (is_any(
                     {"scenario", "customSheetView", "dataConsolidate", "sparklineGroup", "slicerRef", "timelineRef"}))
            contents_.other = true;
    }

    void row_begin(const XmlScan& scan, const RowPart& row) override {
        if (flag(scan.attr(row.open, "hidden")))
            contents_.hidden = true;
    }

    void cell(const XmlScan& scan, const CellPart& c) override {
        const QByteArray& xml = scan.xml();
        QString formula;
        const QByteArrayView f_type = c.has_f ? scan.attr(c.f, "t") : QByteArrayView();
        const int shared = f_type == "shared" ? scan.attr(c.f, "si").toInt() : -1;
        if (c.has_f) {
            formula = xml_text(xml, c.f_text.begin, c.f_text.end).trimmed();
            // The master's text serves cells inside the limits even when it is not one of them.
            if (shared >= 0 && !formula.isEmpty() && !masters_.contains(shared))
                masters_.insert(shared, {c.row, c.col, formula});
        }
        const bool filled = c.has_f || c.v_text.valid() || c.is_text.valid();
        if (!filled)
            return;
        if (c.row >= limits_.rows || c.col >= limits_.cols) {
            sheet_.truncated = true;
            return;
        }

        const NumberFormatInfo format = styles_.of(scan.attr(c.open, "s").toInt());
        const CellText value = stored_value(scan, c, format);
        const qint64 key = sheet_cell_key(c.row, c.col);
        if (!c.has_f) {
            put(c.row, c.col, value.text);
            if (!value.shown.isEmpty())
                sheet_.notes.shown.insert(key, value.shown);
            return;
        }

        if (f_type == "dataTable") {
            formula = QStringLiteral("TABLE(%1,%2)").arg(scan.attr_text(c.f, "r1"), scan.attr_text(c.f, "r2"));
            sheet_.notes.stored_only.insert(key);
            contents_.arrays = true;
        } else if (f_type == "array") {
            sheet_.notes.stored_only.insert(key);
            contents_.arrays = true;
        } else if (shared >= 0 && formula.isEmpty()) {
            followers_.append({c.row, c.col, shared});
        } else if (formula.isEmpty()) { // <f/> without text: only the value counts
            put(c.row, c.col, value.text);
            return;
        }
        // An empty <v/> is a result nobody worked out, unless the formula gives text.
        if (c.v_text.end > c.v_text.begin || c.is_text.valid() || (c.v_text.valid() && scan.attr(c.open, "t") == "str"))
            sheet_.notes.cached.insert(key, value.text);
        if (!value.shown.isEmpty())
            sheet_.notes.shown.insert(key, value.shown);
        if (!formula.isEmpty())
            put_formula(c.row, c.col, formula);
    }

    /// Cells that share another cell's formula, once every master is known.
    void finish() {
        for (const Follower& f : followers_) {
            const auto it = masters_.constFind(f.group);
            if (it != masters_.constEnd())
                put_formula(f.row, f.col, shift_shared_formula(it->text, f.row - it->row, f.col - it->col));
        }
    }

  private:
    struct Master {
        int row;
        int col;
        QString text;
    };
    struct Follower {
        int row;
        int col;
        int group;
    };

    void put(int row, int col, const QString& text) {
        if (text.isEmpty())
            return;
        if (sheet_.cells.size() <= row)
            sheet_.cells.resize(row + 1);
        QVector<QString>& line = sheet_.cells[row];
        if (line.size() <= col)
            line.resize(col + 1);
        line[col] = text;
    }

    void put_formula(int row, int col, const QString& stored) {
        const QString text = QLatin1Char('=') + formula_from_file(stored);
        put(row, col, text);
        const qint64 key = sheet_cell_key(row, col);
        if (sheet_.notes.stored_only.contains(key))
            return;
        const formula::Compiled compiled = formula::compile(text);
        if (!compiled.program) { // syntax the grid does not know
            sheet_.notes.stored_only.insert(key);
            return;
        }
        Reach reach{key, {}};
        for (const formula::RangeRef& r : compiled.refs)
            if (r.whole_col || r.whole_row || r.row2 >= limits_.rows || r.col2 >= limits_.cols)
                reach.sheets << r.sheet;
        if (!reach.sheets.isEmpty())
            reaches.append(reach);
    }

    CellText stored_value(const XmlScan& scan, const CellPart& c, const NumberFormatInfo& format) const {
        const QByteArray& xml = scan.xml();
        const QByteArrayView type = scan.attr(c.open, "t");
        if (type == "inlineStr" || (c.is_text.valid() && !c.v_text.valid()))
            return {c.is_text.valid() ? text_cell_text(string_item(xml, c.is_text.begin, c.is_text.end)) : QString(),
                    {}};
        if (!c.v_text.valid())
            return {};
        const QByteArrayView raw = QByteArrayView(xml).sliced(c.v_text.begin, c.v_text.end - c.v_text.begin);
        if (type == "s") {
            bool ok = false;
            const qlonglong index = raw.trimmed().toLongLong(&ok);
            return {ok && index >= 0 && index < strings_.size() ? strings_[index] : QString(), {}};
        }
        if (type == "str")
            return {text_cell_text(decode_office_escapes(xml_text(xml, c.v_text.begin, c.v_text.end))), {}};
        if (type == "b")
            return {flag(raw.trimmed()) ? QStringLiteral("TRUE") : QStringLiteral("FALSE"), {}};
        const QString text = xml_text(xml, c.v_text.begin, c.v_text.end).trimmed();
        if (type == "e")
            return {text, {}};
        if (type == "d") { // ISO 8601, written by some other programs
            const QDateTime when = QDateTime::fromString(text, Qt::ISODateWithMs);
            if (!when.isValid())
                return {text_cell_text(text), {}};
            const double serial = static_cast<double>(QDate(1899, 12, 30).daysTo(when.date())) +
                                  when.time().msecsSinceStartOfDay() / 86400000.0;
            NumberFormatInfo date;
            date.kind = NumberKind::DateTime;
            date.has_date = true;
            return number_cell_text(serial, date, false);
        }
        bool ok = false;
        const double number = raw.trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(number))
            return {text_cell_text(text), {}};
        return number_cell_text(number, format, date1904_);
    }

    ReadSheet& sheet_;
    WorkbookContents& contents_;
    const ReadLimits limits_;
    const QVector<QString>& strings_;
    const StyleFormats& styles_;
    const bool date1904_;
    QHash<int, Master> masters_;
    QVector<Follower> followers_;
};

bool has_shapes(const QByteArray& drawing_xml) {
    XmlScan scan(drawing_xml);
    XmlTag t;
    while (scan.next(&t))
        if (scan.is(t, "sp") || scan.is(t, "cxnSp") || scan.is(t, "grpSp") || scan.is(t, "contentPart"))
            return true;
    return false;
}

/// Goes by what [Content_Types].xml calls each part, so unusual part names do not
/// matter, and accounts for every part: one nobody recognises counts as `other`.
void read_contents(const ZipPackage& zip, WorkbookContents* contents) {
    QHash<QString, QString> by_part;
    QHash<QString, QString> by_extension;
    const QByteArray xml = xml_part(zip, QStringLiteral("[Content_Types].xml"));
    XmlScan scan(xml);
    XmlTag t;
    while (scan.next(&t)) {
        if (t.closing)
            continue;
        const QString type = scan.attr_text(t, "ContentType").toLower();
        if (scan.is(t, "Override"))
            by_part.insert(scan.attr_text(t, "PartName").mid(1).toLower(), type);
        else if (scan.is(t, "Default"))
            by_extension.insert(scan.attr_text(t, "Extension").toLower(), type);
    }

    // The parts every workbook has, and those that only serve a part counted below.
    static const char* const kExpected[] = {"relationships+xml",
                                            "core-properties+xml",
                                            "extended-properties+xml",
                                            "sheet.main+xml",
                                            "template.main+xml",
                                            "macroenabled.main+xml",
                                            "worksheet+xml",
                                            "styles+xml",
                                            "sharedstrings+xml",
                                            "calcchain+xml",
                                            "theme+xml",
                                            "sheetmetadata+xml",
                                            "person+xml",
                                            "chartsheet+xml",
                                            "chartstyle+xml",
                                            "chartcolorstyle+xml",
                                            "chartshapes+xml",
                                            "vmldrawing",
                                            "threadedcomments+xml",
                                            "pivotcachedefinition+xml",
                                            "pivotcacherecords+xml",
                                            "vbaprojectsignature"};
    for (const QString& name : zip.names()) {
        const QString part = name.toLower();
        if (part.endsWith(QLatin1Char('/')) || part == QLatin1String("[content_types].xml") ||
            part.startsWith(QLatin1String("docprops/thumbnail")))
            continue;
        const QString type = by_part.value(part, by_extension.value(part.section(QLatin1Char('.'), -1)));
        auto has = [&type](const char* word) { return type.contains(QLatin1String(word)); };
        if (part.startsWith(QLatin1String("_xmlsignatures/")) || has("digital-signature"))
            contents->signature = true;
        else if (std::any_of(std::begin(kExpected), std::end(kExpected), has))
            continue;
        else if (has("drawingml.chart+xml") || has("chartex+xml"))
            ++contents->charts;
        else if (has("officedocument.drawing+xml"))
            contents->shapes = contents->shapes || has_shapes(xml_part(zip, name));
        else if (type.startsWith(QLatin1String("image/")))
            ++contents->images;
        else if (has("comments+xml"))
            ++contents->comments;
        else if (has("pivottable+xml"))
            ++contents->pivots;
        else if (has("spreadsheetml.table+xml"))
            ++contents->tables;
        else if (has("printersettings"))
            contents->printing = true;
        else if (has("externallink") || has("connections+xml") || has("querytable+xml"))
            contents->external = true;
        else if (has("vbaproject") || has("macrosheet"))
            contents->macros = true;
        else if (has("oleobject") || has("activex") || has("controlproperties") ||
                 part.contains(QLatin1String("/embeddings/")))
            contents->objects = true;
        else
            contents->other = true;
    }
}

} // namespace

const char* const kOwnLook =
    "<fonts count=\"3\"><font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"
    "<font><b/><sz val=\"11\"/><color rgb=\"FF000000\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"
    "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font></fonts>"
    "<fills count=\"3\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill "
    "patternType=\"gray125\"/></fill>"
    "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FFD97706\"/><bgColor indexed=\"64\"/></patternFill></fill>"
    "</fills><borders count=\"2\"><border><left/><right/><top/><bottom/><diagonal/></border>"
    "<border><left style=\"thin\"><color auto=\"1\"/></left><right style=\"thin\"><color auto=\"1\"/></right>"
    "<top style=\"thin\"><color auto=\"1\"/></top><bottom style=\"thin\"><color "
    "auto=\"1\"/></bottom><diagonal/></border>"
    "</borders>";

QString rels_part_of(const QString& part) {
    const qsizetype slash = part.lastIndexOf(QLatin1Char('/'));
    return part.left(slash + 1) + QStringLiteral("_rels/") + part.mid(slash + 1) + QStringLiteral(".rels");
}

QVector<Relationship> read_relationships(const ZipPackage& zip, const QString& part) {
    QVector<Relationship> out;
    const QByteArray xml = xml_part(zip, part.isEmpty() ? QStringLiteral("_rels/.rels") : rels_part_of(part));
    XmlScan scan(xml);
    XmlTag t;
    while (scan.next(&t)) {
        if (t.closing || !scan.is(t, "Relationship"))
            continue;
        Relationship r;
        r.id = scan.attr_text(t, "Id");
        r.type = scan.attr_text(t, "Type").section(QLatin1Char('/'), -1);
        r.external = scan.attr(t, "TargetMode") == "External";
        const QString target = scan.attr_text(t, "Target");
        r.target = r.external ? target : resolve_target(part, target);
        out.append(r);
    }
    return out;
}

ReadError map_workbook(const ZipPackage& zip, WorkbookMap* map, QString* detail) {
    auto fail = [detail](ReadError e, const char* why) {
        if (detail)
            *detail = QString::fromLatin1(why);
        return e;
    };
    if (zip.contains(QStringLiteral("content.xml")) && zip.contains(QStringLiteral("mimetype")))
        return fail(ReadError::OpenDocument, "OpenDocument file");
    for (const Relationship& r : read_relationships(zip, QString()))
        if (r.type == QLatin1String("officeDocument") && !r.external)
            map->workbook_part = r.target;
    if (map->workbook_part.isEmpty() || !zip.contains(map->workbook_part))
        return fail(ReadError::NotWorkbook, "no workbook part");
    if (map->workbook_part.endsWith(QLatin1String(".bin"), Qt::CaseInsensitive))
        return fail(ReadError::BinaryWorkbook, "binary workbook");

    const QByteArray xml = xml_part(zip, map->workbook_part);
    if (xml.isEmpty())
        return fail(ReadError::Damaged, "workbook part cannot be read");
    QHash<QString, Relationship> by_id;
    for (const Relationship& r : read_relationships(zip, map->workbook_part)) {
        by_id.insert(r.id, r);
        if (r.external)
            continue;
        if (r.type == QLatin1String("styles"))
            map->styles_part = r.target;
        else if (r.type == QLatin1String("sharedStrings"))
            map->strings_part = r.target;
        else if (r.type == QLatin1String("calcChain"))
            map->calc_chain_part = r.target;
    }

    XmlScan scan(xml);
    XmlTag t;
    bool in_sheets = false;
    bool workbook = false;
    while (scan.next(&t)) {
        if (scan.is(t, "workbook"))
            workbook = true;
        if (scan.is(t, "sheets"))
            in_sheets = !t.closing && !t.empty;
        if (t.closing)
            continue;
        if (scan.is(t, "workbookPr")) {
            map->date1904 = flag(scan.attr(t, "date1904"));
        } else if (in_sheets && scan.is(t, "sheet")) {
            WorkbookMap::Sheet s;
            s.name = scan.attr_text(t, "name");
            const Relationship rel = by_id.value(scan.attr_text(t, "id"));
            s.part = rel.target;
            s.worksheet = rel.type == QLatin1String("worksheet");
            const QByteArrayView state = scan.attr(t, "state");
            s.hidden = state == "hidden" || state == "veryHidden";
            map->sheets.append(s);
        }
    }
    if (scan.failed() || !workbook)
        return fail(ReadError::Damaged, "workbook part is not well formed");
    return ReadError::None;
}

StyleFormats read_style_formats(const QByteArray& xml) {
    StyleFormats out;
    QHash<int, QString> codes;
    XmlScan scan(xml);
    XmlTag t;
    bool in_cell_xfs = false;
    while (scan.next(&t)) {
        if (scan.is(t, "cellXfs")) {
            in_cell_xfs = !t.closing && !t.empty;
        } else if (t.closing) {
            continue;
        } else if (scan.is(t, "numFmt") && !in_cell_xfs && out.formats.isEmpty()) {
            // Differential formats, after the cell styles, reuse ids of their own.
            codes.insert(scan.attr(t, "numFmtId").toInt(), scan.attr_text(t, "formatCode"));
        } else if (in_cell_xfs && scan.is(t, "xf")) {
            const int id = scan.attr(t, "numFmtId").toInt();
            out.formats.append(describe_number_format(id, codes.value(id)));
            out.quote_prefix.append(flag(scan.attr(t, "quotePrefix")));
        }
    }
    return out;
}

ReadBook read_workbook(const QByteArray& bytes, const ReadLimits& limits) {
    ReadBook book;
    ZipPackage zip;
    const ZipError zip_error = zip.load(bytes);
    if (zip_error != ZipError::None) {
        book.error = from_zip(zip_error);
        book.detail = QStringLiteral("zip error %1").arg(static_cast<int>(zip_error));
        return book;
    }
    WorkbookMap map;
    book.error = map_workbook(zip, &map, &book.detail);
    if (book.error != ReadError::None)
        return book;
    book.date1904 = map.date1904;

    auto damaged = [&book](const QString& part, ZipError e) {
        book.error = e == ZipError::None ? ReadError::Damaged : from_zip(e);
        book.detail = QStringLiteral("part %1 cannot be read").arg(part);
        book.sheets.clear();
        return book;
    };
    auto load = [&zip](const QString& part, ZipError* e) { return xml_as_utf8(zip.part(part, e)); };

    ZipError e = ZipError::None;
    StyleFormats styles;
    bool own_look = false;
    if (!map.styles_part.isEmpty() && zip.contains(map.styles_part)) {
        const QByteArray xml = load(map.styles_part, &e);
        if (xml.isEmpty())
            return damaged(map.styles_part, e);
        styles = read_style_formats(xml);
        own_look = xml.contains(kOwnLook);
    }
    QVector<QString> strings;
    if (!map.strings_part.isEmpty() && zip.contains(map.strings_part)) {
        const QByteArray xml = load(map.strings_part, &e);
        if (xml.isEmpty())
            return damaged(map.strings_part, e);
        strings = read_strings(xml);
        book.contents.formatting = xml.contains("rPr>"); // parts of a cell in their own font
    }

    book.contents.formatting = book.contents.formatting || styles.formats.size() > 1;
    read_contents(zip, &book.contents);
    {
        const QByteArray xml = load(map.workbook_part, &e);
        XmlScan scan(xml);
        XmlTag t;
        while (scan.next(&t)) {
            if (t.closing)
                continue;
            // "_xlnm." names are Excel's own bookkeeping (print areas, filters).
            const QByteArrayView name = scan.is(t, "definedName") ? scan.attr(t, "name") : QByteArrayView();
            if (name.startsWith("_xlnm.Print"))
                book.contents.printing = true;
            else if (!name.isEmpty() && !name.startsWith("_xlnm."))
                book.contents.names = true;
            else if (scan.is(t, "workbookProtection"))
                book.contents.protection = book.contents.protection || flag(scan.attr(t, "lockStructure")) ||
                                           flag(scan.attr(t, "lockWindows")) || flag(scan.attr(t, "lockRevision"));
            else if (scan.is(t, "customWorkbookView"))
                book.contents.other = true;
        }
    }

    QVector<QVector<CellReader::Reach>> reaches;
    for (const WorkbookMap::Sheet& s : map.sheets) {
        if (!s.worksheet)
            continue;
        const QByteArray xml = load(s.part, &e);
        if (xml.isEmpty())
            return damaged(s.part, e);
        ReadSheet sheet;
        sheet.name = s.name;
        CellReader reader(sheet, book.contents, limits, strings, styles, map.date1904);
        if (!walk_sheet(xml, reader).ok)
            return damaged(s.part, ZipError::None);
        reader.finish();
        book.contents.hidden = book.contents.hidden || s.hidden;
        book.sheets.append(sheet);
        reaches.append(reader.reaches);
    }
    if (own_look)
        book.contents.formatting = false;
    if (book.sheets.isEmpty()) {
        book.error = ReadError::NoSheets;
        book.detail = QStringLiteral("no worksheets");
        return book;
    }

    // A total over rows that were not loaded would come out wrong: keep the file's own result.
    for (qsizetype i = 0; i < book.sheets.size(); ++i) {
        for (const CellReader::Reach& reach : reaches[i]) {
            for (const QString& name : reach.sheets) {
                bool cut = name.isEmpty() && book.sheets[i].truncated;
                for (const ReadSheet& other : book.sheets)
                    cut = cut || (other.truncated && other.name.compare(name, Qt::CaseInsensitive) == 0);
                if (cut) {
                    book.sheets[i].notes.stored_only.insert(reach.key);
                    break;
                }
            }
        }
    }
    return book;
}

} // namespace fincept::screens::xlsx

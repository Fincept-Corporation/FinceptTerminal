// tst_xlsx_file — src/screens/excel/Xlsx*.{h,cpp}: reading a workbook into grid text and
// writing single cells back into it. The point of most cases is what must NOT change: every part
// of the file the grid does not show, every cell nobody touched, and the original when a change
// cannot be made safely.
//
// The workbooks are put together here from their XML parts, so each case shows exactly the input
// it is about. Pure Qt Core + zlib.

#include "screens/excel/XlsxFormat.h"
#include "screens/excel/XlsxFormula.h"
#include "screens/excel/XlsxPatch.h"
#include "screens/excel/XlsxReader.h"
#include "screens/excel/XlsxXml.h"
#include "screens/excel/XlsxZip.h"

#include <QtTest/QtTest>

using namespace fincept::screens;
using namespace fincept::screens::xlsx;

namespace {

const QByteArray kMain = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const QByteArray kRel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const QByteArray kHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

// Styles by index: 0 General, 1 bold 0.0%, 2 date, 3 $#,##0.00, 4 #,##0 (whole numbers), 5 text,
// 6 quoted text, 7 [h]:mm.
const QByteArray kStyles =
    kHead + "<styleSheet xmlns=\"" + kMain +
    "\"><numFmts count=\"3\"><numFmt numFmtId=\"164\" formatCode=\"0.0%\"/>"
    "<numFmt numFmtId=\"165\" formatCode=\"&quot;$&quot;#,##0.00\"/><numFmt numFmtId=\"166\" formatCode=\"[h]:mm\"/>"
    "</numFmts><fonts count=\"2\"><font><sz val=\"11\"/></font><font><b/><sz val=\"11\"/></font></fonts>"
    "<cellXfs count=\"8\"><xf numFmtId=\"0\" fontId=\"0\"/>"
    "<xf numFmtId=\"164\" fontId=\"1\"><alignment horizontal=\"center\"/></xf>"
    "<xf numFmtId=\"14\" fontId=\"0\"/><xf numFmtId=\"165\" fontId=\"0\"/><xf numFmtId=\"3\" fontId=\"0\"/>"
    "<xf numFmtId=\"49\" fontId=\"0\"/><xf numFmtId=\"0\" fontId=\"1\" quotePrefix=\"1\"/>"
    "<xf numFmtId=\"166\" fontId=\"0\"/></cellXfs>"
    "<dxfs count=\"1\"><dxf><numFmt numFmtId=\"164\" formatCode=\"0.000\"/></dxf></dxfs></styleSheet>";

struct Book {
    QStringList names = {QStringLiteral("Sheet1")};
    QVector<QByteArray> sheets; // <worksheet> contents
    QByteArray workbook_pr;
    QByteArray after_sheets; // definedNames, calcPr
    QByteArray strings;      // <si> elements
    QVector<QPair<QString, QByteArray>> extra; // other parts
    QHash<int, QByteArray> sheet_rels;         // by sheet number from 0
    QByteArray extra_types;
    QByteArray extra_rels; // of the workbook

    QByteArray save() const {
        ZipPackage zip;
        const QByteArray office = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
        QByteArray types = kHead + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                   "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                                   "<Default Extension=\"png\" ContentType=\"image/png\"/>"
                                   "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
                                   "relationships+xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"" +
                           office + "sheet.main+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" + office +
                           "styles+xml\"/><Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" + office +
                           "sharedStrings+xml\"/>";
        QByteArray tabs;
        QByteArray rels = kHead + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
                                  "relationships\">";
        for (int i = 0; i < sheets.size(); ++i) {
            const QByteArray n = QByteArray::number(i + 1);
            tabs += "<sheet name=\"" + xml_escape(names[i]) + "\" sheetId=\"" + n + "\" r:id=\"rId" + n + "\"/>";
            rels += "<Relationship Id=\"rId" + n + "\" Type=\"" + kRel + "/worksheet\" Target=\"worksheets/sheet" + n +
                    ".xml\"/>";
            types += "<Override PartName=\"/xl/worksheets/sheet" + n +
                     ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>";
        }
        rels += "<Relationship Id=\"rId90\" Type=\"" + kRel + "/styles\" Target=\"styles.xml\"/>" +
                "<Relationship Id=\"rId91\" Type=\"" + kRel + "/sharedStrings\" Target=\"/xl/sharedStrings.xml\"/>" +
                extra_rels + "</Relationships>";
        types += extra_types + "</Types>";
        zip.set_part(QStringLiteral("[Content_Types].xml"), types);
        zip.set_part(QStringLiteral("_rels/.rels"),
                     kHead + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                             "<Relationship Id=\"rId1\" Type=\"" +
                         kRel + "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
        zip.set_part(QStringLiteral("xl/workbook.xml"), kHead + "<workbook xmlns=\"" + kMain + "\" xmlns:r=\"" + kRel +
                                                            "\">" + workbook_pr + "<sheets>" + tabs + "</sheets>" +
                                                            after_sheets + "</workbook>");
        zip.set_part(QStringLiteral("xl/_rels/workbook.xml.rels"), rels);
        zip.set_part(QStringLiteral("xl/styles.xml"), kStyles);
        zip.set_part(QStringLiteral("xl/sharedStrings.xml"),
                     kHead + "<sst xmlns=\"" + kMain + "\">" + strings + "</sst>");
        for (int i = 0; i < sheets.size(); ++i) {
            const QString n = QString::number(i + 1);
            const QByteArray& s = sheets[i];
            zip.set_part(QStringLiteral("xl/worksheets/sheet%1.xml").arg(n),
                         s.startsWith("<?xml") ? s
                                               : kHead + "<worksheet xmlns=\"" + kMain + "\" xmlns:r=\"" + kRel +
                                                     "\">" + s + "</worksheet>");
            if (sheet_rels.contains(i))
                zip.set_part(QStringLiteral("xl/worksheets/_rels/sheet%1.xml.rels").arg(n),
                             kHead + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
                                     "relationships\">" +
                                 sheet_rels[i] + "</Relationships>");
        }
        for (const auto& [name, data] : extra)
            zip.set_part(name, data);
        return zip.save();
    }
};

Book one_sheet(const QByteArray& contents) {
    Book b;
    b.sheets = {contents};
    return b;
}

QByteArray data(const QByteArray& rows) {
    return "<sheetData>" + rows + "</sheetData>";
}

/// A workbook being edited: what the screen keeps of a file, and the grid on top of it.
struct Editing {
    WorkbookFile file;
    QVector<GridSheet> grid;

    explicit Editing(const QByteArray& bytes, ReadLimits limits = {}) {
        const ReadBook read = read_workbook(bytes, limits);
        if (read.error != ReadError::None)
            qFatal("sample does not open: %s", qPrintable(read.detail));
        file.bytes = bytes;
        file.limits = limits;
        for (int i = 0; i < read.sheets.size(); ++i) {
            file.text.append(read.sheets[i].cells);
            file.truncated.append(read.sheets[i].truncated);
            GridSheet g;
            g.name = read.sheets[i].name;
            g.source = i;
            g.cells = read.sheets[i].cells;
            grid.append(g);
        }
    }

    void set(int sheet, const char* cell, const QString& text) {
        int row = 0;
        int col = 0;
        const QByteArray ref(cell);
        int digits = 0;
        while (digits < ref.size() && ref[digits] >= 'A')
            ++digits;
        col = formula::column_index(QString::fromLatin1(ref.left(digits)));
        row = ref.mid(digits).toInt() - 1;
        QVector<QVector<QString>>& cells = grid[sheet].cells;
        if (cells.size() <= row)
            cells.resize(row + 1);
        if (cells[row].size() <= col)
            cells[row].resize(col + 1);
        cells[row][col] = text;
    }

    void result(int sheet, int row, int col, const formula::Value& v) {
        grid[sheet].results.insert(sheet_cell_key(row, col), v);
    }

    PatchResult save() const { return patch_workbook(file, grid); }
};

QString problems(const PatchResult& r) {
    QStringList out;
    for (const PatchIssue& i : r.issues)
        out << QStringLiteral("%1 %2 %3,%4")
                   .arg(static_cast<int>(i.problem))
                   .arg(i.where.sheet)
                   .arg(i.where.row)
                   .arg(i.where.col);
    return out.join(QStringLiteral("; "));
}

QByteArray part(const QByteArray& file, const char* name) {
    ZipPackage zip;
    zip.load(file);
    return zip.part(QString::fromLatin1(name));
}

QByteArray sheet_xml(const QByteArray& file, int number = 1) {
    return part(file, ("xl/worksheets/sheet" + QByteArray::number(number) + ".xml").constData());
}

/// Every part of the file except the named ones is unchanged.
QString other_changes(const QByteArray& before, const QByteArray& after, const QStringList& allowed) {
    ZipPackage a;
    ZipPackage b;
    a.load(before);
    b.load(after);
    QStringList out;
    for (const QString& name : a.names())
        if (!allowed.contains(name) && a.part(name) != b.part(name))
            out << name;
    for (const QString& name : b.names())
        if (!allowed.contains(name) && !a.contains(name))
            out << QStringLiteral("new ") + name;
    return out.join(QStringLiteral(", "));
}

QString grid_text(const ReadBook& book, int sheet, int row, int col) {
    const auto& cells = book.sheets[sheet].cells;
    return row < cells.size() && col < cells[row].size() ? cells[row][col] : QString();
}

} // namespace

class TstXlsxFile : public QObject {
    Q_OBJECT

  private slots:
    // ── The container ────────────────────────────────────────────────────────

    void zip_keeps_untouched_entries_byte_for_byte() {
        ZipPackage zip;
        const QByteArray big(50000, 'x');
        zip.set_part(QStringLiteral("a.xml"), big);
        zip.set_part(QStringLiteral("folder/b.bin"), QByteArray("\0\1\2\xFF", 4));
        zip.set_part(QStringLiteral("empty"), QByteArray());
        const QByteArray first = zip.save();
        QVERIFY(first.size() < 2000);

        ZipPackage again;
        QCOMPARE(again.load(first), ZipError::None);
        QCOMPARE(again.names(), QStringList({"a.xml", "folder/b.bin", "empty"}));
        QCOMPARE(again.part(QStringLiteral("/A.XML")), big); // part names ignore case and the leading slash
        QCOMPARE(again.part(QStringLiteral("folder/b.bin")), QByteArray("\0\1\2\xFF", 4));
        ZipError e = ZipError::Damaged;
        QCOMPARE(again.part(QStringLiteral("empty"), &e), QByteArray());
        QCOMPARE(e, ZipError::None);
        QCOMPARE(again.save(), first);

        again.set_part(QStringLiteral("folder/b.bin"), "changed");
        again.remove_part(QStringLiteral("empty"));
        ZipPackage third;
        QCOMPARE(third.load(again.save()), ZipError::None);
        QCOMPARE(third.names(), QStringList({"a.xml", "folder/b.bin"}));
        QCOMPARE(third.part(QStringLiteral("a.xml")), big);
        QCOMPARE(third.part(QStringLiteral("folder/b.bin")), QByteArray("changed"));
    }

    void zip_refuses_damaged_and_foreign_files() {
        const QByteArray good = one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>")).save();
        ZipPackage zip;
        QCOMPARE(zip.load(QByteArray()), ZipError::NotZip);
        QCOMPARE(zip.load("just,a,csv\n1,2,3\n"), ZipError::NotZip);
        QCOMPARE(zip.load(QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) + QByteArray(600, '\0')),
                 ZipError::CompoundFile);
        QCOMPARE(zip.load(good.left(good.size() / 2)), ZipError::Damaged);
        // One flipped byte inside a compressed part is found when that part is read.
        QByteArray flipped = good;
        const qsizetype at = flipped.indexOf("xl/worksheets/sheet1.xml") + 24 + 40;
        flipped[at] = static_cast<char>(flipped[at] ^ 0x55);
        QCOMPARE(read_workbook(flipped, {}).error, ReadError::Damaged);
        QCOMPARE(read_workbook("not a workbook", {}).error, ReadError::NotWorkbook);
        ZipPackage other;
        other.set_part(QStringLiteral("readme.txt"), "hello");
        QCOMPARE(read_workbook(other.save(), {}).error, ReadError::NotWorkbook);
    }

    // ── Formula text ─────────────────────────────────────────────────────────

    void shared_formulas_shift_like_excel_data() {
        QTest::addColumn<QString>("formula");
        QTest::addColumn<int>("rows");
        QTest::addColumn<int>("cols");
        QTest::addColumn<QString>("expected");
        QTest::newRow("relative") << "A1+B$2*$C3" << 2 << 1 << "B3+C$2*$C5";
        QTest::newRow("range") << "SUM(A1:B2)" << 1 << 0 << "SUM(A2:B3)";
        QTest::newRow("whole column") << "SUM(A:C)" << 5 << 1 << "SUM(B:D)";
        QTest::newRow("whole row") << "SUM(1:$3)" << 2 << 7 << "SUM(3:$3)";
        QTest::newRow("other sheet") << "Data!A1*'It''s A1'!B2" << 1 << 1 << "Data!B2*'It''s A1'!C3";
        QTest::newRow("sheet that looks like a cell") << "'Q1'!A1" << 1 << 0 << "'Q1'!A2";
        QTest::newRow("text and numbers stay") << "IF(A1=\"A1\",1.5,2E3)" << 1 << 0 << "IF(A2=\"A1\",1.5,2E3)";
        QTest::newRow("function that looks like a cell") << "LOG10(A1)+ATAN2(B1,1)" << 1 << 0
                                                         << "LOG10(A2)+ATAN2(B2,1)";
        QTest::newRow("table") << "Table1[[#This Row],[A1]]*A1" << 1 << 0 << "Table1[[#This Row],[A1]]*A2";
        QTest::newRow("edge wraps") << "A1048576" << 1 << 0 << "A1";
        QTest::newRow("error code") << "IFERROR(A1,#N/A)+#REF!" << 1 << 0 << "IFERROR(A2,#N/A)+#REF!";
    }
    void shared_formulas_shift_like_excel() {
        QFETCH(QString, formula);
        QFETCH(int, rows);
        QFETCH(int, cols);
        QTEST(shift_shared_formula(formula, rows, cols), "expected");
    }

    void formulas_are_written_the_way_excel_reads_them_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("stored");
        QTest::newRow("plain") << "=SUM(A1:A3)" << "SUM(A1:A3)";
        QTest::newRow("alias and case") << "=avg(a1:b2)+true" << "AVERAGE(A1:B2)+TRUE";
        QTest::newRow("newer function") << "=STDEV.S(A1:A3)+IFNA(B1,0)" << "_xlfn.STDEV.S(A1:A3)+_xlfn.IFNA(B1,0)";
        QTest::newRow("unknown to the grid") << "=xlookup(A1,B:B,C:C)" << "_xlfn.XLOOKUP(A1,B:B,C:C)";
        QTest::newRow("spill function") << "=FILTER(A1:A9,B1:B9)" << "_xlfn._xlws.FILTER(A1:A9,B1:B9)";
        QTest::newRow("semicolons") << "=IF(A1>1;\"a;b\";2)" << "IF(A1>1,\"a;b\",2)";
        QTest::newRow("array rows keep theirs") << "=SUM({1,2;3,4})" << "SUM({1,2;3,4})";
        QTest::newRow("one argument") << "=ROUND(A1/3)+IF(B1)" << "ROUND(A1/3,0)+IF(B1,TRUE)";
        QTest::newRow("nested one argument") << "=ROUND(ROUND(A1))" << "ROUND(ROUND(A1,0),0)";
        QTest::newRow("sheet that looks like a cell") << "=Q1!A1+Sheet2!b2" << "'Q1'!A1+Sheet2!B2";
        QTest::newRow("macro function keeps its case") << "=myFunc(A1)" << "myFunc(A1)";
        QTest::newRow("text is left alone") << "=\"avg(a1)\"&A1" << "\"avg(a1)\"&A1";
    }
    void formulas_are_written_the_way_excel_reads_them() {
        QFETCH(QString, typed);
        QFETCH(QString, stored);
        QCOMPARE(formula_for_file(typed), stored);
        // Reading it back and writing it again changes nothing.
        QCOMPARE(formula_for_file(QLatin1Char('=') + formula_from_file(stored)), stored);
    }

    void formula_from_file_drops_storage_prefixes() {
        QCOMPARE(formula_from_file(QStringLiteral("_xlfn.XLOOKUP(A1,\"_xlfn.x\",_xlfn._xlws.SORT(B:B))")),
                 QStringLiteral("XLOOKUP(A1,\"_xlfn.x\",SORT(B:B))"));
        QCOMPARE(formula_from_file(QStringLiteral("SUM(A1)")), QStringLiteral("SUM(A1)"));
    }

    void formula_dependencies_data() {
        QTest::addColumn<QString>("formula");
        QTest::addColumn<QString>("expected"); // areas | names | anything
        QTest::newRow("cells") << "A1+$B$2" << "!0,0:0,0 !1,1:1,1||0";
        QTest::newRow("range on a sheet") << "SUM('My Sheet'!A1:B3)" << "My Sheet!0,0:2,1||0";
        QTest::newRow("range of sheets") << "SUM(Jan:Mar!B2)" << "Jan~Mar!1,1:1,1||0";
        QTest::newRow("quoted range of sheets") << "SUM('Jan 1:Mar 1'!B2)" << "Jan 1~Mar 1!1,1:1,1||0";
        QTest::newRow("whole column") << "SUM(B:C)" << "!0,1:1048575,2||0";
        QTest::newRow("names and tables") << "Rate*SUM(Sales[Amount])+TRUE" << "|Rate Sales|0";
        QTest::newRow("another workbook") << "[1]Sheet1!A1+'[2]Other one'!B2:B9+C3" << "!2,2:2,2||0";
        QTest::newRow("indirect") << "INDIRECT(\"A\"&B1)" << "!0,1:0,1||1";
        QTest::newRow("range to a result") << "SUM(A1:INDEX(B:B,3))" << "!0,0:0,0 !0,1:1048575,1||1";
        QTest::newRow("both ends named") << "SUM(S!A1:S!B2)" << "S!0,0:0,0 S!1,1:1,1||1";
        QTest::newRow("text only") << "\"A1:B2\"&\"x\"" << "||0";
    }
    void formula_dependencies() {
        QFETCH(QString, formula);
        const FormulaReads reads = formula_reads(formula);
        QStringList areas;
        for (const FormulaReads::Area& a : reads.areas)
            areas << QStringLiteral("%1!%2,%3:%4,%5")
                         .arg(a.last_sheet.isEmpty() ? a.sheet : a.sheet + QLatin1Char('~') + a.last_sheet)
                         .arg(a.row1)
                         .arg(a.col1)
                         .arg(a.row2)
                         .arg(a.col2);
        QTEST(areas.join(QLatin1Char(' ')) + QLatin1Char('|') + reads.names.join(QLatin1Char(' ')) +
                  (reads.anything ? QStringLiteral("|1") : QStringLiteral("|0")),
              "expected");
    }

    void only_formulas_excel_can_read_are_stored_as_formulas() {
        const QStringList sheets = {QStringLiteral("Data"), QStringLiteral("It's")};
        QVERIFY(excel_reads_formula(QStringLiteral("=Data!A1+'It''s'!B2"), sheets));
        QVERIFY(excel_reads_formula(QStringLiteral("=NOSUCHFUNCTION(A1)"), sheets));
        QVERIFY(!excel_reads_formula(QStringLiteral("=SUM(A1:A3"), sheets));
        QVERIFY(!excel_reads_formula(QStringLiteral("=Gone!A1"), sheets));
        const QString quote = QStringLiteral("\"");
        QVERIFY(excel_reads_formula(QStringLiteral("=\"") + QString(255, QLatin1Char('x')) + quote, sheets));
        QVERIFY(!excel_reads_formula(QStringLiteral("=\"") + QString(256, QLatin1Char('x')) + quote, sheets));
        QCOMPARE(longest_text_literal(QStringLiteral("A1&\"a\"\"b\"&'x y z longer'!B1")), 3);
    }

    // ── Numbers and dates ────────────────────────────────────────────────────

    void stored_numbers_become_grid_text_data() {
        QTest::addColumn<double>("value");
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("shown");
        QTest::newRow("general") << 0.1 << "General" << "0.1" << "";
        QTest::newRow("fifteen digits") << 1.0 / 3.0 << "0.00" << "0.333333333333333" << "";
        QTest::newRow("percent") << 0.125 << "0.0%" << "12.5%" << "";
        QTest::newRow("percent hides digits") << 0.12345 << "0.0%" << "12.345%" << "12.3%";
        QTest::newRow("percent pads") << 0.07 << "0.00%" << "7.00%" << "";
        QTest::newRow("negative percent") << -0.5 << "0%" << "-50%" << "";
        QTest::newRow("dollars") << 1234.5 << "\"$\"#,##0.00" << "$1,234.50" << "";
        QTest::newRow("dollars hide digits") << 1234.5678 << "$#,##0.00" << "$1,234.5678" << "$1,234.57";
        QTest::newRow("accounting negative") << -1234.0 << "#,##0;(#,##0)" << "(1,234)" << "";
        QTest::newRow("rupees") << -99.5 << QStringLiteral("[$\u20B9-4009]#,##0.00") << QStringLiteral("-\u20B999.50")
                                << "";
        QTest::newRow("francs stay a number") << 5000.0 << "[$CHF] #,##0" << "5,000" << "";
        QTest::newRow("thousands stay in full") << 1234567.0 << "#,##0,\"k\"" << "1234567" << "";
        QTest::newRow("date") << 45306.0 << "dd/mm/yyyy" << "2024-01-15" << "";
        QTest::newRow("date and time") << 45306.5 << "yyyy-mm-dd hh:mm" << "2024-01-15 12:00:00" << "";
        QTest::newRow("time") << 0.75 << "h:mm AM/PM" << "18:00:00" << "";
        QTest::newRow("milliseconds") << 45306.0 + 0.25 / 86400.0 << "yyyy-mm-dd h:mm:ss" << "2024-01-15 00:00:00.250"
                                      << "2024-01-15";
        QTest::newRow("long duration") << 1.5 << "[h]:mm" << "1.5" << "";
        QTest::newRow("before march 1900") << 45.0 << "yyyy-mm-dd" << "45" << "";
        QTest::newRow("negative date") << -3.0 << "yyyy-mm-dd" << "-3" << "";
        QTest::newRow("month in text is no date") << 5.0 << "0 \"months\"" << "5" << "";
        QTest::newRow("huge") << 1e300 << "#,##0" << "1e+300" << "";
        QTest::newRow("zero") << 0.0 << "0.0%" << "0.0%" << "";
        QTest::newRow("postal code") << 1234.0 << "00000" << "01234" << "";
        QTest::newRow("longer than its zeros") << 123456.0 << "000" << "123456" << "";
        QTest::newRow("one zero is no padding") << 7.0 << "0" << "7" << "";
        QTest::newRow("padding is for whole numbers") << 7.5 << "000" << "7.5" << "";
    }
    void stored_numbers_become_grid_text() {
        QFETCH(double, value);
        QFETCH(QString, code);
        const CellText text = number_cell_text(value, describe_number_format(164, code), false);
        QTEST(text.text, "text");
        QTEST(text.shown, "shown");
        const TypedCell back = read_typed_cell(text.text);
        QCOMPARE(back.kind, TypedCell::Kind::Number);
        QVERIFY(qAbs(back.number - value) <= qAbs(value) * 1e-11 + 1e-9);
    }

    void builtin_formats_and_1904_dates() {
        QCOMPARE(number_cell_text(45306, describe_number_format(14, {}), false).text, QStringLiteral("2024-01-15"));
        QCOMPARE(number_cell_text(43844, describe_number_format(14, {}), true).text, QStringLiteral("2024-01-15"));
        QCOMPARE(number_cell_text(0.5, describe_number_format(20, {}), true).text, QStringLiteral("12:00:00"));
        QCOMPARE(number_cell_text(0.256, describe_number_format(10, {}), false).text, QStringLiteral("25.60%"));
        QCOMPARE(describe_number_format(44, {}).symbol, QString()); // the reader's own currency: not assumed
        QCOMPARE(describe_number_format(49, {}).kind, NumberKind::Text);
    }

    void text_that_reads_as_something_else_is_marked() {
        for (const char* t : {"00123", "TRUE", "=A1", "2024-01-15", "12%", "#N/A", "'quoted"})
            QCOMPARE(text_cell_text(QString::fromLatin1(t)), QLatin1Char('\'') + QString::fromLatin1(t));
        for (const char* t : {"hello", "", "2024-1-5", "a=b", " "})
            QCOMPARE(text_cell_text(QString::fromLatin1(t)), QString::fromLatin1(t));
    }

    void typed_text_is_understood_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<int>("kind");
        QTest::addColumn<double>("number");
        QTest::addColumn<QString>("text_or_format");
        const int number = static_cast<int>(TypedCell::Kind::Number);
        const int text = static_cast<int>(TypedCell::Kind::Text);
        QTest::newRow("number") << "1234.5" << number << 1234.5 << "";
        QTest::newRow("percent") << "12.50%" << number << 0.125 << "0.00%";
        QTest::newRow("grouped") << "1,234" << number << 1234.0 << "#,##0";
        QTest::newRow("dollars") << "$1,234.50" << number << 1234.5 << "$#,##0.00";
        QTest::newRow("parentheses") << "(1,200)" << number << -1200.0 << "#,##0;(#,##0)";
        QTest::newRow("date") << "2024-01-15" << number << 45306.0 << "yyyy-mm-dd";
        QTest::newRow("time") << "09:30:00" << number << 9.5 / 24 << "hh:mm:ss";
        QTest::newRow("too old for a workbook") << "1899-05-01" << text << 0.0 << "1899-05-01";
        QTest::newRow("forced text") << "'007" << text << 0.0 << "007";
        QTest::newRow("leading zeros") << "007" << number << 7.0 << "000";
        QTest::newRow("a decimal is no code") << "0.5" << number << 0.5 << "";
        QTest::newRow("more digits than a number holds") << "1234567890123456789" << text << 0.0 << "1234567890123456789";
        QTest::newRow("long but round") << "1000000000000000000" << number << 1e18 << "";
        QTest::newRow("text") << "hello" << text << 0.0 << "hello";
        QTest::newRow("lone equals sign") << "=" << text << 0.0 << "=";
    }
    void typed_text_is_understood() {
        QFETCH(QString, typed);
        QFETCH(int, kind);
        QFETCH(double, number);
        QFETCH(QString, text_or_format);
        const TypedCell c = read_typed_cell(typed);
        QCOMPARE(static_cast<int>(c.kind), kind);
        QVERIFY(qAbs(c.number - number) < 1e-9);
        QVERIFY(c.kind == TypedCell::Kind::Number || c.number == 0.0);
        QCOMPARE(c.kind == TypedCell::Kind::Number ? c.format : c.text, text_or_format);
    }

    // ── Reading ──────────────────────────────────────────────────────────────

    void reads_every_kind_of_cell() {
        Book b = one_sheet(
            "<dimension ref=\"A1\"/>" // wrong on purpose: only a hint
            + data("<row r=\"1\"><c r=\"A1\"><v>42</v></c><c r=\"B1\" t=\"s\"><v>0</v></c><c r=\"C1\" t=\"s\"><v>1</v></c>"
                   "<c r=\"D1\" t=\"b\"><v>1</v></c><c r=\"E1\" t=\"e\"><v>#N/A</v></c>"
                   "<c r=\"F1\" t=\"inlineStr\"><is><t>in &amp; out</t></is></c></row>"
                   "<row r=\"3\"><c r=\"A3\" s=\"1\"><v>0.125</v></c><c r=\"B3\" s=\"2\"><v>45306</v></c>"
                   "<c r=\"C3\" s=\"3\"><v>1234.5678</v></c><c r=\"D3\" t=\"str\"><f>A1&amp;\"x\"</f><v>42x</v></c>"
                   "<c r=\"E3\"><f>XLOOKUP(1,A:A,B:B)</f><v>7</v></c><c r=\"H3\" s=\"4\"/></row>"));
        b.strings = "<si><t xml:space=\"preserve\"> two words </t></si>"
                    "<si><r><t>rich</t></r><r><rPr><b/></rPr><t> text</t></r><rPh sb=\"0\" eb=\"1\"><t>no</t></rPh></si>";
        const ReadBook book = read_workbook(b.save(), {});
        QCOMPARE(book.error, ReadError::None);
        QCOMPARE(book.sheets.size(), 1);
        QCOMPARE(grid_text(book, 0, 0, 0), QStringLiteral("42")); // a number, not text
        QCOMPARE(grid_text(book, 0, 0, 1), QStringLiteral(" two words "));
        QCOMPARE(grid_text(book, 0, 0, 2), QStringLiteral("rich text"));
        QCOMPARE(grid_text(book, 0, 0, 3), QStringLiteral("TRUE"));
        QCOMPARE(grid_text(book, 0, 0, 4), QStringLiteral("#N/A"));
        QCOMPARE(grid_text(book, 0, 0, 5), QStringLiteral("in & out"));
        QCOMPARE(grid_text(book, 0, 2, 0), QStringLiteral("12.5%")); // no applyNumberFormat needed
        QCOMPARE(grid_text(book, 0, 2, 1), QStringLiteral("2024-01-15"));
        QCOMPARE(grid_text(book, 0, 2, 2), QStringLiteral("$1,234.5678")); // the full value ...
        QCOMPARE(book.sheets[0].notes.shown.value(sheet_cell_key(2, 2)), QStringLiteral("$1,234.57")); // ... and how it looks
        QCOMPARE(grid_text(book, 0, 2, 3), QStringLiteral("=A1&\"x\""));
        QCOMPARE(book.sheets[0].notes.cached.value(sheet_cell_key(2, 3)), QStringLiteral("42x"));
        QCOMPARE(book.sheets[0].cells[2].size(), 5); // the formatted empty cell is not content
        QVERIFY(!book.sheets[0].truncated);
        QVERIFY(!book.sheets[0].notes.stored_only.contains(sheet_cell_key(2, 4)));
    }

    void shared_and_array_formulas() {
        const ReadBook book = read_workbook(
            one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><f t=\"shared\" ref=\"B1:B3\" si=\"0\">A1*2"
                           "</f><v>2</v></c><c r=\"C1\"><f t=\"array\" ref=\"C1:C2\">A1:A2*2</f><v>2</v></c></row>"
                           "<row r=\"2\"><c r=\"A2\"><v>2</v></c><c r=\"B2\"><f t=\"shared\" si=\"0\"/><v>4</v></c>"
                           "<c r=\"C2\"><v>4</v></c></row>"
                           "<row r=\"3\"><c r=\"D3\"><f t=\"dataTable\" ref=\"D3:D4\" r1=\"A1\"/><v>9</v></c></row>"))
                .save(),
            {});
        QCOMPARE(book.error, ReadError::None);
        QCOMPARE(grid_text(book, 0, 1, 1), QStringLiteral("=A2*2"));
        QCOMPARE(grid_text(book, 0, 0, 2), QStringLiteral("=A1:A2*2"));
        QVERIFY(book.sheets[0].notes.stored_only.contains(sheet_cell_key(0, 2)));
        QVERIFY(!book.sheets[0].notes.stored_only.contains(sheet_cell_key(1, 1)));
        QVERIFY(book.sheets[0].notes.stored_only.contains(sheet_cell_key(2, 3)));
    }

    void implied_positions_and_prefixes() {
        const QByteArray sheet = kHead + "<x:worksheet xmlns:x=\"" + kMain +
                                 "\"><x:sheetData><x:row><x:c><x:v>1</x:v></x:c><x:c><x:v>2</x:v></x:c></x:row>"
                                 "<x:row r=\"4\"><x:c r=\"C4\"><x:v>3</x:v></x:c><x:c><x:v>4</x:v></x:c></x:row>"
                                 "<x:row><x:c><x:v>5</x:v></x:c></x:row></x:sheetData></x:worksheet>";
        Book b;
        b.sheets = {sheet};
        const ReadBook book = read_workbook(b.save(), {});
        QCOMPARE(book.error, ReadError::None);
        QCOMPARE(grid_text(book, 0, 0, 1), QStringLiteral("2"));
        QCOMPARE(grid_text(book, 0, 3, 3), QStringLiteral("4"));
        QCOMPARE(grid_text(book, 0, 4, 0), QStringLiteral("5"));
    }

    void large_sheets_are_cut_and_say_so() {
        QByteArray rows;
        for (int r = 1; r <= 12; ++r)
            rows += "<row r=\"" + QByteArray::number(r) + "\"><c r=\"A" + QByteArray::number(r) + "\"><v>" +
                    QByteArray::number(r) + "</v></c></row>";
        rows += "<row r=\"13\"><c r=\"A13\"><f>SUM(A1:A12)</f><v>78</v></c></row>";
        Book b = one_sheet(data("<row r=\"0\"/>"));
        b.sheets = {data(rows), data("<row r=\"1\"><c r=\"A1\"><f>SUM(Sheet1!A1:A12)</f><v>78</v></c>"
                                     "<c r=\"B1\"><f>SUM(Sheet1!A1:A5)</f><v>15</v></c></row>")};
        b.names = {QStringLiteral("Sheet1"), QStringLiteral("Totals")};
        const ReadBook book = read_workbook(b.save(), {10, 5});
        QCOMPARE(book.error, ReadError::None);
        QVERIFY(book.sheets[0].truncated);
        QVERIFY(!book.sheets[1].truncated);
        QCOMPARE(book.sheets[0].cells.size(), 10);
        // A total over rows that were left out keeps the file's own result.
        QVERIFY(book.sheets[1].notes.stored_only.contains(sheet_cell_key(0, 0)));
        QVERIFY(!book.sheets[1].notes.stored_only.contains(sheet_cell_key(0, 1)));
    }

    void missing_results_are_not_empty_results() {
        const ReadBook book = read_workbook(one_sheet(data("<row r=\"1\"><c r=\"A1\"><f>1+1</f><v></v></c><c r=\"B1\"><f>2+2"
                                                           "</f></c><c r=\"C1\" t=\"str\"><f>\"\"</f><v></v></c></row>"))
                                                .save(),
                                            {});
        QVERIFY(!book.sheets[0].notes.cached.contains(sheet_cell_key(0, 0)));
        QVERIFY(!book.sheets[0].notes.cached.contains(sheet_cell_key(0, 1)));
        QVERIFY(book.sheets[0].notes.cached.contains(sheet_cell_key(0, 2)));
    }

    void contents_are_listed() {
        Book b = one_sheet("<cols><col min=\"1\" max=\"1\" width=\"30\"/></cols>" + data("") +
                           "<mergeCells count=\"1\"><mergeCell ref=\"A1:B1\"/></mergeCells>");
        b.extra = {{QStringLiteral("xl/charts/chart1.xml"), "<c/>"}, {QStringLiteral("xl/media/image1.png"), "png"}};
        b.extra_types = "<Override PartName=\"/xl/charts/chart1.xml\" "
                        "ContentType=\"application/vnd.openxmlformats-officedocument.drawingml.chart+xml\"/>";
        const ReadBook book = read_workbook(b.save(), {});
        QCOMPARE(book.error, ReadError::None);
        QCOMPARE(book.contents.charts, 1);
        QCOMPARE(book.contents.images, 1);
        QVERIFY(book.contents.merged);
        QVERIFY(book.contents.formatting);
        QVERIFY(!book.contents.macros);
        QVERIFY(!book.contents.printing);
        QVERIFY(!book.contents.protection);
        QVERIFY(book.contents.any());
    }

    void every_part_and_setting_is_accounted_for_data() {
        QTest::addColumn<QString>("part");
        QTest::addColumn<QString>("type");
        QTest::addColumn<QByteArray>("xml"); // of the part, or of the sheet when `part` is empty
        QTest::addColumn<QString>("found");
        const QString office = QStringLiteral("application/vnd.openxmlformats-officedocument.");
        const QString none;
        QTest::newRow("nothing") << none << none << QByteArray() << "";
        QTest::newRow("theme") << "xl/theme/theme1.xml" << office + "theme+xml" << QByteArray("<t/>") << "";
        QTest::newRow("macros") << "xl/vbaProject.bin" << "application/vnd.ms-office.vbaProject" << QByteArray("x")
                                << "macros";
        QTest::newRow("other workbook") << "xl/externalLinks/externalLink1.xml"
                                        << office + "spreadsheetml.externalLink+xml" << QByteArray("<e/>") << "external";
        QTest::newRow("text box") << "xl/drawings/drawing1.xml" << office + "drawing+xml"
                                  << QByteArray("<d:wsDr xmlns:d=\"x\"><d:sp/></d:wsDr>") << "shapes";
        QTest::newRow("only pictures") << "xl/drawings/drawing1.xml" << office + "drawing+xml"
                                       << QByteArray("<d:wsDr xmlns:d=\"x\"><d:pic/></d:wsDr>") << "";
        QTest::newRow("embedded file") << "xl/embeddings/report.docx" << office + "wordprocessingml.document"
                                       << QByteArray("x") << "objects";
        QTest::newRow("printer") << "xl/printerSettings/printerSettings1.bin" << office + "spreadsheetml.printerSettings"
                                 << QByteArray("x") << "printing";
        QTest::newRow("slicer") << "xl/slicers/slicer1.xml" << "application/vnd.ms-excel.slicer+xml" << QByteArray("<s/>")
                                << "other";
        QTest::newRow("unknown") << "xl/new/thing.xyz" << none << QByteArray("x") << "other";
        QTest::newRow("header") << none << none << QByteArray("<headerFooter><oddHeader>&amp;A</oddHeader></headerFooter>")
                                << "printing";
        QTest::newRow("sheet protected") << none << none << QByteArray("<sheetProtection sheet=\"1\"/>") << "protection";
        QTest::newRow("protection switched off") << none << none << QByteArray("<sheetProtection password=\"AB\"/>") << "";
        QTest::newRow("sparklines") << none << none
                                    << QByteArray("<extLst><ext><x14:sparklineGroup xmlns:x14=\"y\"/></ext></extLst>")
                                    << "other";
    }
    void every_part_and_setting_is_accounted_for() {
        QFETCH(QString, part);
        QFETCH(QString, type);
        QFETCH(QByteArray, xml);
        Book b = one_sheet(data("") + (part.isEmpty() ? xml : QByteArray()));
        if (!part.isEmpty()) {
            b.extra = {{part, xml}};
            if (!type.isEmpty())
                b.extra_types = "<Override PartName=\"/" + part.toUtf8() + "\" ContentType=\"" + type.toUtf8() + "\"/>";
        }
        const WorkbookContents c = read_workbook(b.save(), {}).contents;
        QStringList found;
        const QVector<std::pair<const char*, bool>> facts = {
            {"charts", c.charts > 0}, {"images", c.images > 0}, {"macros", c.macros},
            {"external", c.external}, {"shapes", c.shapes},     {"objects", c.objects},
            {"printing", c.printing}, {"protection", c.protection}, {"other", c.other}};
        for (const auto& [name, on] : facts)
            if (on)
                found << QString::fromLatin1(name);
        QTEST(found.join(QLatin1Char(' ')), "found");
    }

    // ── Saving ───────────────────────────────────────────────────────────────

    void nothing_changed_writes_nothing() {
        const Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>")).save());
        const PatchResult r = e.save();
        QVERIFY(!r.changed);
        QVERIFY(r.bytes.isEmpty());
        QVERIFY(r.issues.isEmpty());
    }

    void one_number_changes_one_cell() {
        Book b = one_sheet("<sheetPr><tabColor rgb=\"FFFF0000\"/></sheetPr>" +
                           data("<row r=\"1\" spans=\"1:3\" ht=\"30\" customHeight=\"1\"><c r=\"A1\" s=\"1\"><v>0.125</v></c>"
                                "<c r=\"B1\" t=\"s\" s=\"6\"><v>0</v></c></row>") +
                           "<drawing r:id=\"rId1\"/>");
        b.strings = "<si><t>label</t></si>";
        b.extra = {{QStringLiteral("xl/drawings/drawing1.xml"), "<d/>"}, {QStringLiteral("xl/charts/chart1.xml"), "<c/>"}};
        const QByteArray before = b.save();
        Editing e(before);
        e.set(0, "A1", QStringLiteral("0.5"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(other_changes(before, r.bytes, {QStringLiteral("xl/worksheets/sheet1.xml")}), QString());
        // The style stays: a plain number typed over a percentage is still shown as one.
        QByteArray expected = sheet_xml(before);
        expected.replace("<c r=\"A1\" s=\"1\"><v>0.125</v></c>", "<c r=\"A1\" s=\"1\"><v>0.5</v></c>");
        expected.replace(" spans=\"1:3\"", "");
        QCOMPARE(sheet_xml(r.bytes), expected);
    }

    void new_cells_and_rows_land_in_order() {
        const QByteArray before =
            one_sheet("<dimension ref=\"B2:B4\"/><cols><col min=\"3\" max=\"4\" style=\"3\"/></cols>" +
                      data("<row r=\"2\"><c r=\"B2\"><v>1</v></c></row>"
                           "<row r=\"4\" s=\"2\" customFormat=\"1\"><c r=\"B4\"><v>4</v></c></row>"))
                .save();
        Editing e(before);
        e.set(0, "A2", QStringLiteral("first"));
        e.set(0, "C2", QStringLiteral("9"));
        e.set(0, "B3", QStringLiteral("between"));
        e.set(0, "C4", QStringLiteral("2024-01-15"));
        e.set(0, "D9", QStringLiteral("TRUE"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const QByteArray xml = sheet_xml(r.bytes);
        QVERIFY(xml.contains("<dimension ref=\"A2:D9\"/>"));
        QVERIFY(xml.contains("<row r=\"2\"><c r=\"A2\" t=\"inlineStr\"><is><t xml:space=\"preserve\">first</t></is></c>"
                             "<c r=\"B2\"><v>1</v></c><c r=\"C2\" s=\"3\"><v>9</v></c></row>"));
        QVERIFY(xml.contains("</row><row r=\"3\"><c r=\"B3\" t=\"inlineStr\">"));
        QVERIFY(xml.contains("<c r=\"C4\" s=\"2\"><v>45306</v></c></row>")); // the row's own date format
        QVERIFY(xml.contains("<row r=\"9\"><c r=\"D9\" s=\"3\" t=\"b\"><v>1</v></c></row></sheetData>"));
    }

    void implied_positions_survive_an_insert() {
        const QByteArray before = one_sheet(data("<row><c><v>1</v></c></row><row r=\"3\"><c r=\"B3\"><v>2</v></c><c><v>3</v>"
                                                 "</c></row><row><c><v>4</v></c></row>"))
                                      .save();
        Editing e(before);
        e.set(0, "A2", QStringLiteral("new"));
        e.set(0, "A3", QStringLiteral("new"));
        e.set(0, "A4", QString());
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const ReadBook book = read_workbook(r.bytes, {});
        QCOMPARE(grid_text(book, 0, 0, 0), QStringLiteral("1"));
        QCOMPARE(grid_text(book, 0, 2, 1), QStringLiteral("2"));
        QCOMPARE(grid_text(book, 0, 2, 2), QStringLiteral("3"));
        QCOMPARE(grid_text(book, 0, 3, 0), QString());
    }

    void empty_sheets_can_be_filled() {
        for (const QByteArray& empty : {QByteArray("<sheetData/>"), data(""), data("<row r=\"2\" ht=\"20\"/>")}) {
            Editing e(one_sheet(empty).save());
            e.set(0, "B2", QStringLiteral("5"));
            const PatchResult r = e.save();
            QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
            QCOMPARE(grid_text(read_workbook(r.bytes, {}), 0, 1, 1), QStringLiteral("5"));
        }
    }

    void text_survives_exactly_data() {
        QTest::addColumn<QString>("typed");
        QTest::newRow("markup") << "a < b & \"c\" > 'd'";
        QTest::newRow("spaces") << "  spaced  out  ";
        QTest::newRow("line breaks") << "one\ntwo\r\nthree\ttab";
        QTest::newRow("control character") << QStringLiteral("a") + QChar(0x01) + QStringLiteral("b");
        QTest::newRow("looks like an escape") << "_x0041_ stays";
        QTest::newRow("other scripts") << QString::fromUtf8("\u20B9 \u4E2D\u6587 \U0001F4C8");
        QTest::newRow("forced") << "'=not a formula";
        QTest::newRow("number kept as text") << "'00123";
    }
    void text_survives_exactly() {
        QFETCH(QString, typed);
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>")).save());
        e.set(0, "A1", typed);
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(grid_text(read_workbook(r.bytes, {}), 0, 0, 0), typed);
    }

    void number_formats_follow_what_was_typed() {
        const QByteArray before = one_sheet(data("<row r=\"1\"><c r=\"A1\" s=\"6\" t=\"inlineStr\"><is><t>x</t></is></c>"
                                                 "<c r=\"B1\" s=\"1\"><v>0.1</v></c><c r=\"C1\" s=\"2\"><v>45306</v></c>"
                                                 "<c r=\"D1\" s=\"3\"><v>5</v></c><c r=\"E1\" s=\"2\"><v>45306</v></c>"
                                                 "<c r=\"F1\" s=\"3\"><v>5</v></c></row>"))
                                      .save();
        Editing e(before);
        e.set(0, "A1", QStringLiteral("12.5%"));      // bold, quoted text → bold percentage
        e.set(0, "B1", QStringLiteral("20%"));        // already a percentage: the file's own format stays
        e.set(0, "C1", QStringLiteral("2024-02-01")); // already a date
        e.set(0, "D1", QStringLiteral("\u20AC5"));    // euros must not be shown as dollars
        e.set(0, "E1", QStringLiteral("7"));          // a plain number where a date was
        e.set(0, "F1", QStringLiteral("$6.00"));
        e.set(0, "G1", QStringLiteral("99.9%")); // same format as A1, other base style
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const QByteArray xml = sheet_xml(r.bytes);
        const QByteArray styles = part(r.bytes, "xl/styles.xml");
        QVERIFY(xml.contains("<c r=\"B1\" s=\"1\"><v>0.2</v></c><c r=\"C1\" s=\"2\"><v>45323</v></c>"));
        QVERIFY(xml.contains("<c r=\"F1\" s=\"3\"><v>6</v></c>"));
        QVERIFY(xml.contains("<c r=\"A1\" s=\"8\"><v>0.125</v></c>"));
        QVERIFY(styles.contains("<cellXfs count=\"12\">"));
        QVERIFY(styles.contains("<xf numFmtId=\"164\" fontId=\"1\" applyNumberFormat=\"1\"/>")); // bold kept, 0.0% reused
        const ReadBook book = read_workbook(r.bytes, {});
        QCOMPARE(grid_text(book, 0, 0, 0), QStringLiteral("12.5%"));
        QCOMPARE(grid_text(book, 0, 0, 3), QStringLiteral("\u20AC5"));
        QCOMPARE(grid_text(book, 0, 0, 4), QStringLiteral("7"));
        QCOMPARE(grid_text(book, 0, 0, 6), QStringLiteral("99.9%"));
        QCOMPARE(other_changes(before, r.bytes, {"xl/worksheets/sheet1.xml", "xl/styles.xml"}), QString());
    }

    void clearing_a_cell_keeps_its_look() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\" s=\"1\"><v>1</v></c><c r=\"B1\"><v>2</v></c><c r=\"C1\"><v>3</v></c>"
                                 "</row>"))
                      .save());
        e.set(0, "A1", QString());
        e.set(0, "B1", QString());
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QVERIFY(sheet_xml(r.bytes).contains("<row r=\"1\"><c r=\"A1\" s=\"1\"/><c r=\"C1\"><v>3</v></c></row>"));
    }

    void outdated_results_are_replaced_or_dropped() {
        Book b;
        b.names = {QStringLiteral("Sheet1"), QStringLiteral("Other")};
        b.sheets = {data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><f>A1*2</f><v>2</v></c>"
                         "<c r=\"C1\"><f>B1+1</f><v>3</v></c><c r=\"D1\"><f>Rate*2</f><v>10</v></c>"
                         "<c r=\"E1\"><v>5</v></c><c r=\"F1\"><f>E1*3</f><v>15</v></c>"
                         "<c r=\"G1\"><f>SUM(Other!A1:A3)</f><v>6</v></c><c r=\"H1\"><f>INDIRECT(\"E1\")</f><v>5</v></c>"
                         "<c r=\"I1\"><f>Limit+1</f><v>100</v></c></row>"),
                    data("<row r=\"1\"><c r=\"A1\"><f>Sheet1!C1</f><v>3</v></c><c r=\"A2\"/></row>"
                         "<row r=\"5\"><c r=\"A5\"><f>SUM(A2:A3)</f><v>0</v></c></row>")};
        b.after_sheets = "<definedNames><definedName name=\"Rate\">Sheet1!$A$1</definedName>"
                         "<definedName name=\"Limit\">Sheet1!$E$1</definedName></definedNames><calcPr calcId=\"191029\"/>";
        b.extra = {{QStringLiteral("xl/calcChain.xml"), "<calcChain/>"}};
        const QByteArray before = b.save();
        // A2 in the row of A1 is not where it says: take it out again, the case is about results.
        Book sound = b;
        sound.sheets[1].replace("<c r=\"A2\"/>", "");
        Editing e(sound.save());
        e.set(0, "A1", QStringLiteral("10"));
        e.result(0, 0, 1, formula::Value::num(20));
        e.result(0, 0, 2, formula::Value::num(21));
        e.result(0, 0, 5, formula::Value::num(999)); // not affected: must not be used
        e.result(0, 0, 6, formula::Value::num(21));
        e.result(1, 0, 0, formula::Value::num(21));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const QByteArray xml = sheet_xml(r.bytes);
        QVERIFY(xml.contains("<c r=\"B1\"><f>A1*2</f><v>20</v></c><c r=\"C1\"><f>B1+1</f><v>21</v></c>"));
        QVERIFY(xml.contains("<c r=\"D1\"><f>Rate*2</f></c>")); // depends on A1 through a name, and nobody worked it out
        QVERIFY(xml.contains("<c r=\"F1\"><f>E1*3</f><v>15</v></c>"));
        QVERIFY(xml.contains("<c r=\"G1\"><f>SUM(Other!A1:A3)</f><v>21</v></c>"));
        QVERIFY(xml.contains("<c r=\"H1\"><f>INDIRECT(\"E1\")</f></c>")); // could read anything
        QVERIFY(xml.contains("<c r=\"I1\"><f>Limit+1</f><v>100</v></c>"));
        QVERIFY(sheet_xml(r.bytes, 2).contains("<c r=\"A1\"><f>Sheet1!C1</f><v>21</v></c>"));
        QVERIFY(sheet_xml(r.bytes, 2).contains("<f>SUM(A2:A3)</f><v>0</v>"));
        QVERIFY(part(r.bytes, "xl/workbook.xml").contains("<calcPr calcId=\"191029\" fullCalcOnLoad=\"1\"/>"));
        QVERIFY(!before.isEmpty());
    }

    void a_result_built_on_an_unknown_one_is_not_trusted() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><f>MYSTERY(A1)</f><v>2</v></c>"
                                 "<c r=\"C1\"><f>B1+1</f><v>3</v></c></row>"))
                      .save());
        e.set(0, "A1", QStringLiteral("10"));
        e.result(0, 0, 2, formula::Value::num(3)); // worked out from the old value of B1
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(r.left_to_excel, 2);
        QVERIFY(sheet_xml(r.bytes).contains("<c r=\"B1\"><f>MYSTERY(A1)</f></c><c r=\"C1\"><f>B1+1</f></c>"));
        QVERIFY(part(r.bytes, "xl/workbook.xml").contains("</sheets><calcPr fullCalcOnLoad=\"1\"/>"));
    }

    void typed_formulas() {
        Book b = one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><v>2</v></c></row>"));
        b.extra = {{QStringLiteral("xl/calcChain.xml"), "<calcChain/>"}};
        b.extra_types = "<Override PartName=\"/xl/calcChain.xml\" ContentType=\"application/vnd.openxmlformats-"
                        "officedocument.spreadsheetml.calcChain+xml\"/>";
        b.extra_rels = "<Relationship Id=\"rId92\" Type=\"" + kRel + "/calcChain\" Target=\"calcChain.xml\"/>";
        const QByteArray before = b.save();
        Editing e(before);
        e.set(0, "C1", QStringLiteral("=avg(A1:B1)"));
        e.set(0, "D1", QStringLiteral("=\"a<b\""));
        e.set(0, "E1", QStringLiteral("=SUM(A1:B1")); // never a formula Excel could load
        e.set(0, "F1", QStringLiteral("=1/0"));
        e.result(0, 0, 2, formula::Value::num(1.5));
        e.result(0, 0, 3, formula::Value::str(QStringLiteral("a<b")));
        e.result(0, 0, 5, formula::Value::err(formula::errors::div0()));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const QByteArray xml = sheet_xml(r.bytes);
        QVERIFY(xml.contains("<c r=\"C1\"><f>AVERAGE(A1:B1)</f><v>1.5</v></c>"));
        QVERIFY(xml.contains("<c r=\"D1\" t=\"str\"><f>&quot;a&lt;b&quot;</f><v>a&lt;b</v></c>"));
        QVERIFY(xml.contains("<c r=\"E1\" t=\"inlineStr\"><is><t xml:space=\"preserve\">=SUM(A1:B1</t></is></c>"));
        QVERIFY(xml.contains("<c r=\"F1\" t=\"e\"><f>1/0</f><v>#DIV/0!</v></c>"));
        QCOMPARE(r.formulas_as_text.size(), 1);
        QCOMPARE(r.formulas_as_text.first().col, 4);
        // The list of formula cells would no longer match: Excel rebuilds it.
        QVERIFY(part(r.bytes, "xl/calcChain.xml").isEmpty());
        QVERIFY(!part(r.bytes, "[Content_Types].xml").contains("calcChain"));
        QVERIFY(!part(r.bytes, "xl/_rels/workbook.xml.rels").contains("calcChain"));
        QVERIFY(part(r.bytes, "xl/_rels/workbook.xml.rels").contains("rId91"));
    }

    void changing_the_first_cell_of_a_shared_formula() {
        const QByteArray before =
            one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\" s=\"3\"><f t=\"shared\" ref=\"B1:B3\" si=\"0\">"
                           "A1*$A$1</f><v>1</v></c></row><row r=\"2\"><c r=\"A2\"><v>2</v></c><c r=\"B2\" s=\"3\"><f "
                           "t=\"shared\" si=\"0\"/><v>2</v></c></row><row r=\"3\"><c r=\"A3\"><v>3</v></c><c r=\"B3\"><f "
                           "t=\"shared\" si=\"0\"/><v>3</v></c></row>"))
                .save();
        Editing e(before);
        e.set(0, "B1", QStringLiteral("7"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const QByteArray xml = sheet_xml(r.bytes);
        QVERIFY(xml.contains("<c r=\"B1\" s=\"3\"><v>7</v></c>"));
        QVERIFY(xml.contains("<c r=\"B2\" s=\"3\"><f>A2*$A$1</f><v>2</v></c>"));
        QVERIFY(xml.contains("<c r=\"B3\"><f>A3*$A$1</f><v>3</v></c>"));

        // Any other cell of the group leaves the rest alone.
        Editing other(before);
        other.set(0, "B2", QStringLiteral("7"));
        const PatchResult r2 = other.save();
        QVERIFY2(r2.issues.isEmpty(), qPrintable(problems(r2)));
        QVERIFY(sheet_xml(r2.bytes).contains("<f t=\"shared\" si=\"0\"/><v>3</v>"));
        QVERIFY(sheet_xml(r2.bytes).contains("ref=\"B1:B3\" si=\"0\">A1*$A$1</f>"));
    }

    void an_array_formula_reached_by_a_change_keeps_no_old_numbers() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"C1\"><f t=\"array\" ref=\"C1:C2\">A1:A2*2</f>"
                                 "<v>2</v></c></row><row r=\"2\"><c r=\"A2\"><v>2</v></c><c r=\"C2\" s=\"3\"><v>4</v></c>"
                                 "</row>"))
                      .save());
        e.set(0, "A1", QStringLiteral("5"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(r.left_to_excel, 1);
        QVERIFY(sheet_xml(r.bytes).contains("<c r=\"C1\"><f t=\"array\" ref=\"C1:C2\">A1:A2*2</f></c>"));
        QVERIFY(sheet_xml(r.bytes).contains("<c r=\"C2\" s=\"3\"></c>"));

        // The grid still shows the old numbers. The next save must neither take them for a change
        // nor trust what is worked out from them.
        e.file.bytes = r.bytes;
        e.file.text = r.text;
        QVERIFY(!e.save().changed);
        e.set(0, "D1", QStringLiteral("=C1+1"));
        e.result(0, 0, 3, formula::Value::num(3));
        const PatchResult next = e.save();
        QVERIFY2(next.issues.isEmpty(), qPrintable(problems(next)));
        QCOMPARE(next.left_to_excel, 1);
        QVERIFY(sheet_xml(next.bytes).contains("<c r=\"D1\"><f>C1+1</f></c>"));
        QVERIFY(sheet_xml(next.bytes).contains("<c r=\"A1\"><v>5</v></c>"));
    }

    void the_saved_text_is_the_start_of_the_next_save() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>")).save());
        e.set(0, "A2", QStringLiteral("=SUM(A1")); // stored as text
        e.set(0, "B1", QStringLiteral("007"));
        const PatchResult first = e.save();
        QVERIFY2(first.issues.isEmpty(), qPrintable(problems(first)));
        QCOMPARE(first.formulas_as_text.size(), 1);
        QCOMPARE(grid_text(read_workbook(first.bytes, {}), 0, 0, 1), QStringLiteral("007"));
        e.file.bytes = first.bytes;
        e.file.text = first.text;
        e.set(0, "A1", QStringLiteral("2"));
        const PatchResult second = e.save();
        QVERIFY2(second.issues.isEmpty(), qPrintable(problems(second)));
        const ReadBook book = read_workbook(second.bytes, {});
        QCOMPARE(grid_text(book, 0, 0, 0), QStringLiteral("2"));
        QCOMPARE(grid_text(book, 0, 1, 0), QStringLiteral("'=SUM(A1"));
        QCOMPARE(grid_text(book, 0, 0, 1), QStringLiteral("007"));
    }

    void sheets_no_workbook_can_hold() {
        Editing e(one_sheet(data("")).save());
        e.grid[0].cells = {QVector<QString>(16384, QStringLiteral("x"))};
        QVERIFY(e.save().issues.isEmpty());
        e.grid[0].cells = {QVector<QString>(16385, QStringLiteral("x"))};
        QCOMPARE(e.save().issues.first().problem, PatchProblem::SheetTooLarge);
        GridSheet tall;
        tall.name = QStringLiteral("Tall");
        tall.cells = QVector<QVector<QString>>(1048577);
        const PatchResult r = new_workbook({tall}, false);
        QVERIFY(r.bytes.isEmpty());
        QCOMPARE(r.issues.first().problem, PatchProblem::SheetTooLarge);
    }

    void changes_that_would_damage_the_file_are_refused_data() {
        QTest::addColumn<QString>("cell");
        QTest::addColumn<QString>("typed");
        QTest::addColumn<int>("problem"); // -1 = allowed
        QTest::newRow("array member") << "A2" << "5" << static_cast<int>(PatchProblem::ArrayFormula);
        QTest::newRow("array cleared") << "A1" << "" << static_cast<int>(PatchProblem::ArrayFormula);
        QTest::newRow("under a merged cell") << "D1" << "hidden" << static_cast<int>(PatchProblem::MergedCell);
        QTest::newRow("merged cell itself") << "C1" << "shown" << -1;
        QTest::newRow("table heading") << "C5" << "New" << static_cast<int>(PatchProblem::TableHeading);
        QTest::newRow("table total") << "D8" << "9" << static_cast<int>(PatchProblem::TableHeading);
        QTest::newRow("table row") << "D6" << "9" << -1;
        QTest::newRow("pivot table") << "G2" << "9" << static_cast<int>(PatchProblem::PivotTable);
        QTest::newRow("pivot filter") << "G10" << "9" << static_cast<int>(PatchProblem::PivotTable);
        QTest::newRow("beside the pivot") << "K10" << "9" << -1;
    }
    void changes_that_would_damage_the_file_are_refused() {
        QFETCH(QString, cell);
        QFETCH(QString, typed);
        QFETCH(int, problem);
        Book b = one_sheet(data("<row r=\"1\"><c r=\"A1\"><f t=\"array\" ref=\"A1:A3\">ROW(1:3)</f><v>1</v></c>"
                                "<c r=\"C1\" t=\"inlineStr\"><is><t>wide</t></is></c></row>"
                                "<row r=\"2\"><c r=\"A2\"><v>2</v></c></row><row r=\"3\"><c r=\"A3\"><v>3</v></c></row>"
                                "<row r=\"5\"><c r=\"C5\" t=\"inlineStr\"><is><t>Name</t></is></c><c r=\"D5\" t=\"inlineStr\">"
                                "<is><t>Amount</t></is></c></row><row r=\"8\"><c r=\"D8\"><v>3</v></c></row>") +
                           "<mergeCells count=\"1\"><mergeCell ref=\"C1:E1\"/></mergeCells>");
        b.sheet_rels[0] = "<Relationship Id=\"rId1\" Type=\"" + kRel + "/table\" Target=\"../tables/table1.xml\"/>" +
                          "<Relationship Id=\"rId2\" Type=\"" + kRel + "/pivotTable\" Target=\"../pivotTables/p1.xml\"/>" +
                          "<Relationship Id=\"rId3\" Type=\"" + kRel + "/pivotTable\" Target=\"../pivotTables/p2.xml\"/>";
        b.extra = {{QStringLiteral("xl/tables/table1.xml"),
                    "<table xmlns=\"" + kMain + "\" displayName=\"T\" ref=\"C5:D8\" totalsRowCount=\"1\"/>"},
                   {QStringLiteral("xl/pivotTables/p1.xml"),
                    "<pivotTableDefinition xmlns=\"" + kMain + "\"><location ref=\"G1:H4\"/></pivotTableDefinition>"},
                   {QStringLiteral("xl/pivotTables/p2.xml"),
                    "<pivotTableDefinition xmlns=\"" + kMain +
                        "\"><location ref=\"G12:H15\" rowPageCount=\"1\"/></pivotTableDefinition>"}};
        Editing e(b.save());
        e.set(0, cell.toLatin1().constData(), typed);
        const PatchResult r = e.save();
        QVERIFY(r.changed);
        if (problem < 0) {
            QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
            QVERIFY(!r.bytes.isEmpty());
            return;
        }
        QVERIFY(r.bytes.isEmpty());
        QCOMPARE(r.issues.size(), 1);
        QCOMPARE(static_cast<int>(r.issues.first().problem), problem);
        QCOMPARE(formula::cell_label(r.issues.first().where.row, r.issues.first().where.col), cell);
    }

    void moved_renamed_and_missing_sheets_are_refused() {
        Book b;
        b.names = {QStringLiteral("One"), QStringLiteral("Two")};
        b.sheets = {data("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>"), data("")};
        const Editing start(b.save());
        auto first = [](const Editing& e) {
            const PatchResult r = e.save();
            return r.issues.isEmpty() || !r.bytes.isEmpty() ? PatchProblem::ReadBack : r.issues.first().problem;
        };
        Editing moved = start;
        moved.grid[0].moved = true;
        QVERIFY(!moved.save().changed); // rows went in and out again: the text is the same
        moved.set(0, "A2", QStringLiteral("2"));
        QCOMPARE(first(moved), PatchProblem::CellsMoved);
        Editing renamed = start;
        renamed.grid[1].name = QStringLiteral("Second");
        QCOMPARE(first(renamed), PatchProblem::SheetRenamed);
        Editing removed = start;
        removed.grid.removeLast();
        QCOMPARE(first(removed), PatchProblem::SheetRemoved);
        Editing reordered = start;
        reordered.grid.swapItemsAt(0, 1);
        QCOMPARE(first(reordered), PatchProblem::SheetsReordered);

        Book signed_book = b;
        signed_book.extra = {{QStringLiteral("_xmlsignatures/sig1.xml"), "<s/>"}};
        Editing signature(signed_book.save());
        QVERIFY(!signature.save().changed);
        signature.set(0, "A1", QStringLiteral("2"));
        QCOMPARE(first(signature), PatchProblem::Signed);
    }

    void sheets_can_be_added() {
        Book b = one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>4</v></c></row>"));
        b.names = {QStringLiteral("Data")};
        const QByteArray before = b.save();
        Editing e(before);
        GridSheet extra;
        extra.name = QStringLiteral("R&D <1>");
        extra.cells = {{QStringLiteral("Total"), QStringLiteral("=Data!A1*2")}, {}, {QString(), QStringLiteral("15%")}};
        extra.results.insert(sheet_cell_key(0, 1), formula::Value::num(8));
        e.grid.append(extra);
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const ReadBook book = read_workbook(r.bytes, {});
        QCOMPARE(book.sheets.size(), 2);
        QCOMPARE(book.sheets[1].name, extra.name);
        QCOMPARE(grid_text(book, 1, 0, 1), QStringLiteral("=Data!A1*2"));
        QCOMPARE(book.sheets[1].notes.cached.value(sheet_cell_key(0, 1)), QStringLiteral("8"));
        QCOMPARE(grid_text(book, 1, 2, 1), QStringLiteral("15%"));
        QCOMPARE(sheet_xml(r.bytes), sheet_xml(before));
        QVERIFY(part(r.bytes, "xl/workbook.xml").contains("sheetId=\"2\" r:id=\"rId2\"/></sheets>"));
        QVERIFY(part(r.bytes, "[Content_Types].xml").contains("/xl/worksheets/sheet2.xml"));
    }

    void rows_that_were_not_loaded_stay() {
        QByteArray rows;
        for (int r = 1; r <= 30; ++r)
            rows += "<row r=\"" + QByteArray::number(r) + "\"><c r=\"A" + QByteArray::number(r) + "\"><v>" +
                    QByteArray::number(r) + "</v></c><c r=\"H" + QByteArray::number(r) + "\"><f>A" +
                    QByteArray::number(r) + "+A1</f><v>" + QByteArray::number(r + 1) + "</v></c></row>";
        Editing e(one_sheet(data(rows)).save(), {10, 5});
        QVERIFY(e.file.truncated.first());
        e.set(0, "A5", QStringLiteral("500"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        const ReadBook all = read_workbook(r.bytes, {});
        QCOMPARE(all.sheets[0].cells.size(), 30);
        QCOMPARE(grid_text(all, 0, 29, 0), QStringLiteral("30"));
        QCOMPARE(grid_text(all, 0, 4, 0), QStringLiteral("500"));
        QCOMPARE(all.sheets[0].notes.cached.value(sheet_cell_key(29, 7)), QStringLiteral("31"));
        QVERIFY(!all.sheets[0].notes.cached.contains(sheet_cell_key(4, 7))); // outdated, and never loaded

        Editing over(e.file.bytes, {10, 5});
        over.set(0, "A12", QStringLiteral("typed over row 12"));
        const PatchResult refused = over.save();
        QVERIFY(refused.bytes.isEmpty());
        QCOMPARE(refused.issues.first().problem, PatchProblem::BeyondLoaded);
    }

    void workbooks_that_count_from_1904() {
        Book b = one_sheet(data("<row r=\"1\"><c r=\"A1\" s=\"2\"><v>43844</v></c><c r=\"B1\"><f>A1+1</f><v>43845</v></c>"
                                "</row>"));
        b.workbook_pr = "<workbookPr date1904=\"1\"/>";
        Editing e(b.save());
        QCOMPARE(e.grid[0].cells[0][0], QStringLiteral("2024-01-15"));
        e.set(0, "A1", QStringLiteral("2024-01-16"));
        e.result(0, 0, 1, formula::Value::num(45308)); // counted from 1900
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QVERIFY(sheet_xml(r.bytes).contains("<c r=\"A1\" s=\"2\"><v>43845</v></c><c r=\"B1\"><f>A1+1</f></c>"));
    }

    void prefixed_parts_get_prefixed_cells() {
        Book b;
        b.sheets = {kHead + "<x:worksheet xmlns:x=\"" + kMain +
                    "\"><x:sheetData><x:row r=\"1\"><x:c r=\"A1\"><x:v>1</x:v></x:c></x:row></x:sheetData></x:worksheet>"};
        Editing e(b.save());
        e.set(0, "A1", QStringLiteral("text"));
        e.set(0, "B2", QStringLiteral("=A1"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QVERIFY(sheet_xml(r.bytes).contains("<x:c r=\"A1\" t=\"inlineStr\"><x:is><x:t xml:space=\"preserve\">text</x:t>"));
        QVERIFY(sheet_xml(r.bytes).contains("<x:row r=\"2\"><x:c r=\"B2\"><x:f>A1</x:f></x:c></x:row>"));
    }

    void cells_that_are_out_of_order_are_not_touched() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"B1\"><v>1</v></c><c r=\"A1\"><v>2</v></c></row>")).save());
        QCOMPARE(e.grid[0].cells[0][0], QStringLiteral("2")); // still readable
        e.set(0, "A1", QStringLiteral("3"));
        const PatchResult r = e.save();
        QVERIFY(r.bytes.isEmpty());
        QCOMPARE(r.issues.first().problem, PatchProblem::Layout);
    }

    void a_wrong_copy_is_noticed() {
        Editing e(one_sheet(data("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><v>2</v></c></row>")).save());
        QString why;
        QVERIFY(reads_back_as(e.file.bytes, e.grid, {}, &why));
        e.set(0, "B1", QStringLiteral("3"));
        QVERIFY(!reads_back_as(e.file.bytes, e.grid, {}, &why));
        QVERIFY(why.contains(QLatin1String("Sheet1!B1")));
        QVERIFY(!reads_back_as(e.file.bytes.left(100), e.grid, {}, &why));
    }

    // ── New workbooks ────────────────────────────────────────────────────────

    void a_new_workbook_holds_what_the_grid_shows() {
        GridSheet s;
        s.name = QStringLiteral("Plan");
        s.cells = {{QStringLiteral("Item"), QStringLiteral("2026"), QStringLiteral("When")},
                   {QStringLiteral("Rent"), QStringLiteral("$1,234.50"), QStringLiteral("2026-03-31")},
                   {QStringLiteral("Growth"), QStringLiteral("12.5%"), QStringLiteral("2026-03-31 09:30:00.250")},
                   {QStringLiteral("Total"), QStringLiteral("=SUM(B2:B3)"), QStringLiteral("=MAX(C2:C3)")},
                   {QStringLiteral("'00123"), QStringLiteral("=stdev.s(B2:B3)"), QStringLiteral("=SUM(B2:B3")}};
        s.results.insert(sheet_cell_key(3, 1), formula::Value::num(1234.625));
        s.results.insert(sheet_cell_key(3, 2), formula::Value::num(46112));
        s.dates.insert(sheet_cell_key(3, 2));
        const PatchResult r = new_workbook({s}, false);
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(r.formulas_as_text.size(), 1);
        QCOMPARE(r.left_to_excel, 1);
        const QByteArray xml = sheet_xml(r.bytes);
        QVERIFY(xml.contains("<cols><col min=\"1\" max=\"1\" width=\"10\" customWidth=\"1\"/>"));
        QVERIFY(xml.contains("<row r=\"1\"><c r=\"A1\" s=\"1\" t=\"inlineStr\">"));
        QVERIFY(xml.contains("<c r=\"B1\" s=\"1\"><v>2026</v></c>")); // a year in the heading stays a number
        QVERIFY(xml.contains("<c r=\"A2\" s=\"2\" t=\"inlineStr\">"));
        QVERIFY(xml.contains("<f>_xlfn.STDEV.S(B2:B3)</f></c>"));
        const ReadBook book = read_workbook(r.bytes, {});
        QCOMPARE(book.error, ReadError::None);
        QCOMPARE(grid_text(book, 0, 1, 1), QStringLiteral("$1,234.50"));
        QCOMPARE(grid_text(book, 0, 1, 2), QStringLiteral("2026-03-31"));
        QCOMPARE(grid_text(book, 0, 2, 1), QStringLiteral("12.5%"));
        QCOMPARE(grid_text(book, 0, 2, 2), QStringLiteral("2026-03-31 09:30:00.250"));
        QCOMPARE(grid_text(book, 0, 4, 0), QStringLiteral("'00123"));
        QCOMPARE(grid_text(book, 0, 4, 2), QStringLiteral("'=SUM(B2:B3"));
        QCOMPARE(book.sheets[0].notes.cached.value(sheet_cell_key(3, 1)), QStringLiteral("1234.625"));
        QCOMPARE(book.sheets[0].notes.cached.value(sheet_cell_key(3, 2)), QStringLiteral("2026-03-31"));
        // Nothing in it is lost when it is created again, until another program restyles it.
        QVERIFY(!book.contents.any());
        ZipPackage zip;
        zip.load(r.bytes);
        zip.set_part(QStringLiteral("xl/styles.xml"),
                     zip.part(QStringLiteral("xl/styles.xml")).replace("FFD97706", "FF00FF00"));
        QVERIFY(read_workbook(zip.save(), {}).contents.formatting);
    }

    void a_new_workbook_can_be_edited_in_place() {
        GridSheet a;
        a.name = QStringLiteral("A");
        a.cells = {{QStringLiteral("x"), QStringLiteral("1")}};
        GridSheet empty;
        empty.name = QStringLiteral("Empty one");
        const PatchResult made = new_workbook({a, empty}, false);
        QVERIFY2(made.issues.isEmpty(), qPrintable(problems(made)));
        Editing e(made.bytes);
        QCOMPARE(e.grid.size(), 2);
        e.set(0, "B1", QStringLiteral("5%"));
        e.set(1, "A1", QStringLiteral("='A'!B1"));
        const PatchResult r = e.save();
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QVERIFY(!read_workbook(r.bytes, {}).contents.any());
        QCOMPARE(grid_text(read_workbook(r.bytes, {}), 1, 0, 0), QStringLiteral("='A'!B1"));
    }

    void a_new_workbook_keeps_values_it_cannot_calculate() {
        GridSheet s;
        s.name = QStringLiteral("S");
        s.cells = {{QStringLiteral("=SUM(Sales[Amount])"), QStringLiteral("=Rate*2"), QStringLiteral("=XLOOKUP(1,A:A,B:B)"),
                    QStringLiteral("=ROW(A1:A3)"), QStringLiteral("=Rate*3")}};
        const char* stored[] = {"1,200", "'n/a", "7", "1"};
        for (int c = 0; c < 4; ++c)
            s.stand_ins.insert(sheet_cell_key(0, c), QString::fromLatin1(stored[c]));
        s.stored_only.insert(sheet_cell_key(0, 0));
        s.stored_only.insert(sheet_cell_key(0, 3)); // an array formula in the file it came from
        const PatchResult r = new_workbook({s}, true);
        QVERIFY2(r.issues.isEmpty(), qPrintable(problems(r)));
        QCOMPARE(r.formulas_as_values.size(), 3);
        QVERIFY(r.formulas_as_text.isEmpty());
        const ReadBook book = read_workbook(r.bytes, {});
        QCOMPARE(grid_text(book, 0, 0, 0), QStringLiteral("1,200"));
        QCOMPARE(grid_text(book, 0, 0, 1), QStringLiteral("n/a"));
        QCOMPARE(grid_text(book, 0, 0, 2), QStringLiteral("=XLOOKUP(1,A:A,B:B)"));
        QCOMPARE(book.sheets[0].notes.cached.value(sheet_cell_key(0, 2)), QStringLiteral("7"));
        QCOMPARE(grid_text(book, 0, 0, 3), QStringLiteral("1"));
        QCOMPARE(grid_text(book, 0, 0, 4), QStringLiteral("=Rate*3")); // typed here, never had a value

        // Once something has changed, a stored value may be outdated: the formula goes without one.
        const PatchResult later = new_workbook({s}, false);
        QCOMPARE(later.left_to_excel, 2);
        const ReadBook edited = read_workbook(later.bytes, {});
        QCOMPARE(grid_text(edited, 0, 0, 2), QStringLiteral("=XLOOKUP(1,A:A,B:B)"));
        QVERIFY(!edited.sheets[0].notes.cached.contains(sheet_cell_key(0, 2)));
    }

    void sheet_names() {
        QVERIFY(is_legal_sheet_name(QStringLiteral("Q1 'plan' (2026)")));
        for (const char* bad : {"", "  ", "a/b", "what?", "[1]", "a:b", "'x", "x'", "history",
                                "12345678901234567890123456789012"})
            QVERIFY2(!is_legal_sheet_name(QString::fromLatin1(bad)), bad);
        QCOMPARE(legal_sheet_name(QStringLiteral("sales/2026: [all]"), {}), QStringLiteral("sales_2026_ _all_"));
        QCOMPARE(legal_sheet_name(QStringLiteral("''"), {}), QStringLiteral("Sheet"));
        QCOMPARE(legal_sheet_name(QStringLiteral("Data"), {QStringLiteral("data"), QStringLiteral("DATA_2")}),
                 QStringLiteral("Data_3"));
        const QString longest(31, QLatin1Char('n'));
        QCOMPARE(legal_sheet_name(longest + QStringLiteral("nnn"), {longest}), QString(29, QLatin1Char('n')) + "_2");
        for (const char* odd : {"a'b'c'", "x\ty", "*", "History", "    "})
            QVERIFY(is_legal_sheet_name(legal_sheet_name(QString::fromLatin1(odd), {})));
    }

    void text_no_workbook_can_hold() {
        GridSheet s;
        s.name = QStringLiteral("S");
        s.cells = {{QString(32767, QLatin1Char('x')), QString(32768, QLatin1Char('x')),
                    QLatin1Char('\'') + QString(32767, QLatin1Char('x'))}};
        const QVector<CellAddress> found = cells_too_long({s});
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().col, 1);
    }
};

QTEST_APPLESS_MAIN(TstXlsxFile)
#include "tst_xlsx_file.moc"

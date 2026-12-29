// tst_spreadsheet_file — src/screens/excel/SpreadsheetFile.{h,cpp}, SheetRecovery.{h,cpp} and
// FilePlaces.h: opening a spreadsheet, what a save would write and lose, and the recovery copy.
//
// Qt Core and zlib only.

#include "screens/excel/FilePlaces.h"
#include "screens/excel/SheetRecovery.h"
#include "screens/excel/SpreadsheetFile.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace fincept::screens;
using xlsx::GridSheet;
using xlsx::PatchProblem;

namespace {

using Rows = QVector<QVector<QString>>;

/// What the screen hands to a save.
QVector<GridSheet> grid_of(const QVector<SheetState>& sheets) {
    QVector<GridSheet> out;
    for (const SheetState& s : sheets) {
        GridSheet g;
        g.name = s.name;
        g.source = s.source;
        g.moved = s.rows.moved() || s.cols.moved();
        g.columns_moved = s.cols.moved();
        g.cells = s.cells;
        g.stand_ins = s.notes.cached;
        g.stored_only = s.notes.stored_only;
        out.append(g);
    }
    return out;
}

GridSheet new_sheet(const char* name, const Rows& cells) {
    GridSheet g;
    g.name = QString::fromLatin1(name);
    g.cells = cells;
    return g;
}

/// A workbook of ours, optionally given something the grid does not show.
QByteArray workbook(const QVector<GridSheet>& sheets, bool with_macros = false) {
    const xlsx::PatchResult r = xlsx::new_workbook(sheets, false);
    if (!with_macros)
        return r.bytes;
    xlsx::ZipPackage zip;
    zip.load(r.bytes);
    zip.set_part(QStringLiteral("xl/vbaProject.bin"), "macros");
    QByteArray types = zip.part(QStringLiteral("[Content_Types].xml"));
    types.replace("</Types>", "<Default Extension=\"bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/></Types>");
    zip.set_part(QStringLiteral("[Content_Types].xml"), types);
    return zip.save();
}

QString cell(const QVector<SheetState>& sheets, int sheet, int row, int col) {
    return sheets.value(sheet).cells.value(row).value(col);
}

} // namespace

class TstSpreadsheetFile : public QObject {
    Q_OBJECT

  private slots:
    // ── Rows and columns ─────────────────────────────────────────────────────

    void places_notice_what_moved() {
        FilePlaces p(5);
        QVERIFY(!p.moved());
        p.insert(5, 2); // behind everything
        p.insert(90, 1);
        QVERIFY(!p.moved());
        p.insert(2, 1);
        QVERIFY(p.moved());
        QCOMPARE(p.remove(2, 1), QVector<int>({-1})); // and out again
        QVERIFY(!p.moved());
        const QVector<int> last = p.remove(4, 3); // the last row: the others stay where they are
        QCOMPARE(last, QVector<int>({4}));
        QVERIFY(!p.moved());
        p.put_back(4, last);
        const QVector<int> second = p.remove(1, 1);
        QVERIFY(p.moved());
        p.insert(1, 1); // a blank row in its place
        QVERIFY(!p.moved());
        p.remove(1, 1);
        p.put_back(1, second);
        QCOMPARE(p.places(), FilePlaces(5).places());
        QVERIFY(!FilePlaces().moved());
        QVERIFY(p.remove(9, 1).isEmpty());
    }

    void rows_that_were_not_loaded_would_move_too() {
        FilePlaces p(5, true);
        const QVector<int> last = p.remove(4, 1);
        QVERIFY(p.moved());
        p.put_back(4, last);
        QVERIFY(!p.moved());
        p.insert(3, 1);
        QVERIFY(p.moved());
        p.remove(3, 1);
        QVERIFY(!p.moved());
    }

    // ── Opening ──────────────────────────────────────────────────────────────

    void a_csv_opens_as_text() {
        const OpenedSpreadsheet o =
            read_spreadsheet(QStringLiteral("C:/x/prices [2026] of every listed company.csv"), "id;=x\r\n007;'a\r\n");
        QCOMPARE(o.problem, OpenProblem::None);
        QCOMPARE(o.file.kind, SpreadsheetFile::Kind::Csv);
        QCOMPARE(o.sheets.size(), 1);
        QVERIFY(xlsx::is_legal_sheet_name(o.sheets[0].name));
        QCOMPARE(o.sheets[0].cells, Rows({{QStringLiteral("id"), QStringLiteral("'=x")},
                                          {QStringLiteral("007"), QStringLiteral("''a")}}));
        QVERIFY(!o.file.partly_loaded());
        QCOMPARE(read_spreadsheet(QStringLiteral("empty.csv"), {}).sheets.size(), 1);
    }

    void what_cannot_be_opened_says_why() {
        QTemporaryDir dir;
        auto problem = [&dir](const char* name, const QByteArray& bytes) {
            const QString path = dir.filePath(QString::fromLatin1(name));
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                return OpenProblem::None;
            f.write(bytes);
            f.close();
            return open_spreadsheet(path).problem;
        };
        QCOMPARE(open_spreadsheet(dir.filePath(QStringLiteral("none.xlsx"))).problem, OpenProblem::Missing);
        QCOMPARE(problem("old.xls", QByteArray::fromHex("D0CF11E0A1B11AE1") + QByteArray(600, '\0')),
                 OpenProblem::LegacyOrPassword);
        QCOMPARE(problem("text.xlsx", "a,b\n1,2\n"), OpenProblem::NotSpreadsheet);
        const QByteArray good = workbook({new_sheet("A", {{QStringLiteral("1")}})});
        QCOMPARE(problem("cut.xlsx", good.left(good.size() / 2)), OpenProblem::Damaged);
        QCOMPARE(problem("good.xlsx", good), OpenProblem::None);
        QCOMPARE(problem("really a workbook.csv", good), OpenProblem::None);
        QCOMPARE(open_spreadsheet(dir.filePath(QStringLiteral("really a workbook.csv"))).file.kind,
                 SpreadsheetFile::Kind::Workbook);
    }

    void only_the_beginning_of_a_very_large_csv_is_read() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("big.csv"));
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            const QByteArray line = QByteArray(4000, 'x') + ",\xE2\x82\xB9\n"; // 4,005 bytes: the cut hits a line
            for (int i = 0; i < 17000; ++i)
                f.write(line);
        }
        const OpenedSpreadsheet o = open_spreadsheet(path);
        QCOMPARE(o.problem, OpenProblem::None);
        QVERIFY(!o.file.whole);
        QVERIFY(o.file.partly_loaded());
        QCOMPARE(o.file.csv.encoding, CsvFile::Encoding::Utf8);
        QCOMPARE(cell(o.sheets, 0, static_cast<int>(o.sheets[0].cells.size()) - 1, 1), QString(QChar(0x20B9)));
        const QVector<GridSheet> grid = grid_of(o.sheets);
        const SavePlan same = plan_csv(o.file, grid, 0, path);
        QVERIFY(same.bytes.isEmpty()); // the rest of it is not here to be written back
        QCOMPARE(same.obstacles.first().problem, PatchProblem::BeyondLoaded);
        const SavePlan copy = plan_csv(o.file, grid, 0, dir.filePath(QStringLiteral("copy.csv")));
        QVERIFY(!copy.bytes.isEmpty());
        QVERIFY(copy.rows_missing);
    }

    // ── Saving a workbook ────────────────────────────────────────────────────

    void changes_go_into_the_open_workbook() {
        const QString path = QStringLiteral("C:/x/plan.xlsm");
        OpenedSpreadsheet o = read_spreadsheet(
            path, workbook({new_sheet("A", {{QStringLiteral("x"), QStringLiteral("1")}}), new_sheet("B", {})}, true));
        QVERIFY(o.file.contents.macros);
        QVector<GridSheet> grid = grid_of(o.sheets);
        QVERIFY(plan_workbook(o.file, grid, path).unchanged);
        grid[0].cells[0][1] = QStringLiteral("2");
        const SavePlan plan = plan_workbook(o.file, grid, path);
        QVERIFY(!plan.unchanged);
        QVERIFY(!plan.plain);
        QVERIFY(plan.obstacles.isEmpty());
        QVERIFY(!plan.after.stand_ins_hold);
        QVERIFY(plan.after.contents.macros);
        const OpenedSpreadsheet again = read_spreadsheet(path, plan.bytes);
        QCOMPARE(cell(again.sheets, 0, 0, 1), QStringLiteral("2"));
        QVERIFY(again.file.contents.macros);
        // The next save starts from there.
        QVERIFY(plan_workbook(plan.after, grid, path).unchanged);
        // A copy with the same suffix keeps everything too, another suffix is another format.
        QVERIFY(!plan_workbook(o.file, grid, QStringLiteral("D:/copy.XLSM")).plain);
        const SavePlan other = plan_workbook(o.file, grid, QStringLiteral("D:/copy.xlsx"));
        QVERIFY(other.plain);
        QVERIFY(other.obstacles.isEmpty());
        QVERIFY(other.loses_from(o.file));
        QVERIFY(!read_spreadsheet(QStringLiteral("D:/copy.xlsx"), other.bytes).file.contents.any());
    }

    void what_cannot_go_into_the_file_makes_a_plain_one() {
        const QString path = QStringLiteral("C:/x/plan.xlsx");
        const QVector<GridSheet> sheets = {new_sheet("A", {{QStringLiteral("1")}, {QStringLiteral("2")}, {QStringLiteral("3")}})};
        for (const bool rich : {false, true}) {
            OpenedSpreadsheet o = read_spreadsheet(path, workbook(sheets, rich));
            o.sheets[0].rows.insert(1, 1);
            o.sheets[0].cells.insert(1, QVector<QString>{QStringLiteral("new")});
            const SavePlan plan = plan_workbook(o.file, grid_of(o.sheets), path);
            QVERIFY(plan.plain);
            QCOMPARE(plan.obstacles.size(), 1);
            QCOMPARE(plan.obstacles.first().problem, PatchProblem::CellsMoved);
            QVERIFY(!plan.bytes.isEmpty());
            QCOMPARE(plan.loses_from(o.file), rich); // nothing in a file of ours is lost
            QCOMPARE(cell(read_spreadsheet(path, plan.bytes).sheets, 0, 1, 0), QStringLiteral("new"));
            QVERIFY(!plan.after.contents.any());
        }
    }

    void a_partly_loaded_workbook_is_never_whole_in_a_plain_copy() {
        Rows tall(20003);
        for (int r = 0; r < tall.size(); ++r)
            tall[r] = {QString::number(r)};
        const QString path = QStringLiteral("C:/x/tall.xlsx");
        OpenedSpreadsheet o = read_spreadsheet(path, workbook({new_sheet("A", tall)}));
        QVERIFY(o.file.partly_loaded());
        QCOMPARE(o.sheets[0].cells.size(), 20000);
        o.sheets[0].cells[7][0] = QStringLiteral("seven");
        const SavePlan in_place = plan_workbook(o.file, grid_of(o.sheets), path);
        QVERIFY(!in_place.plain);
        QVERIFY(!in_place.rows_missing);
        QVERIFY(in_place.after.partly_loaded());
        const SavePlan csv = plan_csv(o.file, grid_of(o.sheets), 0, QStringLiteral("C:/x/tall.csv"));
        QVERIFY(csv.rows_missing);
        o.sheets[0].rows.remove(3, 1);
        o.sheets[0].cells.remove(3);
        const SavePlan plain = plan_workbook(o.file, grid_of(o.sheets), path);
        QVERIFY(plain.plain);
        QVERIFY(plain.rows_missing);
        QVERIFY(plain.loses_from(o.file));
        QVERIFY(!plain.after.partly_loaded());
    }

    void values_only_the_file_knows_are_current_until_something_changes() {
        // XLOOKUP is a formula Excel knows and the grid does not.
        const QString path = QStringLiteral("C:/x/lookup.xlsx");
        GridSheet s = new_sheet("A", {{QStringLiteral("=XLOOKUP(1,B:B,C:C)"), QStringLiteral("1")}});
        s.stand_ins.insert(sheet_cell_key(0, 0), QStringLiteral("7"));
        const QByteArray bytes = xlsx::new_workbook({s}, true).bytes;
        const OpenedSpreadsheet o = read_spreadsheet(path, bytes);
        const QString copy = QStringLiteral("C:/x/copy.xltx"); // another format: a plain file
        const qint64 key = sheet_cell_key(0, 0);
        QVector<GridSheet> grid = grid_of(o.sheets);
        SavePlan plan = plan_workbook(o.file, grid, copy);
        QCOMPARE(read_spreadsheet(copy, plan.bytes).sheets[0].notes.cached.value(key), QStringLiteral("7"));
        QVERIFY(plan.after.stand_ins_hold);
        grid[0].cells[0][1] = QStringLiteral("2");
        plan = plan_workbook(o.file, grid, copy);
        QVERIFY(!read_spreadsheet(copy, plan.bytes).sheets[0].notes.cached.contains(key));
        // Once saved in place the grid is "unchanged" again, but the value stays outdated.
        plan = plan_workbook(o.file, grid, path);
        plan = plan_workbook(plan.after, grid, copy);
        QVERIFY(!read_spreadsheet(copy, plan.bytes).sheets[0].notes.cached.contains(key));
    }

    void names_excel_refuses_are_changed_with_their_formulas() {
        const SavePlan plan = plan_workbook(
            {}, {new_sheet("a/b", {{QStringLiteral("1")}}), new_sheet("A_b", {{QStringLiteral("='a/b'!A1+A_b!B1")}})},
            QStringLiteral("C:/x/new.xlsx"));
        QCOMPARE(plan.names, QStringList({QStringLiteral("a_b_2"), QStringLiteral("A_b")}));
        const OpenedSpreadsheet o = read_spreadsheet(QStringLiteral("C:/x/new.xlsx"), plan.bytes);
        QCOMPARE(o.sheets[0].name, QStringLiteral("a_b_2"));
        QCOMPARE(cell(o.sheets, 1, 0, 0), QStringLiteral("=a_b_2!A1+A_b!B1"));
    }

    void text_too_long_for_a_workbook_is_refused() {
        const QString longest(40000, QLatin1Char('x'));
        const OpenedSpreadsheet o = read_spreadsheet(QStringLiteral("notes.csv"), "id,text\n1," + longest.toLatin1() + "\n");
        const SavePlan plan = plan_workbook(o.file, grid_of(o.sheets), QStringLiteral("notes.xlsx"));
        QVERIFY(plan.bytes.isEmpty());
        QCOMPARE(plan.obstacles.first().problem, PatchProblem::TextTooLong);
        QCOMPARE(plan.obstacles.first().where.row, 1);
        QVERIFY(plan_csv(o.file, grid_of(o.sheets), 0, QStringLiteral("notes.csv")).unchanged);
    }

    // ── Saving a CSV ─────────────────────────────────────────────────────────

    void a_csv_keeps_its_own_way_of_writing() {
        const QString path = QStringLiteral("C:/x/list.csv");
        const QByteArray bytes = "\"id\";\"name\"\r\n007;\"Ann\"\r\n8;=x\r\n";
        OpenedSpreadsheet o = read_spreadsheet(path, bytes);
        QVERIFY(plan_csv(o.file, grid_of(o.sheets), 0, path).unchanged);
        o.sheets[0].cells[1][1] = QStringLiteral("Bob");
        const SavePlan plan = plan_csv(o.file, grid_of(o.sheets), 0, path);
        QCOMPARE(plan.bytes, QByteArray("\"id\";\"name\"\r\n007;Bob\r\n8;=x\r\n"));
        QVERIFY(plan.formulas_as_values.isEmpty());
        QVERIFY(!plan.plain);
        QVERIFY(plan_csv(plan.after, grid_of(o.sheets), 0, path).unchanged);
    }

    void a_csv_has_no_formulas_and_one_sheet() {
        const QString path = QStringLiteral("C:/x/list.csv");
        OpenedSpreadsheet o = read_spreadsheet(path, "a,b\n1,2\n");
        o.sheets[0].cells.append({QStringLiteral("=A2+B2"), QStringLiteral("=MAX(C1:C2)"), QStringLiteral("=NOPE()")});
        QVector<GridSheet> grid = grid_of(o.sheets);
        grid[0].results.insert(sheet_cell_key(2, 0), formula::Value::num(3));
        grid[0].results.insert(sheet_cell_key(2, 1), formula::Value::num(45306));
        grid[0].dates.insert(sheet_cell_key(2, 1));
        grid.append(new_sheet("Notes", {{QStringLiteral("kept?")}}));
        grid.append(new_sheet("Blank", {{QString()}}));
        const SavePlan plan = plan_csv(o.file, grid, 0, path);
        QCOMPARE(plan.bytes, QByteArray("a,b\n1,2\n3,2024-01-15,#NAME?\n"));
        QCOMPARE(plan.formulas_as_values.size(), 3);
        QCOMPARE(plan.other_sheets, QStringList({QStringLiteral("Notes")}));
    }

    void a_csv_that_was_cut_keeps_its_other_rows() {
        QByteArray bytes = "a,b\n";
        for (int i = 0; i < 20005; ++i)
            bytes += QByteArray::number(i) + ",x\n";
        const QString path = QStringLiteral("C:/x/long.csv");
        OpenedSpreadsheet o = read_spreadsheet(path, bytes);
        QVERIFY(o.file.partly_loaded());
        QCOMPARE(o.sheets[0].cells.size(), 20000);
        o.sheets[0].cells.remove(1);
        o.sheets[0].rows.remove(1, 1);
        const SavePlan plan = plan_csv(o.file, grid_of(o.sheets), 0, path);
        QCOMPARE(plan.bytes, QByteArray(bytes).remove(4, 4)); // "0,x\n"
        QVERIFY(!plan.rows_missing);
        QVERIFY(plan.after.partly_loaded());
        // Its columns cannot change while rows it does not show still have the old ones.
        for (auto& row : o.sheets[0].cells)
            row.removeFirst();
        o.sheets[0].cols.remove(0, 1);
        const SavePlan narrow = plan_csv(o.file, grid_of(o.sheets), 0, path);
        QVERIFY(narrow.bytes.isEmpty());
        QCOMPARE(narrow.obstacles.first().problem, PatchProblem::CellsMoved);
        const SavePlan copy = plan_csv(o.file, grid_of(o.sheets), 0, QStringLiteral("C:/x/copy.csv"));
        QVERIFY(copy.rows_missing);
        QVERIFY(copy.bytes.startsWith("b\nx\n"));
        // As a workbook it lacks them as well.
        QVERIFY(plan_workbook(o.file, grid_of(o.sheets), QStringLiteral("C:/x/long.xlsx")).loses_from(o.file));
    }

    void characters_the_csv_cannot_hold_make_it_utf8() {
        const QString path = QStringLiteral("C:/x/menu.csv");
        OpenedSpreadsheet o = read_spreadsheet(path, "caf\xE9,1\n");
        o.sheets[0].cells[0][1] = QString::fromUtf8("\u4E2D");
        const SavePlan plan = plan_csv(o.file, grid_of(o.sheets), 0, path);
        QVERIFY(plan.as_utf8);
        QCOMPARE(plan.bytes, QByteArray("\xEF\xBB\xBF" "caf\xC3\xA9,\xE4\xB8\xAD\n"));
        QVERIFY(!plan_csv(plan.after, grid_of(o.sheets), 0, path).as_utf8);
    }

    // ── Recovery ─────────────────────────────────────────────────────────────

    void a_recovery_copy_brings_everything_back() {
        const QString path = QStringLiteral("C:/x/plan.xlsx");
        GridSheet a = new_sheet("A", {{QStringLiteral("1"), QStringLiteral("=XLOOKUP(1,A:A,A:A)")}, {QStringLiteral("2")}});
        a.stand_ins.insert(sheet_cell_key(0, 1), QStringLiteral("9"));
        const QByteArray bytes = xlsx::new_workbook({a, new_sheet("B", {{QStringLiteral("same")}})}, true).bytes;
        OpenedSpreadsheet o = read_spreadsheet(path, bytes);
        o.sheets[0].rows.insert(0, 1);
        o.sheets[0].cells.prepend({QStringLiteral("typed")});
        o.sheets[0].notes = {};
        o.sheets[0].notes.cached.insert(sheet_cell_key(1, 1), QStringLiteral("9"));
        SheetState added;
        added.name = QStringLiteral("New");
        added.cells = {{QStringLiteral("=A!A1")}};
        o.sheets.append(added);
        o.file.stand_ins_hold = false;

        const QByteArray packed = pack_spreadsheet(o.file, o.sheets, 2);
        OpenedSpreadsheet back;
        int active = 0;
        QVERIFY(unpack_spreadsheet(packed, bytes, &back, &active));
        QCOMPARE(active, 2);
        QCOMPARE(back.file.path, path);
        QVERIFY(!back.file.stand_ins_hold);
        QCOMPARE(back.sheets.size(), 3);
        QCOMPARE(back.sheets[0].cells, o.sheets[0].cells);
        QCOMPARE(back.sheets[0].notes.cached, o.sheets[0].notes.cached);
        QVERIFY(back.sheets[0].rows.moved());
        QCOMPARE(back.sheets[1].cells, o.sheets[1].cells);
        QCOMPARE(back.sheets[1].source, 1);
        QCOMPARE(back.sheets[2].name, added.name);
        QCOMPARE(back.sheets[2].source, -1);

        // Damage is noticed.
        QVERIFY(!unpack_spreadsheet(packed.left(packed.size() - 1), bytes, &back, &active));
        QByteArray flipped = packed;
        flipped[packed.size() / 2] = static_cast<char>(flipped[packed.size() / 2] ^ 1);
        QVERIFY(!unpack_spreadsheet(flipped, bytes, &back, &active));
        QVERIFY(!unpack_spreadsheet(packed, bytes.left(100), &back, &active));
        QVERIFY(!unpack_spreadsheet({}, bytes, &back, &active));
    }

    void a_workbook_that_was_never_saved_has_only_its_edits() {
        SheetState s;
        s.name = QStringLiteral("Sheet1");
        s.cells = {{QStringLiteral("a")}};
        OpenedSpreadsheet back;
        int active = -1;
        QVERIFY(unpack_spreadsheet(pack_spreadsheet({}, {s}, 5), {}, &back, &active));
        QCOMPARE(active, 0);
        QCOMPARE(back.file.kind, SpreadsheetFile::Kind::None);
        QCOMPARE(back.sheets[0].cells, s.cells);
    }
};

QTEST_APPLESS_MAIN(TstSpreadsheetFile)
#include "tst_spreadsheet_file.moc"

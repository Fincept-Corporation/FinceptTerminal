// tst_spreadsheet_screen — src/screens/excel/SpreadsheetWidget and ExcelScreen: the grid's undo and
// what it remembers of the opened file, and the screen's saving, closing and recovery with the real
// widgets, dialogs and files. Nothing may cost the user work or part of a file without a question.
//
// Qt Widgets on the offscreen platform; tests/stubs/spreadsheet replaces the database, the File
// Manager and the search box.

#include "core/config/AppPaths.h"
#include "core/session/ScreenStateManager.h"
#include "screens/excel/ExcelScreen.h"
#include "screens/excel/SpreadsheetWidget.h"
#include "services/file_manager/FileManagerService.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>
#include <QtTest/QtTest>

#include <memory>

using namespace fincept;
using namespace fincept::screens;
using xlsx::GridSheet;

namespace {

using Rows = QVector<QVector<QString>>;

GridSheet sheet_of(const char* name, const Rows& cells) {
    GridSheet g;
    g.name = QString::fromLatin1(name);
    g.cells = cells;
    return g;
}

/// A workbook with macros, which only the original file can keep.
QByteArray macro_workbook(const QVector<GridSheet>& sheets) {
    xlsx::ZipPackage zip;
    zip.load(xlsx::new_workbook(sheets, true).bytes);
    zip.set_part(QStringLiteral("xl/vbaProject.bin"), "macros");
    QByteArray types = zip.part(QStringLiteral("[Content_Types].xml"));
    types.replace("</Types>", "<Default Extension=\"bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/></Types>");
    zip.set_part(QStringLiteral("[Content_Types].xml"), types);
    return zip.save();
}

void put(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}

QByteArray get(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

SheetState state_of(const char* name, const Rows& cells) {
    SheetState s;
    s.name = QString::fromLatin1(name);
    s.cells = cells;
    return s;
}

/// Answers dialogs in the order given: a button's text, or the path to save to. Anything unexpected
/// is noted and cancelled.
class Answers : public QObject {
  public:
    Answers() {
        timer_.setInterval(5);
        connect(&timer_, &QTimer::timeout, this, &Answers::look);
        timer_.start();
    }
    void add(const QString& answer) { queue_ << answer; }
    bool all_given() const { return queue_.isEmpty() && unexpected_.isEmpty(); }
    QString report() const { return QStringLiteral("left: %1; unexpected: %2").arg(queue_.join('|'), unexpected_.join('|')); }
    QStringList seen; ///< the text of every message

  private:
    void look() {
        QWidget* w = QApplication::activeModalWidget();
        if (!w || w == last_)
            return;
        last_ = w;
        connect(w, &QObject::destroyed, this, [this]() { last_ = nullptr; });
        auto* box = qobject_cast<QMessageBox*>(w);
        const QString answer = queue_.isEmpty() ? QString() : queue_.takeFirst();
        if (box)
            seen << box->text() + QLatin1Char('\n') + box->informativeText();
        if (auto* files = qobject_cast<QFileDialog*>(w); files && !answer.isEmpty()) {
            files->selectFile(answer);
            QMetaObject::invokeMethod(files, "accept", Qt::QueuedConnection);
            return;
        }
        for (QAbstractButton* b : w->findChildren<QAbstractButton*>()) {
            QString text = b->text();
            if (!answer.isEmpty() && text.remove(QLatin1Char('&')) == answer) {
                // Not from inside this timer: a click that opens the next dialog would keep it from firing again.
                QTimer::singleShot(0, b, [this, b]() {
                    last_ = nullptr; // the same dialog may ask for more
                    b->click();
                });
                return;
            }
        }
        unexpected_ << (box ? seen.last() : QString::fromLatin1(w->metaObject()->className())) + QStringLiteral(" <- ") + answer;
        if (auto* dialog = qobject_cast<QDialog*>(w))
            dialog->reject();
    }
    QTimer timer_;
    QStringList queue_;
    QStringList unexpected_;
    QWidget* last_ = nullptr;
};

SpreadsheetWidget* grid(ExcelScreen& screen, int tab = 0) {
    return qobject_cast<SpreadsheetWidget*>(screen.findChild<QTabWidget*>()->widget(tab));
}

bool idle(ExcelScreen& screen) {
    for (const QPushButton* b : screen.findChildren<QPushButton*>())
        if (b->text() == QLatin1String("EXPORT"))
            return b->isEnabled();
    return false;
}

bool has_unsaved(ExcelScreen& screen) {
    for (const QLabel* l : screen.findChildren<QLabel*>())
        if (l->text().startsWith(QLatin1String("File: ")))
            return l->text().contains(QLatin1String(" *  |"));
    return false;
}

QString cell_in(const QString& path, int sheet, int row, int col) {
    return open_spreadsheet(path).sheets.value(sheet).cells.value(row).value(col);
}

QStringList kept_copies() {
    return QDir(AppPaths::data() + QStringLiteral("/spreadsheets/recovery")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
}

} // namespace

class TstSpreadsheetScreen : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        dir_ = std::make_unique<QTemporaryDir>();
        AppPaths::folder() = dir_->filePath(QStringLiteral("data"));
        auto& files = services::FileManagerService::instance();
        files.folder = dir_->filePath(QStringLiteral("files"));
        files.files = {};
        files.imported.clear();
        QVERIFY(QDir().mkpath(files.folder));
        answers_ = std::make_unique<Answers>();
    }
    void cleanup() {
        QVERIFY2(answers_->all_given(), qPrintable(answers_->report()));
        answers_.reset();
        QTest::qWait(1); // deleteLater of closed sheets
    }

    // ── The grid ─────────────────────────────────────────────────────────────

    void enter_without_typing_is_no_edit() {
        SpreadsheetWidget w;
        w.set_state(state_of("A", {{QStringLiteral("5")}}));
        w.show();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        auto* table = w.findChild<QTableWidget*>();
        QSignalSpy changed(&w, &SpreadsheetWidget::data_changed);
        table->setCurrentCell(0, 0);
        table->editItem(table->item(0, 0));
        auto* editor = table->findChild<QLineEdit*>();
        QVERIFY(editor);
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(changed.count(), 0);
        QVERIFY(!w.undo_stack()->canUndo()); // undoing it used to blank the cell
        QCOMPARE(w.cell_text(0, 0), QStringLiteral("5"));
        QTRY_VERIFY(!table->findChild<QLineEdit*>());

        table->setFocus();
        table->setCurrentCell(0, 0);
        table->editItem(table->item(0, 0));
        editor = table->findChild<QLineEdit*>();
        QVERIFY(editor);
        QTRY_VERIFY(editor->hasFocus());
        editor->setText(QStringLiteral("6"));
        w.finish_editing(); // what a save does first
        QCOMPARE(w.cell_text(0, 0), QStringLiteral("6"));
        QCOMPARE(changed.count(), 1);
        w.undo();
        QCOMPARE(w.cell_text(0, 0), QStringLiteral("5"));
    }

    void long_text_survives_the_cell_editor() {
        const QString longest(40000, QLatin1Char('x'));
        SpreadsheetWidget w;
        w.set_state(state_of("A", {{longest}}));
        w.show();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        auto* table = w.findChild<QTableWidget*>();
        table->setFocus();
        table->setCurrentCell(0, 0);
        table->editItem(table->item(0, 0));
        auto* editor = table->findChild<QLineEdit*>();
        QVERIFY(editor);
        QTRY_VERIFY(editor->hasFocus());
        editor->setCursorPosition(0);
        editor->insert(QStringLiteral("a"));
        w.finish_editing();
        QCOMPARE(w.cell_text(0, 0).size(), 40001);
    }

    void the_value_of_the_file_stands_in_until_the_formula_changes() {
        SheetState s = state_of("A", {{QStringLiteral("1"), QStringLiteral("=NOSUCH(A1)"), QStringLiteral("=B1+1"),
                                       QStringLiteral("=SUM(A1:A9)"), QStringLiteral("0.123456")}});
        s.notes.cached.insert(sheet_cell_key(0, 1), QStringLiteral("41"));
        s.notes.cached.insert(sheet_cell_key(0, 3), QStringLiteral("500")); // rows that are not here
        s.notes.stored_only.insert(sheet_cell_key(0, 3));
        s.notes.shown.insert(sheet_cell_key(0, 4), QStringLiteral("12.3%"));
        SpreadsheetWidget w;
        w.set_state(s);
        QCOMPARE(w.display_value(0, 1), QStringLiteral("41"));
        QCOMPARE(w.display_value(0, 2), QStringLiteral("42"));
        QCOMPARE(w.display_value(0, 3), QStringLiteral("500")); // not 1
        QCOMPARE(w.display_value(0, 4), QStringLiteral("12.3%"));
        const GridSheet saved = w.snapshot();
        QCOMPARE(saved.stand_ins.value(sheet_cell_key(0, 1)), QStringLiteral("41"));
        QVERIFY(!saved.results.contains(sheet_cell_key(0, 1)));
        QCOMPARE(saved.results.value(sheet_cell_key(0, 2)).number, 42.0);
        QVERIFY(saved.stored_only.contains(sheet_cell_key(0, 3)));

        w.set_cell(0, 1, QStringLiteral("=NOSUCH(A2)"));
        w.set_cell(0, 4, QStringLiteral("0.5"));
        QCOMPARE(w.display_value(0, 1), QStringLiteral("#NAME?"));
        QCOMPARE(w.display_value(0, 4), QStringLiteral("0.5"));
        w.undo();
        w.undo();
        QCOMPARE(w.display_value(0, 1), QStringLiteral("41"));
        QCOMPARE(w.display_value(0, 4), QStringLiteral("12.3%"));

        // Moving the formula keeps it too, and so does moving it back.
        w.insert_rows(0, 1);
        QCOMPARE(w.cell_text(1, 1), QStringLiteral("=NOSUCH(A2)"));
        QCOMPARE(w.display_value(1, 1), QStringLiteral("41"));
        w.undo();
        QCOMPARE(w.display_value(0, 1), QStringLiteral("41"));
        w.delete_rows(0, 1);
        w.undo();
        QCOMPARE(w.display_value(0, 1), QStringLiteral("41"));
        QCOMPARE(w.display_value(0, 3), QStringLiteral("500"));
    }

    void a_sheet_knows_whether_its_rows_moved() {
        SheetState s = state_of("A", {{QStringLiteral("1")}, {QStringLiteral("2")}, {QStringLiteral("3")}});
        s.source = 0;
        s.rows = FilePlaces(3);
        s.cols = FilePlaces(1);
        SpreadsheetWidget w;
        w.set_state(s);
        w.insert_rows(3, 1);
        QVERIFY(!w.snapshot().moved);
        w.insert_rows(1, 1);
        QVERIFY(w.snapshot().moved);
        QVERIFY(!w.snapshot().columns_moved);
        w.undo();
        QVERIFY(!w.snapshot().moved);
        w.delete_rows(1, 1);
        QVERIFY(w.snapshot().moved);
        // Saved like this, the file has two rows. Bringing the third back moves the last one again.
        w.set_file_sheet(0, FilePlaces(2), FilePlaces(1));
        QVERIFY(!w.snapshot().moved);
        w.undo();
        QCOMPARE(w.cell_text(1, 0), QStringLiteral("2"));
        QVERIFY(w.snapshot().moved);
        w.redo();
        QVERIFY(!w.snapshot().moved);
        w.insert_cols(0, 1);
        QVERIFY(w.snapshot().columns_moved);
    }

    void undo_on_one_sheet_leaves_later_edits_on_another() {
        QStackedWidget book; // what the tab widget keeps its pages in
        auto* a = new SpreadsheetWidget(QStringLiteral("Data"), 20, 5);
        auto* b = new SpreadsheetWidget(QStringLiteral("Plan"), 20, 5);
        book.addWidget(a);
        book.addWidget(b);
        a->set_cell(5, 0, QStringLiteral("7"));
        b->set_cell(0, 0, QStringLiteral("=Data!A6"));
        b->set_cell(1, 0, QStringLiteral("=Data!A6*2"));
        a->insert_rows(0, 1);
        QCOMPARE(b->cell_text(0, 0), QStringLiteral("=Data!A7"));
        b->set_cell(1, 0, QStringLiteral("=Data!A7*3"));  // edited since
        b->set_cell(2, 0, QStringLiteral("=Data!A7+1")); // typed since
        a->undo();
        QCOMPARE(b->cell_text(0, 0), QStringLiteral("=Data!A6"));
        QCOMPARE(b->cell_text(1, 0), QStringLiteral("=Data!A6*3"));
        QCOMPARE(b->cell_text(2, 0), QStringLiteral("=Data!A6+1"));
        QCOMPARE(b->display_value(1, 0), QStringLiteral("21"));
    }

    void a_sheet_comes_back_from_its_state() {
        SheetState s = state_of("P&L", {{QStringLiteral("'007"), QString(), QStringLiteral("=NOSUCH()")}, {}, {QStringLiteral("x")}});
        s.source = 3;
        s.rows = FilePlaces(3);
        s.cols = FilePlaces(3);
        s.notes.cached.insert(sheet_cell_key(0, 2), QString()); // an empty text
        SpreadsheetWidget w;
        w.set_state(s);
        QCOMPARE(w.display_value(0, 0), QStringLiteral("007"));
        QCOMPARE(w.display_value(0, 2), QString());
        w.insert_rows(0, 1);
        SpreadsheetWidget copy;
        copy.set_state(w.state());
        const SheetState back = copy.state();
        QCOMPARE(back.name, s.name);
        QCOMPARE(back.source, 3);
        QCOMPARE(back.cells, w.state().cells);
        QVERIFY(back.rows.moved());
        QVERIFY(back.notes.cached.contains(sheet_cell_key(1, 2)));
    }

    // ── Saving ───────────────────────────────────────────────────────────────

    void saving_changes_one_cell_and_keeps_the_rest() {
        const QString path = write_book("plan.xlsm");
        ExcelScreen screen;
        open(screen, path);
        QCOMPARE(services::FileManagerService::instance().imported, QStringList({path}));
        QTabWidget* tabs = screen.findChild<QTabWidget*>();
        QCOMPARE(tabs->tabText(0), QStringLiteral("P&&L"));
        grid(screen)->set_cell(0, 1, QStringLiteral("20"));
        QVERIFY(has_unsaved(screen));
        save(screen);
        QVERIFY(!has_unsaved(screen));
        QCOMPARE(cell_in(path, 0, 0, 1), QStringLiteral("20"));
        QVERIFY(open_spreadsheet(path).file.contents.macros);
        QCOMPARE(services::FileManagerService::instance().imported.size(), 1); // no second copy of the file
        // Nothing changed: nothing is written.
        const QDateTime before = QFileInfo(path).lastModified();
        QTest::qWait(20);
        save(screen);
        QCOMPARE(QFileInfo(path).lastModified(), before);
    }

    void moved_rows_are_not_saved_over_the_original_without_a_question() {
        const QString path = write_book("plan.xlsm");
        const QByteArray original = get(path);
        const QString copy = dir_->filePath(QStringLiteral("copy.xlsx"));
        ExcelScreen screen;
        open(screen, path);
        grid(screen)->insert_rows(0, 1);
        answers_->add(QStringLiteral("Cancel"));
        save(screen);
        QCOMPARE(get(path), original);
        QVERIFY(has_unsaved(screen));
        QVERIFY(answers_->seen.last().contains(QStringLiteral("macros")));
        QVERIFY(answers_->seen.last().contains(QStringLiteral("rows or columns were inserted or deleted on P&L")));

        answers_->add(QStringLiteral("Save a Copy…"));
        answers_->add(copy);
        save(screen);
        QCOMPARE(get(path), original);
        QVERIFY(!has_unsaved(screen));
        QCOMPARE(cell_in(copy, 0, 1, 0), QStringLiteral("Rent"));
        // From here on the copy is what is open.
        grid(screen)->set_cell(0, 0, QStringLiteral("Title"));
        save(screen);
        QCOMPARE(get(path), original);
        QCOMPARE(cell_in(copy, 0, 0, 0), QStringLiteral("Title"));

        ExcelScreen other;
        open(other, path);
        grid(other)->insert_rows(0, 1);
        answers_->add(QStringLiteral("Overwrite Anyway"));
        save(other);
        QVERIFY(!open_spreadsheet(path).file.contents.macros); // said so, and agreed
        QVERIFY(!has_unsaved(other));
    }

    void a_file_of_ours_is_rebuilt_without_a_question() {
        const QString path = dir_->filePath(QStringLiteral("own.xlsx"));
        put(path, xlsx::new_workbook({sheet_of("A", {{QStringLiteral("1")}, {QStringLiteral("2")}})}, false).bytes);
        ExcelScreen screen;
        open(screen, path);
        grid(screen)->delete_rows(0, 1);
        save(screen);
        QCOMPARE(open_spreadsheet(path).sheets.value(0).cells, Rows({{QStringLiteral("2")}}));
        // The undo list survives the save, and the next save knows that rows moved again.
        grid(screen)->undo();
        QCOMPARE(grid(screen)->cell_text(0, 0), QStringLiteral("1"));
        save(screen);
        QCOMPARE(open_spreadsheet(path).sheets.value(0).cells, Rows({{QStringLiteral("1")}, {QStringLiteral("2")}}));
    }

    void a_file_another_program_changed_is_not_overwritten_silently() {
        const QString path = write_book("plan.xlsm");
        ExcelScreen screen;
        open(screen, path);
        const QByteArray theirs = macro_workbook({sheet_of("P&L", {{QStringLiteral("theirs")}})});
        put(path, theirs);
        grid(screen)->set_cell(0, 1, QStringLiteral("20"));
        answers_->add(QStringLiteral("Cancel"));
        save(screen);
        QCOMPARE(get(path), theirs);
        QVERIFY(answers_->seen.last().contains(QStringLiteral("Another program changed the file")));
        QVERIFY(!answers_->seen.last().contains(QStringLiteral("macros"))); // nothing else would be lost
        answers_->add(QStringLiteral("Overwrite Anyway"));
        save(screen);
        QCOMPARE(cell_in(path, 0, 0, 1), QStringLiteral("20"));
    }

    void a_failed_write_keeps_the_file_and_the_changes() {
        const QString path = write_book("plan.xlsm");
        const QByteArray original = get(path);
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::ReadUser | QFile::ReadGroup | QFile::ReadOther));
        ExcelScreen screen;
        open(screen, path);
        grid(screen)->set_cell(0, 1, QStringLiteral("20"));
        answers_->add(QStringLiteral("OK"));
        save(screen);
        QVERIFY(answers_->seen.last().contains(QStringLiteral("was not saved")));
        QVERIFY(answers_->seen.last().contains(QStringLiteral("read-only")));
        QCOMPARE(get(path), original);
        QVERIFY(has_unsaved(screen));
        QCOMPARE(QDir(dir_->path()).entryList({QStringLiteral("~*")}, QDir::Files | QDir::Hidden).size(), 0);
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    }

    void a_csv_says_what_it_cannot_hold() {
        const QString path = dir_->filePath(QStringLiteral("list.csv"));
        put(path, "\"a\",b\r\n1,2\r\n");
        ExcelScreen screen;
        open(screen, path);
        grid(screen)->set_cell(1, 0, QStringLiteral("5"));
        save(screen); // plain values go straight back
        QCOMPARE(get(path), QByteArray("\"a\",b\r\n5,2\r\n"));
        grid(screen)->set_cell(1, 1, QStringLiteral("=A2*2"));
        answers_->add(QStringLiteral("Save as CSV Anyway"));
        save(screen);
        QCOMPARE(get(path), QByteArray("\"a\",b\r\n5,10\r\n"));
        grid(screen)->set_cell(1, 0, QStringLiteral("6"));
        save(screen); // asked once is enough
        QCOMPARE(get(path), QByteArray("\"a\",b\r\n6,12\r\n"));
    }

    void a_new_workbook_asks_where_to_go() {
        const QString path = dir_->filePath(QStringLiteral("new"));
        ExcelScreen screen;
        grid(screen)->set_cell(0, 0, QStringLiteral("=SUM(1"));
        answers_->add(path);
        answers_->add(QStringLiteral("OK")); // the formula was saved as text
        save(screen);
        QCOMPARE(cell_in(path + QStringLiteral(".xlsx"), 0, 0, 0), QStringLiteral("'=SUM(1"));
        QVERIFY(answers_->seen.last().contains(QStringLiteral("Sheet1!A1")));
        grid(screen)->set_cell(1, 0, QStringLiteral("1"));
        save(screen); // told once
        QCOMPARE(cell_in(path + QStringLiteral(".xlsx"), 0, 1, 0), QStringLiteral("1"));
    }

    // ── Closing and recovery ─────────────────────────────────────────────────

    void closing_asks_about_unsaved_changes() {
        const QString path = write_book("plan.xlsm");
        const QByteArray original = get(path);
        auto screen = std::make_unique<ExcelScreen>();
        open(*screen, path);
        QVERIFY(screen->confirm_close()); // nothing to ask
        grid(*screen)->set_cell(0, 1, QStringLiteral("20"));
        screen->flush_pending_state();
        QCOMPARE(kept_copies().size(), 1);
        answers_->add(QStringLiteral("Cancel"));
        QVERIFY(!screen->confirm_close());
        answers_->add(QStringLiteral("Don't Save"));
        QVERIFY(screen->confirm_close());
        QCOMPARE(kept_copies().size(), 1); // the window may still stay open
        screen.reset();
        QVERIFY(kept_copies().isEmpty());
        QCOMPARE(get(path), original);

        screen = std::make_unique<ExcelScreen>();
        open(*screen, path);
        grid(*screen)->set_cell(0, 1, QStringLiteral("30"));
        answers_->add(QStringLiteral("Save"));
        QVERIFY(screen->confirm_close());
        QCOMPARE(cell_in(path, 0, 0, 1), QStringLiteral("30"));
        QVERIFY(kept_copies().isEmpty());
    }

    void unsaved_changes_survive_without_a_question() {
        const QString path = write_book("plan.xlsm");
        QVariantMap state;
        {
            ExcelScreen screen;
            open(screen, path);
            grid(screen)->set_cell(0, 1, QStringLiteral("20"));
            grid(screen)->insert_rows(0, 1);
            screen.flush_pending_state();
            state = screen.save_state();
        }
        QCOMPARE(kept_copies().size(), 1);
        ExcelScreen screen;
        screen.restore_state(state);
        QTRY_VERIFY(idle(screen));
        QCOMPARE(grid(screen)->cell_text(1, 1), QStringLiteral("20"));
        QVERIFY(has_unsaved(screen));
        QVERIFY(grid(screen)->snapshot().moved);
        grid(screen)->delete_rows(0, 1);
        save(screen); // in place again: the macros are still there
        QCOMPARE(cell_in(path, 0, 0, 1), QStringLiteral("20"));
        QVERIFY(open_spreadsheet(path).file.contents.macros);
        QVERIFY(kept_copies().isEmpty());
        QVERIFY(!screen.save_state().contains(QStringLiteral("recovery")));
    }

    void a_workbook_without_a_file_survives_too() {
        QVariantMap state;
        {
            ExcelScreen screen;
            grid(screen)->set_cell(2, 2, QStringLiteral("note"));
            screen.flush_pending_state();
            state = screen.save_state();
        }
        ExcelScreen screen;
        screen.restore_state(state);
        QTRY_VERIFY(idle(screen));
        QCOMPARE(grid(screen)->cell_text(2, 2), QStringLiteral("note"));
        answers_->add(QStringLiteral("Don't Save"));
        QVERIFY(screen.confirm_close());
    }

    void the_copy_is_written_soon_after_an_edit() {
        ExcelScreen screen;
        screen.show();
        grid(screen)->set_cell(0, 0, QStringLiteral("x"));
        QTRY_COMPARE_WITH_TIMEOUT(kept_copies().size(), 1, 6000);
        answers_->add(QStringLiteral("Don't Save"));
        QVERIFY(screen.confirm_close());
    }

    void changes_nobody_came_back_for_are_offered() {
        const QString path = write_book("plan.xlsm");
        for (const char* text : {"first", "second"}) {
            ExcelScreen screen;
            open(screen, path);
            screen.show();
            grid(screen)->set_cell(0, 1, QString::fromLatin1(text));
            screen.hide(); // writes the copy without waiting for the clock
            QTRY_VERIFY(!RecoveryStore(AppPaths::data() + QStringLiteral("/spreadsheets/recovery")).copies().isEmpty());
            QTest::qWait(5); // the two copies must not have the same time
        }
        QCOMPARE(kept_copies().size(), 2);
        ExcelScreen screen;
        screen.show();
        QPushButton* show = nullptr;
        for (QPushButton* b : screen.findChildren<QPushButton*>())
            if (b->text() == QStringLiteral("Show…"))
                show = b;
        QVERIFY(show);
        QVERIFY(!show->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(show->isVisible(), 6000);
        answers_->add(QStringLiteral("Delete…")); // the newest is selected
        answers_->add(QStringLiteral("Yes"));
        answers_->add(QStringLiteral("Open"));
        show->click();
        QTRY_VERIFY(idle(screen));
        QTRY_COMPARE(grid(screen)->cell_text(0, 1), QStringLiteral("first"));
        QCOMPARE(kept_copies().size(), 1);
        QVERIFY(!show->isVisible()); // the last one is open here now
        answers_->add(QStringLiteral("Don't Save"));
        QVERIFY(screen.confirm_close());
    }

    void a_panel_that_moves_takes_its_changes_along() {
        const QString path = write_book("plan.xlsm");
        ExcelScreen here;
        open(here, path);
        grid(here)->set_cell(0, 1, QStringLiteral("20"));
        QVERIFY(here.hand_over());
        const QVariantMap state = here.save_state();
        ExcelScreen there;
        there.restore_state(state);
        QTRY_VERIFY(idle(there));
        QCOMPARE(grid(there)->cell_text(0, 1), QStringLiteral("20"));
        QVERIFY(here.confirm_close()); // its part is over
        QCOMPARE(kept_copies().size(), 1);
        save(there);
        QVERIFY(kept_copies().isEmpty());
    }

    void two_panels_do_not_open_one_file() {
        const QString path = write_book("plan.xlsm");
        ExcelScreen first;
        open(first, path);
        ExcelScreen second;
        second.restore_state(first.save_state());
        QTRY_VERIFY(idle(second));
        QCOMPARE(grid(second)->cell_text(0, 0), QString());
        QVERIFY(!second.save_state().contains(QStringLiteral("path")));
    }

    void a_layout_opens_its_file_but_never_over_unsaved_work() {
        const QString plan = write_book("plan.xlsm");
        const QString other = write_book("other.xlsm");
        ExcelScreen screen;
        open(screen, other);
        screen.restore_state({{QStringLiteral("path"), plan}});
        QTRY_VERIFY(idle(screen));
        QCOMPARE(screen.save_state().value(QStringLiteral("path")).toString(), plan);
        grid(screen)->set_cell(0, 0, QStringLiteral("typed"));
        screen.restore_state({{QStringLiteral("path"), other}, {QStringLiteral("tab_index"), 1}});
        QTRY_VERIFY(idle(screen));
        QCOMPARE(grid(screen)->cell_text(0, 0), QStringLiteral("typed"));
        screen.restore_state({{QStringLiteral("tab_index"), 0}});
        QCOMPARE(grid(screen)->cell_text(0, 0), QStringLiteral("typed"));
        answers_->add(QStringLiteral("Don't Save"));
        QVERIFY(screen.confirm_close());
    }

    void the_open_file_comes_back_by_itself() {
        const QString path = write_book("plan.xlsm");
        ExcelScreen screen;
        screen.restore_state({{QStringLiteral("path"), path}, {QStringLiteral("tab_index"), 1}});
        QVERIFY(!idle(screen));
        QCOMPARE(screen.save_state().value(QStringLiteral("path")).toString(), path); // closed before it was back
        QTRY_VERIFY(idle(screen));
        QCOMPARE(screen.findChild<QTabWidget*>()->currentIndex(), 1);
        QVERIFY(!has_unsaved(screen));
        QVERIFY(services::FileManagerService::instance().imported.isEmpty());
        ExcelScreen gone;
        gone.restore_state({{QStringLiteral("path"), dir_->filePath(QStringLiteral("deleted.xlsx"))}});
        QTRY_VERIFY(idle(gone)); // quiet: nobody asked for it just now
    }

  private:
    QString write_book(const char* name) {
        const QString path = dir_->filePath(QString::fromLatin1(name));
        put(path, macro_workbook({sheet_of("P&L", {{QStringLiteral("Rent"), QStringLiteral("10")},
                                                   {QStringLiteral("Food"), QStringLiteral("=B1*2")}}),
                                  sheet_of("Notes", {{QStringLiteral("n")}})}));
        return path;
    }
    void open(ExcelScreen& screen, const QString& path) {
        QVERIFY(screen.open_file_path(path));
        QTRY_VERIFY(idle(screen));
        QCOMPARE(screen.save_state().value(QStringLiteral("path")).toString(), path);
    }
    void save(ExcelScreen& screen) {
        QVERIFY(QMetaObject::invokeMethod(&screen, "on_save"));
        QTRY_VERIFY(idle(screen));
        QTRY_VERIFY(!QApplication::activeModalWidget());
    }

    std::unique_ptr<QTemporaryDir> dir_;
    std::unique_ptr<Answers> answers_;
};

int main(int argc, char** argv) {
    // Real windows would come up on somebody's desktop, with file dialogs no test can answer.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TstSpreadsheetScreen test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "tst_spreadsheet_screen.moc"

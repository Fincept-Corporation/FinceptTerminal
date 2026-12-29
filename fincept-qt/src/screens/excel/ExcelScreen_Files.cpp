// src/screens/excel/ExcelScreen_Files.cpp
//
// Opening, saving, closing and recovering the workbook. SpreadsheetFile.h works out what a
// save writes, SafeFileWrite.h replaces the file, SheetRecovery.h and RecoveryStore.h keep the
// unsaved changes; this file asks the questions.
//
// Part of the partial-class split of ExcelScreen.cpp.

#include "core/agent/AgentRiskMarkers.h"
#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/common/RecoveryDialog.h"
#include "screens/excel/ExcelScreen.h"
#include "screens/excel/SafeFileWrite.h"
#include "screens/excel/SheetRecovery.h"
#include "screens/excel/SpreadsheetWidget.h"
#include "services/file_manager/FileManagerService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/MnemonicText.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <type_traits>
#include <utility>

namespace fincept::screens {

using namespace fincept::ui;

namespace {

const QString kXlOriginal = QStringLiteral("original");
const QString kXlEdits = QStringLiteral("edits");

RecoveryStore xl_recovery_store() {
    return RecoveryStore(AppPaths::data() + QStringLiteral("/spreadsheets/recovery"));
}

bool xl_same_file(const QString& a, const QString& b) {
    if (a.isEmpty() || b.isEmpty())
        return false;
    auto real = [](const QString& path) {
        const QFileInfo info(path);
        return info.exists() ? info.canonicalFilePath() : QDir::cleanPath(info.absoluteFilePath());
    };
#ifdef Q_OS_WIN
    return real(a).compare(real(b), Qt::CaseInsensitive) == 0;
#else
    return real(a) == real(b);
#endif
}

bool xl_is_managed(const QString& path) {
    return xl_same_file(QFileInfo(path).absolutePath(), services::FileManagerService::instance().storage_dir());
}

/// The File Manager stores files under an id; show the name they came with.
QString xl_shown_name(const QString& path) {
    const QString name = QFileInfo(path).fileName();
    if (!xl_is_managed(path))
        return name;
    const QJsonArray files = services::FileManagerService::instance().all_files();
    for (const QJsonValue& v : files) {
        const QJsonObject f = v.toObject();
        if (f.value(QLatin1String("name")).toString() == name)
            return f.value(QLatin1String("originalName")).toString(name);
    }
    return name;
}

/// The File Manager takes a copy of every file it is told about, so it hears of one when the file is
/// opened or created, and of later saves only when it is the File Manager's own.
void xl_register(const QString& path, bool new_here) {
    if (new_here || xl_is_managed(path))
        services::FileManagerService::instance().import_file(path, "excel");
}

template <typename Work, typename Then>
void xl_in_background(ExcelScreen* screen, Work work, Then then) {
    using Result = std::invoke_result_t<Work>;
    auto* watcher = new QFutureWatcher<Result>(screen);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, screen, [watcher, then = std::move(then)]() {
        const Result result = watcher->result();
        watcher->deleteLater();
        then(result);
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

QString xl_open_problem(OpenProblem problem, const QString& path) {
    switch (problem) {
        case OpenProblem::Missing:
            return ExcelScreen::tr("The file no longer exists:\n%1").arg(path);
        case OpenProblem::Unreadable:
            return ExcelScreen::tr("Could not open file for reading:\n%1").arg(path);
        case OpenProblem::TooLarge:
            return ExcelScreen::tr("This file is too large to open here:\n%1").arg(path);
        case OpenProblem::LegacyOrPassword:
            return ExcelScreen::tr("This is an old .xls workbook, or one that needs a password. Save it in Excel as "
                                   ".xlsx without a password and import that:\n%1")
                .arg(path);
        case OpenProblem::BinaryWorkbook:
        case OpenProblem::OpenDocument:
            return ExcelScreen::tr("This format is not supported — save the file as .xlsx or .csv and import that:\n%1")
                .arg(path);
        case OpenProblem::None:
        case OpenProblem::NotSpreadsheet:
        case OpenProblem::Damaged:
        case OpenProblem::NoSheets:
            break;
    }
    return ExcelScreen::tr("No sheets could be read from:\n%1\n\nThe file may be corrupt or "
                           "in an unsupported format.")
        .arg(path);
}

QString xl_write_problem(SafeWriteResult result) {
    switch (result) {
        case SafeWriteResult::NoFolder:
            return ExcelScreen::tr("The folder does not exist any more.");
        case SafeWriteResult::ReadOnly:
            return ExcelScreen::tr("The file is marked read-only.");
        case SafeWriteResult::NoPermission:
            return ExcelScreen::tr("You have no permission to write in this folder.");
        case SafeWriteResult::InUse:
            return ExcelScreen::tr("Another program has the file open. Close it there and save again.");
        case SafeWriteResult::NoSpace:
            return ExcelScreen::tr("The disk is full.");
        case SafeWriteResult::NotVerified:
            return ExcelScreen::tr("The disk did not store the data correctly.");
        case SafeWriteResult::Ok:
        case SafeWriteResult::Failed:
            break;
    }
    return ExcelScreen::tr("The file could not be written.");
}

QString xl_cell_name(const xlsx::CellAddress& where) {
    return where.row < 0 ? where.sheet : where.sheet + QLatin1Char('!') + formula::cell_label(where.row, where.col);
}

/// Why a change cannot be put into the file as it is.
QString xl_reason(const xlsx::PatchIssue& issue) {
    using P = xlsx::PatchProblem;
    const QString where = xl_cell_name(issue.where);
    switch (issue.problem) {
        case P::SheetTooLarge:
            return ExcelScreen::tr("%1 has more rows or columns than a workbook can hold").arg(where);
        case P::TextTooLong:
            return ExcelScreen::tr("%1 holds more text than a workbook cell can").arg(where);
        case P::SheetRemoved:
            return ExcelScreen::tr("the sheet %1 was deleted").arg(where);
        case P::SheetRenamed:
            return ExcelScreen::tr("the sheet %1 was renamed").arg(where);
        case P::SheetsReordered:
            return ExcelScreen::tr("the order of the sheets changed");
        case P::CellsMoved:
            return ExcelScreen::tr("rows or columns were inserted or deleted on %1").arg(where);
        case P::ArrayFormula:
            return ExcelScreen::tr("%1 belongs to an array formula or data table").arg(where);
        case P::TableHeading:
            return ExcelScreen::tr("%1 is a heading or total of a table").arg(where);
        case P::PivotTable:
            return ExcelScreen::tr("%1 belongs to a pivot table").arg(where);
        case P::MergedCell:
            return ExcelScreen::tr("%1 is covered by a merged cell").arg(where);
        case P::BeyondLoaded:
            return issue.where.row < 0 ? ExcelScreen::tr("only the beginning of the file was loaded")
                                       : ExcelScreen::tr("%1 is in a part of the sheet that was not loaded").arg(where);
        case P::Signed:
            return ExcelScreen::tr("the file has a digital signature, which any change breaks");
        case P::Layout:
            return ExcelScreen::tr("the file is built in a way that cannot be changed safely here");
        case P::ReadBack:
            break;
    }
    return ExcelScreen::tr("the changed file did not read back correctly");
}

QString xl_reasons(const SavePlan& plan) {
    QStringList out;
    for (const xlsx::PatchIssue& issue : plan.obstacles) {
        if (issue.problem == xlsx::PatchProblem::ReadBack || issue.problem == xlsx::PatchProblem::Layout)
            LOG_WARN("ExcelScreen", logf("Workbook cannot be changed in place", {{"detail", issue.where.sheet}}));
        const QString reason = xl_reason(issue);
        if (!out.contains(reason) && out.size() < 5)
            out << reason;
    }
    return out.join(QStringLiteral("; "));
}

/// What a workbook made anew does not have of `file`.
QString xl_losses(const SpreadsheetFile& file, const SavePlan& plan) {
    const xlsx::WorkbookContents& c = file.contents;
    QStringList out;
    auto add = [&out](bool there, const QString& what) {
        if (there)
            out << what;
    };
    add(plan.rows_missing, file.kind == SpreadsheetFile::Kind::Csv
                               ? ExcelScreen::tr("the rows that were not loaded")
                               : ExcelScreen::tr("the rows and columns that were not loaded"));
    add(c.formatting, ExcelScreen::tr("fonts, colours, number formats and column widths"));
    add(c.charts > 0, ExcelScreen::tr("charts"));
    add(c.images > 0, ExcelScreen::tr("pictures"));
    add(c.comments > 0, ExcelScreen::tr("comments"));
    add(c.merged, ExcelScreen::tr("merged cells"));
    add(c.conditional, ExcelScreen::tr("conditional formatting"));
    add(c.tables > 0, ExcelScreen::tr("tables"));
    add(c.pivots > 0, ExcelScreen::tr("pivot tables"));
    add(c.validation, ExcelScreen::tr("drop-down lists and input rules"));
    add(c.filters, ExcelScreen::tr("filters"));
    add(c.frozen, ExcelScreen::tr("frozen rows and columns"));
    add(c.hidden, ExcelScreen::tr("the hidden state of rows, columns or sheets"));
    add(c.names, ExcelScreen::tr("defined names"));
    add(c.arrays, ExcelScreen::tr("array formulas and data tables"));
    add(c.links, ExcelScreen::tr("links"));
    add(c.shapes, ExcelScreen::tr("text boxes and drawings"));
    add(c.objects, ExcelScreen::tr("embedded files and form controls"));
    add(c.external, ExcelScreen::tr("links to other workbooks and data connections"));
    add(c.macros, ExcelScreen::tr("macros"));
    add(c.protection, ExcelScreen::tr("protection"));
    add(c.printing, ExcelScreen::tr("page setup"));
    add(c.signature, ExcelScreen::tr("the digital signature"));
    add(c.other, ExcelScreen::tr("other settings of Excel"));
    return out.join(QStringLiteral(", "));
}

} // namespace

// A save, from the click to the file. Plain values except for `widgets`, which only the GUI thread
// looks at.
struct ExcelScreen::SaveJob {
    enum class Disk { Same, Changed, Missing }; // the open file, compared with what was read from it

    SpreadsheetFile file;
    QString name; // of the open workbook
    quint64 document = 0;
    quint64 revision = 0;
    QVector<xlsx::GridSheet> sheets;
    QVector<QPointer<SpreadsheetWidget>> widgets;
    QString path;
    bool in_place = false; // into the open file
    bool csv = false;
    int which = 0;           // CSV: the sheet to write
    bool stays_open = false; // CSV button: the open workbook remains what it is
    bool agreed = false;     // the user knows what will be missing
    bool replace = false;    // … and that another program's changes will be lost
    bool wait = false;       // on this thread: a window is closing

    SavePlan plan;
    bool planned = false;
    Disk disk = Disk::Same;
    bool done = false;
    bool tried = false;
    SafeWriteResult result = SafeWriteResult::Ok;
    QString detail;

    bool leaves_out() const {
        if (!csv)
            return plan.loses_from(file);
        if (!in_place)
            return plan.rows_missing;
        return !plan.formulas_as_values.isEmpty() || !plan.other_sheets.isEmpty() || plan.as_utf8;
    }

    static Disk look_at_disk(const SpreadsheetFile& file) {
        QFile f(file.path);
        if (!f.exists())
            return Disk::Missing;
        if (!f.open(QIODevice::ReadOnly))
            return Disk::Same; // the save itself will say what is wrong
        if (f.size() != file.base.bytes.size())
            return Disk::Changed;
        return f.readAll() == file.base.bytes ? Disk::Same : Disk::Changed;
    }

    /// Off the GUI thread. Writes at once when there is nothing to ask.
    void work() {
        if (!planned)
            plan = csv ? plan_csv(file, sheets, which, path) : plan_workbook(file, sheets, path);
        planned = true;
        disk = in_place ? look_at_disk(file) : Disk::Same;
        if (plan.bytes.isEmpty())
            return;
        if (in_place && plan.unchanged && disk != Disk::Missing) {
            done = true;
            return;
        }
        if ((leaves_out() && !agreed) || (disk == Disk::Changed && !replace))
            return;
        tried = true;
        result = write_file_safely(path, plan.bytes, in_place ? QString() : file.path, &detail);
        done = result == SafeWriteResult::Ok;
    }
};

// ── Questions ────────────────────────────────────────────────────────────────

int ExcelScreen::ask(const QString& title, const QString& text, const QString& more,
                     const QVector<QPair<QString, bool>>& choices) {
    // The panel can be rebuilt while the question is open, which takes the box down with it.
    const QPointer<QMessageBox> box(new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::NoButton, this));
    box->setInformativeText(more);
    QVector<QAbstractButton*> buttons;
    for (const auto& [label, destructive] : choices) {
        QPushButton* button =
            box->addButton(label, destructive ? QMessageBox::DestructiveRole : QMessageBox::AcceptRole);
        if (destructive)
            button->setProperty(core::agent::kAgentRiskProperty, "destructive");
        buttons << button;
    }
    QPushButton* cancel = box->addButton(QMessageBox::Cancel);
    box->setDefaultButton(qobject_cast<QPushButton*>(buttons.first()));
    box->setEscapeButton(cancel);
    box->exec();
    if (!box)
        return -1;
    const int chosen = static_cast<int>(buttons.indexOf(box->clickedButton()));
    delete box.data();
    return chosen;
}

bool ExcelScreen::confirm_discard(const QString& action) {
    if (auto* sheet = current_sheet())
        sheet->finish_editing();
    if (!dirty_)
        return true;
    const QPointer<ExcelScreen> self = this;
    const int choice = ask(tr("Unsaved changes"), tr("\"%1\" has unsaved changes.").arg(file_name_),
                           tr("%1 will discard them unless you save them first.").arg(action),
                           {{tr("Save"), false}, {tr("Discard"), true}});
    if (!self || choice < 0)
        return false;
    if (choice == 1)
        return true;
    save_in_place(true);
    return self && !dirty_;
}

bool ExcelScreen::confirm_close() {
    if (handed_over_)
        return true;
    if (auto* sheet = current_sheet())
        sheet->finish_editing();
    give_up_ = false;
    if (!dirty_)
        return true;
    if (busy_) {
        QMessageBox::information(this, tr("Unsaved changes"),
                                 tr("\"%1\" is being saved. Close the window again in a moment.").arg(file_name_));
        return false;
    }
    const QPointer<ExcelScreen> self = this;
    const int choice = ask(tr("Unsaved changes"), tr("Save the changes to \"%1\"?").arg(file_name_), QString(),
                           {{tr("Save"), false}, {tr("Don't Save"), true}});
    if (!self || choice < 0)
        return false;
    if (choice == 1) {
        give_up_ = true; // until something changes again, in case the window stays open after all
        return true;
    }
    save_in_place(true);
    return self && !dirty_;
}

// ── Opening ──────────────────────────────────────────────────────────────────

bool ExcelScreen::open_file_path(const QString& path) {
    if (busy_) {
        queued_path_ = path; // a restored workbook is still being read, for example
        return true;
    }
    if (!QFileInfo(path).isFile()) {
        QMessageBox::warning(this, tr("Open failed"), tr("The file no longer exists:\n%1").arg(path));
        return false;
    }
    if (!confirm_discard(tr("Opening another file")))
        return false;
    load(path, true);
    return true;
}

void ExcelScreen::on_import() {
    if (busy_)
        return;
    const QPointer<ExcelScreen> self = this;
    if (!confirm_discard(tr("Importing a different file")) || !self)
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import Spreadsheet"), {}, tr("Spreadsheet Files (*.xlsx *.xlsm *.csv *.tsv);;All Files (*)"));
    if (!self || path.isEmpty())
        return;
    load(path, true);
}

void ExcelScreen::load(const QString& path, bool asked_for, int tab) {
    const QString name = xl_shown_name(path);
    set_busy(true, tr("Importing %1...").arg(name));
    xl_in_background(
        this, [path]() { return open_spreadsheet(path); },
        [this, path, name, asked_for, tab](const OpenedSpreadsheet& opened) {
            restoring_.clear();
            if (opened.problem != OpenProblem::None) {
                LOG_WARN("ExcelScreen",
                         logf("Spreadsheet could not be opened", {{"path", log_path(path)},
                                                                  {"problem", static_cast<int>(opened.problem)},
                                                                  {"detail", opened.detail}}));
                if (!asked_for)
                    status_note_ = tr("%1 could not be opened again").arg(name);
                set_busy(false);
                if (asked_for)
                    QMessageBox::warning(this, tr("Import failed"), xl_open_problem(opened.problem, path));
                return;
            }
            show_opened(opened, tab);
            set_busy(false);
            LOG_INFO("ExcelScreen",
                     logf("Spreadsheet opened", {{"path", log_path(path)}, {"sheets", opened.sheets.size()}}));
            if (!asked_for)
                return;
            xl_register(path, true);
            if (!opened.file.partly_loaded())
                return;
            const QString rows = formatting::number(opened.file.base.limits.rows, 0);
            QMessageBox::information(
                this, tr("Import truncated"),
                opened.file.kind == SpreadsheetFile::Kind::Csv
                    ? tr("This file is longer than the spreadsheet can show: only its beginning, up to %1 rows, was "
                         "loaded.")
                          .arg(rows)
                    : tr("This workbook is larger than the spreadsheet can show: only the first %1 rows and %2 columns "
                         "of each sheet were loaded. The rest stays in the file when you save.")
                          .arg(rows)
                          .arg(opened.file.base.limits.cols));
        });
}

void ExcelScreen::show_opened(const OpenedSpreadsheet& opened, int tab) {
    drop_recovery(); // of the workbook that was open: saved, or given up by the user
    {
        const QSignalBlocker quiet(sheet_tabs_);
        while (sheet_tabs_->count() > 0) {
            QWidget* old = sheet_tabs_->widget(0);
            sheet_tabs_->removeTab(0);
            old->deleteLater();
        }
        for (const SheetState& state : opened.sheets) {
            auto* sheet = new SpreadsheetWidget(state.name, 100, 26, sheet_tabs_);
            sheet->set_state(state);
            add_sheet_tab(sheet);
        }
        sheet_tabs_->setCurrentIndex(std::clamp(tab, 0, sheet_tabs_->count() - 1));
    }
    ++document_;
    file_ = opened.file;
    file_name_ = file_.path.isEmpty() ? QStringLiteral("Untitled.xlsx") : xl_shown_name(file_.path);
    dirty_ = false;
    give_up_ = false;
    ++revision_;
    status_note_.clear();
    told_.clear();
    csv_values_ok_ = false;
    update_status();
    ScreenStateManager::instance().notify_changed(this);
}

// ── Saving ───────────────────────────────────────────────────────────────────

ExcelScreen::SaveJob ExcelScreen::save_job() {
    if (auto* sheet = current_sheet())
        sheet->finish_editing();
    SaveJob job;
    job.file = file_;
    job.name = file_name_;
    job.document = document_;
    job.revision = revision_;
    for (int i = 0; i < sheet_tabs_->count(); ++i) {
        if (auto* sheet = sheet_at(i)) {
            job.sheets.append(sheet->snapshot());
            job.widgets.append(sheet);
        }
    }
    return job;
}

void ExcelScreen::on_save() {
    save_in_place(false);
}

void ExcelScreen::on_export() {
    if (!busy_)
        save_as(save_job(), false);
}

void ExcelScreen::save_in_place(bool wait) {
    if (busy_)
        return;
    SaveJob job = save_job();
    job.wait = wait;
    job.path = file_.path;
    job.in_place = file_.kind != SpreadsheetFile::Kind::None;
    if (file_.kind == SpreadsheetFile::Kind::Csv) {
        job.csv = true;
        job.agreed = csv_values_ok_;
        const auto own = std::find_if(job.sheets.cbegin(), job.sheets.cend(),
                                      [](const xlsx::GridSheet& s) { return s.source == 0; });
        job.in_place = own != job.sheets.cend(); // the CSV's own sheet may have been deleted
        job.which = static_cast<int>(own - job.sheets.cbegin());
    }
    if (job.in_place)
        run_save(job);
    else
        save_as(job, false);
}

void ExcelScreen::save_as(SaveJob job, bool agreed) {
    const QFileInfo open_file(job.file.path);
    const QString own = job.file.kind == SpreadsheetFile::Kind::Workbook ? open_file.suffix().toLower() : QString();
    const bool other_format = !own.isEmpty() && own != QLatin1String("xlsx"); // .xlsm keeps its macros as .xlsm only
    const QString plain = tr("Excel Files (*.xlsx)");
    QString name = QFileInfo(job.name).completeBaseName();
    if (agreed)
        name = tr("%1 (copy)").arg(name);
    name += QLatin1Char('.') + (other_format && !agreed ? own : QStringLiteral("xlsx"));
    if (!job.file.path.isEmpty() && !xl_is_managed(job.file.path))
        name = open_file.dir().filePath(name);

    // The dialog runs an event loop in which the panel can be rebuilt; `job` holds
    // everything the save needs, and `self` tells whether this screen still exists.
    const QPointer<ExcelScreen> self = this;
    QString path = QFileDialog::getSaveFileName(
        this, tr("Export as XLSX"), name,
        other_format ? tr("Same format as the original (*.%1)").arg(own) + QStringLiteral(";;") + plain : plain);
    if (!self || path.isEmpty())
        return;
    // QFileDialog on Linux/macOS does not always append the filter suffix.
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != QLatin1String("xlsx") && (own.isEmpty() || suffix != own))
        path += QStringLiteral(".xlsx");

    job.csv = false;
    job.which = 0;
    job.planned = false;
    job.in_place = xl_same_file(path, job.file.path);
    job.path = job.in_place ? job.file.path : path;
    job.agreed = agreed && !job.in_place;
    job.replace = false;
    run_save(job);
}

void ExcelScreen::on_export_csv() {
    if (busy_)
        return;
    auto* sheet = current_sheet();
    if (!sheet)
        return;
    // CSV carries values, as Excel's "Save as CSV" does. Taken before the dialog, see save_as().
    sheet->finish_editing();
    SaveJob job;
    job.file = file_;
    job.name = file_name_;
    job.sheets = {sheet->snapshot()};
    job.csv = true;
    job.stays_open = true;

    const QPointer<ExcelScreen> self = this;
    QString path =
        QFileDialog::getSaveFileName(this, tr("Export CSV"), sheet->sheet_name() + ".csv", tr("CSV Files (*.csv)"));
    if (!self || path.isEmpty())
        return;
    if (!path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive))
        path += QLatin1String(".csv");
    if (xl_same_file(path, file_.path)) {
        if (file_.kind == SpreadsheetFile::Kind::Csv && job.sheets.first().source == 0)
            save_in_place(false);
        else
            QMessageBox::warning(this, tr("Export CSV"),
                                 tr("\"%1\" is the file that is open here. Choose another name.").arg(file_name_));
        return;
    }
    job.path = path;
    run_save(job);
}

void ExcelScreen::run_save(const SaveJob& job) {
    if (job.wait) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        SaveJob now = job;
        now.work();
        QApplication::restoreOverrideCursor();
        finish_save(now);
        return;
    }
    set_busy(true, tr("Saving %1...").arg(xl_shown_name(job.path)));
    xl_in_background(
        this,
        [job]() {
            SaveJob now = job;
            now.work();
            return now;
        },
        [this](const SaveJob& done) {
            set_busy(false);
            finish_save(done);
        });
}

void ExcelScreen::finish_save(const SaveJob& job) {
    if (job.done) {
        adopt_saved(job);
        return;
    }
    if (!job.tried) {
        ask_about_save(job);
        return;
    }
    LOG_ERROR("ExcelScreen",
              logf("Spreadsheet could not be saved",
                   {{"path", log_path(job.path)}, {"result", static_cast<int>(job.result)}, {"error", job.detail}}));
    QMessageBox::warning(
        this, tr("Save failed"),
        tr("\"%1\" was not saved. %2").arg(xl_shown_name(job.path), xl_write_problem(job.result)) +
            (QFileInfo::exists(job.path) ? QStringLiteral("\n\n") + tr("The file on disk is unchanged.") : QString()));
}

void ExcelScreen::ask_about_save(const SaveJob& job) {
    const SavePlan& plan = job.plan;
    const QPointer<ExcelScreen> self = this;
    const QString copy = tr("Save a Copy…");

    if (plan.bytes.isEmpty()) {
        if (!job.csv) { // no workbook can hold this
            QMessageBox::warning(
                this, tr("Save failed"),
                tr("This spreadsheet cannot be saved as an Excel workbook: %1.").arg(xl_reasons(plan)) +
                    QStringLiteral("\n\n") + tr("The CSV button saves one sheet without this limit."));
            return;
        }
        if (ask(tr("Save"), tr("The changes cannot be saved into \"%1\": %2.").arg(job.name, xl_reasons(plan)),
                tr("A copy will only have the rows that were loaded. The original stays as it is."),
                {{copy, false}}) == 0)
            save_as(job, true);
        return;
    }

    if (!job.in_place) { // a new file: say what it will not have before it is written
        QStringList more;
        if (!plan.obstacles.isEmpty())
            more << tr("Why not everything can be kept: %1.").arg(xl_reasons(plan));
        more << tr("Missing from the new file: %1.").arg(xl_losses(job.file, plan))
             << tr("The original stays as it is.");
        if (ask(tr("Export"), tr("The new file will not have everything that is in \"%1\".").arg(job.name),
                more.join(QStringLiteral("\n\n")), {{tr("Save"), false}}) != 0)
            return;
        SaveJob next = job;
        next.agreed = true;
        run_save(next);
        return;
    }

    // Into the open file itself.
    const bool newer = job.disk == SaveJob::Disk::Changed && !job.replace;
    const bool less = job.leaves_out() && !job.agreed;
    QStringList more;
    if (newer)
        more << tr("Another program changed the file after you opened it. Saving would replace those changes.");
    if (less && job.csv) {
        if (!plan.formulas_as_values.isEmpty())
            more << tr("Formulas will be saved as their results only.");
        if (!plan.other_sheets.isEmpty())
            more << tr("These sheets will not be saved: %1.").arg(plan.other_sheets.join(QStringLiteral(", ")));
        if (plan.as_utf8)
            more << tr("The file's character set lacks some of the characters, so the file will change to UTF-8.");
    } else if (less) {
        if (!plan.obstacles.isEmpty())
            more << tr("Reason: %1.").arg(xl_reasons(plan));
        more << tr("Overwriting the file would remove from it: %1.").arg(xl_losses(job.file, plan));
    }
    if (less && !job.csv)
        more << tr("A copy will lack the same things, but the original stays as it is.");

    QVector<QPair<QString, bool>> choices;
    choices.append({less && job.csv ? tr("Save as Excel Workbook…") : copy, false});
    // Rows that were never loaded cannot be brought back by anyone: no overwriting then.
    if (less && job.csv)
        choices.append({tr("Save as CSV Anyway"), true});
    else if (!plan.rows_missing)
        choices.append({tr("Overwrite Anyway"), true});
    const int choice =
        ask(tr("Save"),
            less && job.csv ? tr("\"%1\" is a CSV file, which can only hold one sheet of plain values.").arg(job.name)
            : less          ? tr("The changes cannot be put into \"%1\" without losing part of it.").arg(job.name)
                            : tr("\"%1\" is not the file you opened any more.").arg(job.name),
            more.join(QStringLiteral("\n\n")), choices);
    if (!self || choice < 0)
        return;
    if (choice == 0) {
        save_as(job, less && !job.csv);
        return;
    }
    if (less && job.csv)
        csv_values_ok_ = true;
    SaveJob next = job;
    next.agreed = true;
    next.replace = true;
    run_save(next);
}

void ExcelScreen::adopt_saved(const SaveJob& job) {
    LOG_INFO("ExcelScreen", logf("Spreadsheet saved",
                                 {{"path", log_path(job.path)}, {"in_place", job.in_place}, {"written", job.tried}}));
    // Another file may have been opened while the save dialog was up.
    if (job.stays_open || job.document != document_) {
        status_note_ = tr("Exported %1").arg(QFileInfo(job.path).fileName());
        update_status();
        xl_register(job.path, true);
        return;
    }
    file_ = job.plan.after;
    for (int i = 0; i < job.widgets.size(); ++i) {
        SpreadsheetWidget* sheet = job.widgets[i];
        if (!sheet)
            continue;
        const int source = !job.csv ? i : i == job.which ? 0 : -1;
        sheet->set_file_sheet(source, rows_in_file(file_, source), columns_in_file(file_, source));
        const QString name = job.plan.names.value(i, sheet->sheet_name());
        if (name != sheet->sheet_name()) { // a name Excel does not accept
            sheet->set_sheet_name(name);
            sheet_tabs_->setTabText(sheet_tabs_->indexOf(sheet), literal_ampersands(name));
        }
    }
    if (job.tried)
        xl_register(job.path, !job.in_place);
    file_name_ = xl_shown_name(job.path);
    drop_recovery();
    dirty_ = revision_ != job.revision;
    give_up_ = false;
    if (job.tried)
        status_note_ = tr("Saved %1").arg(formatting::time(QDateTime::currentDateTime(), true));
    else if (job.disk == SaveJob::Disk::Changed)
        status_note_ = tr("Nothing to save, but another program has changed the file");
    else
        status_note_ = tr("Nothing to save");
    if (job.tried && job.plan.left_to_excel > 0)
        status_note_ +=
            QStringLiteral(" · ") + tr("%n formula(s) left for Excel to calculate", "", job.plan.left_to_excel);
    if (dirty_)
        write_recovery(false); // changed while it was being saved
    update_status();
    ScreenStateManager::instance().notify_changed(this);
    tell_about_formulas(job);
}

void ExcelScreen::tell_about_formulas(const SaveJob& job) {
    if (job.csv)
        return; // asked before
    auto new_ones = [this, &job](const QVector<xlsx::CellAddress>& cells) {
        QStringList names;
        int more = 0;
        for (const xlsx::CellAddress& a : cells) {
            QString text;
            for (const xlsx::GridSheet& s : job.sheets)
                if (s.name == a.sheet)
                    text = s.cells.value(a.row).value(a.col);
            const QString key = xl_cell_name(a) + text;
            if (told_.contains(key))
                continue;
            told_.insert(key);
            if (names.size() < 12)
                names << xl_cell_name(a);
            else
                ++more;
        }
        if (more > 0)
            names << tr("%n more", "", more);
        return names.join(QStringLiteral(", "));
    };
    QStringList notes;
    if (const QString cells = new_ones(job.plan.formulas_as_text); !cells.isEmpty())
        notes << tr("Excel cannot read these formulas, so they were saved as text: %1").arg(cells);
    if (const QString cells = new_ones(job.plan.formulas_as_values); !cells.isEmpty())
        notes << tr("These formulas need something the new file does not have (a name, a table or an array). The value "
                    "each one had when the file was opened was saved instead: %1")
                     .arg(cells);
    if (!notes.isEmpty())
        QMessageBox::information(this, tr("Some formulas were not saved as formulas"),
                                 notes.join(QStringLiteral("\n\n")));
}

// ── Recovery copy ────────────────────────────────────────────────────────────

QVector<ExcelScreen*>& ExcelScreen::live_screens() {
    static QVector<ExcelScreen*> screens;
    return screens;
}

ExcelScreen::~ExcelScreen() {
    live_screens().removeAll(this);
    if (handed_over_)
        return; // the new panel goes on with the copy
    if (give_up_) {
        drop_recovery();
        return;
    }
    write_recovery(true);
    if (recovery_)
        xl_recovery_store().let_go(recovery_->id());
}

bool ExcelScreen::write_recovery(bool wait) {
    if (!dirty_ || handed_over_ || (recovery_ && recovered_revision_ >= revision_))
        return true;
    if (recovery_running_ && !wait)
        return true; // the timer comes back to it
    if (!recovery_) {
        const QString id = RecoveryStore::new_id();
        xl_recovery_store().hold(id);
        recovery_ = std::make_shared<RecoveryWriter>(xl_recovery_store(), id);
        original_copied_ = false;
        recovered_revision_ = 0;
        ScreenStateManager::instance().notify_changed(this); // so that the panel finds it again
    }
    QElapsedTimer clock;
    clock.start();
    QVector<SheetState> states;
    for (int i = 0; i < sheet_tabs_->count(); ++i)
        if (const auto* sheet = sheet_at(i))
            states.append(sheet->state());
    // A large workbook takes a moment to read out: leave more time between copies then.
    recovery_timer_->setInterval(static_cast<int>(std::clamp<qint64>(clock.elapsed() * 20, 2000, 60000)));

    auto work = [writer = recovery_, states, file = file_, tab = sheet_tabs_->currentIndex(), revision = revision_,
                 title = file_name_, with_original = !original_copied_]() {
        RecoveryStore::Files files;
        if (with_original && file.kind != SpreadsheetFile::Kind::None)
            files.append({kXlOriginal, file.base.bytes});
        files.append({kXlEdits, pack_spreadsheet(file, states, tab)});
        return writer->write(revision, title, file.path, files);
    };
    auto written = [this, writer = recovery_, revision = revision_](bool ok) {
        if (writer != recovery_)
            return; // saved or closed meanwhile
        if (ok) {
            original_copied_ = true;
            recovered_revision_ = std::max(recovered_revision_, revision);
        } else {
            LOG_WARN("ExcelScreen", "Recovery copy of the open workbook could not be written");
            recovery_timer_->setInterval(60000);
            status_note_ = tr("Unsaved changes could not be backed up");
            update_status();
        }
        if (dirty_ && recovered_revision_ < revision_ && !recovery_timer_->isActive())
            recovery_timer_->start();
    };
    if (wait) {
        const bool ok = work();
        if (ok) {
            original_copied_ = true;
            recovered_revision_ = revision_;
        }
        return ok;
    }
    recovery_running_ = true;
    xl_in_background(this, work, [this, written](bool ok) {
        recovery_running_ = false;
        written(ok);
    });
    return true;
}

void ExcelScreen::drop_recovery() {
    if (recovery_timer_)
        recovery_timer_->stop();
    if (!recovery_)
        return;
    recovery_->remove();
    xl_recovery_store().let_go(recovery_->id());
    recovery_.reset();
    recovered_revision_ = 0;
    original_copied_ = false;
}

void ExcelScreen::flush_pending_state() {
    if (!busy_ && !give_up_)
        write_recovery(true);
}

bool ExcelScreen::hand_over() {
    if (busy_ || !write_recovery(true))
        return false;
    if (recovery_)
        xl_recovery_store().let_go(recovery_->id());
    handed_over_ = true;
    recovery_timer_->stop();
    return true;
}

bool ExcelScreen::open_recovery(const QString& id, const QString& path_instead) {
    const RecoveryStore store = xl_recovery_store();
    RecoveryStore::Copy copy;
    if (!store.find(id, &copy) || !store.hold(id))
        return false;
    set_busy(true, tr("Restoring %1...").arg(copy.title));
    struct Restored {
        bool ok = false;
        OpenedSpreadsheet opened;
        int tab = 0;
    };
    xl_in_background(
        this,
        [store, id]() {
            Restored r;
            r.ok = unpack_spreadsheet(store.read(id, kXlEdits), store.read(id, kXlOriginal), &r.opened, &r.tab);
            return r;
        },
        [this, store, copy, path_instead](const Restored& r) {
            restoring_.clear();
            if (!r.ok) {
                store.let_go(copy.id);
                LOG_ERROR("ExcelScreen", logf("Recovery copy could not be read", {{"id", copy.id}}));
                status_note_ = tr("The unsaved changes of %1 could not be read").arg(copy.title);
                set_busy(false);
                if (!path_instead.isEmpty())
                    load(path_instead, false);
                return;
            }
            show_opened(r.opened, r.tab);
            file_name_ = copy.title;
            recovery_ = std::make_shared<RecoveryWriter>(store, copy.id);
            original_copied_ = true;
            recovered_revision_ = revision_;
            dirty_ = true;
            status_note_ = tr("Unsaved changes of %1 restored")
                               .arg(formatting::date_time(copy.saved_at, formatting::DateStyle::Medium));
            set_busy(false);
            LOG_INFO("ExcelScreen", logf("Unsaved changes restored", {{"id", copy.id}}));
            ScreenStateManager::instance().notify_changed(this);
            for (ExcelScreen* screen : live_screens())
                screen->refresh_recovery_bar(); // one copy less to offer
        });
    return true;
}

QWidget* ExcelScreen::build_recovery_bar() {
    recovery_bar_ = new QWidget(this);
    recovery_bar_->setObjectName(QStringLiteral("excelRecoveryBar"));
    recovery_bar_->setAttribute(Qt::WA_StyledBackground, true);
    recovery_bar_->setAccessibleName(tr("Unsaved changes that were kept"));
    recovery_bar_->setStyleSheet(
        QStringLiteral("#excelRecoveryBar { background:%1; border-bottom:1px solid %2; border-left:3px solid %3; }"
                       "#excelRecoveryBar QLabel { background:transparent; color:%4; }")
            .arg(colors::ACCENT_BG(), colors::BORDER_MED(), colors::AMBER(), colors::TEXT_PRIMARY()));
    auto* hl = new QHBoxLayout(recovery_bar_);
    hl->setContentsMargins(12, 6, 8, 6);
    recovery_label_ = new QLabel(recovery_bar_);
    recovery_label_->setWordWrap(true);
    hl->addWidget(recovery_label_, 1);
    recovery_open_btn_ = new QPushButton(tr("Show…"), recovery_bar_);
    connect(recovery_open_btn_, &QPushButton::clicked, this, &ExcelScreen::open_kept_copy);
    hl->addWidget(recovery_open_btn_);
    recovery_later_btn_ = new QPushButton(tr("Not Now"), recovery_bar_);
    connect(recovery_later_btn_, &QPushButton::clicked, this, [this]() {
        bar_dismissed_ = true; // the copies stay; the bar is back with the next panel or start
        refresh_recovery_bar();
    });
    hl->addWidget(recovery_later_btn_);
    recovery_bar_->hide();
    return recovery_bar_;
}

void ExcelScreen::refresh_recovery_bar() {
    const int kept = bar_dismissed_ ? 0 : static_cast<int>(RecoveryDialog::available(xl_recovery_store()).size());
    recovery_label_->setText(tr("%n spreadsheet(s) with unsaved changes were kept.", "", kept));
    recovery_bar_->setVisible(kept > 0);
}

void ExcelScreen::open_kept_copy() {
    if (busy_)
        return;
    const QPointer<ExcelScreen> self = this;
    const QPointer<RecoveryDialog> dialog(new RecoveryDialog(xl_recovery_store(), this));
    const bool open = dialog->exec() == QDialog::Accepted;
    if (!self)
        return;
    const QString id = dialog ? dialog->chosen() : QString();
    delete dialog.data();
    if (open && !id.isEmpty() && confirm_discard(tr("Opening another file")) && self)
        open_recovery(id, {});
    if (self)
        refresh_recovery_bar();
}

// ── IStatefulScreen ──────────────────────────────────────────────────────────

QVariantMap ExcelScreen::save_state() const {
    if (!restoring_.isEmpty())
        return restoring_; // closed again before the workbook was back
    QVariantMap state{{QStringLiteral("tab_index"), sheet_tabs_->currentIndex()}};
    if (!file_.path.isEmpty())
        state.insert(QStringLiteral("path"), file_.path);
    if (recovery_)
        state.insert(QStringLiteral("recovery"), recovery_->id());
    return state;
}

void ExcelScreen::restore_state(const QVariantMap& state) {
    const int tab = state.value(QStringLiteral("tab_index")).toInt();
    const QString path = state.value(QStringLiteral("path")).toString();
    const QString copy = state.value(QStringLiteral("recovery")).toString();
    // Unsaved work stays, whatever a layout says; so does a workbook the state knows nothing better than.
    if (busy_ || dirty_ || (path.isEmpty() && copy.isEmpty()) || xl_same_file(path, file_.path)) {
        if (tab >= 0 && tab < sheet_tabs_->count())
            sheet_tabs_->setCurrentIndex(tab);
        return;
    }
    restoring_ = state;
    if (!copy.isEmpty() && open_recovery(copy, path))
        return;
    // One file in two panels would make each overwrite the other: the first one keeps it.
    const bool elsewhere =
        std::any_of(live_screens().cbegin(), live_screens().cend(), [this, &path](const ExcelScreen* s) {
            return s != this && !s->handed_over_ && xl_same_file(s->file_.path, path);
        });
    if (path.isEmpty() || elsewhere) {
        restoring_.clear();
        if (elsewhere) {
            status_note_ = tr("%1 is open in another panel").arg(xl_shown_name(path));
            update_status();
        }
        return;
    }
    load(path, false, tab);
}

} // namespace fincept::screens

// src/screens/excel/ExcelScreen.h
// Full-featured Excel/Spreadsheet screen with multi-sheet tabs,
// formula bar, import/export (.xlsx), snapshots, and dark theme.
#pragma once

#include "screens/common/ISectionLinked.h"
#include "screens/common/IStatefulScreen.h"
#include "screens/common/RecoveryStore.h"
#include "screens/excel/SpreadsheetFile.h"

#include <QElapsedTimer>
#include <QEvent>
#include <QHideEvent>
#include <QLabel>
#include <QPair>
#include <QPushButton>
#include <QSet>
#include <QShowEvent>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <memory>

class QTimer;

namespace fincept::screens {

class SpreadsheetWidget;

class ExcelScreen : public QWidget, public IStatefulScreen, public ISectionLinked {
    Q_OBJECT
  public:
    explicit ExcelScreen(QWidget* parent = nullptr);
    ~ExcelScreen() override;

    /// ISectionLinked — "import" (the IMPORT file picker; asks before discarding edits) |
    /// "sheet:<name>" (that sheet tab, as a click). focus unused.
    bool open_section(const QString& section, const QString& focus) override;

    /// Load a .xlsx/.csv from disk, replacing the workbook (asks before
    /// discarding unsaved edits). Returns false if nothing will be opened.
    bool open_file_path(const QString& path);

    /// For callers that may run before the screen has been constructed (the
    /// File Manager "EXCEL" button navigates here lazily): opens the file now when
    /// a live ExcelScreen exists, otherwise parks the path so the next
    /// ExcelScreen to be shown picks it up.
    static void open_when_ready(const QString& path);

    /// Brings back the open workbook: its unsaved changes from the recovery copy, else the file.
    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "excel"; }
    int state_version() const override { return 1; }
    void flush_pending_state() override;
    bool confirm_close() override;
    bool hand_over() override;

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private slots:
    void on_import();
    void on_export();
    /// Ctrl+S: put the changes into the open file (Save As when there is none).
    void on_save();
    void on_add_sheet();
    void on_delete_sheet();
    void on_rename_sheet();
    void on_tab_changed(int index);
    void on_export_csv();

  private:
    void build_ui();
    QWidget* build_toolbar();
    void retranslateUi();
    void update_status();
    SpreadsheetWidget* current_sheet() const;
    SpreadsheetWidget* sheet_at(int index) const;
    QString generate_sheet_name() const;
    int add_sheet_tab(SpreadsheetWidget* sheet);

    /// Lock/unlock the toolbar and grid while a worker is reading/writing.
    void set_busy(bool busy, const QString& message = {});
    /// Something changed: warn before it is discarded, and keep a recovery copy.
    void mark_dirty();
    /// Attach a new sheet's data_changed to mark_dirty().
    void watch_sheet(SpreadsheetWidget* sheet);

    // ── Files (ExcelScreen_Files.cpp) ────────────────────────────────────────
    struct SaveJob;

    /// Reads the file on a worker thread and shows it. `asked_for`: by the user just now,
    /// not by a restored panel, which stays quiet about problems.
    void load(const QString& path, bool asked_for, int tab = 0);
    void show_opened(const OpenedSpreadsheet& opened, int tab);
    /// Everything a save needs, taken out of the widgets at once.
    SaveJob save_job();
    void save_in_place(bool wait);
    /// `agreed`: the user already knows what the copy will not have.
    void save_as(SaveJob job, bool agreed);
    void run_save(const SaveJob& job);
    void finish_save(const SaveJob& job);
    void adopt_saved(const SaveJob& job);
    void ask_about_save(const SaveJob& job);
    void tell_about_formulas(const SaveJob& job);
    /// Index of the clicked choice (label, destructive), the first being the default; -1 for
    /// Cancel - or when the screen is gone, so callers return at once then.
    int ask(const QString& title, const QString& text, const QString& more,
            const QVector<QPair<QString, bool>>& choices);
    /// Returns true if it is safe to proceed: nothing unsaved, or saved now, or
    /// given up by the user. `action` names what is about to happen.
    bool confirm_discard(const QString& action);

    // ── Recovery copy ────────────────────────────────────────────────────────
    static QVector<ExcelScreen*>& live_screens();
    QWidget* build_recovery_bar();
    void refresh_recovery_bar();
    void open_kept_copy();
    /// Writes the copy unless it is current already. False when that failed.
    bool write_recovery(bool wait);
    /// Its changes are saved or given up.
    void drop_recovery();
    /// Opens a copy as this screen's workbook; false when another panel has it or it is gone.
    bool open_recovery(const QString& id, const QString& path_instead);

    QTabWidget* sheet_tabs_ = nullptr;
    QLabel* status_label_ = nullptr;
    QString file_name_ = "Untitled.xlsx";
    SpreadsheetFile file_; // what the workbook was opened from or last saved to
    bool dirty_ = false;
    bool busy_ = false;          // a read or write is running on a worker thread
    quint64 document_ = 0;       // counts the workbooks shown here
    quint64 revision_ = 0;       // counts the changes
    QString status_note_;        // result of the last save or restore, until the next change
    QString queued_path_;        // to be opened once the current read or write is done
    QVariantMap restoring_;      // the state being restored, until its file has been read
    QSet<QString> told_;         // formulas the user knows are not stored as formulas
    bool csv_values_ok_ = false; // the user chose to keep a CSV although it only holds values

    std::shared_ptr<RecoveryWriter> recovery_;
    quint64 recovered_revision_ = 0; // newest change that is in the copy
    bool original_copied_ = false;
    bool recovery_running_ = false;
    QTimer* recovery_timer_ = nullptr;
    bool give_up_ = false;     // closing without saving: the copy goes with the screen
    bool handed_over_ = false; // another window's panel continues with the copy
    bool bar_dismissed_ = false;
    bool bar_checked_ = false;
    QWidget* recovery_bar_ = nullptr;
    QLabel* recovery_label_ = nullptr;
    QPushButton* recovery_open_btn_ = nullptr;
    QPushButton* recovery_later_btn_ = nullptr;

    // Toolbar text widgets (cached for retranslateUi)
    QLabel* toolbar_title_ = nullptr;
    QPushButton* import_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    QPushButton* export_csv_btn_ = nullptr;
    QPushButton* add_sheet_btn_ = nullptr;
    QPushButton* rename_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
};

} // namespace fincept::screens

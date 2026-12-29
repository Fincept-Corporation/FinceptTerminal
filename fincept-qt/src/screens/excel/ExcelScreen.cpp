// src/screens/excel/ExcelScreen.cpp
#include "screens/excel/ExcelScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/common/CommandRows.h"
#include "screens/excel/SpreadsheetWidget.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/MnemonicText.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace fincept::screens {

using namespace fincept::ui;

static QString kAccent() {
    return QString(colors::AMBER()); // the theme accent
}

// Parked path for ExcelScreen::open_when_ready() (File Manager "EXCEL" button,
// which can fire before this lazily-built screen exists).
static QString g_excel_pending_path;

// ─────────────────────────────────────────────────────────────────────────────
// Constructor
// ─────────────────────────────────────────────────────────────────────────────

ExcelScreen::ExcelScreen(QWidget* parent) : QWidget(parent) {
    // Started by the first change after a recovery copy, not by the clock.
    recovery_timer_ = new QTimer(this);
    recovery_timer_->setSingleShot(true);
    recovery_timer_->setInterval(2000);
    connect(recovery_timer_, &QTimer::timeout, this, [this]() { write_recovery(false); });
    build_ui();
    live_screens().append(this);
}

void ExcelScreen::open_when_ready(const QString& path) {
    if (path.isEmpty())
        return;
    const QVector<ExcelScreen*>& screens = live_screens();
    for (qsizetype i = screens.size() - 1; i >= 0; --i) {
        if (!screens[i]->handed_over_) {
            screens[i]->open_file_path(path);
            return;
        }
    }
    g_excel_pending_path = path;
}


// ─────────────────────────────────────────────────────────────────────────────
// Show / Hide
// ─────────────────────────────────────────────────────────────────────────────

void ExcelScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    LOG_DEBUG("ExcelScreen", "Screen shown");

    // A file handed over by the File Manager before this screen existed.
    if (!g_excel_pending_path.isEmpty()) {
        const QString pending = std::exchange(g_excel_pending_path, QString());
        QTimer::singleShot(0, this, [this, pending]() { open_file_path(pending); });
    }
    // Other panels may still be coming back with their own workbooks: what nobody has
    // claimed after a moment was left behind.
    if (!bar_checked_) {
        bar_checked_ = true;
        QTimer::singleShot(3000, this, [this]() { refresh_recovery_bar(); });
    }
}

void ExcelScreen::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    LOG_DEBUG("ExcelScreen", "Screen hidden");
    recovery_timer_->stop();
    write_recovery(false);
}

// ─────────────────────────────────────────────────────────────────────────────
// Build UI
// ─────────────────────────────────────────────────────────────────────────────

void ExcelScreen::build_ui() {
    setStyleSheet(QString("QWidget { background:%1; color:%2; }").arg(colors::BG_BASE(), colors::TEXT_PRIMARY()));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Toolbar
    root->addWidget(build_toolbar());
    root->addWidget(build_recovery_bar());

    // Tab widget for sheets
    sheet_tabs_ = new QTabWidget(this);
    sheet_tabs_->setTabPosition(QTabWidget::South);
    sheet_tabs_->setMovable(true);
    sheet_tabs_->setTabsClosable(false); // We handle close via button
    sheet_tabs_->setStyleSheet(QString("QTabWidget::pane { border:none; background:%3; }"
                                       "QTabBar { background:%4; }"
                                       "QTabBar::tab { background:%5; color:%6; border:1px solid %7;"
                                       "  padding:4px 14px; font-family:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; margin-right:2px; }"
                                       "QTabBar::tab:selected { background:%2; color:%8; border-color:%2; }"
                                       "QTabBar::tab:!selected:hover { background:%9; color:%10; }")
                                   .arg(fonts::DATA_FAMILY, kAccent(), colors::BG_BASE(), colors::BG_RAISED(),
                                        colors::BG_SURFACE(), colors::TEXT_SECONDARY(), colors::BORDER_MED(),
                                        colors::TEXT_ON_ACCENT(), colors::BG_HOVER())
                                   .arg(colors::TEXT_PRIMARY()));

    // Add initial sheet
    add_sheet_tab(new SpreadsheetWidget("Sheet1", 100, 26, sheet_tabs_));

    connect(sheet_tabs_, &QTabWidget::currentChanged, this, &ExcelScreen::on_tab_changed);
    connect(sheet_tabs_->tabBar(), &QTabBar::tabMoved, this, &ExcelScreen::mark_dirty); // the order is saved too

    // Ctrl+S saves back to the current file path (or prompts on first save) —
    // previously the only way to persist work was the EXPORT button, which
    // always re-asked for a filename.
    auto* save_sc = new QShortcut(QKeySequence::Save, this);
    save_sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(save_sc, &QShortcut::activated, this, &ExcelScreen::on_save);

    root->addWidget(sheet_tabs_, 1);

    // Status bar
    auto* status_bar = new QWidget(this);
    status_bar->setMinimumHeight(24); // grows with the status text at large font sizes
    status_bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    status_bar->setStyleSheet(
        QString("background:%1; border-top:1px solid %2;").arg(colors::BG_RAISED(), colors::BORDER_MED()));

    auto* status_hl = new QHBoxLayout(status_bar);
    status_hl->setContentsMargins(12, 0, 12, 0);
    status_hl->setSpacing(12);

    status_label_ = new QLabel(this);
    status_label_->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    status_hl->addWidget(status_label_);
    status_hl->addStretch();

    root->addWidget(status_bar);

    update_status();
}

QWidget* ExcelScreen::build_toolbar() {
    auto* bar = new QWidget(this);
    bar->setFixedHeight(40);
    bar->setStyleSheet(
        QString("background:%1; border-bottom:1px solid %2;").arg(colors::BG_RAISED(), colors::BORDER_MED()));

    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(4);

    // Title
    toolbar_title_ = new QLabel(tr("EXCEL SPREADSHEET"), bar);
    toolbar_title_->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; margin-right:12px;")
            .arg(kAccent(), fonts::DATA_FAMILY));
    hl->addWidget(toolbar_title_);

    // Button factory
    auto make_btn = [&](const QString& text, const QString& tooltip = {}) -> QPushButton* {
        auto* btn = new QPushButton(text, bar);
        btn->setToolTip(tooltip);
        btn->setStyleSheet(QString("QPushButton { background:%3; color:%4; border:none;"
                                   " font-family:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:600; padding:6px 12px; }"
                                   "QPushButton:hover { background:%5; }"
                                   "QPushButton:pressed { background:%2; color:%6; }")
                               .arg(fonts::DATA_FAMILY, kAccent(), colors::BG_HOVER(), colors::TEXT_PRIMARY(),
                                    colors::BORDER_MED(), colors::TEXT_ON_ACCENT()));
        return btn;
    };

    import_btn_ = make_btn(tr("IMPORT"), tr("Import XLSX/CSV file"));
    import_btn_->setProperty("fincept_agent_risk", "destructive"); // replaces the open workbook
    connect(import_btn_, &QPushButton::clicked, this, &ExcelScreen::on_import);
    hl->addWidget(import_btn_);

    export_btn_ = make_btn(tr("EXPORT"), tr("Export as XLSX"));
    connect(export_btn_, &QPushButton::clicked, this, &ExcelScreen::on_export);
    hl->addWidget(export_btn_);

    export_csv_btn_ = make_btn(tr("CSV"), tr("Export active sheet as CSV"));
    connect(export_csv_btn_, &QPushButton::clicked, this, &ExcelScreen::on_export_csv);
    hl->addWidget(export_csv_btn_);

    // Separator
    auto* sep1 = new QWidget(bar);
    sep1->setFixedSize(1, 20);
    sep1->setStyleSheet(QString("background:%1;").arg(colors::BORDER_MED()));
    hl->addWidget(sep1);

    add_sheet_btn_ = make_btn(tr("+ SHEET"), tr("Add new sheet"));
    connect(add_sheet_btn_, &QPushButton::clicked, this, &ExcelScreen::on_add_sheet);
    hl->addWidget(add_sheet_btn_);

    rename_btn_ = make_btn(tr("RENAME"), tr("Rename current sheet"));
    connect(rename_btn_, &QPushButton::clicked, this, &ExcelScreen::on_rename_sheet);
    hl->addWidget(rename_btn_);

    delete_btn_ = make_btn(tr("DELETE"), tr("Delete current sheet"));
    delete_btn_->setProperty("fincept_agent_risk", "delete");
    delete_btn_->setStyleSheet(
        QString("QPushButton { background:%2; color:%3; border:none;"
                " font-family:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:600; padding:6px 12px; }"
                "QPushButton:hover { background:%4; color:%5; }")
            .arg(fonts::DATA_FAMILY, colors::BG_HOVER(), colors::TEXT_PRIMARY(), colors::DANGER(),
                 colors::TEXT_ON_ACCENT()));
    connect(delete_btn_, &QPushButton::clicked, this, &ExcelScreen::on_delete_sheet);
    hl->addWidget(delete_btn_);

    hl->addStretch();

    // File name label
    auto* fname_label = new QLabel(file_name_, bar);
    fname_label->setObjectName("excelFileName");
    fname_label->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    hl->addWidget(fname_label);

    return bar;
}

// ─────────────────────────────────────────────────────────────────────────────
// Sheet management
// ─────────────────────────────────────────────────────────────────────────────

void ExcelScreen::set_busy(bool busy, const QString& message) {
    busy_ = busy;
    for (QPushButton* btn : {import_btn_, export_btn_, export_csv_btn_, add_sheet_btn_, rename_btn_, delete_btn_}) {
        if (btn)
            btn->setEnabled(!busy);
    }
    if (sheet_tabs_)
        sheet_tabs_->setEnabled(!busy);
    if (busy && status_label_)
        status_label_->setText(message);
    else
        update_status();
    if (!busy && !queued_path_.isEmpty()) {
        const QString path = std::exchange(queued_path_, QString());
        QTimer::singleShot(0, this, [this, path]() { open_file_path(path); });
    }
}

int ExcelScreen::add_sheet_tab(SpreadsheetWidget* sheet) {
    watch_sheet(sheet);
    // "P&L" is a sheet name, not a keyboard shortcut.
    return sheet_tabs_->addTab(sheet, literal_ampersands(sheet->sheet_name()));
}

void ExcelScreen::on_add_sheet() {
    sheet_tabs_->setCurrentIndex(add_sheet_tab(new SpreadsheetWidget(generate_sheet_name(), 100, 26, sheet_tabs_)));
    mark_dirty();
    update_status();
}

// ── Dirty tracking ───────────────────────────────────────────────────────────

void ExcelScreen::watch_sheet(SpreadsheetWidget* sheet) {
    if (!sheet)
        return;
    connect(sheet, &SpreadsheetWidget::data_changed, this, &ExcelScreen::mark_dirty);
    // Excel-style SUM / AVG / COUNT of the selection in the status bar.
    connect(sheet, &SpreadsheetWidget::selection_changed, this, &ExcelScreen::update_status);
}

void ExcelScreen::mark_dirty() {
    ++revision_;
    give_up_ = false;
    const bool news = !dirty_ || !status_note_.isEmpty();
    dirty_ = true;
    status_note_.clear();
    if (news)
        update_status();
    if (!recovery_timer_->isActive())
        recovery_timer_->start();
}

void ExcelScreen::on_delete_sheet() {
    if (sheet_tabs_->count() <= 1) {
        QMessageBox::warning(this, tr("Cannot Delete"), tr("Cannot delete the last sheet."));
        return;
    }

    const QPointer<ExcelScreen> self = this;
    const QPointer<SpreadsheetWidget> sheet = current_sheet();
    if (!sheet)
        return;

    auto reply = QMessageBox::question(this, tr("Delete Sheet"),
                                       tr("Delete \"%1\"? This cannot be undone.").arg(sheet->sheet_name()),
                                       QMessageBox::Yes | QMessageBox::No);

    if (self && sheet && reply == QMessageBox::Yes) {
        sheet_tabs_->removeTab(sheet_tabs_->indexOf(sheet));
        sheet->deleteLater();
        mark_dirty();
        update_status();
    }
}

void ExcelScreen::on_rename_sheet() {
    const QPointer<ExcelScreen> self = this;
    const QPointer<SpreadsheetWidget> sheet = current_sheet();
    if (!sheet)
        return;

    bool ok = false;
    QString name =
        QInputDialog::getText(this, tr("Rename Sheet"), tr("New name:"), QLineEdit::Normal, sheet->sheet_name(), &ok);

    if (!self || !sheet || !ok || name.trimmed().isEmpty())
        return;
    name = name.trimmed();
    if (name == sheet->sheet_name())
        return;

    // A workbook takes neither two sheets of one name nor every character.
    for (int i = 0; i < sheet_tabs_->count(); ++i) {
        const SpreadsheetWidget* other = sheet_at(i);
        if (other && other != sheet && other->sheet_name().compare(name, Qt::CaseInsensitive) == 0) {
            QMessageBox::warning(this, tr("Rename Sheet"), tr("A sheet named \"%1\" already exists.").arg(name));
            return;
        }
    }
    if (!xlsx::is_legal_sheet_name(name)) {
        QMessageBox::warning(this, tr("Rename Sheet"),
                             tr("A sheet name has at most 31 characters, none of them [ ] : * ? / \\, and no "
                                "apostrophe at either end. Excel keeps \"History\" for itself."));
        return;
    }

    sheet_tabs_->setTabText(sheet_tabs_->indexOf(sheet), literal_ampersands(name));
    sheet->set_sheet_name(name);
    mark_dirty();
    update_status();
}

void ExcelScreen::on_tab_changed(int index) {
    Q_UNUSED(index);
    update_status();
    ScreenStateManager::instance().notify_changed(this);
}

// ─────────────────────────────────────────────────────────────────────────────
// Helpers
// ─────────────────────────────────────────────────────────────────────────────

SpreadsheetWidget* ExcelScreen::current_sheet() const {
    return qobject_cast<SpreadsheetWidget*>(sheet_tabs_->currentWidget());
}

SpreadsheetWidget* ExcelScreen::sheet_at(int index) const {
    return qobject_cast<SpreadsheetWidget*>(sheet_tabs_->widget(index));
}

QString ExcelScreen::generate_sheet_name() const {
    // Compare against the names in use: deleting "Sheet2" from Sheet1/2/3 and adding
    // a sheet must not produce a second "Sheet3".
    auto taken = [this](const QString& n) {
        for (int i = 0; i < sheet_tabs_->count(); ++i)
            if (const auto* sheet = sheet_at(i); sheet && sheet->sheet_name().compare(n, Qt::CaseInsensitive) == 0)
                return true;
        return false;
    };
    for (int n = sheet_tabs_->count() + 1; n <= 999; ++n) {
        const QString name = QString("Sheet%1").arg(n);
        if (!taken(name))
            return name;
    }
    return QString("Sheet%1").arg(QDateTime::currentMSecsSinceEpoch());
}

void ExcelScreen::update_status() {
    auto* sheet = current_sheet();
    QString info = tr("File: %1%2  |  Sheets: %3")
                       .arg(file_name_, dirty_ ? QStringLiteral(" *") : QString())
                       .arg(sheet_tabs_->count());
    if (sheet) {
        info += tr("  |  Active: %1  |  %2 rows x %3 cols")
                    .arg(sheet->sheet_name())
                    .arg(sheet->row_count())
                    .arg(sheet->col_count());
        const QString summary = sheet->selection_summary();
        if (!summary.isEmpty())
            info += QStringLiteral("  |  ") + summary;
    }
    if (!status_note_.isEmpty())
        info += QStringLiteral("  |  ") + status_note_;
    if (status_label_)
        status_label_->setText(info);
    if (auto* name = findChild<QLabel*>("excelFileName"))
        name->setText(file_name_);
}

// ── Live language switch ─────────────────────────────────────────────────────

void ExcelScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void ExcelScreen::retranslateUi() {
    if (toolbar_title_)
        toolbar_title_->setText(tr("EXCEL SPREADSHEET"));
    if (import_btn_) {
        import_btn_->setText(tr("IMPORT"));
        import_btn_->setToolTip(tr("Import XLSX/CSV file"));
    }
    if (export_btn_) {
        export_btn_->setText(tr("EXPORT"));
        export_btn_->setToolTip(tr("Export as XLSX"));
    }
    if (export_csv_btn_) {
        export_csv_btn_->setText(tr("CSV"));
        export_csv_btn_->setToolTip(tr("Export active sheet as CSV"));
    }
    if (add_sheet_btn_) {
        add_sheet_btn_->setText(tr("+ SHEET"));
        add_sheet_btn_->setToolTip(tr("Add new sheet"));
    }
    if (rename_btn_) {
        rename_btn_->setText(tr("RENAME"));
        rename_btn_->setToolTip(tr("Rename current sheet"));
    }
    if (delete_btn_) {
        delete_btn_->setText(tr("DELETE"));
        delete_btn_->setToolTip(tr("Delete current sheet"));
    }
    if (recovery_bar_) {
        recovery_open_btn_->setText(tr("Show…"));
        recovery_later_btn_->setText(tr("Not Now"));
        refresh_recovery_bar();
    }
    update_status(); // re-render the status bar summary in the new language
}


// ── ISectionLinked ────────────────────────────────────────────────────────────

bool ExcelScreen::open_section(const QString& section, const QString& focus) {
    Q_UNUSED(focus);
    const QString key = section.trimmed();
    if (key.isEmpty())
        return true;
    if (key.compare(QLatin1String("import"), Qt::CaseInsensitive) == 0) {
        // The IMPORT button (discard question + file picker, both modal): after the link has landed.
        QMetaObject::invokeMethod(this, [this]() { on_import(); }, Qt::QueuedConnection);
        return true;
    }
    QString name;
    if (command_rows::split_kind(key, "sheet", &name) && !name.isEmpty() && sheet_tabs_) {
        for (const Qt::CaseSensitivity cs : {Qt::CaseSensitive, Qt::CaseInsensitive}) {
            for (int i = 0; i < sheet_tabs_->count(); ++i) {
                if (const auto* sheet = sheet_at(i); sheet && sheet->sheet_name().compare(name, cs) == 0) {
                    sheet_tabs_->setCurrentIndex(i); // the sheet tab's click
                    return true;
                }
            }
        }
    }
    return false;
}

// ── Search box rows (core/command/CommandRegistry.h; screens/common/CommandRows.h) ──
namespace {

QList<command::CommandItem> xl_command_rows() {
    namespace rows = command_rows;
    return {
        rows::section(QStringLiteral("excel"), QStringLiteral("import"), ExcelScreen::tr("Import spreadsheet"),
                      {QStringLiteral("import"), QStringLiteral("xlsx"), QStringLiteral("csv"),
                       QStringLiteral("open spreadsheet"), QStringLiteral("workbook")},
                      ExcelScreen::tr("Excel")),
    };
}

void xl_install_commands() {
    command_rows::install(QStringLiteral("excel"), &xl_command_rows);
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(xl_install_commands)

} // namespace fincept::screens

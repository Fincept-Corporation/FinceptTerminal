// BackupsPanel.cpp — see BackupsPanel.h.

#include "screens/settings/BackupsPanel.h"

#include "core/agent/AgentRiskMarkers.h"
#include "screens/settings/SettingsStyles.h"
#include "storage/sqlite/Database.h"
#include "storage/sync/CloudSyncSettings.h"
#include "ui/formatting/DateFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

using Kind = LocalBackup::Kind;

namespace {

QString bkp_time(const QDateTime& at) {
    return ui::formatting::date_time(at, ui::formatting::DateStyle::Medium);
}

QString bkp_kind(Kind kind) {
    switch (kind) {
        case Kind::Daily:
            return BackupsPanel::tr("Daily");
        case Kind::Manual:
            return BackupsPanel::tr("Yours");
        case Kind::BeforeUpdate:
            return BackupsPanel::tr("Before an update");
        case Kind::BeforeSync:
            return BackupsPanel::tr("Before the first cloud sync");
        case Kind::BeforeRestore:
            return BackupsPanel::tr("Before a restore");
    }
    return {};
}

} // namespace

BackupsPanel::BackupsPanel(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("backupsPanel"));
    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(12, 8, 12, 10);
    vl->setSpacing(8);

    auto* head = new QHBoxLayout;
    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("bkpTitle"));
    head->addWidget(title_);
    head->addStretch();
    daily_ = new QCheckBox;
    head->addWidget(daily_);
    vl->addLayout(head);

    info_ = new QLabel;
    info_->setWordWrap(true);
    vl->addWidget(info_);

    scheduled_ = new QWidget;
    scheduled_->setObjectName(QStringLiteral("bkpScheduled"));
    auto* sl = new QHBoxLayout(scheduled_);
    sl->setContentsMargins(10, 6, 10, 6);
    scheduled_text_ = new QLabel;
    scheduled_text_->setWordWrap(true);
    sl->addWidget(scheduled_text_, 1);
    close_now_ = new QPushButton;
    sl->addWidget(close_now_);
    call_off_ = new QPushButton;
    sl->addWidget(call_off_);
    vl->addWidget(scheduled_);

    table_ = new QTableWidget(0, 3);
    table_->setObjectName(QStringLiteral("bkpTable"));
    table_->verticalHeader()->setVisible(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setShowGrid(false);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setHighlightSections(false);
    vl->addWidget(table_);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(6);
    const auto button = [&buttons](const char* name) {
        auto* b = new QPushButton;
        b->setObjectName(QString::fromLatin1(name));
        buttons->addWidget(b);
        return b;
    };
    now_btn_ = button("bkpNow");
    restore_btn_ = button("bkpRestore");
    export_btn_ = button("bkpExport");
    delete_btn_ = button("bkpDelete");
    buttons->addStretch();
    file_btn_ = button("bkpFile");
    folder_btn_ = button("bkpFolder");
    vl->addLayout(buttons);
    // For agents that operate the terminal: these ask the user first.
    for (QPushButton* b : {restore_btn_, delete_btn_, file_btn_})
        b->setProperty(core::agent::kAgentRiskProperty, QStringLiteral("delete"));

    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("bkpStatus"));
    status_->setWordWrap(true);
    vl->addWidget(status_);

    auto& backups = LocalBackups::instance();
    connect(&backups, &LocalBackups::changed, this, [this]() {
        if (isVisible())
            reload();
    });
    connect(&backups, &LocalBackups::done, this, &BackupsPanel::on_done);
    connect(daily_, &QCheckBox::toggled, this, [](bool on) { LocalBackups::instance().set_daily(on); });
    connect(table_, &QTableWidget::itemSelectionChanged, this, &BackupsPanel::update_buttons);
    connect(now_btn_, &QPushButton::clicked, this, [this]() {
        if (LocalBackups::instance().back_up_now())
            say(tr("Saving a copy…"), "plain");
    });
    connect(restore_btn_, &QPushButton::clicked, this, &BackupsPanel::restore);
    connect(export_btn_, &QPushButton::clicked, this, &BackupsPanel::export_selected);
    connect(delete_btn_, &QPushButton::clicked, this, &BackupsPanel::delete_selected);
    connect(file_btn_, &QPushButton::clicked, this, &BackupsPanel::from_file);
    connect(folder_btn_, &QPushButton::clicked, this, []() {
        const QString folder = LocalBackups::folder(Database::instance().path());
        QDir().mkpath(folder);
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    connect(close_now_, &QPushButton::clicked, this,
            []() { QTimer::singleShot(0, qApp, []() { QCoreApplication::quit(); }); });
    connect(call_off_, &QPushButton::clicked, this, [this]() {
        LocalBackups::cancel_restore(Database::instance().path());
        say(tr("The terminal keeps the data it has."), "plain");
        reload();
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { apply_theme(); });
    apply_theme();
    retranslateUi();
}

void BackupsPanel::apply_theme() {
    using namespace ui::colors;
    setStyleSheet(
        QString("QFrame#backupsPanel{background:%1;border:1px solid %2;}"
                "QLabel{background:transparent;color:%3;}"
                "QLabel#bkpTitle{color:%4;font-weight:700;letter-spacing:0.5px;}"
                "QLabel#bkpStatus[tone=\"ok\"]{color:%5;}"
                "QLabel#bkpStatus[tone=\"bad\"]{color:%6;}"
                "QWidget#bkpScheduled{background:%7;border:1px solid %4;}"
                "QWidget#bkpScheduled QLabel{color:%8;}")
            .arg(BG_SURFACE(), BORDER_DIM(), TEXT_SECONDARY(), AMBER(), POSITIVE(), NEGATIVE(), BG_RAISED(),
                 TEXT_PRIMARY()) +
        QString("QPushButton{background:%1;color:%2;border:1px solid %3;padding:4px 10px;}"
                "QPushButton:hover{border-color:%4;}"
                "QPushButton:disabled{color:%5;}"
                "QPushButton#bkpDelete{color:%6;}"
                "QPushButton#bkpDelete:disabled{color:%5;}"
                "QTableWidget#bkpTable{background:%7;color:%2;border:1px solid %3;selection-background-color:%8;"
                "selection-color:%2;}")
            .arg(BG_RAISED(), TEXT_PRIMARY(), BORDER_DIM(), AMBER(), TEXT_DIM(), NEGATIVE(), BG_BASE(), BG_HOVER()) +
        QString("QTableWidget#bkpTable QHeaderView::section{background:%1;color:%2;border:none;"
                "border-bottom:1px solid %3;padding:2px 6px;font-weight:700;}")
            .arg(BG_RAISED(), TEXT_SECONDARY(), BORDER_DIM()) +
        settings_styles::check_ss());
    const int row = QFontMetrics(ui::fonts::font()).height() + 8;
    table_->verticalHeader()->setDefaultSectionSize(row);
    table_->setFixedHeight(row * 8); // seven copies and the header; more scroll
}

void BackupsPanel::retranslateUi() {
    title_->setText(tr("BACKUPS"));
    daily_->setText(tr("Every day"));
    daily_->setToolTip(tr("One copy on each day you use the terminal"));
#ifdef Q_OS_WIN
    const QString secrets = tr("Saved passwords and API keys are in the copies too, encrypted. They can be used again "
                               "only by the same Windows user on this computer; anywhere else they have to be entered "
                               "again.");
#else
    const QString secrets = tr("Saved passwords and API keys are in the copies too, encrypted. They can be used again "
                               "only on this computer; anywhere else they have to be entered again.");
#endif
    info_->setText(tr("A copy of your settings, watchlists, portfolios, notes, reports, workflows and chats. Of the "
                      "daily copies the last %1 days and %2 weeks stay. They are on this computer: export one now and "
                      "then to keep it somewhere else.")
                       .arg(LocalBackups::kDays)
                       .arg(LocalBackups::kWeeks) +
                   QLatin1Char('\n') + secrets);
    close_now_->setText(tr("CLOSE THE TERMINAL NOW"));
    call_off_->setText(tr("DO NOT RESTORE"));
    table_->setAccessibleName(tr("Backups"));
    table_->setHorizontalHeaderLabels({tr("MADE"), tr("WHAT"), tr("SIZE")});
    now_btn_->setText(tr("BACK UP NOW"));
    restore_btn_->setText(tr("RESTORE"));
    export_btn_->setText(tr("EXPORT"));
    delete_btn_->setText(tr("DELETE"));
    file_btn_->setText(tr("RESTORE FROM A FILE"));
    folder_btn_->setText(tr("OPEN FOLDER"));
    reload();
}

void BackupsPanel::showEvent(QShowEvent* e) {
    QFrame::showEvent(e);
    reload();
}

void BackupsPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslateUi();
    QFrame::changeEvent(e);
}

const LocalBackup* BackupsPanel::selected() const {
    const auto rows = table_->selectionModel()->selectedRows();
    const int row = rows.isEmpty() ? -1 : rows.first().row();
    return row >= 0 && row < copies_.size() ? &copies_.at(row) : nullptr;
}

void BackupsPanel::reload() {
    const QString db_path = Database::instance().path();
    if (db_path.isEmpty())
        return;
    auto& backups = LocalBackups::instance();
    const QString keep = selected() ? selected()->path : QString();
    copies_ = LocalBackups::list(db_path);
    {
        const QSignalBlocker quiet(daily_);
        daily_->setChecked(backups.daily());
    }
    const QSignalBlocker quiet(table_);
    table_->clearSelection();
    table_->setRowCount(static_cast<int>(copies_.size()));
    for (int row = 0; row < copies_.size(); ++row) {
        const LocalBackup& b = copies_.at(row);
        auto* size = new QTableWidgetItem(QLocale().formattedDataSize(b.bytes));
        size->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table_->setItem(row, 0, new QTableWidgetItem(bkp_time(b.made)));
        table_->setItem(row, 1, new QTableWidgetItem(bkp_kind(b.kind)));
        table_->setItem(row, 2, size);
        for (int c = 0; c < 3; ++c)
            table_->item(row, c)->setToolTip(QDir::toNativeSeparators(b.path));
        if (b.path == keep)
            table_->selectRow(row);
    }

    const QString next = LocalBackups::scheduled_restore(db_path);
    scheduled_->setVisible(!next.isEmpty());
    if (!next.isEmpty()) {
        const auto it =
            std::find_if(copies_.cbegin(), copies_.cend(), [&next](const LocalBackup& b) { return b.path == next; });
        scheduled_text_->setText(
            it == copies_.cend()
                ? tr("The terminal restores a backup the next time it starts.")
                : tr("The terminal starts with the data of %1 next time. What is there now is saved as a copy first.")
                      .arg(bkp_time(it->made)));
    }
    if (!backups.daily_problem().isEmpty() && !backups.busy())
        say(tr("The daily copy could not be made: %1").arg(backups.daily_problem()), "bad");
    update_buttons();
}

void BackupsPanel::update_buttons() {
    const bool idle = !LocalBackups::instance().busy();
    const bool chosen = idle && selected();
    now_btn_->setEnabled(idle);
    file_btn_->setEnabled(idle);
    for (QPushButton* b : {restore_btn_, export_btn_, delete_btn_})
        b->setEnabled(chosen);
}

void BackupsPanel::say(const QString& text, const char* tone) {
    status_->setText(text);
    status_->setProperty("tone", QString::fromLatin1(tone));
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
}

void BackupsPanel::on_done(bool ok, const QString& message, const QString& path) {
    if (std::exchange(restore_after_bring_in_, false) && ok) {
        LocalBackups::instance().prepare_restore(path);
        return;
    }
    if (ok && message.isEmpty()) // prepared: the bar above the table says what happens next
        say({}, "plain");
    else
        say(ok ? message + QLatin1Char('.') : message, ok ? "ok" : "bad");
    if (isVisible())
        reload();
}

void BackupsPanel::restore() {
    const LocalBackup* b = selected();
    if (!b)
        return;
    const QString path = b->path;
    QString info = tr("It replaces what you have changed since then: settings, watchlists, portfolios, notes, reports, "
                      "workflows and chats. What is there now is saved as a copy first, so that you can go back.\n\n"
                      "It takes place when the terminal is closed and started again.");
    if (CloudSyncSettings::master_enabled())
        info += QStringLiteral("\n\n") + tr("Cloud sync is on: afterwards it brings back what is newer in the cloud.");
    QMessageBox box(QMessageBox::Question, tr("Restore a backup"),
                    tr("Go back to the data of %1?").arg(bkp_time(b->made)), QMessageBox::NoButton, this);
    box.setInformativeText(info);
    auto* go = box.addButton(tr("Restore at the next start"), QMessageBox::AcceptRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(box.addButton(QMessageBox::Cancel)));
    box.exec();
    if (box.clickedButton() != go)
        return;
    if (LocalBackups::instance().prepare_restore(path))
        say(tr("Checking the copy…"), "plain");
}

void BackupsPanel::export_selected() {
    const LocalBackup* b = selected();
    if (!b)
        return;
    const QString path = b->path;
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString target =
        QFileDialog::getSaveFileName(this, tr("Export a backup"),
                                     documents + QStringLiteral("/Fincept Terminal ") +
                                         b->made.toString(QStringLiteral("yyyyMMdd-hhmmss")) + QStringLiteral(".db"),
                                     tr("Backups (*.db)"));
    if (!target.isEmpty() && LocalBackups::instance().export_copy(path, target))
        say(tr("Copying…"), "plain");
}

void BackupsPanel::delete_selected() {
    const LocalBackup* b = selected();
    if (!b)
        return;
    const QString path = b->path;
    if (QMessageBox::warning(this, tr("Delete a backup"),
                             tr("Delete the copy of %1? This cannot be undone.").arg(bkp_time(b->made)),
                             QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    const auto r = LocalBackups::instance().remove(path);
    if (r.is_err())
        say(QString::fromStdString(r.error()) + QLatin1Char('.'), "bad");
}

void BackupsPanel::from_file() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Restore from a file"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        tr("Backups (*.db *.bak);;All files (*)"));
    if (path.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("Restore from a file"),
                    tr("Replace the terminal's data with %1?").arg(QFileInfo(path).fileName()), QMessageBox::NoButton,
                    this);
    box.setInformativeText(
        tr("The file is checked and added to the backups. What is there now is saved as a copy first, "
           "so that you can go back.\n\nIt takes place when the terminal is closed and started "
           "again."));
    auto* go = box.addButton(tr("Restore at the next start"), QMessageBox::AcceptRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(box.addButton(QMessageBox::Cancel)));
    box.exec();
    if (box.clickedButton() != go)
        return;
    restore_after_bring_in_ = LocalBackups::instance().bring_in(path);
    if (restore_after_bring_in_)
        say(tr("Checking the file…"), "plain");
}

} // namespace fincept::screens

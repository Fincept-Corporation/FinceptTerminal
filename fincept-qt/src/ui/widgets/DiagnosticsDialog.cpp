#include "ui/widgets/DiagnosticsDialog.h"

#include "core/agent/AgentRiskMarkers.h"
#include "core/config/AppPaths.h"
#include "core/crash/CrashHandler.h"
#include "core/diagnostics/DiagnosticsFacts.h"
#include "ui/formatting/DateFormat.h"
#include "ui/notifications/NotificationService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace fincept::ui {

namespace {
QPointer<DiagnosticsDialog> diagdlg_open;
bool diagdlg_crash_told = false;
} // namespace

QString last_crash_text() {
    const auto& last = crash::last_session();
    if (!last)
        return {};
    diagdlg_crash_told = true;
    const QString at = formatting::date_time(last->at);
    return last->where.isEmpty()
               ? DiagnosticsDialog::tr("The terminal crashed on %1: %2.").arg(at, last->what)
               : DiagnosticsDialog::tr("The terminal crashed on %1: %2, in %3.").arg(at, last->what, last->where);
}

void tell_about_last_crash() {
    if (diagdlg_crash_told)
        return;
    const QString text = last_crash_text();
    if (text.isEmpty())
        return;
    QTimer::singleShot(2000, qApp, [text]() { // when the window is on screen
        ToastService::instance().post(ToastService::Severity::Warning,
                                      text + QLatin1Char(' ') +
                                          DiagnosticsDialog::tr("For a support request, use Help › Save Diagnostics."),
                                      QStringLiteral("crash"));
    });
}

void DiagnosticsDialog::show_now(QWidget* parent) {
    if (!diagdlg_open) {
        diagdlg_open = new DiagnosticsDialog(parent ? parent->window() : nullptr);
        diagdlg_open->setAttribute(Qt::WA_DeleteOnClose);
    }
    diagdlg_open->show();
    diagdlg_open->raise();
    diagdlg_open->activateWindow();
}

DiagnosticsDialog::DiagnosticsDialog(QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("diagnosticsDialog"));
    setWindowTitle(tr("Save diagnostics"));
    resize(metrics::width(900), metrics::width(560));
    setStyleSheet(QString("QDialog#diagnosticsDialog{background:%1;}"
                          "QLabel{color:%2;background:transparent;}"
                          "QListWidget,QPlainTextEdit{background:%3;color:%4;border:1px solid %5;}"
                          "QListWidget::item{padding:4px;}"
                          "QListWidget::item:selected{background:%6;color:%4;}"
                          "QPushButton{background:%7;color:%4;border:1px solid %5;padding:5px 14px;}"
                          "QPushButton:hover{border-color:%8;}"
                          "QPushButton:disabled{color:%9;}")
                      .arg(colors::BG_SURFACE(), colors::TEXT_SECONDARY(), colors::BG_BASE(), colors::TEXT_PRIMARY(),
                           colors::BORDER_DIM(), colors::BG_HOVER(), colors::BG_RAISED(), colors::AMBER(),
                           colors::TEXT_DIM()));
    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(16, 14, 16, 14);
    vl->setSpacing(10);

    auto* intro = new QLabel(tr(
        "For a support request: these files go into one ZIP file at the place you choose. Nothing is sent anywhere. "
        "Passwords, keys, e-mail addresses, folders and the names of your accounts have been taken out, but the logs "
        "name the symbols you looked at. Please look through the files before you pass them on, and untick what you "
        "do not want to give."));
    intro->setWordWrap(true);
    vl->addWidget(intro);

    auto* split = new QSplitter(Qt::Horizontal);
    list_ = new QListWidget;
    list_->setAccessibleName(tr("Files"));
    list_->setWordWrap(true);
    split->addWidget(list_);
    content_ = new QPlainTextEdit;
    content_->setAccessibleName(tr("Content of the selected file"));
    content_->setReadOnly(true);
    content_->setLineWrapMode(QPlainTextEdit::NoWrap);
    split->addWidget(content_);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 5);
    vl->addWidget(split, 1);

    QString left_out = tr("Not included: your orders and payments (audit.log), the databases and memory dumps.");
    const QString dumps = AppPaths::crashdumps();
    if (!QDir(dumps).entryList({QStringLiteral("crash_*.dmp")}, QDir::Files).isEmpty())
        left_out +=
            QLatin1Char(' ') + tr("There are dumps of earlier crashes in %1. They help to find the cause, but can "
                                  "hold anything that was in memory, passwords too: give them only to people "
                                  "you trust.")
                                   .arg(QDir::toNativeSeparators(dumps));
    auto* note = new QLabel(left_out);
    note->setWordWrap(true);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    vl->addWidget(note);

    auto* row = new QHBoxLayout;
    status_ = new QLabel(tr("Reading the logs…"));
    status_->setWordWrap(true);
    row->addWidget(status_, 1);
    show_ = new QPushButton(tr("SHOW IN FOLDER"));
    show_->hide();
    row->addWidget(show_);
    save_ = new QPushButton(tr("SAVE"));
    save_->setDefault(true);
    save_->setProperty(core::agent::kAgentRiskProperty, "file");
    row->addWidget(save_);
    auto* close_btn = new QPushButton(tr("CLOSE"));
    row->addWidget(close_btn);
    vl->addLayout(row);

    connect(list_, &QListWidget::currentRowChanged, this, &DiagnosticsDialog::show_content);
    connect(list_, &QListWidget::itemChanged, this, &DiagnosticsDialog::update_buttons);
    connect(save_, &QPushButton::clicked, this, &DiagnosticsDialog::save);
    connect(show_, &QPushButton::clicked, this,
            [this]() { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(saved_).absolutePath())); });
    connect(close_btn, &QPushButton::clicked, this, &QDialog::close);

    add(diagnostics::facts());
    save_->setEnabled(false);
    auto* logs = new QFutureWatcher<QVector<diagnostics::File>>(this);
    connect(logs, &QFutureWatcherBase::finished, this, [this, logs]() {
        add(logs->result());
        status_->clear();
        update_buttons();
        logs->deleteLater();
    });
    logs->setFuture(QtConcurrent::run([folder = AppPaths::logs(), dumps, names = diagnostics::known_names()]() {
        return diagnostics::read_files(folder, dumps, names);
    }));
}

void DiagnosticsDialog::add(const QVector<diagnostics::File>& files) {
    for (const diagnostics::File& f : files) {
        files_.append(f);
        auto* item = new QListWidgetItem(
            QStringLiteral("%1  (%2)\n%3").arg(f.name, QLocale().formattedDataSize(f.content.size()), f.about));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
        list_->addItem(item);
    }
    if (list_->currentRow() < 0 && list_->count() > 0)
        list_->setCurrentRow(0);
}

void DiagnosticsDialog::show_content() {
    const int row = list_->currentRow();
    content_->setPlainText(row >= 0 && row < files_.size() ? QString::fromUtf8(files_.at(row).content) : QString());
}

void DiagnosticsDialog::update_buttons() {
    bool any = false;
    for (int i = 0; i < list_->count(); ++i)
        any = any || list_->item(i)->checkState() == Qt::Checked;
    save_->setEnabled(any);
}

void DiagnosticsDialog::save() {
    QVector<diagnostics::File> chosen;
    for (int i = 0; i < list_->count() && i < files_.size(); ++i) {
        if (list_->item(i)->checkState() == Qt::Checked)
            chosen.append(files_.at(i));
    }
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save diagnostics"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/fincept-diagnostics-") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmm")) + QStringLiteral(".zip"),
        tr("ZIP files (*.zip)"));
    if (path.isEmpty())
        return;
    save_->setEnabled(false);
    status_->setText(tr("Writing the file…"));
    auto* job = new QFutureWatcher<Result<void>>(this);
    connect(job, &QFutureWatcherBase::finished, this, [this, job, path]() {
        const Result<void> r = job->result();
        saved_ = r.is_ok() ? path : QString();
        status_->setText(r.is_ok() ? tr("Saved to %1").arg(QDir::toNativeSeparators(path))
                                   : QString::fromStdString(r.error()));
        show_->setVisible(r.is_ok());
        update_buttons();
        job->deleteLater();
    });
    job->setFuture(QtConcurrent::run([path, chosen]() { return diagnostics::save(path, chosen); }));
}

} // namespace fincept::ui

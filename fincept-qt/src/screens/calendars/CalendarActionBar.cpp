// src/screens/calendars/CalendarActionBar.cpp
#include "screens/calendars/CalendarActionBar.h"

#include "screens/calendars/CalendarUi.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "services/equity/CalendarReminderService.h"
#include "ui/widgets/report/AddToReportButton.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QTableWidget>

#include <algorithm>
#include <utility>

namespace fincept::screens {

namespace {
namespace cab_eq = services::equity;
} // namespace

CalendarActionBar::CalendarActionBar(QTableWidget* table, std::function<std::optional<Item>(int)> item_at,
                                     std::function<QString()> title, QWidget* parent)
    : QWidget(parent), table_(table), item_at_(std::move(item_at)), title_(std::move(title)) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    filters_ = new QHBoxLayout;
    filters_->setSpacing(8);
    row->addLayout(filters_);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("calNote"));
    row->addWidget(note_, 1);
    const auto button = [&](QMenu*& menu) {
        auto* b = new QPushButton(this);
        b->setObjectName(QStringLiteral("calButton"));
        b->setCursor(Qt::PointingHandCursor);
        menu = new QMenu(b);
        b->setMenu(menu);
        row->addWidget(b);
        return b;
    };
    remind_btn_ = button(remind_menu_);
    connect(remind_menu_, &QMenu::aboutToShow, this, &CalendarActionBar::fill_reminder_menu);
    export_btn_ = button(export_menu_);
    auto* report = new ui::AddToReportButton(QStringLiteral("Calendars"), this);
    report->set_payload_provider([this]() {
        report::ReportPayload p;
        p.title = title_();
        p.tables << er_ui::report_table(table_, {});
        if (p.tables.first().rows.isEmpty())
            return report::ReportPayload{};
        return p;
    });
    row->addWidget(report);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &CalendarActionBar::update_buttons);
    retranslate();
    update_buttons();
}

void CalendarActionBar::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::LanguageChange)
        retranslate();
}

void CalendarActionBar::retranslate() {
    remind_btn_->setText(tr("REMIND ME…"));
    remind_btn_->setToolTip(tr("A notification before the selected events, in the morning, while the terminal runs"));
    export_btn_->setText(tr("EXPORT…"));
    export_btn_->setToolTip(tr("Save the events on show to a file"));
    export_menu_->clear();
    connect(export_menu_->addAction(tr("Spreadsheet (CSV)…")), &QAction::triggered, this,
            [this]() { export_file(false); });
    connect(export_menu_->addAction(tr("Calendar file (ICS), for Outlook, Google or Apple Calendar…")),
            &QAction::triggered, this, [this]() { export_file(true); });
}

void CalendarActionBar::set_note(const QString& text) {
    say(text, false);
}

void CalendarActionBar::say(const QString& text, bool warn) {
    note_->setText(text);
    const QString tone = warn ? QStringLiteral("warn") : QString();
    if (note_->property("tone").toString() != tone) {
        note_->setProperty("tone", tone);
        note_->style()->unpolish(note_);
        note_->style()->polish(note_);
    }
}

void CalendarActionBar::update_buttons() {
    bool any = false;
    for (int r = 0; r < table_->rowCount() && !any; ++r)
        any = !table_->isRowHidden(r);
    export_btn_->setEnabled(any);
    remind_btn_->setEnabled(any);
}

QVector<CalendarActionBar::Item> CalendarActionBar::items(bool selected_only) const {
    QVector<Item> out;
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (table_->isRowHidden(r) || (selected_only && !table_->selectionModel()->isRowSelected(r)))
            continue;
        if (auto item = item_at_(r))
            out.append(*item);
    }
    return out;
}

// ── Reminders ────────────────────────────────────────────────────────────────

void CalendarActionBar::fill_reminder_menu() {
    remind_menu_->clear();
    const auto picked = items(true);
    const QDate today = QDate::currentDate();
    const bool ahead = std::any_of(picked.cbegin(), picked.cend(), [&today](const Item& i) {
        return (i.last_day.isValid() ? i.last_day : i.day) >= today;
    });
    if (!ahead) {
        remind_menu_
            ->addAction(picked.isEmpty() ? tr("Select the events in the table first") : tr("These events have passed"))
            ->setEnabled(false);
        return;
    }
    for (const int days : {0, 1, 2, 3, 7, 14})
        connect(remind_menu_->addAction(cab_eq::reminders::before_text(days)), &QAction::triggered, this,
                [this, days]() { remind(days); });
    const auto& service = cab_eq::CalendarReminderService::instance();
    if (std::any_of(picked.cbegin(), picked.cend(),
                    [&service](const Item& i) { return service.reminder(i).has_value(); })) {
        remind_menu_->addSeparator();
        connect(remind_menu_->addAction(tr("No reminder")), &QAction::triggered, this, &CalendarActionBar::forget);
    }
}

void CalendarActionBar::remind(int days_before) {
    const QDate today = QDate::currentDate();
    int done = 0;
    for (const Item& i : items(true)) {
        if ((i.last_day.isValid() ? i.last_day : i.day) < today)
            continue;
        if (const auto r = cab_eq::CalendarReminderService::instance().set_reminder(i, days_before); r.is_err()) {
            say(tr("The reminder could not be saved: %1").arg(QString::fromStdString(r.error())), true);
            return;
        }
        ++done;
    }
    say(tr("%n reminder(s) set.", nullptr, done), false);
}

void CalendarActionBar::forget() {
    for (const Item& i : items(true))
        if (const auto r = cab_eq::CalendarReminderService::instance().remove_reminder(i); r.is_err()) {
            say(tr("The reminder could not be removed: %1").arg(QString::fromStdString(r.error())), true);
            return;
        }
    say(tr("No reminders on the selected events."), false);
}

// ── Export ───────────────────────────────────────────────────────────────────

void CalendarActionBar::export_file(bool calendar_format) {
    const auto shown = items(false);
    if (shown.isEmpty()) {
        say(tr("There is nothing to export: none of the events on show has a day."), true);
        return;
    }
    static const QRegularExpression kUnsafe(QStringLiteral("[^\\w.-]+"),
                                            QRegularExpression::UseUnicodePropertiesOption);
    const QString ending = calendar_format ? QStringLiteral(".ics") : QStringLiteral(".csv");
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suggested = QString(title_()).replace(kUnsafe, QStringLiteral("_")) + ending;
    QString path = QFileDialog::getSaveFileName(
        this, calendar_format ? tr("Export Calendar File") : tr("Export CSV"), QDir(folder).filePath(suggested),
        calendar_format ? tr("Calendar files (*.ics)") : tr("CSV files (*.csv)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(ending, Qt::CaseInsensitive))
        path += ending;
    const QByteArray data =
        calendar_format ? cab_eq::calendar_ics(shown, QDateTime::currentDateTimeUtc()) : cab_eq::calendar_csv(shown);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        say(tr("%1 could not be written: %2").arg(QDir::toNativeSeparators(path), file.errorString()), true);
        return;
    }
    say(tr("%n event(s) written to %1", nullptr, static_cast<int>(shown.size())).arg(QDir::toNativeSeparators(path)),
        false);
}

} // namespace fincept::screens

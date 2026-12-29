// src/screens/calendars/NamesCalendarPanel.cpp
#include "screens/calendars/NamesCalendarPanel.h"

#include "core/events/EventBus.h"
#include "datahub/DataHub.h"
#include "screens/calendars/CalendarActionBar.h"
#include "screens/calendars/CalendarUi.h"
#include "services/equity/CalendarReminderService.h"
#include "services/news/NewsSymbolDirectory.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/EmptyState.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace fincept::screens {

namespace {

namespace nc_eq = services::equity;
namespace nc_ui = calendar_ui;

enum Column { kDate, kWhen, kSymbol, kCompany, kEvent, kNote, kFrom, kReminder, kColumns };
constexpr int kRowRole = Qt::UserRole + 1; ///< index into rows_, whatever the table is sorted by

} // namespace

NamesCalendarPanel::NamesCalendarPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("calendarPanel"));
    render_timer_ = new QTimer(this);
    render_timer_->setSingleShot(true);
    render_timer_->setInterval(150);
    connect(render_timer_, &QTimer::timeout, this, &NamesCalendarPanel::render);
    build_ui();
    retranslate();
    connect(&services::NewsSymbolDirectory::instance(), &services::NewsSymbolDirectory::dictionary_changed, this,
            [this]() {
                if (isVisible())
                    read_names();
            });
    connect(&nc_eq::CalendarReminderService::instance(), &nc_eq::CalendarReminderService::changed, this, [this]() {
        if (isVisible())
            render_timer_->start();
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        table_->verticalHeader()->setDefaultSectionSize(nc_ui::row_height());
        render_timer_->start();
    });
}

void NamesCalendarPanel::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(8);

    auto* controls = new QFrame(this);
    controls->setObjectName(QStringLiteral("calCtrl"));
    auto* row = new QHBoxLayout(controls);
    row->setContentsMargins(12, 6, 12, 6);
    row->setSpacing(8);
    const auto combo = [&](QLabel*& caption) {
        caption = new QLabel(controls);
        caption->setObjectName(QStringLiteral("calCaption"));
        row->addWidget(caption);
        auto* c = new QComboBox(controls);
        row->addWidget(c);
        connect(c, &QComboBox::currentIndexChanged, this, &NamesCalendarPanel::render);
        return c;
    };
    scope_combo_ = combo(scope_caption_);
    kind_combo_ = combo(kind_caption_);
    days_combo_ = combo(days_caption_);
    row->addStretch(1);
    status_ = new QLabel(controls);
    status_->setObjectName(QStringLiteral("calFresh"));
    row->addWidget(status_);
    refresh_btn_ = new QPushButton(controls);
    refresh_btn_->setObjectName(QStringLiteral("calButton"));
    refresh_btn_->setCursor(Qt::PointingHandCursor);
    connect(refresh_btn_, &QPushButton::clicked, this, &NamesCalendarPanel::refresh);
    row->addWidget(refresh_btn_);
    root->addWidget(controls);

    stack_ = new QStackedWidget(this);
    table_ = new QTableWidget(0, kColumns, stack_);
    nc_ui::prepare_table(table_);
    table_->setSortingEnabled(false);
    connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
        auto* header = table_->horizontalHeader();
        const bool again = header->isSortIndicatorShown() && header->sortIndicatorSection() == column;
        const auto order =
            again && header->sortIndicatorOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
        header->setSortIndicatorShown(true);
        header->setSortIndicator(column, order);
        table_->sortItems(column, order);
    });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int r, int) {
        if (const auto* item = table_->item(r, kSymbol))
            nc_ui::open_symbol(item->text());
    });
    stack_->addWidget(table_);
    instead_ = new ui::EmptyState(stack_);
    connect(instead_, &ui::EmptyState::primary_clicked, this, [this]() {
        if (instead_does_ == QLatin1String("all_days"))
            days_combo_->setCurrentIndex(days_combo_->findData(0));
        else if (instead_does_ == QLatin1String("refresh"))
            refresh();
        else
            EventBus::instance().publish(QStringLiteral("nav.switch_screen"),
                                         {{QStringLiteral("screen_id"), QStringLiteral("watchlist")}});
    });
    stack_->addWidget(instead_);
    root->addWidget(stack_, 1);

    actions_ = new CalendarActionBar(
        table_,
        [this](int r) -> std::optional<nc_eq::CalendarItem> {
            const auto* item = table_->item(r, kDate);
            const int at = item ? item->data(kRowRole).toInt() : -1;
            if (at < 0 || at >= rows_.size())
                return std::nullopt;
            return nc_eq::calendar_item(rows_.at(at));
        },
        [this]() { return tr("My names, %1").arg(days_combo_->currentText().toLower()); }, this);
    rule_btn_ = new QPushButton(actions_);
    rule_btn_->setObjectName(QStringLiteral("calButton"));
    rule_btn_->setCursor(Qt::PointingHandCursor);
    connect(rule_btn_, &QPushButton::clicked, this, &NamesCalendarPanel::edit_standing_rule);
    actions_->filters()->addWidget(rule_btn_);
    root->addWidget(actions_);
}

void NamesCalendarPanel::retranslate() {
    scope_caption_->setText(tr("SHOW"));
    kind_caption_->setText(tr("EVENTS"));
    days_caption_->setText(tr("NEXT"));
    const auto fill = [](QComboBox* combo, const QVector<QPair<QString, QVariant>>& entries) {
        const QSignalBlocker block(combo);
        const int at = std::max(0, combo->currentIndex());
        combo->clear();
        for (const auto& [text, data] : entries)
            combo->addItem(text, data);
        combo->setCurrentIndex(std::min(at, combo->count() - 1));
    };
    const bool first = days_combo_->count() == 0;
    fill(kind_combo_, {{tr("All events"), QString()},
                       {tr("Earnings"), QStringLiteral("earnings")},
                       {tr("Ex-dividend days"), QStringLiteral("ex_dividend")},
                       {tr("Dividend payments"), QStringLiteral("dividend")}});
    fill(days_combo_, {{tr("7 days"), 7}, {tr("30 days"), 30}, {tr("90 days"), 90}, {tr("All known days"), 0}});
    if (first) {
        const QSignalBlocker block(days_combo_);
        days_combo_->setCurrentIndex(1);
    }
    scope_combo_->setAccessibleName(tr("Which of my names"));
    kind_combo_->setAccessibleName(tr("Which events"));
    days_combo_->setAccessibleName(tr("How far ahead"));
    refresh_btn_->setText(tr("⟳ REFRESH"));
    refresh_btn_->setToolTip(tr("Ask for the days again, free. Dividend days are renewed once a day."));
    rule_btn_->setText(tr("AUTOMATIC REMINDERS…"));
    rule_btn_->setToolTip(tr("Remind me before every earnings report or ex-dividend day of my names"));
    table_->setHorizontalHeaderLabels(
        {tr("DATE"), tr("WHEN"), tr("SYMBOL"), tr("COMPANY"), tr("EVENT"), tr("NOTE"), tr("FROM"), tr("REMINDER")});
    table_->setAccessibleName(tr("Coming events of my names"));
    table_->setToolTip(tr("Double-click a row to open its company in Equity Research"));
    read_names();
}

void NamesCalendarPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!services::NewsSymbolDirectory::instance().loaded())
        services::NewsSymbolDirectory::instance().request_reload();
    read_names();
}

void NamesCalendarPanel::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    render_timer_->stop();
    datahub::DataHub::instance().unsubscribe(this);
}

void NamesCalendarPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

// ── Names and their days ─────────────────────────────────────────────────────

void NamesCalendarPanel::read_names() {
    const auto& dir = services::NewsSymbolDirectory::instance();
    QVector<QPair<QString, QStringList>> lists;
    list_names_.clear();
    const auto symbols = dir.watchlist_symbols();
    for (const auto& [id, name] : dir.watchlists()) {
        lists.append({id, symbols.value(id)});
        list_names_.insert(id, name);
    }
    {
        const QSignalBlocker block(scope_combo_);
        const QString scope = wanted_scope_.isEmpty() ? scope_combo_->currentData().toString() : wanted_scope_;
        scope_combo_->clear();
        scope_combo_->addItem(tr("All my names"), QString());
        scope_combo_->addItem(tr("Holdings"), QStringLiteral("held"));
        for (const auto& [id, name] : dir.watchlists())
            scope_combo_->addItem(name, id);
        const int at = scope_combo_->findData(scope);
        scope_combo_->setCurrentIndex(std::max(0, at));
        if (at >= 0)
            wanted_scope_.clear();
    }
    names_ = nc_eq::merge_names(dir.held_symbols(), lists);
    if (isVisible())
        follow();
    render();
}

void NamesCalendarPanel::follow() {
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this);
    for (const auto& n : std::as_const(names_)) {
        const QString symbol = n.symbol, topic = nc_eq::company_dates_topic(symbol);
        hub.subscribe<nc_eq::CompanyDates>(this, topic, [this, symbol](const nc_eq::CompanyDates& d) {
            dates_.insert(symbol, d);
            errors_.remove(symbol);
            render_timer_->start();
        });
        hub.subscribe_errors(this, topic, [this, symbol](const QString& error) {
            errors_.insert(symbol, error);
            render_timer_->start();
        });
    }
}

void NamesCalendarPanel::refresh() {
    for (const auto& n : std::as_const(names_))
        datahub::DataHub::instance().request(nc_eq::company_dates_topic(n.symbol), /*force=*/true);
    status_->setText(tr("Loading…"));
}

// ── Drawing ──────────────────────────────────────────────────────────────────

nc_eq::NamesFilter NamesCalendarPanel::filter() const {
    nc_eq::NamesFilter f;
    f.scope = scope_combo_->currentData().toString();
    f.days = days_combo_->currentData().toInt();
    const QString kind = kind_combo_->currentData().toString();
    if (!kind.isEmpty()) {
        f.earnings = kind == QLatin1String("earnings");
        f.ex_dividend = kind == QLatin1String("ex_dividend");
        f.dividend_paid = kind == QLatin1String("dividend");
    }
    return f;
}

QString NamesCalendarPanel::lists_text(const nc_eq::MyName& name) const {
    QStringList from;
    if (name.held)
        from << tr("Holdings");
    for (const QString& id : name.list_ids)
        from << list_names_.value(id);
    return from.join(QStringLiteral(", "));
}

QString NamesCalendarPanel::status_text(int shown) const {
    int in_scope = 0, waiting = 0, failed = 0, dividends = 0;
    const QString scope = scope_combo_->currentData().toString();
    for (const auto& n : names_) {
        if (!nc_eq::in_scope(n, scope))
            continue;
        ++in_scope;
        const auto it = dates_.constFind(n.symbol);
        if (it == dates_.constEnd())
            ++(errors_.contains(n.symbol) ? failed : waiting);
        else if (it->dividends == nc_eq::CompanyDates::Dividends::Pending ||
                 it->dividends == nc_eq::CompanyDates::Dividends::Failed)
            ++dividends;
    }
    QStringList parts{tr("%1 events of %2 names").arg(shown).arg(in_scope)};
    if (waiting > 0)
        parts << tr("%1 names loading").arg(waiting);
    if (failed > 0)
        parts << tr("%1 without an answer").arg(failed);
    if (dividends > 0)
        parts << tr("dividend days of %1 names to follow").arg(dividends);
    return parts.join(QStringLiteral(" · "));
}

void NamesCalendarPanel::show_instead(const QString& title, const QString& message, const QString& action,
                                      const char* does) {
    instead_does_ = QLatin1String(does);
    ui::EmptyState::Spec spec = ui::EmptyState::no_data_spec(title, message, action);
    spec.glyph = QStringLiteral("◷");
    instead_->apply(spec);
    stack_->setCurrentWidget(instead_);
}

void NamesCalendarPanel::render() {
    render_timer_->stop();
    const QDate today = QDate::currentDate();
    const auto f = filter();
    rows_ = nc_eq::names_calendar(names_, dates_, f, today);

    auto* header = table_->horizontalHeader();
    const int sorted_by = header->isSortIndicatorShown() ? header->sortIndicatorSection() : -1;
    const Qt::SortOrder order = header->sortIndicatorOrder();
    table_->setUpdatesEnabled(false);
    for (int c = 0; c < kColumns; ++c)
        header->setSectionResizeMode(c, QHeaderView::Interactive);
    table_->setRowCount(static_cast<int>(rows_.size()));
    for (int r = 0; r < rows_.size(); ++r) {
        const auto& row = rows_.at(r);
        const auto item = nc_eq::calendar_item(row);
        const double day = static_cast<double>(row.day.toJulianDay());
        auto* date = nc_ui::cell(nc_ui::days_text(row.day, row.last_day), day);
        date->setData(kRowRole, r);
        table_->setItem(r, kDate, date);
        table_->setItem(r, kWhen, nc_ui::cell(nc_eq::reminders::when_text(std::max(row.day, today), today), day));
        table_->setItem(r, kSymbol, nc_ui::cell(row.name.symbol));
        table_->setItem(r, kCompany, nc_ui::cell(row.company));
        table_->setItem(r, kEvent, nc_ui::cell(nc_eq::calendar_kind_name(row.kind)));
        QString note = item.details;
        if (row.kind != QLatin1String("earnings"))
            note = std::isfinite(row.dividend_yield_pct)
                       ? tr("Dividend yield %1").arg(ui::formatting::pct(row.dividend_yield_pct, 2, false))
                       : QString();
        auto* note_cell = nc_ui::cell(note);
        note_cell->setToolTip(item.details);
        table_->setItem(r, kNote, note_cell);
        table_->setItem(r, kFrom, nc_ui::cell(lists_text(row.name)));
        table_->setItem(r, kReminder, nc_ui::cell(nc_ui::reminder_text(item)));
    }
    if (sorted_by >= 0)
        table_->sortItems(sorted_by, order);
    for (int c = 0; c < kColumns; ++c) {
        if (c == kCompany || c == kNote)
            header->setSectionResizeMode(c, QHeaderView::Stretch);
        else
            table_->resizeColumnToContents(c);
    }
    table_->setUpdatesEnabled(true);
    actions_->update_buttons();

    const auto& dir = services::NewsSymbolDirectory::instance();
    const bool of_scope = std::any_of(names_.cbegin(), names_.cend(),
                                      [&f](const nc_eq::MyName& n) { return nc_eq::in_scope(n, f.scope); });
    status_->setText(of_scope ? status_text(static_cast<int>(rows_.size())) : QString());
    if (!rows_.isEmpty()) {
        stack_->setCurrentWidget(table_);
        return;
    }
    if (!dir.loaded()) {
        show_instead(tr("Reading your holdings and watchlists…"), {}, {}, "");
        return;
    }
    if (!of_scope) {
        show_instead(tr("No companies here yet"),
                     tr("Put companies on a watchlist or into a portfolio: their earnings reports, ex-dividend days "
                        "and dividend payments then stand here, free of charge."),
                     tr("OPEN WATCHLIST"), "watchlist");
        return;
    }
    const bool any_answer = std::any_of(names_.cbegin(), names_.cend(), [&](const nc_eq::MyName& n) {
        return nc_eq::in_scope(n, f.scope) && dates_.contains(n.symbol);
    });
    if (!any_answer && !errors_.isEmpty())
        show_instead(tr("The days could not be loaded"), errors_.cbegin().value(), tr("TRY AGAIN"), "refresh");
    else if (!any_answer)
        show_instead(tr("Loading the days of your names…"), {}, {}, "");
    else if (f.days > 0)
        show_instead(tr("Nothing in the next %1 days").arg(f.days),
                     tr("None of these companies has such an event scheduled in that time."), tr("ALL KNOWN DAYS"),
                     "all_days");
    else
        show_instead(tr("No day is known"),
                     tr("The source names no coming event for these companies. Funds, indices and crypto have none."),
                     {}, "");
}

// ── The standing rule ────────────────────────────────────────────────────────

void NamesCalendarPanel::edit_standing_rule() {
    auto& service = nc_eq::CalendarReminderService::instance();
    const auto now = service.standing();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Automatic Reminders"));
    auto* form = new QFormLayout(&dialog);
    const auto line = [&](const QString& text, bool on, int days) {
        auto* check = new QCheckBox(text, &dialog);
        auto* spin = new QSpinBox(&dialog);
        spin->setRange(0, nc_eq::reminders::kMostDaysBefore);
        spin->setSuffix(tr(" days before"));
        spin->setSpecialValueText(tr("on the day"));
        spin->setAccessibleName(text);
        check->setChecked(on);
        spin->setValue(days);
        spin->setEnabled(on);
        connect(check, &QCheckBox::toggled, spin, &QSpinBox::setEnabled);
        form->addRow(check, spin);
        return QPair<QCheckBox*, QSpinBox*>(check, spin);
    };
    const auto earnings = line(tr("Every earnings report"), now.earnings, now.earnings_days);
    const auto dividends = line(tr("Every ex-dividend day"), now.ex_dividend, now.ex_dividend_days);
    auto* scope = new QComboBox(&dialog);
    for (int i = 0; i < scope_combo_->count(); ++i)
        scope->addItem(scope_combo_->itemText(i), scope_combo_->itemData(i));
    scope->setCurrentIndex(std::max(0, scope->findData(now.scope)));
    form->addRow(tr("Of"), scope);
    auto* about = new QLabel(tr("You are told in the morning, once per event, while the terminal runs: as a "
                                "notification and through the channels you have set up. When it was closed, at its "
                                "next start. Reminders use the \"Price Alerts\" switch of the notification settings."),
                             &dialog);
    about->setWordWrap(true);
    form->addRow(about);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    nc_eq::reminders::Standing rule;
    rule.earnings = earnings.first->isChecked();
    rule.earnings_days = earnings.second->value();
    rule.ex_dividend = dividends.first->isChecked();
    rule.ex_dividend_days = dividends.second->value();
    rule.scope = scope->currentData().toString();
    if (const auto r = service.set_standing(rule); r.is_err())
        actions_->set_note(tr("The rule could not be saved: %1").arg(QString::fromStdString(r.error())));
    else
        actions_->set_note(rule.any() ? tr("Automatic reminders are on.") : tr("Automatic reminders are off."));
}

// ── State ────────────────────────────────────────────────────────────────────

QVariantMap NamesCalendarPanel::save_state() const {
    return {{QStringLiteral("scope"), wanted_scope_.isEmpty() ? scope_combo_->currentData().toString() : wanted_scope_},
            {QStringLiteral("kind"), kind_combo_->currentData().toString()},
            {QStringLiteral("days"), days_combo_->currentData().toInt()}};
}

void NamesCalendarPanel::restore_state(const QVariantMap& state) {
    const auto pick = [](QComboBox* combo, const QVariant& data) {
        const QSignalBlocker block(combo);
        if (const int at = combo->findData(data); at >= 0)
            combo->setCurrentIndex(at);
    };
    wanted_scope_ = state.value(QStringLiteral("scope")).toString();
    if (state.contains(QStringLiteral("kind")))
        pick(kind_combo_, state.value(QStringLiteral("kind")).toString());
    if (state.contains(QStringLiteral("days")))
        pick(days_combo_, state.value(QStringLiteral("days")).toInt());
    read_names();
}

} // namespace fincept::screens

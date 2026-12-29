// src/screens/calendars/EconWeekPanel.cpp
#include "screens/calendars/EconWeekPanel.h"

#include "datahub/DataHub.h"
#include "screens/calendars/CalendarActionBar.h"
#include "screens/calendars/CalendarUi.h"
#include "services/economics/EconomicsService.h"
#include "services/equity/CalendarReminderService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/EmptyState.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>
#include <utility>

namespace fincept::screens {

namespace {

namespace ew_ui = calendar_ui;
namespace ew_eq = services::equity;

enum Column { kTime, kCountry, kEvent, kImpact, kForecast, kPrevious, kReminder, kColumns };
constexpr int kEventRole = Qt::UserRole + 1; ///< index into events_, whatever the table is sorted by

/// The countries the file names by their currency.
QString ew_country(const QString& currency) {
    static const QHash<QString, const char*> kNames{
        {QStringLiteral("USD"), QT_TRANSLATE_NOOP("EconWeekPanel", "United States")},
        {QStringLiteral("EUR"), QT_TRANSLATE_NOOP("EconWeekPanel", "Euro area")},
        {QStringLiteral("GBP"), QT_TRANSLATE_NOOP("EconWeekPanel", "United Kingdom")},
        {QStringLiteral("JPY"), QT_TRANSLATE_NOOP("EconWeekPanel", "Japan")},
        {QStringLiteral("CNY"), QT_TRANSLATE_NOOP("EconWeekPanel", "China")},
        {QStringLiteral("CAD"), QT_TRANSLATE_NOOP("EconWeekPanel", "Canada")},
        {QStringLiteral("AUD"), QT_TRANSLATE_NOOP("EconWeekPanel", "Australia")},
        {QStringLiteral("NZD"), QT_TRANSLATE_NOOP("EconWeekPanel", "New Zealand")},
        {QStringLiteral("CHF"), QT_TRANSLATE_NOOP("EconWeekPanel", "Switzerland")},
        {QStringLiteral("ALL"), QT_TRANSLATE_NOOP("EconWeekPanel", "Worldwide")},
    };
    const char* name = kNames.value(currency.toUpper(), nullptr);
    return name ? QCoreApplication::translate("EconWeekPanel", name) : currency;
}

QString ew_impact(int impact) {
    return impact == 3   ? EconWeekPanel::tr("High")
           : impact == 2 ? EconWeekPanel::tr("Medium")
           : impact == 1 ? EconWeekPanel::tr("Low")
                         : EconWeekPanel::tr("Holiday");
}

} // namespace

EconWeekPanel::EconWeekPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("calendarPanel"));
    build_ui();
    retranslate();
    connect(&ew_eq::CalendarReminderService::instance(), &ew_eq::CalendarReminderService::changed, this, [this]() {
        if (isVisible())
            render();
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        table_->verticalHeader()->setDefaultSectionSize(ew_ui::row_height());
        render();
    });
}

void EconWeekPanel::build_ui() {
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
        connect(c, &QComboBox::currentIndexChanged, this, &EconWeekPanel::render);
        return c;
    };
    country_combo_ = combo(country_caption_);
    impact_combo_ = combo(impact_caption_);
    row->addStretch(1);
    status_ = new QLabel(controls);
    status_->setObjectName(QStringLiteral("calFresh"));
    row->addWidget(status_);
    refresh_btn_ = new QPushButton(controls);
    refresh_btn_->setObjectName(QStringLiteral("calButton"));
    refresh_btn_->setCursor(Qt::PointingHandCursor);
    connect(refresh_btn_, &QPushButton::clicked, this, &EconWeekPanel::refresh);
    row->addWidget(refresh_btn_);
    root->addWidget(controls);

    stack_ = new QStackedWidget(this);
    table_ = new QTableWidget(0, kColumns, stack_);
    ew_ui::prepare_table(table_);
    connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
        auto* header = table_->horizontalHeader();
        const bool again = header->isSortIndicatorShown() && header->sortIndicatorSection() == column;
        const auto order =
            again && header->sortIndicatorOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
        header->setSortIndicatorShown(true);
        header->setSortIndicator(column, order);
        table_->sortItems(column, order);
    });
    stack_->addWidget(table_);
    instead_ = new ui::EmptyState(stack_);
    connect(instead_, &ui::EmptyState::primary_clicked, this, [this]() {
        if (error_.isEmpty()) { // "show all"
            country_combo_->setCurrentIndex(0);
            impact_combo_->setCurrentIndex(0);
        } else {
            refresh();
        }
    });
    stack_->addWidget(instead_);
    root->addWidget(stack_, 1);

    actions_ = new CalendarActionBar(
        table_,
        [this](int r) -> std::optional<ew_eq::CalendarItem> {
            const auto* cell = table_->item(r, kTime);
            const int at = cell ? cell->data(kEventRole).toInt() : -1;
            if (at < 0 || at >= events_.size())
                return std::nullopt;
            const Event& e = events_.at(at);
            ew_eq::CalendarItem i;
            i.kind = QStringLiteral("economic");
            i.key = e.currency + QLatin1Char('|') + e.title;
            i.day = e.at.toLocalTime().date();
            if (e.impact > 0) // a holiday is the whole day
                i.at = e.at;
            i.title = tr("%1: %2").arg(ew_country(e.currency), e.title);
            QStringList details{tr("Importance: %1").arg(ew_impact(e.impact))};
            if (!e.forecast.isEmpty())
                details << tr("forecast %1").arg(e.forecast);
            if (!e.previous.isEmpty())
                details << tr("previous %1").arg(e.previous);
            i.details = details.join(QStringLiteral(", "));
            return i;
        },
        [this]() { return tr("Economic events, %1").arg(ew_ui::days_text(week_start_, week_end_)); }, this);
    root->addWidget(actions_);
}

void EconWeekPanel::retranslate() {
    country_caption_->setText(tr("COUNTRY"));
    impact_caption_->setText(tr("IMPORTANCE"));
    {
        const QSignalBlocker block(impact_combo_);
        const int at = std::max(0, impact_combo_->currentIndex());
        impact_combo_->clear();
        impact_combo_->addItem(tr("Any"), 0);
        impact_combo_->addItem(tr("Medium and high"), 2);
        impact_combo_->addItem(tr("High only"), 3);
        impact_combo_->setCurrentIndex(at);
    }
    country_combo_->setAccessibleName(tr("Country"));
    impact_combo_->setAccessibleName(tr("Least importance"));
    refresh_btn_->setText(tr("⟳ REFRESH"));
    refresh_btn_->setToolTip(tr("Ask for the file again, free"));
    table_->setHorizontalHeaderLabels(
        {tr("TIME"), tr("COUNTRY"), tr("EVENT"), tr("IMPORTANCE"), tr("FORECAST"), tr("PREVIOUS"), tr("REMINDER")});
    table_->setAccessibleName(tr("Economic events of this week"));
    render();
}

void EconWeekPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    auto& hub = datahub::DataHub::instance();
    if (topic_.isEmpty())
        topic_ = services::EconomicsService::instance().remember_topic(
            QStringLiteral("econ_calendar"), QStringLiteral("economic_calendar.py"), QStringLiteral("week"), {},
            QStringLiteral("week"));
    hub.subscribe<services::EconomicsResult>(this, topic_, [this](const services::EconomicsResult& r) { take(r); });
    hub.subscribe_errors(this, topic_, [this](const QString& error) {
        services::EconomicsResult failed;
        failed.error = error;
        take(failed);
    });
    render();
}

void EconWeekPanel::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    datahub::DataHub::instance().unsubscribe(this);
}

void EconWeekPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void EconWeekPanel::refresh() {
    if (topic_.isEmpty())
        return;
    status_->setText(tr("Loading…"));
    datahub::DataHub::instance().request(topic_, /*force=*/true);
}

void EconWeekPanel::take(const services::EconomicsResult& answer) {
    answered_ = true;
    if (!answer.success) {
        error_ = answer.error.isEmpty() ? tr("The calendar did not answer.") : answer.error;
        render(); // what was there before stays, with the reason beside it
        return;
    }
    error_.clear();
    events_.clear();
    const QJsonObject data = answer.data;
    for (const auto& v : data.value(QLatin1String("events")).toArray()) {
        const QJsonObject o = v.toObject();
        Event e;
        e.at = QDateTime::fromString(o.value(QLatin1String("datetime")).toString(), Qt::ISODate);
        if (!e.at.isValid())
            continue;
        e.currency = o.value(QLatin1String("currency")).toString();
        e.impact = o.value(QLatin1String("impact")).toInt();
        e.title = o.value(QLatin1String("event")).toString();
        e.forecast = o.value(QLatin1String("forecast")).toString();
        e.previous = o.value(QLatin1String("previous")).toString();
        events_.append(e);
    }
    week_start_ = QDate::fromString(data.value(QLatin1String("week_start")).toString(), Qt::ISODate);
    week_end_ = QDate::fromString(data.value(QLatin1String("week_end")).toString(), Qt::ISODate);
    QStringList countries;
    for (const Event& e : std::as_const(events_))
        if (!countries.contains(e.currency))
            countries << e.currency;
    std::sort(countries.begin(), countries.end(),
              [](const QString& a, const QString& b) { return ew_country(a).localeAwareCompare(ew_country(b)) < 0; });
    {
        const QSignalBlocker block(country_combo_);
        const QString chosen = wanted_country_.isEmpty() ? country_combo_->currentData().toString() : wanted_country_;
        country_combo_->clear();
        country_combo_->addItem(tr("All countries"), QString());
        for (const QString& c : std::as_const(countries))
            country_combo_->addItem(c == QLatin1String("All") ? ew_country(c) : tr("%1 (%2)").arg(ew_country(c), c), c);
        // A country without an event this week stays chosen: its week is empty, not everybody's.
        if (!chosen.isEmpty() && country_combo_->findData(chosen) < 0)
            country_combo_->addItem(tr("%1 (%2)").arg(ew_country(chosen), chosen), chosen);
        country_combo_->setCurrentIndex(std::max(0, country_combo_->findData(chosen)));
        wanted_country_.clear();
    }
    render();
}

bool EconWeekPanel::passes(const Event& e) const {
    const QString country = country_combo_->currentData().toString();
    return (country.isEmpty() || e.currency == country) && e.impact >= impact_combo_->currentData().toInt();
}

void EconWeekPanel::render() {
    auto* header = table_->horizontalHeader();
    const int sorted_by = header->isSortIndicatorShown() ? header->sortIndicatorSection() : -1;
    const Qt::SortOrder order = header->sortIndicatorOrder();
    table_->setUpdatesEnabled(false);
    for (int c = 0; c < kColumns; ++c)
        header->setSectionResizeMode(c, QHeaderView::Interactive);
    table_->setRowCount(0);
    const QDateTime now = QDateTime::currentDateTime();
    QFont bold = table_->font();
    bold.setBold(true);
    for (int i = 0; i < events_.size(); ++i) {
        const Event& e = events_.at(i);
        if (!passes(e))
            continue;
        const int r = table_->rowCount();
        table_->insertRow(r);
        const QDateTime local = e.at.toLocalTime();
        auto* time =
            ew_ui::cell(e.impact > 0 ? ui::formatting::date_time(local) : ui::formatting::calendar_date(local.date()),
                        static_cast<double>(e.at.toSecsSinceEpoch()));
        time->setData(kEventRole, i);
        ew_eq::CalendarItem key;
        key.kind = QStringLiteral("economic");
        key.key = e.currency + QLatin1Char('|') + e.title;
        key.day = local.date();
        QTableWidgetItem* cells[kColumns] = {
            time,
            ew_ui::cell(ew_country(e.currency)),
            ew_ui::cell(e.title),
            ew_ui::cell(ew_impact(e.impact), e.impact),
            ew_ui::cell(e.forecast),
            ew_ui::cell(e.previous),
            ew_ui::cell(ew_ui::reminder_text(key)),
        };
        const bool over = local < now;
        for (int c = 0; c < kColumns; ++c) {
            if (e.impact == 3 && (c == kEvent || c == kImpact))
                cells[c]->setFont(bold);
            if (over)
                cells[c]->setToolTip(tr("Passed: this free file has no results. The Economic tab has them."));
            table_->setItem(r, c, cells[c]);
        }
    }
    if (sorted_by >= 0)
        table_->sortItems(sorted_by, order);
    for (int c = 0; c < kColumns; ++c) {
        if (c == kEvent)
            header->setSectionResizeMode(c, QHeaderView::Stretch);
        else
            table_->resizeColumnToContents(c);
    }
    table_->setUpdatesEnabled(true);
    actions_->update_buttons();

    if (!error_.isEmpty() && !events_.isEmpty())
        status_->setText(tr("Not refreshed: %1").arg(error_.left(80)));
    else if (!events_.isEmpty())
        status_->setText(tr("%1 of %2 events, %3 · Forex Factory, free: forecasts, no results")
                             .arg(table_->rowCount())
                             .arg(events_.size())
                             .arg(ew_ui::days_text(week_start_, week_end_)));
    else
        status_->clear();
    status_->setToolTip(error_);
    if (table_->rowCount() > 0) {
        stack_->setCurrentWidget(table_);
        return;
    }
    ui::EmptyState::Spec spec;
    if (!error_.isEmpty() && events_.isEmpty())
        spec = ui::EmptyState::error_spec(error_);
    else if (!answered_)
        spec = ui::EmptyState::no_data_spec(tr("Loading this week's events…"), {});
    else if (events_.isEmpty())
        spec = ui::EmptyState::no_data_spec(tr("No events this week"), tr("The file of this week is empty."));
    else
        spec = ui::EmptyState::no_data_spec(tr("No event passes the filters"),
                                            tr("This week has %1 events in all.").arg(events_.size()), tr("SHOW ALL"));
    instead_->apply(spec);
    stack_->setCurrentWidget(instead_);
}

QVariantMap EconWeekPanel::save_state() const {
    return {{QStringLiteral("country"),
             wanted_country_.isEmpty() ? country_combo_->currentData().toString() : wanted_country_},
            {QStringLiteral("impact"), impact_combo_->currentData().toInt()}};
}

void EconWeekPanel::restore_state(const QVariantMap& state) {
    wanted_country_ = state.value(QStringLiteral("country")).toString();
    const QSignalBlocker block(impact_combo_);
    if (const int at = impact_combo_->findData(state.value(QStringLiteral("impact")).toInt()); at >= 0)
        impact_combo_->setCurrentIndex(at);
}

} // namespace fincept::screens

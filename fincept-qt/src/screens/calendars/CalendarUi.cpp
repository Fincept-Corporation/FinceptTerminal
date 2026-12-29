// src/screens/calendars/CalendarUi.cpp
#include "screens/calendars/CalendarUi.h"

#include "core/events/EventBus.h"
#include "services/equity/CalendarReminderService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/tables/NumericTableWidgetItem.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QFontMetrics>
#include <QHeaderView>
#include <QTableWidget>
#include <QTableWidgetItem>

#include <algorithm>

namespace fincept::screens::calendar_ui {

QString stylesheet() {
    namespace c = ui::colors;
    namespace f = ui::fonts;
    return QStringLiteral("#calendarPanel { background:%1; }"
                          "QFrame#calCtrl { background:%2; border:1px solid %3; }"
                          "QLabel { background:transparent; border:0; }"
                          "QLabel#calCaption { color:%4; font-size:%5px; font-weight:700; letter-spacing:1px; }"
                          "QLabel#calFresh, QLabel#calPage, QLabel#calNote { color:%6; font-size:%5px; }"
                          "QLabel#calFresh[tone=\"stale\"], QLabel#calNote[tone=\"warn\"] { color:%7; }"
                          "QLabel#calMessage { color:%4; font-size:%8px; padding:10px 6px; }"
                          "QLabel#calMessage[tone=\"warn\"] { color:%7; }")
               .arg(c::BG_BASE(), c::BG_SURFACE(), c::BORDER_DIM(), c::TEXT_SECONDARY(), f::px(-4), c::TEXT_TERTIARY(),
                    c::WARNING(), f::px(-2)) +
           QStringLiteral(
               "QLabel#calMessage[tone=\"error\"] { color:%1; }"
               "QPushButton#calButton { background:transparent; color:%2; border:1px solid %3; padding:3px 12px;"
               " font-size:%4px; font-weight:700; letter-spacing:0.5px; }"
               "QPushButton#calButton:hover { background:%2; color:%5; }"
               "QPushButton#calButton:disabled { color:%6; border-color:%7; }"
               "QPushButton#calButton::menu-indicator { image:none; }"
               "QDateEdit, QLineEdit, QComboBox { background:%8; color:%9; border:1px solid %7; padding:2px 6px; ")
               .arg(c::DANGER(), c::AMBER(), c::AMBER_DIM(), f::px(-4), c::TEXT_ON_ACCENT(), c::TEXT_TERTIARY(),
                    c::BORDER_DIM(), c::BG_RAISED(), c::TEXT_PRIMARY()) +
           QStringLiteral(
               "font-size:%1px; }"
               "QLineEdit:focus, QDateEdit:focus { border-color:%2; }"
               "QTableWidget { background:%3; alternate-background-color:%4; gridline-color:%5; color:%6; border:0;"
               " font-size:%1px; }"
               "QHeaderView::section { background:%7; color:%8; font-size:%9px; font-weight:700; padding:5px 4px;")
               .arg(f::px(-3), c::AMBER(), c::BG_SURFACE(), c::BG_BASE(), c::BORDER_DIM(), c::TEXT_PRIMARY(),
                    c::BG_RAISED(), c::TEXT_SECONDARY(), f::px(-5)) +
           QStringLiteral(" border:0; border-bottom:1px solid %1; letter-spacing:1px; }"
                          "QTableWidget::item { padding:2px 6px; }")
               .arg(c::BORDER_DIM());
}

int row_height() {
    return std::max(24, QFontMetrics(ui::fonts::font(-3)).height() + 8);
}

void prepare_table(QTableWidget* table) {
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setWordWrap(false);
    table->verticalHeader()->setDefaultSectionSize(row_height());
    table->verticalHeader()->hide();
    auto* header = table->horizontalHeader();
    header->setStretchLastSection(false);
    header->setMinimumSectionSize(48);
    header->setHighlightSections(false);
    header->setSectionsClickable(true);
}

QTableWidgetItem* cell(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return item;
}

QTableWidgetItem* cell(const QString& text, double key) {
    auto* item = new ui::NumericTableWidgetItem(text, key);
    item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return item;
}

QString reminder_text(const services::equity::CalendarItem& item) {
    const auto days = services::equity::CalendarReminderService::instance().reminder(item);
    return days ? services::equity::reminders::before_text(*days) : QString();
}

QString days_text(const QDate& day, const QDate& last_day) {
    const QString first = ui::formatting::calendar_date(day);
    if (!last_day.isValid() || last_day <= day)
        return first;
    return QCoreApplication::translate("CalendarUi", "%1 to %2").arg(first, ui::formatting::calendar_date(last_day));
}

void open_symbol(const QString& symbol) {
    if (symbol.isEmpty())
        return;
    // nav.open_symbol navigates first (constructing Equity Research if needed), then hands the
    // symbol over through IGroupLinked: the same path Markets and Watchlist use.
    EventBus::instance().publish(
        QStringLiteral("nav.open_symbol"),
        {{QStringLiteral("screen_id"), QStringLiteral("equity_research")}, {QStringLiteral("symbol"), symbol}});
}

} // namespace fincept::screens::calendar_ui

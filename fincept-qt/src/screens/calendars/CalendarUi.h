// src/screens/calendars/CalendarUi.h — the look and the small table helpers the calendars share.
#pragma once

#include "services/equity/CalendarItem.h"

#include <QDate>
#include <QString>

class QTableWidget;
class QTableWidgetItem;

namespace fincept::screens::calendar_ui {

/// Rules for every calendar panel, set once on the screen (a style sheet per panel would be parsed
/// again for each).
QString stylesheet();

/// 24 px at the default font size, growing with the user's font.
int row_height();

/// A read-only table of whole rows in the calendars' look.
void prepare_table(QTableWidget* table);

/// A cell that sorts by `key` when one is given, else by its text.
QTableWidgetItem* cell(const QString& text);
QTableWidgetItem* cell(const QString& text, double key);

/// What the user has asked for on this event: "1 day before", or empty.
QString reminder_text(const services::equity::CalendarItem& item);

/// "28 Jan 2027", "28 Jan 2027 to 1 Feb 2027"
QString days_text(const QDate& day, const QDate& last_day);

/// Open `symbol` in Equity Research.
void open_symbol(const QString& symbol);

} // namespace fincept::screens::calendar_ui

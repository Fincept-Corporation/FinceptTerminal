// src/screens/calendars/CalendarActionBar.h
//
// What can be done with the events of a calendar's table: a reminder on the selected rows, an
// export of the rows on show (CSV, iCalendar) and "Add to report". The filters of the calendar
// stand on its left.
#pragma once

#include "services/equity/CalendarItem.h"

#include <QVector>
#include <QWidget>

#include <functional>
#include <optional>

class QHBoxLayout;
class QLabel;
class QMenu;
class QPushButton;
class QTableWidget;

namespace fincept::screens {

class CalendarActionBar : public QWidget {
    Q_OBJECT
  public:
    using Item = services::equity::CalendarItem;

    /// `item_at` gives the event of a table row, nullopt when it has no day. `title` names the list
    /// with its dates ("Earnings, 28 Dec 2026 to 4 Jan 2027").
    CalendarActionBar(QTableWidget* table, std::function<std::optional<Item>(int row)> item_at,
                      std::function<QString()> title, QWidget* parent = nullptr);

    QHBoxLayout* filters() const { return filters_; }
    /// "Showing 3 of the 50 events of this page"; empty = nothing to say.
    void set_note(const QString& text);
    /// After the rows changed.
    void update_buttons();

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void retranslate();
    void fill_reminder_menu();
    /// Rows on show, or only the selected ones, in the order on screen.
    QVector<Item> items(bool selected_only) const;
    void remind(int days_before);
    void forget();
    void export_file(bool calendar_format);
    void say(const QString& text, bool warn);

    QTableWidget* table_;
    std::function<std::optional<Item>(int)> item_at_;
    std::function<QString()> title_;
    QHBoxLayout* filters_ = nullptr;
    QLabel* note_ = nullptr;
    QPushButton* remind_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    QMenu* remind_menu_ = nullptr;
    QMenu* export_menu_ = nullptr;
};

} // namespace fincept::screens

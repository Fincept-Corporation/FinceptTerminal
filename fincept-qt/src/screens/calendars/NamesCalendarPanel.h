// src/screens/calendars/NamesCalendarPanel.h
//
// Calendars → My names: the coming earnings reports, ex-dividend days and dividend payments of
// the companies the user holds or watches, in one list. Free: the days come from
// calendar:company:<symbol> (CompanyDatesService), subscribed while the panel is on screen.
#pragma once

#include "services/equity/NamesCalendar.h"

#include <QHash>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;

namespace fincept::ui {
class EmptyState;
} // namespace fincept::ui

namespace fincept::screens {

class CalendarActionBar;

class NamesCalendarPanel : public QWidget {
    Q_OBJECT
  public:
    explicit NamesCalendarPanel(QWidget* parent = nullptr);

    /// Ask for the days again (REFRESH / F5).
    void refresh();
    QVariantMap save_state() const;
    void restore_state(const QVariantMap& state);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void build_ui();
    void retranslate();
    /// The user's holdings and watchlists; follows their companies' days while on screen.
    void read_names();
    void follow();
    services::equity::NamesFilter filter() const;
    void render();
    /// What stands instead of the table: nothing held or watched, nothing scheduled, a failure.
    void show_instead(const QString& title, const QString& message, const QString& action, const char* does);
    QString status_text(int shown) const;
    QString lists_text(const services::equity::MyName& name) const;
    void edit_standing_rule();

    QLabel* scope_caption_ = nullptr;
    QLabel* kind_caption_ = nullptr;
    QLabel* days_caption_ = nullptr;
    QComboBox* scope_combo_ = nullptr;
    QComboBox* kind_combo_ = nullptr;
    QComboBox* days_combo_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* refresh_btn_ = nullptr;
    QPushButton* rule_btn_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QTableWidget* table_ = nullptr;
    ui::EmptyState* instead_ = nullptr;
    QString instead_does_; ///< what the empty state's button does
    CalendarActionBar* actions_ = nullptr;
    QTimer* render_timer_ = nullptr; ///< a hundred companies answer at once: draw once

    QVector<services::equity::MyName> names_;
    QHash<QString, QString> list_names_; ///< watchlist id → name
    QHash<QString, services::equity::CompanyDates> dates_;
    QHash<QString, QString> errors_;
    QVector<services::equity::NamesCalendarRow> rows_;
    QString wanted_scope_; ///< restored before the lists were known
};

} // namespace fincept::screens

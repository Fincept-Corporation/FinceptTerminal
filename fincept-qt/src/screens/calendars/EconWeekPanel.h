// src/screens/calendars/EconWeekPanel.h
//
// Calendars → This week: the economic releases and speeches of the current week with their
// importance, by country. Free: Forex Factory's public weekly file (scripts/economic_calendar.py
// week) through the hub topic econ:econ_calendar:week. It gives forecasts and previous values, no
// results; the Economic tab has any dates and results, but no importance.
#pragma once

#include <QDateTime>
#include <QString>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace fincept::services {
struct EconomicsResult;
}
namespace fincept::ui {
class EmptyState;
}

namespace fincept::screens {

class CalendarActionBar;

class EconWeekPanel : public QWidget {
    Q_OBJECT
  public:
    explicit EconWeekPanel(QWidget* parent = nullptr);

    void refresh();
    QVariantMap save_state() const;
    void restore_state(const QVariantMap& state);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    struct Event {
        QDateTime at;
        QString currency; ///< the country by its currency: "USD"; "All" = worldwide
        int impact = 0;   ///< 3 high, 2 medium, 1 low, 0 holiday
        QString title;
        QString forecast;
        QString previous;
    };

    void build_ui();
    void retranslate();
    void take(const services::EconomicsResult& answer);
    void render();
    bool passes(const Event& e) const;

    QString topic_;
    QVector<Event> events_;
    QDate week_start_, week_end_;
    QString error_;
    bool answered_ = false;
    QString wanted_country_; ///< restored before the countries were known

    QLabel* country_caption_ = nullptr;
    QLabel* impact_caption_ = nullptr;
    QLabel* status_ = nullptr;
    QComboBox* country_combo_ = nullptr;
    QComboBox* impact_combo_ = nullptr;
    QPushButton* refresh_btn_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QTableWidget* table_ = nullptr;
    ui::EmptyState* instead_ = nullptr;
    CalendarActionBar* actions_ = nullptr;
};

} // namespace fincept::screens

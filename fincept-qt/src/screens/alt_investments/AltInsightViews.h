#pragma once
// AltInsightViews — two pictures over results the Alt Investments tab already has.
//
//   BookValueView   the fund book per unit paid in, by strategy and by vintage: what came back, what
//                   is still held, against the whole book
//   OccupancyView   how much of a property has to be let for its cash to cover costs and debt, year by
//                   year, against the occupancy the pro forma assumes
//
// Plain widgets: they are handed data and fetch nothing. The figures come from
// services/alt_investments/AltInsights.

#include "services/alt_investments/AltInsights.h"

#include <QWidget>

#include <functional>

class QButtonGroup;
class QHBoxLayout;
class QLabel;

namespace fincept::ui {
class BarChart;
class KpiStrip;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens::alt {

class BookValueView : public QWidget {
    Q_OBJECT
  public:
    /// `strategy_name`: what a stored strategy key is called on screen.
    explicit BookValueView(std::function<QString(const QString&)> strategy_name, QWidget* parent = nullptr);

    /// One entry per currency; the first is shown, the others behind buttons.
    void set_book(const QVector<services::alt::BookValue>& books);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void render();

    std::function<QString(const QString&)> strategy_name_;
    QVector<services::alt::BookValue> books_;
    int shown_ = 0;

    QHBoxLayout* currencies_ = nullptr;
    QButtonGroup* currency_buttons_ = nullptr;
    QLabel* caption_ = nullptr;
    ui::RangeRows* strategies_ = nullptr;
    ui::RangeRows* vintages_ = nullptr;
};

class OccupancyView : public QWidget {
    Q_OBJECT
  public:
    explicit OccupancyView(QWidget* parent = nullptr);

    void set_plan(const services::alt::OccupancyPlan& plan);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void render();

    services::alt::OccupancyPlan plan_;
    ui::KpiStrip* tiles_ = nullptr;
    QLabel* caption_ = nullptr;
    ui::BarChart* chart_ = nullptr;
};

} // namespace fincept::screens::alt

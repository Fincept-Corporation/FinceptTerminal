// src/screens/equity_research/EquityPriceBehaviourPanel.h
//
// Equity Research → Technicals, under the performance and risk tables: how this share falls, how long
// it takes to come back, and whether it is calm or wild now.
//
//   readings    what stands out, in sentences
//   falls       the distance from the highest close over time, and the five deepest falls with their dates
//   volatility  over 10 to 250 days, each against its own past
//   moves       how large daily changes are, and how much further out they go than a normal distribution
//   volume      at which prices the last year was traded
//
// One choice of history (3, 5, 10 years or all) holds for all of it but the volume. A plain widget: it is
// handed the daily bars the tab already holds (set_prices) and works on them only while it is shown.
// The figures come from services/equity/PriceBehaviour.
#pragma once

#include "services/equity/PriceBehaviour.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QGridLayout;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::ui {
class DistributionChart;
class InsightList;
class PanelHeader;
class PriceProfileChart;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class EquityPriceBehaviourPanel : public QWidget {
    Q_OBJECT
  public:
    using Bars = services::equity::tmath::Bars;

    explicit EquityPriceBehaviourPanel(QWidget* parent = nullptr);

    /// Daily bars as traded, stamped at UTC midnight, oldest first; `currency` as quoted ("GBp").
    void set_prices(const QString& symbol, const Bars& daily, const QString& currency);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void set_years(int years);
    /// Works the figures out when they are out of date and somebody can see them.
    void refresh();
    void fit();
    void place_cards();
    void retranslate();
    void render();
    void render_falls();
    void render_volatility();
    void render_moves();
    void render_volume();
    void render_readings();
    QString sentence(const services::equity::PriceFact& f, QString* basis) const;
    QString price_text(double v) const;

    QString symbol_;
    QString currency_;
    Bars bars_;
    int years_ = 10;
    bool stale_ = false;
    services::equity::PriceBehaviour data_;

    ui::PanelHeader* title_ = nullptr;
    QVector<QPushButton*> buttons_;
    QBoxLayout* top_ = nullptr;
    QGridLayout* bottom_ = nullptr;
    QVector<QWidget*> cards_; ///< volatility, moves, volume
    int columns_ = 0;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* falls_header_ = nullptr;
    ui::TimeSeriesChart* falls_ = nullptr;
    QTableWidget* falls_table_ = nullptr;
    QLabel* falls_note_ = nullptr;
    ui::PanelHeader* volatility_header_ = nullptr;
    ui::RangeRows* volatility_ = nullptr;
    QLabel* volatility_note_ = nullptr;
    ui::PanelHeader* moves_header_ = nullptr;
    ui::DistributionChart* moves_ = nullptr;
    QLabel* moves_note_ = nullptr;
    ui::PanelHeader* volume_header_ = nullptr;
    ui::PriceProfileChart* volume_ = nullptr;
    QLabel* volume_note_ = nullptr;
};

} // namespace fincept::screens

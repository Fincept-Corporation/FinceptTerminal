// src/screens/equity_research/EquityStrengthPanel.h
//
// Equity Research → Technicals, below the performance table: the price against its country index and
// its sector over time (each line is price ÷ benchmark, 100 at the left edge, so a rising line is a
// share that does better), and what the price did in each calendar month over the years.
#pragma once

#include "services/equity/EquityTechnicalMath.h"

#include <QString>
#include <QWidget>

class QLabel;
class QTableWidget;

namespace fincept::ui {
class BarChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class EquityStrengthPanel : public QWidget {
    Q_OBJECT
  public:
    using Bars = services::equity::tmath::Bars;
    struct Benchmark {
        QString name;
        Bars bars; ///< empty = none, or not here yet
    };

    explicit EquityStrengthPanel(QWidget* parent = nullptr);

    /// Daily bars (UTC midnights) of the share and what it is measured against.
    void set_data(const QString& symbol, const Bars& share, const Benchmark& index, const Benchmark& sector);

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void render();
    void render_strength();
    void render_seasons();

    QString symbol_;
    Bars share_;
    Benchmark index_;
    Benchmark sector_;

    QLabel* strength_title_ = nullptr;
    ui::TimeSeriesChart* strength_ = nullptr;
    QLabel* season_title_ = nullptr;
    ui::BarChart* season_chart_ = nullptr;
    QTableWidget* season_table_ = nullptr;
    QLabel* season_note_ = nullptr;
};

} // namespace fincept::screens

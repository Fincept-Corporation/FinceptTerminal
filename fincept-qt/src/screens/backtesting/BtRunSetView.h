// src/screens/backtesting/BtRunSetView.h
#pragma once
// BtRunSetView — HOW DIFFERENT ARE THEY: the compared runs on the days all of them have.
//
//   readings   which run leads the baseline and how often luck gives that, how many different
//              strategies the runs amount to, what an equal mix would have given
//   lead       each run's growth above the baseline's as a ratio with its margin of error
//   matrix     correlation of the daily returns (from three runs on; of two a reading says it)
//   map        volatility across, return up: every run and the equal mix of them
//
// It is handed the runs of the COMPARE tab; the figures come from services/backtesting/RunEvidence.
// A run's label is its whole recipe, so the runs are A, B, C ... here; the lead list names them.
// Colours are the runs' chart colours. Like the rest of the tab it sets no style sheet (BtTabKit.h).

#include "services/backtesting/BacktestResultModel.h"
#include "services/backtesting/RunEvidence.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;

namespace fincept::ui {
class InsightList;
class MatrixHeatmap;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens::bt {

class BtRunSetView : public QWidget {
    Q_OBJECT
  public:
    struct Entry {
        QString name{};
        services::backtest::BtRunPtr run{};
    };
    explicit BtRunSetView(QWidget* parent = nullptr);

    void show_runs(const QVector<Entry>& runs, int baseline);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_readings();
    void render_lead();
    void render_matrix();
    void render_map();
    static QString letter(int run);
    QString sentence(const services::backtest::RunFact& f, QString* basis) const;

    QVector<Entry> runs_;
    int baseline_ = 0;
    services::backtest::RunComparison comparison_;

    QBoxLayout* halves_ = nullptr; ///< (readings over lead) | (matrix | map); under each other on a narrow page
    ui::InsightList* readings_ = nullptr;
    ui::RangeRows* lead_ = nullptr;
    ui::MatrixHeatmap* matrix_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
};

} // namespace fincept::screens::bt

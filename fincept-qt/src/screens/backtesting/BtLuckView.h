// src/screens/backtesting/BtLuckView.h
#pragma once
// BtLuckView — SKILL OR LUCK: how often luck alone gives a run this good.
//
//   rows      the Sharpe ratio above the benchmark and above cash with its margin of error, and what
//             the best of 10 and of 100 worthless variants shows by luck in a record this long,
//             and how often it does as well as this run
//   readings  the same in sentences, each with what it rests on
//
// It is handed the run the tab shows; the figures come from services/backtesting/RunEvidence. Like
// the rest of the tab it sets no style sheet (BtTabKit.h).

#include "services/backtesting/BacktestResultModel.h"
#include "services/backtesting/RunEvidence.h"

#include <QString>
#include <QWidget>

class QBoxLayout;

namespace fincept::ui {
class InsightList;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens::bt {

class BtLuckView : public QWidget {
    Q_OBJECT
  public:
    explicit BtLuckView(QWidget* parent = nullptr);

    void show_run(const services::backtest::BtRunPtr& run);

    /// "about 1 time in 20", "about 4 times in 10" (also used by BtRunSetView).
    static QString odds(double chance);
    /// The same in a column: "5%", "< 1%".
    static QString chance_text(double chance);
    /// "8 months", "3.1 years".
    static QString length(double years);
    /// "At this rate it takes 5.2 years to get to 1 in 20."
    static QString time_needed(double years);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    QString sentence(const services::backtest::RunFact& f, QString* basis) const;
    QString benchmark_name() const;

    services::backtest::BtRunPtr run_;
    services::backtest::RunEvidence evidence_;

    QBoxLayout* layout_ = nullptr; ///< rows | readings; one above the other on a narrow page
    ui::RangeRows* rows_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::bt

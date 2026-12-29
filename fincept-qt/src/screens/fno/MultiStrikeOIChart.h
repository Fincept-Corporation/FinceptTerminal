#pragma once
// MultiStrikeOIChart — Sensibull's signature horizontal OI bar visual.
//
//   ┌──────────────┬─┬──────────────┐
//   │              │ │              │
//   │  ◀── CE OI   │S│   PE OI ──▶  │  one row per strike
//   │              │ │              │
//   └──────────────┴─┴──────────────┘
//
// CE bars extend leftward (green tint), PE bars rightward (red tint). The
// highest strike is on top. The chart uses two QHorizontalBarSeries with
// mirrored signs — CE values are negated so they render to the left of zero on
// one axis, whose labels count up from zero to both sides.
//
// Limited to ±10 strikes around ATM by default to keep the chart readable
// (a deep NIFTY chain can have 80+ strikes). Caller can override the
// window via `set_strike_window()`.

#include "services/options/OptionChainTypes.h"

#include <QChartView>
#include <QEvent>

class QBarSet;
class QHorizontalBarSeries;
class QBarCategoryAxis;
class QCategoryAxis;

namespace fincept::screens::fno {

class MultiStrikeOIChart : public QChartView {
    Q_OBJECT
  public:
    explicit MultiStrikeOIChart(QWidget* parent = nullptr);

    /// Replace the chart contents. Strikes outside the configured window
    /// around ATM are dropped from the visual.
    void set_chain(const fincept::services::options::OptionChain& chain);

    /// Window of strikes shown around ATM (default 10 → ±10 strikes).
    void set_strike_window(int n) { strike_window_ = n > 0 ? n : 10; }

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void retranslateUi();
    /// Re-apply the theme's colours and font to the chart, bars and axes.
    void refresh_theme();

    QChart* chart_ = nullptr;
    QHorizontalBarSeries* ce_series_ = nullptr;
    QHorizontalBarSeries* pe_series_ = nullptr;
    QBarSet* ce_set_ = nullptr;
    QBarSet* pe_set_ = nullptr;
    QBarCategoryAxis* axis_y_ = nullptr;
    QCategoryAxis* axis_x_ = nullptr;
    int strike_window_ = 10;
};

} // namespace fincept::screens::fno

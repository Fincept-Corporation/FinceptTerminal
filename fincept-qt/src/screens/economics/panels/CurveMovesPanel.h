// src/screens/economics/panels/CurveMovesPanel.h
// How the US Treasury yield curve has moved: the CURVE page of the Federal Reserve panel's daily
// yields. The table there shows one maturity; the answer holds eleven, for every day of a year.
//
//   tiles     2-, 10- and 30-year yield, 10-year less 2-year, 10-year less 3-month, the bend at 5 years
//   curves    the curve now, one month, three months and a year ago
//   change    how much each maturity moved over one and three months
//   steepness 10-year less 2-year and less 3-month through time, below zero = inverted
//   ranges    where each yield stands in its own past year
//   readings  what stands out, in sentences
//
// A plain widget: it is handed the rows (yields in percent) and fetches nothing. The figures come from
// services/analytics/YieldCurveMoves.
#pragma once

#include "services/analytics/YieldCurveMoves.h"

#include <QJsonArray>
#include <QWidget>

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class CurveMovesPanel : public QWidget {
    Q_OBJECT
  public:
    explicit CurveMovesPanel(QWidget* parent = nullptr);

    void set_rows(const QJsonArray& rows);
    const services::analytics::CurveHistory& history() const { return history_; }

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_tiles();
    void render_curves();
    void render_change();
    void render_steepness();
    void render_ranges();
    void render_readings();
    /// "3M", "10Y".
    QString tenor_name(int tenor) const;
    /// Day of the history about `days` calendar days before the last one; -1 = the history starts later.
    int day_back(int days) const;

    services::analytics::CurveHistory history_;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* curves_header_ = nullptr;
    ui::TimeSeriesChart* curves_ = nullptr;
    ui::PanelHeader* change_header_ = nullptr;
    ui::BarChart* change_ = nullptr;
    ui::PanelHeader* steepness_header_ = nullptr;
    ui::TimeSeriesChart* steepness_ = nullptr;
    ui::PanelHeader* ranges_header_ = nullptr;
    ui::RangeRows* ranges_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens

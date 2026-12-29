#pragma once
// PeerComparisonPanel — many series of one unit side by side: who is high, who is low, who moved most,
// and are they growing apart?
//
//   rows      highest first at one common period: the figure, its own ten years, its change on the year;
//             in a long list the picked one stands on top as well
//   tiles     highest, lowest, the middle one, the picked one with its rank, the width of the middle half
//   spread    the middle half of the same series through time, with the picked one
//   scatter   now against five years before: above the line = risen
//   readings  what stands out, in sentences; under the rows who is not ranked, and why
//
// A plain widget: it is handed the series and fetches nothing. The figures come from
// services/analytics/PeerComparison. Computes only while it is on screen.

#include "services/analytics/PeerComparison.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;

namespace fincept::ui {
class FanChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class PeerComparisonPanel : public QWidget {
    Q_OBJECT
  public:
    explicit PeerComparisonPanel(QWidget* parent = nullptr);

    /// `picked`: index of the series to start with (the user's own country); -1 = none. What the user
    /// picked himself stays picked from one list to the next, where the next one has it.
    void set_peers(const services::analytics::PeerList& list, int picked);
    void pick(int series);
    int picked() const { return picked_; }

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void retranslate();
    void compute();
    void render();
    void render_tiles();
    void render_rows();
    void render_note();
    void render_spread();
    void render_scatter();
    void render_readings();
    void choose_scale();
    const services::analytics::PeerRow* world_row() const; ///< the group "World"; null = not in the list

    double scaled(double v) const; ///< a figure on the axis: itself, or its logarithm
    QString value_text(double v) const;
    QString axis_text(double scaled_value) const;
    QString change_text(double v) const;
    QString width_text(double v) const;
    QString period_text(double x) const;
    QString name(int series, int most = 40) const;
    QString names(const QVector<int>& series, int most) const;
    QString sentence(const services::analytics::PeerFact& f, QString* basis) const;

    services::analytics::PeerList list_;
    services::analytics::PeerComparison cmp_;
    int picked_ = -1;
    QString wanted_; ///< the name the user picked
    bool stale_ = false;
    bool log_ = false; ///< levels of very different size: a logarithmic axis
    double lo_ = 0;    ///< ends of the axis of the rows, scaled; equal = as wide as the rows are
    double hi_ = 0;
    int decimals_ = 1;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* rows_header_ = nullptr;
    QComboBox* picker_ = nullptr;
    ui::RangeRows* rows_ = nullptr;
    QLabel* note_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* spread_header_ = nullptr;
    ui::FanChart* spread_ = nullptr;
    ui::PanelHeader* scatter_header_ = nullptr;
    ui::ScatterChart* scatter_ = nullptr;
};

} // namespace fincept::screens

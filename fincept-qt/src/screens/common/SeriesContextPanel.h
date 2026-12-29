#pragma once
// SeriesContextPanel — one dated series in context: is it high or low against its own past, where is
// it heading, has it turned, does it have a season? For any screen that holds a date and a number.
//
//   auto* context = new SeriesContextPanel(parent);
//   context->set_series({{.id = "cpi", .name = tr("Consumer prices"), .unit = tr("Index 2015 = 100"),
//                         .points = points,                                 // x = epoch ms UTC
//                         .kind = services::analytics::SeriesKind::Level,
//                         .adjustment = services::analytics::SeasonAdjustment::Adjusted}});
//
//   tiles     latest value, change on the year, last three months, last turning point, range, season
//   chart     the level or its change on the year before, with the middle half and the 5-95 % range of
//             the chosen window, the turning points and the latest value as a line; projections dashed
//   readings  what stands out, in sentences
//   ranges    the latest value against 1, 3, 5, 10 years and everything
//   season    what each month (quarter) usually brings, only where a season is there
//
// A plain widget: it is handed the numbers and fetches nothing. Several series add a picker. The
// figures come from services/analytics/SeriesContext; they are computed when a series is set or
// picked (about 20 ms for 20,000 points), never while painting.

#include "services/analytics/SeriesContext.h"

#include <QPair>
#include <QString>
#include <QVector>
#include <QWidget>

class QComboBox;
class QFrame;
class QPushButton;
class QVBoxLayout;

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class SeriesContextPanel : public QWidget {
    Q_OBJECT
  public:
    explicit SeriesContextPanel(QWidget* parent = nullptr);

    /// Shows the series with the id `selected`, else the one shown before, else the first.
    void set_series(const QVector<services::analytics::ContextSeries>& series, const QString& selected = {});
    /// Why nothing is shown, while there is no series.
    void set_empty_text(const QString& text);
    /// Off where the host already shows the latest value and its changes.
    void set_tiles_visible(bool on);
    QString selected() const;

  signals:
    /// The user picked another series.
    void series_picked(const QString& id);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void analyse();
    void show_measure(bool change);
    void render();
    void render_tiles();
    void render_chart();
    void render_ranges();
    void fit_side();
    void render_season();
    void render_readings();
    const services::analytics::SeriesMeasure& shown() const;
    const services::analytics::SeriesStanding* shown_window() const;

    // Text of a value, a change, a date and a stretch of history of the series shown.
    QString level_text(double v) const;
    QString change_text(double v) const;
    QString measure_text(double v, bool change) const;
    /// The size of a move of the level or of its change, without a sign.
    QString size_text(double v, bool change) const;
    /// The same value with enough decimals to tell the ticks of an axis over `range` apart.
    QString axis_text(double v, double range, bool change) const;
    QString period_text(double x) const;
    QString window_text(const services::analytics::SeriesStanding& s) const;
    QString slot_text(int slot, bool abbreviated) const;
    QString pace_word() const;
    QString sentence(const services::analytics::ContextFact& f, QString* basis) const;

    QVector<services::analytics::ContextSeries> series_;
    int at_ = -1;
    services::analytics::SeriesContext context_;
    bool change_shown_ = false; ///< the chart shows the change on the year, not the level
    int years_ = 0;             ///< window of the chart; 0 = everything
    int level_decimals_ = 2;
    int change_decimals_ = 2;
    bool narrow_ranges_ = false; ///< no room for the second column beside the range
    bool drawing_ = false;       ///< the chart is being filled: its range changes are ours
    QString empty_text_;

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* chart_header_ = nullptr;
    QComboBox* picker_ = nullptr;
    QPushButton* level_btn_ = nullptr;
    QPushButton* change_btn_ = nullptr;
    ui::TimeSeriesChart* chart_ = nullptr;
    /// The two edges of a band, upper and lower: the legend hides and shows both.
    QVector<QPair<int, int>> band_twin_;
    QFrame* season_card_ = nullptr;
    ui::PanelHeader* season_header_ = nullptr;
    ui::BarChart* season_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* ranges_header_ = nullptr;
    QVBoxLayout* ranges_body_ = nullptr;
    ui::RangeRows* level_ranges_ = nullptr;
    ui::RangeRows* change_ranges_ = nullptr;
};

} // namespace fincept::screens

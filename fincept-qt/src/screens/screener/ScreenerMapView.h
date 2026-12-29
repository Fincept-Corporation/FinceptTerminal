#pragma once
// ScreenerMapView — the Screener's MAP page: where the results of a screen cluster on two metrics of
// choice, and how one of them compares with the others on everything the screen asks for.
//
//   tiles     what is shown out of how many, the medians, how far the two metrics rise together, the
//             largest sector
//   map       one mark per company; the lines are the medians, the corner both criteria ask for is named
//   standing  the selected company's place among the results on every criterion, turned round where the
//             criterion asks for less
//   overall   the companies that are strong on all criteria, with the one each is weakest on
//   readings  what stands out, in sentences
//
// The rows are the ones the table lists: one page of a sorted answer, which the page says. A plain widget:
// it is handed the result the screen already holds and fetches nothing. The figures come from
// services/screener/ScreenMap.

#include "services/screener/ScreenMap.h"
#include "services/screener/ScreenerTypes.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class ScreenerMapView : public QWidget {
    Q_OBJECT
  public:
    explicit ScreenerMapView(QWidget* parent = nullptr);

    /// `rows`: what the table lists, filtered or not; `about`: the result they are from.
    void set_result(const QVector<services::ScreenerRow>& rows, const services::ScreenerResult& about);
    /// The company compared with the others; one that is not listed gives way to the strongest.
    void set_selected(const QString& symbol);

  signals:
    void symbol_selected(const QString& symbol);
    void symbol_activated(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

  private:
    void retranslate();
    /// Metrics, axes and ranking anew: other rows, another language.
    void rebuild();
    void render();
    void render_tiles();
    void render_map();
    void render_standing();
    void render_overall();
    void render_readings();
    void select(const QString& symbol);
    void pick_axis(int axis);
    QVector<services::screen_map::Metric> base_metrics() const;
    const services::ScreenerRow* row_of(const QString& symbol) const;
    /// The figure as the table prints it, with its currency.
    QString figure(double v, const services::screen_map::Metric& m, const QString& currency) const;
    /// A short text for an axis tick; "> 60" at an edge that has figures beyond it.
    QString tick(const services::screen_map::Axis& axis, double place) const;
    QString axis_title(const services::screen_map::Axis& axis) const;

    QVector<services::ScreenerRow> rows_;
    services::ScreenerResult about_; ///< without its rows
    int listed_ = 0;                 ///< rows of the result, before the table's filter
    QVector<services::screen_map::Metric> metrics_;
    services::screen_map::Axis axis_[2]; ///< across, up
    services::screen_map::OverallList overall_;
    QStringList coloured_; ///< the sectors that have a colour
    QString picked_[2];    ///< the user's metrics, kept while a result has them
    QString selected_;
    bool roomy_ = true;
    bool filling_ = false; ///< the pickers are being filled, nobody chose

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    QLabel* pick_label_[2] = {};
    QComboBox* pick_[2] = {};
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* standing_header_ = nullptr;
    ui::RangeRows* standing_ = nullptr;
    ui::PanelHeader* overall_header_ = nullptr;
    ui::RangeRows* overall_rows_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens

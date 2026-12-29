#pragma once
// SeriesLinksPanel — how two to a dozen dated series move together, and which of a pair moves first.
//
//   matrix    correlation of their changes, every pair; a click opens the pair (from three series on)
//   tiles     the pair at the same time, its best shift, how it has been lately, what it rests on
//   scatter   one change against the other, at the shift found; the latest stretch stands out
//   shifts    the correlation at every lead and lag, with what chance alone reaches
//   lately    the same correlation through time: does the link last?
//   readings  what stands out, in sentences
//
// A plain widget: it is handed the series (epoch ms UTC, value) and fetches nothing. The figures come
// from services/analytics/SeriesLinks: changes, never levels; by rank, so that no single month decides;
// at the spacing of the coarser series; without the season.

#include "services/analytics/SeriesLinks.h"

#include <QStringList>
#include <QVector>
#include <QWidget>

class QFrame;
class QHBoxLayout;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class MatrixHeatmap;
class PanelHeader;
class ScatterChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class SeriesLinksPanel : public QWidget {
    Q_OBJECT
  public:
    /// More are not compared, and the panel says so: 24 series are 276 pairs.
    static constexpr int kMostSeries = 24;

    explicit SeriesLinksPanel(QWidget* parent = nullptr);

    /// Shows the pair with the clearest link first.
    void set_series(const QVector<services::analytics::ContextSeries>& series);
    void show_pair(int a, int b);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_matrix();
    void render_tiles();
    void render_scatter();
    void render_shifts();
    void render_lately();
    void render_readings();
    void fit_readings();
    QString name(int series) const;
    /// "3M": a number of steps of the pair on screen.
    QString steps_text(int n) const;
    QString period_text(double x) const;
    QString change_text(double v, services::analytics::ChangeIn in, int decimals) const;
    QString changes_word() const; ///< "monthly changes"
    QString sentence(const services::analytics::LinkFact& f, QString* basis) const;

    QVector<services::analytics::ContextSeries> series_;
    QStringList names_; ///< short, without what all of them share
    services::analytics::SeriesLinks links_;
    services::analytics::SeriesLinkDetail pair_;
    int left_out_ = 0; ///< series beyond kMostSeries

    QHBoxLayout* columns_ = nullptr;
    QFrame* matrix_card_ = nullptr;
    ui::PanelHeader* matrix_header_ = nullptr;
    ui::MatrixHeatmap* matrix_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* scatter_header_ = nullptr;
    ui::ScatterChart* scatter_ = nullptr;
    ui::PanelHeader* shifts_header_ = nullptr;
    ui::TimeSeriesChart* shifts_ = nullptr;
    ui::PanelHeader* lately_header_ = nullptr;
    ui::TimeSeriesChart* lately_ = nullptr;
};

} // namespace fincept::screens

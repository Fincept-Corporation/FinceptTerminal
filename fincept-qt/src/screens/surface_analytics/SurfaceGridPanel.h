#pragma once
// SurfaceGridPanel — the general reading of a surface (READ view): where it is highest and lowest, where it
// changes most from one cell to the next, how it runs along its axes, and the two slices through a point that
// is picked on the map.
//
// It works for any grid of numbers and knows nothing about what the surface is. A plain view; the maths is
// services/analytics/GridReading.h.

#include "services/analytics/GridReading.h"

#include <QString>
#include <QVector>
#include <QWidget>

#include <string>
#include <vector>

class QFrame;
class QGridLayout;
class QStackedWidget;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class MatrixHeatmap;
class PanelHeader;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::surface {

struct SurfaceGridInput {
    services::analytics::grid::Grid grid{};
    QString row_axis{};     ///< "DTE", "PAIR"
    QString column_axis{};  ///< "STRIKE"
    QString value{};        ///< name and unit: "IV %", "SPREAD bp"
    bool diverging = false; ///< zero is the middle of the colours
};
/// From what the 3D view is given (Surface3DWidget::set_surface): the names and labels are the same.
SurfaceGridInput surface_grid_input(const std::vector<std::vector<float>>& grid, const std::string& x_label,
                                    const std::string& y_label, const std::string& z_label, bool diverging,
                                    const std::vector<std::string>& col_labels,
                                    const std::vector<std::string>& row_labels);

class SurfaceGridPanel : public QWidget {
    Q_OBJECT
  public:
    explicit SurfaceGridPanel(QWidget* parent = nullptr);
    /// The picked point stays while the names of the grid do; otherwise it is the highest one.
    void set_input(const SurfaceGridInput& in);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    using Cell = services::analytics::grid::Cell;
    using Axis = services::analytics::grid::Axis;
    using Shape = services::analytics::grid::Shape;
    struct Slice {
        ui::PanelHeader* header = nullptr;
        QStackedWidget* stack = nullptr; ///< a line along an axis that counts, bars for the names of things
        ui::TimeSeriesChart* line = nullptr;
        ui::RangeRows* bars = nullptr;
    };

    void build();
    void place_cards();
    void retranslate();
    void refresh();
    void render();
    void render_tiles();
    void render_map();
    void render_slice(bool across);
    void render_readings();
    void pick(int row, int column);

    QString text(double v) const;        ///< a value with its unit
    QString change_text(double v) const; ///< a difference of two values
    QString row_name(int row) const;
    QString column_name(int column) const;
    QString cell_name(const Cell& c) const;
    /// Who does this along the axis: names while they are few things, else how many of how many.
    QString who(const QVector<Shape>& shapes, Shape shape, bool across) const;
    QString along_sentence(bool across, QString* basis) const;

    SurfaceGridInput in_;
    services::analytics::grid::Reading reading_;
    Cell picked_;
    int decimals_ = 2;
    QString unit_;
    bool stale_ = false; ///< changed while hidden

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_;
    int columns_ = 0;
    bool one_slice_ = false; ///< one of the axes has a single name: no slice along it
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    ui::MatrixHeatmap* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    Slice across_; ///< along the columns, through the picked row
    Slice down_;   ///< along the rows, through the picked column
};

} // namespace fincept::surface

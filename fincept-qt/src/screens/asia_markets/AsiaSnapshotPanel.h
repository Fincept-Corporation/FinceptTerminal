#pragma once
// AsiaSnapshotPanel — what a table of moves says as a whole (Asia Markets and AkShare): a market, a
// sector list or a ranking with one row per name.
//
//   tiles     how many rise and fall, the median move, the move weighted by market value, ...
//   map       every name sized by market value (or money traded) and coloured by its move; the
//             largest moves as bars when the table has no size that adds up
//   moves     how the moves are spread
//   compare   the move against what stands behind it: money flow, volume, members, or the place in
//             the day's range, whichever columns the table has
//   readings  what stands out, in sentences
//
// A plain widget: it is handed the rows on screen and fetches nothing. The figures come from
// services/akshare/AkSnapshot.

#include "services/akshare/AkSnapshot.h"

#include <QJsonArray>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QFrame;
class QStackedWidget;

namespace fincept::ui {
class BarChart;
class DistributionChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class ScatterChart;
class Treemap;
} // namespace fincept::ui

namespace fincept::screens {

class AsiaSnapshotPanel : public QWidget {
    Q_OBJECT
  public:
    explicit AsiaSnapshotPanel(QWidget* parent = nullptr);

    /// The table on screen. Returns false (and says why on the page) when it is no list of moves.
    bool set_result(const QJsonArray& rows, const QStringList& columns, const QString& endpoint);

  signals:
    /// A name was clicked: its row in the table that was handed in.
    void row_clicked(int source_row);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

  private:
    enum class Behind { Flow, VolumeRatio, Breadth, DayPlace };

    void retranslate();
    void render();
    void render_tiles();
    void render_map();
    void render_moves();
    void render_behind();
    void render_readings();
    /// The comparisons the table allows, the most telling first.
    QVector<Behind> choices() const;
    QString behind_name(Behind b) const;
    void fit_cards();
    /// Names there is room for: cells of the map, or bars each way.
    int map_room() const;
    void open_row(const QString& id);

    services::akshare::Snapshot data_;
    services::akshare::SnapshotColumns columns_;
    QStringList headers_;
    QString endpoint_;
    Behind behind_ = Behind::DayPlace;
    bool picked_ = false; ///< the user chose `behind_`: kept as long as a table allows it
    bool filling_ = false;
    int map_cells_ = 0; ///< names the map (bars: each way) had room for when it was drawn

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    QStackedWidget* map_stack_ = nullptr;
    ui::Treemap* map_ = nullptr;
    ui::BarChart* leaders_ = nullptr;
    QVector<int> leader_rows_; ///< source row of each bar
    QFrame* moves_card_ = nullptr;
    ui::PanelHeader* moves_header_ = nullptr;
    ui::DistributionChart* moves_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    QFrame* behind_card_ = nullptr;
    ui::PanelHeader* behind_header_ = nullptr;
    QComboBox* behind_pick_ = nullptr;
    ui::ScatterChart* behind_map_ = nullptr;
};

} // namespace fincept::screens

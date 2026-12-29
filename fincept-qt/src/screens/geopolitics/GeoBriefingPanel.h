#pragma once
// GeoBriefingPanel — the loaded page of events as a whole: how close the violence comes to the
// straits and canals of world trade, whether its pace changes, where it happens, and how many
// separate incidents the reports describe.
//
// A plain widget: it is handed the events on screen and requests nothing. The figures come from
// services/geopolitics/EventBrief.

#include "services/geopolitics/EventBrief.h"
#include "services/geopolitics/GeopoliticsTypes.h"

#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class GeoBriefingPanel : public QWidget {
    Q_OBJECT
  public:
    explicit GeoBriefingPanel(QWidget* parent = nullptr);

    /// Worked out at once when shown, otherwise with the next show.
    void set_events(const QVector<services::geo::NewsEvent>& events);

  signals:
    /// A strait was clicked: show it on the map.
    void place_requested(double lat, double lng);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void retranslate();
    void arrange();
    void refresh();
    void render();
    void render_tiles();
    void render_lanes();
    void render_time();
    void render_readings();
    /// "Explosions, Mocha, Yemen"
    QString described(int incident) const;
    void open_lane(const QString& id);

    QVector<services::geo::BriefEvent> events_;
    QVector<services::geo::Lane> straits_;
    services::geo::EventBrief brief_;
    bool fresh_ = false; ///< brief_ belongs to events_
    int layout_ = -1;

    ui::KpiStrip* tiles_ = nullptr;
    QGridLayout* grid_ = nullptr;
    QFrame* lanes_card_ = nullptr;
    QFrame* time_card_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* lanes_header_ = nullptr;
    ui::PanelHeader* time_header_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::RangeRows* lanes_ = nullptr;
    ui::BarChart* time_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens

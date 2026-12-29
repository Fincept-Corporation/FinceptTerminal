#pragma once
// TradeDependencePanel — how dependent is this country? Who matters as a customer and who as a
// supplier, how much hangs on the largest few, where the surplus and the deficit come from, and what
// changed since the year before when that year has been looked at as well.
//
// A plain view: the trade screen hands it the partners it has loaded (all of them, not the 15 its table
// shows). The maths is services/economics/TradeDependence.h. Values in USD millions.

#include "services/economics/TradeDependence.h"

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;
class QLabel;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class TradeDependencePanel : public QWidget {
    Q_OBJECT
  public:
    explicit TradeDependencePanel(QWidget* parent = nullptr);

    /// All partners of one country in one year. The years handed over before stay in memory: the one
    /// before `year` is what the changes are measured against.
    void set_data(const QString& country, int year, const QVector<services::trade_flows::Partner>& partners);
    /// There is nothing to work out, and why.
    void set_unavailable(const QString& why);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    void build();
    void place_cards();
    void retranslate();
    void refresh();
    void render();
    void render_tiles();
    void render_map();
    void render_adds_up();
    void render_balance();
    void render_changes();
    void render_readings();
    QString sentence(const services::trade_flows::DependenceFact& fact, QString* basis) const;
    QString nothing() const;

    QString country_;
    int year_ = 0;
    QString why_not_;
    bool stale_ = false; ///< changed while hidden
    QVector<services::trade_flows::Partner> now_;
    QVector<services::trade_flows::Partner> before_;               ///< the year before; empty = not loaded
    QHash<QString, QVector<services::trade_flows::Partner>> seen_; ///< by "country|year"
    services::trade_flows::Concentration sells_;
    services::trade_flows::Concentration buys_;

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_;
    int columns_ = 0;
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* adds_header_ = nullptr;
    ui::TimeSeriesChart* adds_ = nullptr;
    int adds_exports_ = -1;
    int adds_imports_ = -1;
    ui::PanelHeader* balance_header_ = nullptr;
    ui::RangeRows* balance_ = nullptr;
    ui::PanelHeader* changes_header_ = nullptr;
    ui::RangeRows* changes_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::screens

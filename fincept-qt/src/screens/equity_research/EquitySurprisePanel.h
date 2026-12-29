// src/screens/equity_research/EquitySurprisePanel.h
//
// Equity Research → Earnings, under the charts: does the price follow the surprise in the earnings?
//
//   map       every report whose day is on file: the surprise against the move of the price around it
//   readings  how often the two agree, and whether that is more than chance; how large such a move is
//
// A plain widget: it is handed what the tab already holds (set_data), works on it only while it is shown,
// and fetches nothing. The figures come from services/equity/SurpriseReaction.
#pragma once

#include "services/equity/SurpriseReaction.h"

#include <QString>
#include <QWidget>

class QBoxLayout;
class QLabel;

namespace fincept::ui {
class InsightList;
class PanelHeader;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class EquitySurprisePanel : public QWidget {
    Q_OBJECT
  public:
    using Bars = services::equity::tmath::Bars;

    explicit EquitySurprisePanel(QWidget* parent = nullptr);

    /// Daily bars as traded, stamped at UTC midnight; `index` may be empty.
    void set_data(const Bars& daily, const Bars& index, const QString& index_name,
                  const QVector<services::equity::EarningsEvent>& reports);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    /// Works the reactions out when there is newer data and somebody can see them.
    void refresh();
    void fit();
    void retranslate();
    void render();
    void render_map();
    void render_readings();
    QString sentence(const services::equity::SurpriseFact& f, QString* basis) const;

    Bars daily_;
    Bars index_;
    QString index_name_;
    QVector<services::equity::EarningsEvent> reports_;
    bool stale_ = false;
    services::equity::SurpriseReaction data_;

    QBoxLayout* cards_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
    QLabel* map_note_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens

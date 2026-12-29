#pragma once
// DeploymentCheckPanel — is this deployment still behaving like its backtest? The path of its closed
// trades inside the cone the backtest leads to expect, and win rate, average trade, pace and
// slippage, each against the range luck alone allows. The maths is
// services/algo_trading/DeploymentCheck.h.
//
// A plain view: the dashboard hands it fills and the strategy's saved backtest. It shows; it never
// pauses, resumes or stops anything.

#include "services/algo_trading/DeploymentCheck.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;

namespace fincept::ui {
class FanChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

struct DeploymentCheckData {
    fincept::services::algo::check::CheckInput input;
    QString runs_on;        ///< "QQQ 1d"
    QString tested_on;      ///< the same for the backtest; empty = none saved
    qint64 tested_from = 0; ///< its period, epoch ms
    qint64 tested_to = 0;
};

class DeploymentCheckPanel : public QWidget {
    Q_OBJECT
  public:
    explicit DeploymentCheckPanel(QWidget* parent = nullptr);
    void set_data(const DeploymentCheckData& data);
    /// Another deployment was picked and its fills are being read.
    void set_loading();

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
    void render_cone();
    void render_measures();
    void render_readings();
    QString sentence(const fincept::services::algo::check::CheckFact& fact, QString* basis) const;

    DeploymentCheckData data_;
    fincept::services::algo::check::DeploymentCheck check_;
    bool loading_ = true;
    bool stale_ = false; ///< changed while hidden

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_;
    int columns_ = 0;
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* cone_header_ = nullptr;
    ui::FanChart* cone_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* measures_header_ = nullptr;
    ui::RangeRows* measures_ = nullptr;
};

} // namespace fincept::screens

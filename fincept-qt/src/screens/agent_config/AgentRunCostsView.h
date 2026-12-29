// src/screens/agent_config/AgentRunCostsView.h
#pragma once
// AgentRunCostsView — what the runs in the list cost and how often they succeed.
//
//   tiles     runs that are over, share that succeeds, dollars and credits spent (never added), what a
//             result costs, what went to runs without one, how long a run takes
//   readings  what stands out, in sentences, each with what it rests on
//   success   by engine and model: the share that succeeds and the range it can really lie in
//   costs     by engine and model: cost of the single runs and what one result costs, a list for
//             each unit in use
//
// It shows the runs it is handed (the list as filtered) and fetches nothing. The figures come from
// services/agent_tasks/RunEconomics.

#include "screens/agent_config/AgentRunListLogic.h"
#include "services/agent_tasks/RunEconomics.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QFrame;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
} // namespace fincept::ui

namespace fincept::screens {

class AgentRunCostsView : public QWidget {
    Q_OBJECT
  public:
    explicit AgentRunCostsView(QWidget* parent = nullptr);

    void set_runs(const QVector<agent_runs::RunRow>& rows);
    /// The engine and model a run counts under: versions and steps of a task do not make a new one.
    static QString group_of(const agent_runs::RunRow& row);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_tiles();
    void render_readings();
    void render_success();
    void render_costs(ui::RangeRows* list, bool credits);
    QString sentence(const agent_tasks::economics::RunCostFact& f, QString* basis) const;

    agent_tasks::economics::RunEconomics economics_;
    int unfinished_ = 0; ///< runs handed over that are not over

    ui::KpiStrip* tiles_ = nullptr;
    QBoxLayout* halves_ = nullptr; ///< (readings over success) | costs; under each other in a narrow panel
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* success_header_ = nullptr;
    ui::RangeRows* success_ = nullptr;
    QFrame* dollars_card_ = nullptr;
    ui::PanelHeader* dollars_header_ = nullptr;
    ui::RangeRows* dollars_ = nullptr;
    QFrame* credits_card_ = nullptr;
    ui::PanelHeader* credits_header_ = nullptr;
    ui::RangeRows* credits_ = nullptr;
};

} // namespace fincept::screens

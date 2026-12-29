#pragma once
// ArenaEvidencePanel — the models against simply holding the competition's coins: how far each is
// ahead and whether luck explains it, how much of its result is the market's, and what its trading
// cost. The maths is services/alpha_arena/ArenaEvidence.h.
//
// A plain view: the dashboard hands it what the store already has.

#include "services/alpha_arena/ArenaEvidence.h"

#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens::alpha_arena {

/// One competition as stored.
struct ArenaEvidenceInput {
    QVector<fincept::arena::RoundMarket> rounds; ///< ascending
    QStringList coins;
    double capital = 0; ///< of each model, USD
    fincept::arena::ArenaCosts costs;
    int cadence_seconds = 0;
    QVector<fincept::arena::ArenaTrack> tracks;
};

class ArenaEvidencePanel : public QWidget {
    Q_OBJECT
  public:
    explicit ArenaEvidencePanel(QWidget* parent = nullptr);
    void set_data(const ArenaEvidenceInput& input);

  signals:
    /// A model's row was clicked.
    void model_clicked(const QString& id);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void build();
    void retranslate();
    void render();
    void render_tiles();
    void render_lead();
    void render_luck();
    void render_fees();
    void render_readings();
    QString sentence(const fincept::arena::ArenaFact& fact, QString* basis) const;

    QStringList coins_;
    fincept::arena::HoldingCurve holding_;
    double capital_ = 0;
    int models_ = 0;                               ///< with a lead
    QVector<fincept::arena::AgainstHolding> rows_; ///< best lead first

    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* lead_header_ = nullptr;
    ui::TimeSeriesChart* lead_ = nullptr;
    ui::PanelHeader* luck_header_ = nullptr;
    ui::RangeRows* luck_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* fees_header_ = nullptr;
    ui::RangeRows* fees_ = nullptr;
};

} // namespace fincept::screens::alpha_arena

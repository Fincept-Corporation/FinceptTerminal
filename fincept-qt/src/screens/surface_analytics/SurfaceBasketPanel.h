#pragma once
// SurfaceBasketPanel — how much do these names really diversify? The one reading behind the correlation, PCA,
// beta, drawdown and VaR surfaces (READ view), which all come from the same daily closes: how many independent
// things the list amounts to, which pairs are nearly the same, who carries the risk, and how much calmer the
// mix was than its names.
//
// A plain view; the maths is services/analytics/BasketDiversity.h.

#include "services/analytics/BasketDiversity.h"

#include <QString>
#include <QStringList>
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
} // namespace fincept::ui

namespace fincept::surface {

struct SurfaceBasketInput {
    QStringList names{};
    QVector<QVector<double>> returns{}; ///< daily, as fractions, one series per name over the same days
    int benchmark = -1;                 ///< the name betas are measured on (SPY); -1 = not in the basket
    /// Share of all movement of each principal component, 0..1, of the correlation matrix of `returns`. When given,
    /// the reading quotes the first one, so that it and the bars cannot differ.
    QVector<double> components{};
};

class SurfaceBasketPanel : public QWidget {
    Q_OBJECT
  public:
    explicit SurfaceBasketPanel(QWidget* parent = nullptr);
    void set_input(const SurfaceBasketInput& in);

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
    void render_pairs();
    void render_risk();
    void render_components();
    void render_readings();
    QString sentence(const services::analytics::basket::DiversityFact& fact, QString* basis) const;
    QString nothing() const; ///< why there is no answer

    SurfaceBasketInput in_;
    services::analytics::basket::Diversity diversity_;
    bool stale_ = false; ///< changed while hidden

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_;
    int columns_ = 0;
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* map_header_ = nullptr;
    ui::ScatterChart* map_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* pairs_header_ = nullptr;
    ui::RangeRows* pairs_ = nullptr;
    ui::PanelHeader* risk_header_ = nullptr;
    ui::RangeRows* risk_ = nullptr;
    ui::PanelHeader* components_header_ = nullptr;
    ui::RangeRows* components_ = nullptr;
    QLabel* note_ = nullptr;
};

} // namespace fincept::surface

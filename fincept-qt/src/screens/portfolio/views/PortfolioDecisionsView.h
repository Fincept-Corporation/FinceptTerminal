// src/screens/portfolio/views/PortfolioDecisionsView.h
#pragma once
// PortfolioDecisionsView — DECISIONS: what the owner's own choices did for the book.
//
//   tiles      against the benchmark, Sharpe ratio, what luck alone does, winners, days held, falls, risk
//   mirror     the book beside the same money in the benchmark, the difference below it
//   readings   what stands out, in sentences, each with what it rests on
//   skill      the Sharpe ratio above the benchmark and above cash, with its margin of error and how
//              often luck alone gives one as good
//   risk       share of the risk against share of the book: above the line, more risk than money
//   trim       what moving 1 % of the book out of a holding does to the volatility
//   sales      every closed sale: days held across, result up; the corners name the habits
//   falls      the deepest falls: how long down, how long until the book was back
//
// A plain widget: it is handed what the portfolio screen already holds and fetches nothing. The figures come from
// services/portfolio/PortfolioDecisions and DecisionFacts; money is in the portfolio's base currency.

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/DecisionFacts.h"
#include "services/portfolio/PortfolioLots.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QScrollArea;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens {

class PortfolioDecisionsView : public QWidget {
    Q_OBJECT
  public:
    explicit PortfolioDecisionsView(QWidget* parent = nullptr);

    /// The whole page: the book, the metrics of its whole history (window "ALL"), benchmark levels and
    /// the risk of each holding, every lot a sale has closed. Metrics and risk of another portfolio
    /// (the new one's are still being worked out) are left out.
    void set_data(const portfolio::PortfolioSummary& summary, const QString& currency,
                  const portfolio::ComputedMetrics& metrics, const portfolio::MarketAnalytics& analytics,
                  const QVector<portfolio::RealizedLot>& realized);
    /// The two that arrive later.
    void set_metrics(const portfolio::ComputedMetrics& metrics);
    void set_analytics(const portfolio::MarketAnalytics& analytics);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    /// Four cards side by side on a wide page, two on a narrow one.
    void arrange();
    void recompute();
    void render();
    void render_tiles();
    void render_mirror();
    void render_readings();
    void render_skill();
    void render_risk();
    void render_sales();
    void render_falls();
    QString benchmark_text() const;
    QString no_mirror_reason() const;
    QString sentence(const portfolio::DecisionFact& f, QString* basis) const;

    portfolio::PortfolioSummary summary_;
    portfolio::ComputedMetrics metrics_;
    portfolio::MarketAnalytics analytics_;
    QVector<portfolio::RealizedLot> realized_;
    QString currency_;

    portfolio::DecisionInput in_; ///< everything below shows this

    ui::KpiStrip* tiles_ = nullptr;
    QScrollArea* page_ = nullptr;
    QWidget* body_ = nullptr;
    QBoxLayout* top_ = nullptr;    ///< mirror | words
    QBoxLayout* words_ = nullptr;  ///< readings over skill, or beside it
    QBoxLayout* bottom_ = nullptr; ///< (risk | trim) | (sales | falls)
    ui::PanelHeader* mirror_header_ = nullptr;
    ui::TimeSeriesChart* mirror_ = nullptr;
    int gap_pane_ = 0;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* skill_header_ = nullptr;
    ui::RangeRows* skill_ = nullptr;
    ui::PanelHeader* risk_header_ = nullptr;
    ui::ScatterChart* risk_ = nullptr;
    ui::PanelHeader* trim_header_ = nullptr;
    ui::RangeRows* trim_ = nullptr;
    ui::PanelHeader* sales_header_ = nullptr;
    ui::ScatterChart* sales_ = nullptr;
    ui::PanelHeader* falls_header_ = nullptr;
    ui::RangeRows* falls_ = nullptr;
};

} // namespace fincept::screens

// src/screens/portfolio/PortfolioDetailWrapper.h
#pragma once
#include "screens/portfolio/PortfolioTypes.h"
#include "services/markets/MarketDataTypes.h"

#include <QHash>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QWidget>

namespace fincept::screens {

/// Container for full-screen detail views with a 36px header bar (back button + title).
/// Detail view widgets are lazily constructed on first navigation (P2 principle).
class PortfolioDetailWrapper : public QWidget {
    Q_OBJECT
  public:
    explicit PortfolioDetailWrapper(QWidget* parent = nullptr);

    void show_view(portfolio::DetailView view, const portfolio::PortfolioSummary& summary, const QString& currency);
    void update_data(const portfolio::PortfolioSummary& summary, const QString& currency);
    void update_snapshots(const QVector<portfolio::PortfolioSnapshot>& snapshots);
    void update_metrics(const portfolio::ComputedMetrics& metrics);
    /// Market analytics (correlation matrix + per-holding ex-ante risk).
    void update_analytics(const portfolio::MarketAnalytics& analytics);
    /// The fundamentals the positions table shows, by symbol.
    void update_info(const QHash<QString, services::InfoData>& info);
    /// Pre-select the Optimization view's "Target Return" method at
    /// @p annual_return (a fraction, e.g. 0.08). Creates the view if needed.
    void set_optimization_target(double annual_return);
    /// Selects the RISK view's STRESS tab (creates the view if needed).
    void show_risk_stress();

  protected:
    void changeEvent(QEvent* event) override;

  signals:
    void back_requested();
    void sector_selected(QString sector);          // forwarded from AnalyticsSectorsView
    void optimize_requested(double target_return); // PlanningView → open Optimization tab
    /// An empty-book state's BUY action in a detail view → the screen's Add Asset dialog.
    void buy_requested();
    /// ECONOMICS › MACRO SHOCKS "OPEN RISK › STRESS".
    void risk_stress_requested();

  private:
    void build_ui();
    QWidget* get_or_create_view(portfolio::DetailView view);
    QString view_title(portfolio::DetailView view) const;
    void retranslateUi();

    QLabel* title_label_ = nullptr;
    QLabel* portfolio_label_ = nullptr;
    QPushButton* back_btn_ = nullptr;
    QStackedWidget* view_stack_ = nullptr;

    // Lazily created views
    QHash<int, QWidget*> views_;
    portfolio::DetailView current_view_ = portfolio::DetailView::AnalyticsSectors;

    // Data passed to views
    portfolio::PortfolioSummary current_summary_;
    portfolio::ComputedMetrics current_metrics_;
    QString current_currency_;
    QVector<portfolio::PortfolioSnapshot> current_snapshots_;
    portfolio::MarketAnalytics current_analytics_; // correlation keyed "SYM_A|SYM_B"
    QHash<QString, services::InfoData> current_info_;
};

} // namespace fincept::screens

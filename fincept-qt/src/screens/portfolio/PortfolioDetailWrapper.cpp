// src/screens/portfolio/PortfolioDetailWrapper.cpp
#include "screens/portfolio/PortfolioDetailWrapper.h"

#include "screens/portfolio/views/AnalyticsSectorsView.h"
#include "screens/portfolio/views/CustomIndexView.h"
#include "screens/portfolio/views/EconomicsView.h"
#include "screens/portfolio/views/IncomeView.h"
#include "screens/portfolio/views/PerformanceRiskView.h"
#include "screens/portfolio/views/PlanningView.h"
#include "screens/portfolio/views/PortfolioDecisionsView.h"
#include "screens/portfolio/views/PortfolioFundamentalsView.h"
#include "screens/portfolio/views/PortfolioOptimizationView.h"
#include "screens/portfolio/views/QuantStatsView.h"
#include "screens/portfolio/views/ReportsView.h"
#include "screens/portfolio/views/RiskManagementView.h"
#include "screens/portfolio/views/TaxLotsView.h"
#include "services/portfolio/PortfolioService.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QVBoxLayout>

namespace fincept::screens {

PortfolioDetailWrapper::PortfolioDetailWrapper(QWidget* parent) : QWidget(parent) {
    build_ui();
}

void PortfolioDetailWrapper::build_ui() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ── Header bar (36px) ────────────────────────────────────────────────────
    auto* header = new QWidget(this);
    header->setMinimumHeight(36);
    // Flat fill — DESIGN_SYSTEM §9 forbids gradients ("depth comes from
    // background layering only").
    header->setStyleSheet(QString("background:%1; border-bottom:1px solid %2;")
                              .arg(ui::colors::BG_RAISED(), ui::colors::AMBER()));

    auto* h_layout = new QHBoxLayout(header);
    h_layout->setContentsMargins(8, 0, 8, 0);
    h_layout->setSpacing(8);

    // Back button
    back_btn_ = new QPushButton(tr("\u2190 BACK"), header);
    back_btn_->setMinimumHeight(24);
    back_btn_->setCursor(Qt::PointingHandCursor);
    back_btn_->setStyleSheet(QString("QPushButton { background:transparent; color:%1; border:1px solid %1;"
                                     "  padding:0 10px; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:700; letter-spacing:0.5px; }"
                                     "QPushButton:hover { background:%1; color:%2; }")
                                 .arg(ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT()));
    // Esc leaves the detail view. Owned by the button, so it is inert while
    // this page is not the visible one in PortfolioScreen's stack.
    back_btn_->setShortcut(QKeySequence(Qt::Key_Escape));
    back_btn_->setToolTip(tr("Back to the portfolio workspace  (Esc)"));
    back_btn_->setAccessibleName(tr("Back to the portfolio workspace"));
    connect(back_btn_, &QPushButton::clicked, this, &PortfolioDetailWrapper::back_requested);
    h_layout->addWidget(back_btn_);

    // Vertical divider
    auto* div = new QWidget(this);
    div->setFixedSize(1, 20);
    div->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_MED()));
    h_layout->addWidget(div);

    // View title
    title_label_ = new QLabel(header);
    title_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    h_layout->addWidget(title_label_);

    h_layout->addStretch();

    // Portfolio info (right side)
    portfolio_label_ = new QLabel(header);
    portfolio_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:600;").arg(ui::colors::TEXT_SECONDARY()));
    h_layout->addWidget(portfolio_label_);

    layout->addWidget(header);

    // ── View stack ───────────────────────────────────────────────────────────
    // Created under its final parent, and every view is created inside it
    // (get_or_create_view): a view built parentless and then moved into the stack
    // was re-styled as a whole by the move (~0.2 s of the Optimization first open).
    view_stack_ = new QStackedWidget(this);
    view_stack_->setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    layout->addWidget(view_stack_, 1);
}

void PortfolioDetailWrapper::show_view(portfolio::DetailView view, const portfolio::PortfolioSummary& summary,
                                       const QString& currency) {
    current_view_ = view;
    current_summary_ = summary;
    current_currency_ = currency;

    title_label_->setText(view_title(view));
    portfolio_label_->setText(tr("%1 · base %2").arg(summary.portfolio.name, summary.portfolio.currency));

    auto* widget = get_or_create_view(view);
    view_stack_->setCurrentWidget(widget);

    update_data(summary, currency);
}

void PortfolioDetailWrapper::update_snapshots(const QVector<portfolio::PortfolioSnapshot>& snapshots) {
    current_snapshots_ = snapshots;
    // Push to any already-created PerformanceRiskView
    int key = static_cast<int>(portfolio::DetailView::PerfRisk);
    auto it = views_.find(key);
    if (it != views_.end()) {
        if (auto* v = qobject_cast<PerformanceRiskView*>(*it))
            v->set_snapshots(snapshots);
    }
    // Planning derives its real return/volatility assumptions from snapshots.
    auto pit = views_.find(static_cast<int>(portfolio::DetailView::Planning));
    if (pit != views_.end()) {
        if (auto* p = qobject_cast<PlanningView*>(*pit))
            p->set_snapshots(snapshots);
    }
}

void PortfolioDetailWrapper::update_data(const portfolio::PortfolioSummary& summary, const QString& currency) {
    current_summary_ = summary;
    current_currency_ = currency;

    auto* current = view_stack_->currentWidget();
    if (!current)
        return;

    // Update the active view with new data
    if (auto* sectors_v = qobject_cast<AnalyticsSectorsView*>(current)) {
        sectors_v->set_data(summary, currency);
        sectors_v->set_correlation(current_analytics_.correlation);
    } else if (auto* perf_v = qobject_cast<PerformanceRiskView*>(current)) {
        perf_v->set_data(summary, currency);
        perf_v->set_snapshots(current_snapshots_);
        perf_v->set_metrics(current_metrics_);
        perf_v->set_benchmark(current_analytics_.benchmark, current_analytics_.benchmark_dates,
                              current_analytics_.benchmark_closes);
    } else if (auto* risk_v = qobject_cast<RiskManagementView*>(current)) {
        risk_v->set_data(summary, currency);
        risk_v->set_metrics(current_metrics_);
        risk_v->set_analytics(current_analytics_);
    } else if (auto* opt_v = qobject_cast<PortfolioOptimizationView*>(current)) {
        opt_v->set_analytics(current_analytics_); // per-holding betas for the STRESS tab
        opt_v->set_data(summary, currency);
    } else if (auto* quant_v = qobject_cast<QuantStatsView*>(current)) {
        quant_v->set_data(summary, currency);
    } else if (auto* reports_v = qobject_cast<ReportsView*>(current)) {
        reports_v->set_data(summary, currency);
    } else if (auto* idx_v = qobject_cast<CustomIndexView*>(current)) {
        idx_v->set_data(summary, currency);
    } else if (auto* plan_v = qobject_cast<PlanningView*>(current)) {
        plan_v->set_data(summary, currency);
        plan_v->set_snapshots(current_snapshots_);
        plan_v->set_metrics(current_metrics_);
    } else if (auto* econ_v = qobject_cast<EconomicsView*>(current)) {
        econ_v->set_data(summary, currency);
    } else if (auto* lots_v = qobject_cast<TaxLotsView*>(current)) {
        lots_v->set_data(summary, currency);
    } else if (auto* inc_v = qobject_cast<IncomeView*>(current)) {
        inc_v->set_data(summary, currency);
    } else if (auto* dec_v = qobject_cast<PortfolioDecisionsView*>(current)) {
        dec_v->set_data(summary, currency, current_metrics_, current_analytics_,
                        services::PortfolioService::instance().replay_ledger(summary.portfolio.id).realized);
    } else if (auto* fund_v = qobject_cast<PortfolioFundamentalsView*>(current)) {
        fund_v->set_data(summary, current_info_);
    }
}

void PortfolioDetailWrapper::update_metrics(const portfolio::ComputedMetrics& metrics) {
    current_metrics_ = metrics;
    auto* current = view_stack_->currentWidget();
    if (!current)
        return;
    if (auto* v = qobject_cast<RiskManagementView*>(current))
        v->set_metrics(metrics);
    else if (auto* p = qobject_cast<PerformanceRiskView*>(current))
        p->set_metrics(metrics);
    else if (auto* plan = qobject_cast<PlanningView*>(current))
        plan->set_metrics(metrics);
    else if (auto* dec = qobject_cast<PortfolioDecisionsView*>(current); dec && dec->isVisible())
        dec->set_metrics(metrics); // hidden: show_view() hands it everything
}

void PortfolioDetailWrapper::update_analytics(const portfolio::MarketAnalytics& analytics) {
    current_analytics_ = analytics;
    auto* current = view_stack_->currentWidget();
    if (!current)
        return;
    if (auto* v = qobject_cast<AnalyticsSectorsView*>(current))
        v->set_correlation(analytics.correlation);
    else if (auto* r = qobject_cast<RiskManagementView*>(current))
        r->set_analytics(analytics);
    else if (auto* p = qobject_cast<PerformanceRiskView*>(current))
        p->set_benchmark(analytics.benchmark, analytics.benchmark_dates, analytics.benchmark_closes);
    else if (auto* o = qobject_cast<PortfolioOptimizationView*>(current))
        o->set_analytics(analytics);
    else if (auto* dec = qobject_cast<PortfolioDecisionsView*>(current); dec && dec->isVisible())
        dec->set_analytics(analytics);
}

void PortfolioDetailWrapper::update_info(const QHash<QString, services::InfoData>& info) {
    current_info_ = info;
    if (auto* v = qobject_cast<PortfolioFundamentalsView*>(view_stack_->currentWidget()); v && v->isVisible())
        v->set_info(info); // hidden: show_view() hands it everything
}

void PortfolioDetailWrapper::set_optimization_target(double annual_return) {
    auto* widget = get_or_create_view(portfolio::DetailView::Optimization);
    if (auto* opt = qobject_cast<PortfolioOptimizationView*>(widget))
        opt->set_target_return(annual_return);
}

void PortfolioDetailWrapper::show_risk_stress() {
    auto* widget = get_or_create_view(portfolio::DetailView::RiskMgmt);
    if (auto* risk = qobject_cast<RiskManagementView*>(widget))
        risk->show_stress_tab();
}

QWidget* PortfolioDetailWrapper::get_or_create_view(portfolio::DetailView view) {
    int key = static_cast<int>(view);
    auto it = views_.find(key);
    if (it != views_.end())
        return *it;

    // Each view is built directly inside the stack: addWidget() below then does not move
    // (and re-style) a finished widget tree.
    QWidget* const host = view_stack_;
    QWidget* widget = nullptr;
    switch (view) {
        case portfolio::DetailView::AnalyticsSectors: {
            auto* asv = new AnalyticsSectorsView(host);
            connect(asv, &AnalyticsSectorsView::sector_selected, this, &PortfolioDetailWrapper::sector_selected);
            if (!current_analytics_.correlation.isEmpty())
                asv->set_correlation(current_analytics_.correlation);
            widget = asv;
            break;
        }
        case portfolio::DetailView::PerfRisk: {
            auto* prv = new PerformanceRiskView(host);
            if (!current_snapshots_.isEmpty())
                prv->set_snapshots(current_snapshots_);
            prv->set_metrics(current_metrics_);
            prv->set_benchmark(current_analytics_.benchmark, current_analytics_.benchmark_dates,
                               current_analytics_.benchmark_closes);
            widget = prv;
            break;
        }
        case portfolio::DetailView::RiskMgmt: {
            auto* rmv = new RiskManagementView(host);
            rmv->set_metrics(current_metrics_);
            rmv->set_analytics(current_analytics_);
            connect(rmv, &RiskManagementView::add_position_requested, this, &PortfolioDetailWrapper::buy_requested);
            widget = rmv;
            break;
        }
        case portfolio::DetailView::Optimization: {
            auto* pov = new PortfolioOptimizationView(host);
            connect(pov, &PortfolioOptimizationView::add_position_requested, this,
                    &PortfolioDetailWrapper::buy_requested);
            widget = pov;
            break;
        }
        case portfolio::DetailView::QuantStats: {
            auto* qsv = new QuantStatsView(host);
            connect(qsv, &QuantStatsView::add_position_requested, this, &PortfolioDetailWrapper::buy_requested);
            widget = qsv;
            break;
        }
        case portfolio::DetailView::ReportsPme:
            widget = new ReportsView(host);
            break;
        case portfolio::DetailView::Indices:
            widget = new CustomIndexView(host);
            break;
        case portfolio::DetailView::Planning: {
            auto* pv = new PlanningView(host);
            if (!current_snapshots_.isEmpty())
                pv->set_snapshots(current_snapshots_);
            pv->set_metrics(current_metrics_);
            // "Optimize for this return" → navigate to the Optimization sub-tab.
            connect(pv, &PlanningView::optimize_for_return, this,
                    [this](double target) { emit optimize_requested(target); });
            widget = pv;
            break;
        }
        case portfolio::DetailView::Economics: {
            auto* ev = new EconomicsView(host);
            connect(ev, &EconomicsView::add_position_requested, this, &PortfolioDetailWrapper::buy_requested);
            connect(ev, &EconomicsView::open_stress_requested, this, &PortfolioDetailWrapper::risk_stress_requested);
            widget = ev;
            break;
        }
        case portfolio::DetailView::TaxLots:
            widget = new TaxLotsView(host);
            break;
        case portfolio::DetailView::Income:
            widget = new IncomeView(host);
            break;
        case portfolio::DetailView::Decisions:
            widget = new PortfolioDecisionsView(host);
            break;
        case portfolio::DetailView::Fundamentals:
            widget = new PortfolioFundamentalsView(host);
            break;
    }

    view_stack_->addWidget(widget);
    views_[key] = widget;
    return widget;
}

void PortfolioDetailWrapper::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void PortfolioDetailWrapper::retranslateUi() {
    if (back_btn_) {
        back_btn_->setText(tr("← BACK"));
        back_btn_->setToolTip(tr("Back to the portfolio workspace  (Esc)"));
        back_btn_->setAccessibleName(tr("Back to the portfolio workspace"));
    }
    if (title_label_)
        title_label_->setText(view_title(current_view_));
    // portfolio_label_ holds "NAME | CURRENCY" — pure portfolio data, no
    // translation needed.
}

QString PortfolioDetailWrapper::view_title(portfolio::DetailView view) const {
    switch (view) {
        case portfolio::DetailView::AnalyticsSectors:
            return tr("ANALYTICS & SECTORS");
        case portfolio::DetailView::PerfRisk:
            return tr("PERFORMANCE & RISK");
        case portfolio::DetailView::Optimization:
            return tr("PORTFOLIO OPTIMIZATION");
        case portfolio::DetailView::QuantStats:
            return tr("QUANTSTATS REPORT");
        case portfolio::DetailView::ReportsPme:
            return tr("REPORTS"); // no PME analysis exists; the command-bar tab already says REPORTS
        case portfolio::DetailView::Indices:
            return tr("CUSTOM INDICES");
        case portfolio::DetailView::RiskMgmt:
            return tr("RISK MANAGEMENT");
        case portfolio::DetailView::Planning:
            return tr("FINANCIAL PLANNING");
        case portfolio::DetailView::Economics:
            return tr("ECONOMICS");
        case portfolio::DetailView::TaxLots:
            return tr("TAX LOTS & REALISED GAINS");
        case portfolio::DetailView::Income:
            return tr("INCOME");
        case portfolio::DetailView::Decisions:
            return tr("DECISIONS");
        case portfolio::DetailView::Fundamentals:
            return tr("WHAT YOU OWN");
    }
    return tr("DETAIL VIEW");
}

} // namespace fincept::screens

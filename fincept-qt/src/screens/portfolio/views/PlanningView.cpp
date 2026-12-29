// src/screens/portfolio/views/PlanningView.cpp
#include "screens/portfolio/views/PlanningView.h"

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "core/market/MarketProfile.h"
#include "screens/portfolio/PortfolioFormat.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/charts/FanChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QAbstractItemView>
#include <QColor>
#include <QDate>
#include <QDateEdit>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QMessageBox>
#include <QTabBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

namespace fincept::screens {

namespace {
/// Dynamic-property guard set by load_goals() when the stored goal array could
/// not be *read*. While it is set, save_goals() refuses to write: goals_ was
/// emptied for display, and the next add/remove would persist that truncation
/// over the user's real goals. Cleared by the next successful load.
constexpr const char* kGoalsReadFailedProp = "fincept_goals_read_failed";

/// "4 years 3 months".
QString planning_time_left(int months) {
    QStringList parts;
    if (months >= 12)
        parts << PlanningView::tr("%n year(s)", "", months / 12);
    if (months % 12 > 0)
        parts << PlanningView::tr("%n month(s)", "", months % 12);
    return parts.join(QLatin1Char(' '));
}

/// Width of the calculators' input panels: 320px at the default font size,
/// growing in proportion to it so the labels and fields keep fitting.
int input_panel_width() {
    return std::max(320, 320 * ui::fonts::font_px(0) / ui::ThemeManager::kDefaultFontPx);
}

/// Restyles only when the text changes: the results re-render on a format change,
/// which must not restyle anything.
void planning_set_css(QWidget* w, const QString& css) {
    if (w && w->styleSheet() != css)
        w->setStyleSheet(css);
}

/// Wide enough for rupiah and dong (a goal of Rp 100 billion is about 6 million dollars).
constexpr double kPlanningMaxAmount = 1e15;

/// A dollar-sized sample amount; bind_money_affixes() scales it to the portfolio's currency while
/// the user has not typed one of their own.
void planning_set_sample(QDoubleSpinBox* box, double amount) {
    box->setValue(amount);
    box->setProperty("planning_sample", amount);
}

/// A whole-unit amount in the portfolio currency, for the calculators' sentences.
QString planning_money(double v, const QString& ccy) {
    return ui::formatting::money(v, ccy, ui::formatting::Compact::None, 0);
}
} // namespace

PlanningView::PlanningView(QWidget* parent) : QWidget(parent) {
    build_ui();
    bind_money_affixes(); // display currency until a portfolio is loaded
    // Panel widths and result colours follow the appearance: once a change has settled.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { refresh_theme(); });
    // Currency / number format changed: re-format the results from the inputs and
    // data already held (the simulations are seeded, so the figures stay put).
    ui::formatting::on_format_changed(this, [this]() {
        if (has_data_) {
            recalculate();
            recalculate_goals();
            recalculate_savings();
        } else {
            refresh_goals_list();
        }
    });
}

void PlanningView::bind_money_affixes() {
    namespace fmt = ui::formatting;
    for (QDoubleSpinBox* sb : {annual_expense_, monthly_contrib_, goal_target_, goal_monthly_, sav_income_}) {
        if (!sb)
            continue;
        // bind_currency_affix() adds a binding per call: drop the previous currency's
        // first, so a portfolio switch leaves exactly one (the spin box is its context).
        QObject::disconnect(&fmt::FormatSettings::instance(), &fmt::FormatSettings::changed, sb, nullptr);
        fmt::bind_currency_affix(sb, currency_);
    }
    // The sample amounts are dollar-sized: in rupiah or yen they mean something only at that
    // currency's size. A figure the user typed is left alone.
    const double scale = core::market::currency_scale(core::market::major_currency(currency_));
    for (QDoubleSpinBox* sb : {annual_expense_, monthly_contrib_, goal_target_, goal_monthly_, sav_income_}) {
        if (!sb)
            continue;
        const double sample = sb->property("planning_sample").toDouble();
        if (sample <= 0 || !qFuzzyCompare(sb->value(), sample * preset_scale_))
            continue;
        const QSignalBlocker block(sb);
        sb->setValue(sample * scale);
    }
    preset_scale_ = scale;
}

void PlanningView::refresh_theme() {
    for (auto* panel : findChildren<QWidget*>(QStringLiteral("planInputPanel")))
        panel->setFixedWidth(input_panel_width());
    // The tables' item colours and the Monte Carlo lines' rich text carry their
    // colours: recompute them (the simulation is seeded, so the figures stay put).
    if (has_data_) {
        recalculate();
        recalculate_goals();
        recalculate_savings();
    } else {
        refresh_goals_list();
    }
}

void PlanningView::build_ui() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    tabs_ = new QTabWidget;
    tabs_->setDocumentMode(true);
    // Tabs must show their full label ("RETIREMENT", not "RETIRE…"). Size each
    // tab to its text and never elide; scroll buttons appear only if the bar
    // genuinely can't fit (it can, for these three short labels).
    tabs_->tabBar()->setElideMode(Qt::ElideNone);
    tabs_->tabBar()->setExpanding(false);
    tabs_->tabBar()->setUsesScrollButtons(false);
    tabs_->setStyleSheet(QString("QTabWidget::pane { border:0; background:%1; }"
                                 "QTabBar::tab { background:%2; color:%3; padding:6px 16px; border:0;"
                                 "  border-bottom:2px solid transparent; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:700;"
                                 "  letter-spacing:0.5px; min-width:72px; }"
                                 "QTabBar::tab:selected { color:%4; border-bottom:2px solid %4; }"
                                 "QTabBar::tab:hover { color:%5; }")
                             .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::TEXT_SECONDARY(),
                                  ui::colors::AMBER(), ui::colors::TEXT_PRIMARY()));

    retirement_tab_index_ = tabs_->addTab(build_retirement_tab(), tr("RETIREMENT"));
    goals_tab_index_ = tabs_->addTab(build_goals_tab(), tr("GOALS"));
    savings_tab_index_ = tabs_->addTab(build_savings_tab(), tr("SAVINGS"));

    layout->addWidget(tabs_);
}

QWidget* PlanningView::build_retirement_tab() {
    auto* w = new QWidget(this);
    auto* layout = new QHBoxLayout(w);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(24);

    // Left: inputs
    auto* input_panel = new QWidget(this);
    input_panel->setObjectName(QStringLiteral("planInputPanel"));
    input_panel->setFixedWidth(input_panel_width());
    input_panel->setStyleSheet(
        QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* input_layout = new QVBoxLayout(input_panel);
    input_layout->setContentsMargins(16, 12, 16, 12);
    input_layout->setSpacing(8);

    input_title_ = new QLabel(tr("RETIREMENT CALCULATOR"));
    input_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    input_layout->addWidget(input_title_);

    retire_assump_note_ = new QLabel;
    retire_assump_note_->setWordWrap(true);
    retire_assump_note_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px; padding:2px 0 4px 0;").arg(ui::colors::CYAN()));
    input_layout->addWidget(retire_assump_note_);

    auto* form = new QFormLayout;
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignRight);

    auto style_spin = [](QDoubleSpinBox* sb) {
        sb->setMinimumHeight(26);
        sb->setStyleSheet(
            QString("QDoubleSpinBox { background:%1; color:%2; border:1px solid %3;"
                    "  padding:0 8px; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                    "QDoubleSpinBox:focus { border-color:%4; }")
                .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    };
    auto label_style = QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(ui::colors::TEXT_SECONDARY());

    current_age_ = new QDoubleSpinBox;
    current_age_->setRange(18, 100);
    current_age_->setValue(30);
    current_age_->setDecimals(0);
    style_spin(current_age_);
    l_current_age_ = new QLabel(tr("Current Age:"));
    l_current_age_->setStyleSheet(label_style);
    form->addRow(l_current_age_, current_age_);

    retire_age_ = new QDoubleSpinBox;
    retire_age_->setRange(30, 100);
    retire_age_->setValue(65);
    retire_age_->setDecimals(0);
    style_spin(retire_age_);
    l_retire_age_ = new QLabel(tr("Retire Age:"));
    l_retire_age_->setStyleSheet(label_style);
    form->addRow(l_retire_age_, retire_age_);

    annual_expense_ = new QDoubleSpinBox;
    annual_expense_->setRange(0, kPlanningMaxAmount);
    planning_set_sample(annual_expense_, 60000);
    annual_expense_->setDecimals(0);
    style_spin(annual_expense_);
    l_annual_expense_ = new QLabel(tr("Annual Expense:"));
    l_annual_expense_->setStyleSheet(label_style);
    form->addRow(l_annual_expense_, annual_expense_);

    monthly_contrib_ = new QDoubleSpinBox;
    monthly_contrib_->setRange(0, kPlanningMaxAmount);
    planning_set_sample(monthly_contrib_, 2000);
    monthly_contrib_->setDecimals(0);
    style_spin(monthly_contrib_);
    l_monthly_contrib_ = new QLabel(tr("Monthly Savings:"));
    l_monthly_contrib_->setStyleSheet(label_style);
    form->addRow(l_monthly_contrib_, monthly_contrib_);

    expected_return_ = new QDoubleSpinBox;
    expected_return_->setRange(0, 30);
    expected_return_->setValue(8);
    expected_return_->setSuffix(" %");
    expected_return_->setDecimals(1);
    style_spin(expected_return_);
    l_expected_return_ = new QLabel(tr("Exp. Return:"));
    l_expected_return_->setStyleSheet(label_style);
    form->addRow(l_expected_return_, expected_return_);

    inflation_ = new QDoubleSpinBox;
    inflation_->setRange(0, 20);
    inflation_->setValue(3);
    inflation_->setSuffix(" %");
    inflation_->setDecimals(1);
    style_spin(inflation_);
    l_inflation_ = new QLabel(tr("Inflation:"));
    l_inflation_->setStyleSheet(label_style);
    form->addRow(l_inflation_, inflation_);

    withdrawal_rate_ = new QDoubleSpinBox;
    withdrawal_rate_->setRange(2, 8);
    withdrawal_rate_->setValue(4);
    withdrawal_rate_->setSuffix(" %");
    withdrawal_rate_->setDecimals(1);
    withdrawal_rate_->setSingleStep(0.5);
    style_spin(withdrawal_rate_);
    l_withdrawal_rate_ = new QLabel(tr("Withdrawal Rate:"));
    l_withdrawal_rate_->setStyleSheet(label_style);
    form->addRow(l_withdrawal_rate_, withdrawal_rate_);

    input_layout->addLayout(form);

    calc_btn_ = new QPushButton(tr("CALCULATE"));
    calc_btn_->setMinimumHeight(28);
    calc_btn_->setCursor(Qt::PointingHandCursor);
    calc_btn_->setStyleSheet(
        QString("QPushButton { background:%1; color:%3; border:none; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; }"
                "QPushButton:hover { background:%2; }")
            .arg(ui::colors::AMBER(), ui::colors::WARNING(), ui::colors::TEXT_ON_ACCENT()));
    connect(calc_btn_, &QPushButton::clicked, this, &PlanningView::recalculate);
    input_layout->addWidget(calc_btn_);
    input_layout->addStretch();

    layout->addWidget(input_panel);

    // Right: results
    auto* results = new QWidget(this);
    auto* res_layout = new QVBoxLayout(results);
    res_layout->setContentsMargins(0, 0, 0, 0);
    res_layout->setSpacing(12);

    res_title_ = new QLabel(tr("PROJECTION RESULTS"));
    res_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    res_layout->addWidget(res_title_);

    auto* grid = new QGridLayout;
    grid->setSpacing(8);

    auto add_card = [&](int r, int c, const QString& label, QLabel*& val_label, QLabel*& title_label,
                        const char* color) {
        auto* card = new QWidget(this);
        card->setStyleSheet(
            QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(12, 8, 12, 8);
        cl->setSpacing(2);

        title_label = new QLabel(label);
        title_label->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-6) + "px; font-weight:700; letter-spacing:0.5px;")
                                       .arg(ui::colors::TEXT_TERTIARY()));
        cl->addWidget(title_label);

        val_label = new QLabel("--");
        val_label->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:700;").arg(color));
        cl->addWidget(val_label);

        grid->addWidget(card, r, c);
    };

    add_card(0, 0, tr("YEARS TO RETIREMENT"), years_label_, years_card_label_, ui::colors::CYAN);
    add_card(0, 1, tr("TARGET NEST EGG"), target_label_, target_card_label_, ui::colors::WARNING);
    add_card(1, 0, tr("PROJECTED VALUE"), projected_label_, projected_card_label_, ui::colors::POSITIVE);
    add_card(1, 1, tr("SURPLUS / GAP"), gap_label_, gap_card_label_, ui::colors::TEXT_PRIMARY);

    res_layout->addLayout(grid);

    // Monte Carlo outcome (probability + percentile band).
    retire_mc_label_ = new QLabel;
    retire_mc_label_->setWordWrap(true);
    retire_mc_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; padding:8px 12px 0 12px; background:transparent;")
            .arg(ui::colors::TEXT_PRIMARY()));
    res_layout->addWidget(retire_mc_label_);

    // The simulated paths as a percentile fan, year by year (was one sentence).
    retire_fan_ = new ui::FanChart(this);
    retire_fan_->setMinimumHeight(std::max(180, ui::fonts::font_px(0) * 13));
    retire_fan_->set_x_formatter([](double x) { return PlanningView::tr("Year %1").arg(ui::formatting::number(x, 0)); });
    retire_fan_->set_state(ui::PaintedChart::Empty, tr("Set the inputs to simulate the plan."));
    res_layout->addWidget(retire_fan_, 1);

    // Drawdown/VaR stress line (real metrics).
    retire_stress_label_ = new QLabel;
    retire_stress_label_->setWordWrap(true);
    retire_stress_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; padding:2px 12px 0 12px; background:transparent;")
            .arg(ui::colors::NEGATIVE()));
    res_layout->addWidget(retire_stress_label_);

    status_label_ = new QLabel;
    status_label_->setWordWrap(true);
    status_label_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:12px;").arg(ui::colors::TEXT_SECONDARY()));
    res_layout->addWidget(status_label_);

    // Cross-link: optimize the portfolio for the return this plan needs.
    retire_optimize_btn_ = new QPushButton(tr("⚙  OPTIMIZE PORTFOLIO FOR THIS GOAL"));
    retire_optimize_btn_->setCursor(Qt::PointingHandCursor);
    retire_optimize_btn_->setMinimumHeight(28);
    retire_optimize_btn_->setStyleSheet(
        QString("QPushButton { background:transparent; color:%1; border:1px solid %1; font-size:" + fincept::ui::fonts::px(-4) + "px;"
                "  font-weight:700; letter-spacing:1px; } QPushButton:hover { background:%2; color:%3; }")
            .arg(ui::colors::CYAN(), ui::colors::CYAN(), ui::colors::TEXT_ON_ACCENT()));
    connect(retire_optimize_btn_, &QPushButton::clicked, this, [this]() {
        // Annualised return the plan needs to exactly hit the target; hand it to
        // the Optimization tab so the user can build a portfolio that targets it.
        const double years = retire_age_->value() - current_age_->value();
        const double target = (withdrawal_rate_->value() > 1e-6)
                                  ? (annual_expense_->value() / (withdrawal_rate_->value() / 100.0))
                                  : annual_expense_->value() * 25.0;
        const double pv = summary_.total_market_value;
        const double contrib = monthly_contrib_->value() * 12.0;
        // Solve required real return r s.t. FV(pv, contrib, years, r) = target (bisection).
        double lo = -0.10, hi = 0.40, req = 0.08;
        for (int it = 0; it < 60; ++it) {
            req = 0.5 * (lo + hi);
            double bal = pv;
            for (int y = 0; y < static_cast<int>(years); ++y)
                bal = bal * (1.0 + req) + contrib;
            (bal < target ? lo : hi) = req;
        }
        emit optimize_for_return(std::max(0.0, req));
    });
    res_layout->addWidget(retire_optimize_btn_);

    res_layout->addStretch();
    layout->addWidget(results, 1);

    return w;
}

QWidget* PlanningView::build_goals_tab() {
    auto* w = new QWidget(this);
    auto* layout = new QHBoxLayout(w);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(24);

    auto style_spin = [](QAbstractSpinBox* sb) {
        sb->setMinimumHeight(26);
        sb->setStyleSheet(
            QString("QAbstractSpinBox { background:%1; color:%2; border:1px solid %3;"
                    "  padding:0 8px; font-size:" +
                    fincept::ui::fonts::px(-3) +
                    "px; }"
                    "QAbstractSpinBox:focus { border-color:%4; }")
                .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    };
    const QString label_style = QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(ui::colors::TEXT_SECONDARY());

    // ── Left: inputs ──────────────────────────────────────────────────────────
    auto* input_panel = new QWidget(this);
    input_panel->setObjectName(QStringLiteral("planInputPanel"));
    input_panel->setFixedWidth(input_panel_width());
    input_panel->setStyleSheet(
        QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* input_layout = new QVBoxLayout(input_panel);
    input_layout->setContentsMargins(16, 12, 16, 12);
    input_layout->setSpacing(8);

    goals_title_ = new QLabel(tr("GOAL-BASED PLANNING"));
    goals_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    input_layout->addWidget(goals_title_);

    auto* form = new QFormLayout;
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignRight);

    goal_name_ = new QLineEdit(tr("House Down Payment"));
    goal_name_->setMinimumHeight(26);
    goal_name_->setStyleSheet(
        QString("QLineEdit { background:%1; color:%2; border:1px solid %3; padding:0 8px; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                "QLineEdit:focus { border-color:%4; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    l_goal_name_ = new QLabel(tr("Goal:"));
    l_goal_name_->setStyleSheet(label_style);
    form->addRow(l_goal_name_, goal_name_);

    goal_target_ = new QDoubleSpinBox;
    goal_target_->setRange(0, kPlanningMaxAmount);
    planning_set_sample(goal_target_, 100000);
    goal_target_->setDecimals(0);
    style_spin(goal_target_);
    l_goal_target_ = new QLabel(tr("Target Amount:"));
    l_goal_target_->setStyleSheet(label_style);
    form->addRow(l_goal_target_, goal_target_);

    goal_due_ = new QDateEdit;
    goal_due_->setCalendarPopup(true);
    goal_due_->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    const QDate today = QDate::currentDate();
    goal_due_->setDateRange(QDate(2000, 1, 1), today.addYears(100)); // a saved goal may be over
    goal_due_->setDate(today.addYears(5));
    style_spin(goal_due_);
    l_goal_due_ = new QLabel(tr("Target Date:"));
    l_goal_due_->setStyleSheet(label_style);
    form->addRow(l_goal_due_, goal_due_);

    goal_return_ = new QDoubleSpinBox;
    goal_return_->setRange(0, 30);
    goal_return_->setValue(6);
    goal_return_->setSuffix(" %");
    goal_return_->setDecimals(1);
    style_spin(goal_return_);
    l_goal_return_ = new QLabel(tr("Exp. Return:"));
    l_goal_return_->setStyleSheet(label_style);
    form->addRow(l_goal_return_, goal_return_);

    goal_monthly_ = new QDoubleSpinBox;
    goal_monthly_->setRange(0, kPlanningMaxAmount);
    planning_set_sample(goal_monthly_, 1000);
    goal_monthly_->setDecimals(0);
    style_spin(goal_monthly_);
    l_goal_monthly_ = new QLabel(tr("Monthly Saving:"));
    l_goal_monthly_->setStyleSheet(label_style);
    form->addRow(l_goal_monthly_, goal_monthly_);

    goal_alloc_pct_ = new QDoubleSpinBox;
    goal_alloc_pct_->setRange(0, 100);
    goal_alloc_pct_->setValue(0);
    goal_alloc_pct_->setSuffix(" %");
    goal_alloc_pct_->setDecimals(0);
    style_spin(goal_alloc_pct_);
    l_goal_alloc_ = new QLabel(tr("% Portfolio Allocated:"));
    l_goal_alloc_->setStyleSheet(label_style);
    form->addRow(l_goal_alloc_, goal_alloc_pct_);

    input_layout->addLayout(form);

    goals_calc_btn_ = new QPushButton(tr("ADD / UPDATE GOAL"));
    goals_calc_btn_->setMinimumHeight(28);
    goals_calc_btn_->setCursor(Qt::PointingHandCursor);
    goals_calc_btn_->setStyleSheet(
        QString("QPushButton { background:%1; color:%3; border:none; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; }"
                "QPushButton:hover { background:%2; }")
            .arg(ui::colors::AMBER(), ui::colors::WARNING(), ui::colors::TEXT_ON_ACCENT()));
    connect(goals_calc_btn_, &QPushButton::clicked, this, [this]() {
        recalculate_goals();  // refresh the projection cards for the typed goal
        add_or_update_goal(); // and persist it into the saved list
    });
    input_layout->addWidget(goals_calc_btn_);
    input_layout->addStretch();

    layout->addWidget(input_panel);

    // ── Right: results ──────────────────────────────────────────────────────────
    auto* results = new QWidget(this);
    auto* res_layout = new QVBoxLayout(results);
    res_layout->setContentsMargins(0, 0, 0, 0);
    res_layout->setSpacing(12);

    goals_res_title_ = new QLabel(tr("GOAL PROJECTION"));
    goals_res_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    res_layout->addWidget(goals_res_title_);

    auto* grid = new QGridLayout;
    grid->setSpacing(8);
    auto add_card = [&](int r, int c, const QString& label, QLabel*& val_label, QLabel*& title_label,
                        const char* color) {
        auto* card = new QWidget(this);
        card->setStyleSheet(
            QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(12, 8, 12, 8);
        cl->setSpacing(2);
        title_label = new QLabel(label);
        title_label->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-6) + "px; font-weight:700; letter-spacing:0.5px;")
                                       .arg(ui::colors::TEXT_TERTIARY()));
        cl->addWidget(title_label);
        val_label = new QLabel("--");
        val_label->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:700;").arg(color));
        cl->addWidget(val_label);
        grid->addWidget(card, r, c);
    };
    add_card(0, 0, tr("TARGET AMOUNT"), goal_target_value_label_, goal_target_card_label_, ui::colors::WARNING);
    add_card(0, 1, tr("PROJECTED VALUE"), goal_projected_label_, goal_projected_card_label_, ui::colors::POSITIVE);
    add_card(1, 0, tr("REQUIRED MONTHLY"), goal_required_label_, goal_required_card_label_, ui::colors::CYAN);
    add_card(1, 1, tr("PROGRESS"), goal_progress_label_, goal_progress_card_label_, ui::colors::TEXT_PRIMARY);
    res_layout->addLayout(grid);

    goal_mc_label_ = new QLabel;
    goal_mc_label_->setWordWrap(true);
    goal_mc_label_->setTextFormat(Qt::RichText);
    goal_mc_label_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; padding:0 12px;").arg(ui::colors::TEXT_PRIMARY()));
    res_layout->addWidget(goal_mc_label_);

    goal_status_label_ = new QLabel;
    goal_status_label_->setWordWrap(true);
    goal_status_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:12px;").arg(ui::colors::TEXT_SECONDARY()));
    res_layout->addWidget(goal_status_label_);

    // ── Saved goals list (per-portfolio, with funding %) ─────────────────────
    auto* saved_title = new QLabel(tr("SAVED GOALS"));
    saved_title->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; letter-spacing:1px; padding:0 0 0 12px;")
            .arg(ui::colors::TEXT_TERTIARY()));
    res_layout->addWidget(saved_title);

    goals_list_ = new QTableWidget;
    goals_list_->setColumnCount(6);
    goals_list_->setHorizontalHeaderLabels(
        {tr("GOAL"), tr("TARGET"), tr("DATE"), tr("RETURN"), tr("FUNDED NOW"), tr("ON TRACK")});
    goals_list_->setAccessibleName(tr("Saved goals"));
    goals_list_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    goals_list_->verticalHeader()->setVisible(false);
    goals_list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    goals_list_->setSelectionBehavior(QAbstractItemView::SelectRows);
    goals_list_->setSelectionMode(QAbstractItemView::SingleSelection);
    goals_list_->setStyleSheet(
        QString("QTableWidget { background:%1; color:%2; border:1px solid %3; gridline-color:%3; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                "QHeaderView::section { background:%4; color:%5; border:0; padding:5px; font-size:" + fincept::ui::fonts::px(-5) + "px;"
                "  font-weight:700; letter-spacing:0.5px; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::BG_SURFACE(),
                 ui::colors::TEXT_SECONDARY()));
    // Clicking a saved goal loads it back into the editor.
    connect(goals_list_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (row < 0 || row >= goals_.size())
            return;
        const portfolio::SavingsGoal g = goals_[row];
        if (goal_name_)
            goal_name_->setText(g.name);
        if (goal_target_)
            goal_target_->setValue(g.target);
        if (goal_due_)
            goal_due_->setDate(g.due);
        if (goal_return_ && g.annual_return)
            goal_return_->setValue(*g.annual_return);
        if (goal_monthly_)
            goal_monthly_->setValue(g.monthly);
        if (goal_alloc_pct_)
            goal_alloc_pct_->setValue(g.alloc_pct);
        recalculate_goals();
    });
    res_layout->addWidget(goals_list_, 1);

    goal_remove_btn_ = new QPushButton(tr("REMOVE SELECTED GOAL"));
    goal_remove_btn_->setProperty("fincept_agent_risk", "delete");
    goal_remove_btn_->setMinimumHeight(24);
    goal_remove_btn_->setCursor(Qt::PointingHandCursor);
    goal_remove_btn_->setStyleSheet(
        QString("QPushButton { background:transparent; color:%1; border:1px solid %2; font-size:" + fincept::ui::fonts::px(-5) + "px;"
                "  font-weight:700; } QPushButton:hover { color:%3; border-color:%3; }")
            .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM(), ui::colors::NEGATIVE()));
    connect(goal_remove_btn_, &QPushButton::clicked, this, &PlanningView::remove_selected_goal);
    res_layout->addWidget(goal_remove_btn_);

    layout->addWidget(results, 1);
    return w;
}

QWidget* PlanningView::build_savings_tab() {
    auto* w = new QWidget(this);
    auto* layout = new QHBoxLayout(w);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(24);

    auto style_spin = [](QDoubleSpinBox* sb) {
        sb->setMinimumHeight(26);
        sb->setStyleSheet(
            QString("QDoubleSpinBox { background:%1; color:%2; border:1px solid %3;"
                    "  padding:0 8px; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                    "QDoubleSpinBox:focus { border-color:%4; }")
                .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    };
    const QString label_style = QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(ui::colors::TEXT_SECONDARY());

    // ── Left: inputs ──────────────────────────────────────────────────────────
    auto* input_panel = new QWidget(this);
    input_panel->setObjectName(QStringLiteral("planInputPanel"));
    input_panel->setFixedWidth(input_panel_width());
    input_panel->setStyleSheet(
        QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* input_layout = new QVBoxLayout(input_panel);
    input_layout->setContentsMargins(16, 12, 16, 12);
    input_layout->setSpacing(8);

    savings_title_ = new QLabel(tr("SAVINGS RATE ANALYSIS"));
    savings_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    input_layout->addWidget(savings_title_);

    savings_desc_ = new QLabel(tr("Projects wealth accumulation across a range of savings rates, "
                                  "starting from your current portfolio value."));
    savings_desc_->setWordWrap(true);
    savings_desc_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(ui::colors::TEXT_TERTIARY()));
    input_layout->addWidget(savings_desc_);

    sav_assump_note_ = new QLabel;
    sav_assump_note_->setWordWrap(true);
    sav_assump_note_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px; padding:2px 0;").arg(ui::colors::CYAN()));
    input_layout->addWidget(sav_assump_note_);

    auto* form = new QFormLayout;
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignRight);

    sav_income_ = new QDoubleSpinBox;
    sav_income_->setRange(0, kPlanningMaxAmount);
    planning_set_sample(sav_income_, 120000);
    sav_income_->setDecimals(0);
    style_spin(sav_income_);
    l_sav_income_ = new QLabel(tr("Annual Income:"));
    l_sav_income_->setStyleSheet(label_style);
    form->addRow(l_sav_income_, sav_income_);

    sav_rate_ = new QDoubleSpinBox;
    sav_rate_->setRange(0, 90);
    sav_rate_->setValue(20);
    sav_rate_->setSuffix(" %");
    sav_rate_->setDecimals(0);
    style_spin(sav_rate_);
    l_sav_rate_ = new QLabel(tr("Savings Rate:"));
    l_sav_rate_->setStyleSheet(label_style);
    form->addRow(l_sav_rate_, sav_rate_);

    sav_return_ = new QDoubleSpinBox;
    sav_return_->setRange(0, 30);
    sav_return_->setValue(7);
    sav_return_->setSuffix(" %");
    sav_return_->setDecimals(1);
    style_spin(sav_return_);
    l_sav_return_ = new QLabel(tr("Exp. Return:"));
    l_sav_return_->setStyleSheet(label_style);
    form->addRow(l_sav_return_, sav_return_);

    sav_years_ = new QDoubleSpinBox;
    sav_years_->setRange(1, 60);
    sav_years_->setValue(20);
    sav_years_->setDecimals(0);
    style_spin(sav_years_);
    l_sav_years_ = new QLabel(tr("Years:"));
    l_sav_years_->setStyleSheet(label_style);
    form->addRow(l_sav_years_, sav_years_);

    input_layout->addLayout(form);

    savings_calc_btn_ = new QPushButton(tr("CALCULATE"));
    savings_calc_btn_->setMinimumHeight(28);
    savings_calc_btn_->setCursor(Qt::PointingHandCursor);
    savings_calc_btn_->setStyleSheet(
        QString("QPushButton { background:%1; color:%3; border:none; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; }"
                "QPushButton:hover { background:%2; }")
            .arg(ui::colors::AMBER(), ui::colors::WARNING(), ui::colors::TEXT_ON_ACCENT()));
    connect(savings_calc_btn_, &QPushButton::clicked, this, &PlanningView::recalculate_savings);
    input_layout->addWidget(savings_calc_btn_);
    input_layout->addStretch();

    layout->addWidget(input_panel);

    // ── Right: comparison table ─────────────────────────────────────────────────
    auto* results = new QWidget(this);
    auto* res_layout = new QVBoxLayout(results);
    res_layout->setContentsMargins(0, 0, 0, 0);
    res_layout->setSpacing(12);

    savings_res_title_ = new QLabel(tr("WEALTH BY SAVINGS RATE"));
    savings_res_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; font-weight:700; letter-spacing:1px;").arg(ui::colors::AMBER()));
    res_layout->addWidget(savings_res_title_);

    savings_table_ = new QTableWidget;
    savings_table_->setColumnCount(4);
    savings_table_->setHorizontalHeaderLabels(
        {tr("SAVINGS RATE"), tr("ANNUAL SAVED"), tr("PROJECTED WEALTH"), tr("VS CURRENT RATE")});
    savings_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    savings_table_->verticalHeader()->setVisible(false);
    savings_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    savings_table_->setSelectionMode(QAbstractItemView::NoSelection);
    savings_table_->setStyleSheet(
        QString("QTableWidget { background:%1; color:%2; border:1px solid %3; gridline-color:%3; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                "QHeaderView::section { background:%4; color:%5; border:0; padding:6px; font-size:" + fincept::ui::fonts::px(-5) + "px;"
                "  font-weight:700; letter-spacing:0.5px; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::BG_SURFACE(),
                 ui::colors::TEXT_SECONDARY()));
    res_layout->addWidget(savings_table_, 1);

    savings_status_label_ = new QLabel;
    savings_status_label_->setWordWrap(true);
    savings_status_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:8px;").arg(ui::colors::TEXT_SECONDARY()));
    res_layout->addWidget(savings_status_label_);

    layout->addWidget(results, 1);
    return w;
}

portfolio::SavingsGoal PlanningView::typed_goal() const {
    portfolio::SavingsGoal g;
    g.name = goal_name_->text().trimmed();
    g.target = goal_target_->value();
    g.due = goal_due_->date();
    g.monthly = goal_monthly_->value();
    g.alloc_pct = goal_alloc_pct_->value();
    g.annual_return = goal_return_->value();
    return g;
}

double PlanningView::goal_return(const portfolio::SavingsGoal& g) const {
    return g.annual_return.value_or(goal_return_ ? goal_return_->value() : 0.0);
}

void PlanningView::recalculate_goals() {
    if (!goal_target_)
        return;
    const portfolio::SavingsGoal goal = typed_goal();
    const double target = goal.target, monthly = goal.monthly;
    const auto plan =
        portfolio::project_goal(goal, summary_.total_market_value, *goal.annual_return, QDate::currentDate());
    const double projected = plan.projected, progress = plan.projected_pct;

    goal_target_value_label_->setText(ui::formatting::money(target, currency_, ui::formatting::Compact::None, 0));
    goal_projected_label_->setText(ui::formatting::money(projected, currency_, ui::formatting::Compact::None, 0));
    goal_required_label_->setText(plan.required_monthly ? ui::formatting::money(*plan.required_monthly, currency_,
                                                                                ui::formatting::Compact::None, 0)
                                                        : QStringLiteral("—"));
    goal_progress_label_->setText(QString("%1%").arg(ui::formatting::number(std::min(progress, 999.0), 0)));

    const bool on_track = projected >= target;
    const char* col = on_track ? ui::colors::POSITIVE : ui::colors::WARNING;
    planning_set_css(goal_progress_label_,
                     QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:700;").arg(col));

    const QString name = goal.name.isEmpty() ? tr("this goal") : goal.name;
    if (plan.months == 0) {
        // Nothing can be saved any more: what is earmarked is what there is.
        goal_status_label_->setText(
            tr("The date of %1 leaves no month to save in. %2 are set aside, %3% of the %4 target. "
               "Pick a later date to plan on.")
                .arg(name, planning_money(plan.start, currency_), ui::formatting::number(plan.funded_pct, 0),
                     planning_money(target, currency_)));
        planning_set_css(goal_status_label_,
                         QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:12px;")
                             .arg(on_track ? ui::colors::POSITIVE() : ui::colors::WARNING()));
    } else if (on_track) {
        goal_status_label_->setText(tr("✓ On track for %1. Saving %2/month reaches %3 in %4 — "
                                       "%5% of the %6 target.")
                                        .arg(name)
                                        .arg(planning_money(monthly, currency_))
                                        .arg(planning_money(projected, currency_))
                                        .arg(planning_time_left(plan.months))
                                        .arg(ui::formatting::number(progress, 0))
                                        .arg(planning_money(target, currency_)));
        planning_set_css(goal_status_label_, QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) +
                                                     "px; padding:12px;")
                                                 .arg(ui::colors::POSITIVE()));
    } else {
        goal_status_label_->setText(tr("⚠ Short of %1. At %2/month you reach %3 (%4%). "
                                       "Save %5/month to hit the %6 target in %7.")
                                        .arg(name)
                                        .arg(planning_money(monthly, currency_))
                                        .arg(planning_money(projected, currency_))
                                        .arg(ui::formatting::number(progress, 0))
                                        .arg(planning_money(plan.required_monthly.value_or(0), currency_))
                                        .arg(planning_money(target, currency_))
                                        .arg(planning_time_left(plan.months)));
        planning_set_css(goal_status_label_, QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) +
                                                     "px; padding:12px;")
                                                 .arg(ui::colors::WARNING()));
    }

    // Monte Carlo probability of hitting this goal, calibrated to portfolio vol.
    if (goal_mc_label_) {
        const double vol = have_history_ ? hist_vol_ : 0.15;
        const McResult mc = monte_carlo(plan.start, monthly, plan.months, *goal.annual_return / 100.0, vol, target);
        if (!mc.valid) {
            goal_mc_label_->clear();
        } else {
            const char* pc = mc.success_prob >= 0.75  ? ui::colors::POSITIVE
                             : mc.success_prob >= 0.5 ? ui::colors::WARNING
                                                      : ui::colors::NEGATIVE;
            // NOTE: QString::arg() has no "%%" escape (that is printf/asprintf).
            // "%2%%" rendered a literal double percent sign — use "%2%".
            goal_mc_label_->setText(tr("Monte Carlo: <b><span style='color:%1'>%2% chance</span></b> of reaching "
                                       "%3 — likely %4 – %5.")
                                        .arg(pc)
                                        .arg(ui::formatting::number(mc.success_prob * 100, 0))
                                        .arg(planning_money(target, currency_).toHtmlEscaped())
                                        .arg(planning_money(mc.p5, currency_).toHtmlEscaped())
                                        .arg(planning_money(mc.p95, currency_).toHtmlEscaped()));
        }
    }

    refresh_goals_list(); // goals without a return of their own use the one typed here
}

void PlanningView::recalculate_savings() {
    if (!savings_table_)
        return;
    const double income = sav_income_->value();
    const double base_rate = sav_rate_->value();
    const double ret = sav_return_->value() / 100.0;
    const int years = static_cast<int>(sav_years_->value());
    const double start_capital = summary_.total_market_value;

    // Compare the user's rate against a band of nearby rates.
    QVector<double> rates;
    for (double delta : {-10.0, -5.0, 0.0, 5.0, 10.0}) {
        const double r = base_rate + delta;
        if (r >= 0.0 && r <= 100.0)
            rates.append(r);
    }
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());

    auto project = [&](double rate_pct) {
        const double annual_saved = income * rate_pct / 100.0;
        const double growth = std::pow(1.0 + ret, years);
        const double fv_start = start_capital * growth;
        const double fv_saved = annual_saved * portfolio::annuity_factor(ret, years);
        return std::make_pair(annual_saved, fv_start + fv_saved);
    };

    const double base_wealth = project(base_rate).second;

    savings_table_->setRowCount(rates.size());
    for (int i = 0; i < rates.size(); ++i) {
        const double rate = rates[i];
        const auto [annual_saved, wealth] = project(rate);
        const bool is_base = std::abs(rate - base_rate) < 0.01;
        const double diff = wealth - base_wealth;

        auto make_item = [&](const QString& text, const char* color = nullptr) {
            auto* it = new QTableWidgetItem(text);
            it->setTextAlignment(Qt::AlignCenter);
            if (color)
                it->setForeground(QColor(QString(color)));
            if (is_base)
                it->setBackground(QColor(ui::colors::BG_SURFACE()));
            return it;
        };

        savings_table_->setItem(
            i, 0,
            make_item(QString("%1%%2").arg(ui::formatting::number(rate, 0), is_base ? tr("  (current)") : QString())));
        savings_table_->setItem(i, 1,
                                make_item(ui::formatting::money(annual_saved, currency_, ui::formatting::Compact::None, 0)));
        savings_table_->setItem(i, 2, make_item(ui::formatting::money(wealth, currency_, ui::formatting::Compact::None, 0)));
        const char* dcol = diff > 0   ? ui::colors::POSITIVE
                           : diff < 0 ? ui::colors::NEGATIVE
                                      : ui::colors::TEXT_TERTIARY();
        savings_table_->setItem(
            i, 3,
            make_item(is_base ? ui::formatting::placeholder()
                              : ui::formatting::signed_money(diff, currency_, ui::formatting::Compact::None, 0),
                      dcol));
    }

    const auto [base_annual, base_proj] = project(base_rate);
    savings_status_label_->setText(tr("At a %1% savings rate you set aside %2/year and project %3 "
                                      "after %4 years (%5% annual return, starting from %6).")
                                       .arg(ui::formatting::number(base_rate, 0))
                                       .arg(planning_money(base_annual, currency_))
                                       .arg(planning_money(base_proj, currency_))
                                       .arg(years)
                                       .arg(ui::formatting::number(sav_return_->value(), 1))
                                       .arg(planning_money(start_capital, currency_)));
}

void PlanningView::set_data(const portfolio::PortfolioSummary& summary, const QString& currency) {
    summary_ = summary;
    const bool ccy_changed = currency != currency_;
    currency_ = currency;
    has_data_ = true;

    // The money inputs carry the portfolio's own currency unit, placed like the
    // results beside them ("$ 60,000", "60.000 €").
    if (ccy_changed)
        bind_money_affixes();

    load_goals();
    recalculate();
    recalculate_goals();
    recalculate_savings();
}

void PlanningView::set_snapshots(const QVector<portfolio::PortfolioSnapshot>& snapshots) {
    snapshots_ = snapshots;
    recompute_assumptions();
    if (has_data_) {
        recalculate();
        recalculate_goals();
        recalculate_savings();
    }
}

void PlanningView::set_metrics(const portfolio::ComputedMetrics& metrics) {
    metrics_ = metrics;
    recompute_assumptions();
    if (has_data_) {
        recalculate();
        recalculate_goals();
    }
}

void PlanningView::recompute_assumptions() {
    have_history_ = false;
    hist_cagr_ = 0.0;
    hist_vol_ = 0.0;

    // Calibrate from the service's flow-adjusted (time-weighted) figures. The
    // old code compounded raw day-over-day NAV changes, so every BUY counted
    // as a gain — a portfolio that doubled its money via deposits "returned"
    // 35% (the clamp) — and annualised the arithmetic daily mean with ^252.
    const int periods = metrics_.perf_observations;
    if (metrics_.annualized_return.has_value() && metrics_.volatility.has_value() && periods >= 60) {
        hist_cagr_ = *metrics_.annualized_return / 100.0;
        hist_vol_ = *metrics_.volatility / 100.0;
        // Clamp to sane planning bounds (a short sample can be extreme).
        hist_cagr_ = std::max(-0.5, std::min(0.35, hist_cagr_));
        hist_vol_ = std::max(0.01, std::min(1.0, hist_vol_));
        have_history_ = true;
    }

    const QString note = have_history_
                             ? tr("◉ Calibrated to your portfolio: %1% annualised time-weighted return, %2% "
                                  "volatility (from %3 periods of history). Edit any field to override.")
                                   .arg(ui::formatting::number(hist_cagr_ * 100, 1))
                                   .arg(ui::formatting::number(hist_vol_ * 100, 1))
                                   .arg(periods)
                             : tr("○ Not enough portfolio history yet to calibrate — using your typed assumptions. "
                                  "Estimates improve as daily snapshots accumulate.");
    if (retire_assump_note_)
        retire_assump_note_->setText(note);
    if (sav_assump_note_)
        sav_assump_note_->setText(note);

    // Seed the return inputs from the real CAGR (user can still override) - ONCE
    // per portfolio. This runs on every snapshot reload, i.e. every refresh, and
    // re-seeding each time overwrote whatever the user had typed into the very
    // fields the note above tells them to edit.
    const QString snap_pid = summary_.portfolio.id;
    if (have_history_ && !snap_pid.isEmpty() && snap_pid != assumptions_seeded_for_) {
        assumptions_seeded_for_ = snap_pid;
        const double pct = hist_cagr_ * 100.0;
        if (expected_return_)
            expected_return_->setValue(pct);
        if (goal_return_)
            goal_return_->setValue(pct);
        if (sav_return_)
            sav_return_->setValue(pct);
    }
}

PlanningView::McResult PlanningView::monte_carlo(double start, double monthly, int months, double mean_annual,
                                                 double vol_annual, double target) const {
    McResult r;
    if (months <= 0)
        return r;
    const int years = (months + 11) / 12; // the last one may be a part of a year
    constexpr int kSims = 2000;
    std::mt19937 gen(12345u); // fixed seed → stable, reproducible projections
    // Lognormal annual growth with MEDIAN 1+g, where g is the (compound) return the
    // deterministic projection uses — so the MC median lands on that projection instead
    // of ~σ²/2 a year below it. Normal returns fed the compound rate in as the
    // arithmetic mean, and could draw losses beyond -100%.
    const double g = std::max(mean_annual, -0.95);
    const double s = std::max(vol_annual, 1e-6);
    const double log_var = std::log(1.0 + (s * s) / ((1.0 + g) * (1.0 + g)));
    std::normal_distribution<double> nd(0.0, 1.0);
    // Length of a step in years, and what its monthly savings are worth at its end.
    struct Step {
        double drift, spread, paid_in;
    };
    QVector<Step> steps;
    for (int left = months; left > 0; left -= 12) {
        const int n = std::min(left, 12);
        steps.append({std::log(1.0 + g) * n / 12.0, std::sqrt(log_var * n / 12.0),
                      monthly * portfolio::annuity_factor(portfolio::monthly_rate_for(g), n)});
    }
    QVector<double> ends;
    ends.reserve(kSims);
    // Balance of every path at the end of every year, for the percentile fan.
    QVector<QVector<double>> by_year(years + 1, QVector<double>(kSims, start));
    int success = 0;
    for (int sim = 0; sim < kSims; ++sim) {
        double bal = start;
        for (int y = 0; y < years; ++y) {
            bal = bal * std::exp(steps[y].drift + steps[y].spread * nd(gen)) + steps[y].paid_in;
            if (bal < 0.0)
                bal = 0.0;
            by_year[y + 1][sim] = bal;
        }
        ends.append(bal);
        if (bal >= target)
            ++success;
    }
    std::sort(ends.begin(), ends.end());
    auto pct = [&](double p) { return ends[std::clamp(static_cast<int>(p * kSims), 0, kSims - 1)]; };
    r.p5 = pct(0.05);
    r.p50 = pct(0.50);
    r.p95 = pct(0.95);
    for (auto& col : by_year) {
        std::sort(col.begin(), col.end());
        auto q = [&col](double p) { return col[std::clamp(static_cast<int>(p * col.size()), 0, int(col.size()) - 1)]; };
        r.y_p5.append(q(0.05));
        r.y_p25.append(q(0.25));
        r.y_p50.append(q(0.50));
        r.y_p75.append(q(0.75));
        r.y_p95.append(q(0.95));
    }
    r.paths = kSims;
    r.success_prob = static_cast<double>(success) / kSims;
    r.valid = true;
    return r;
}

// ── Goals persistence (per-portfolio) ─────────────────────────────────────────

void PlanningView::load_goals() {
    goals_.clear();
    const QString pid = summary_.portfolio.id;
    if (!pid.isEmpty()) {
        const QString key = QString("pi.goals.%1").arg(pid);
        auto res = SettingsRepository::instance().get(key);
        if (res.is_err()) {
            // A read error is not "no goals". The empty list above is a display
            // fallback only — arm the guard so the next add/remove cannot
            // persist it over the user's real goals.
            LOG_ERROR("Planning", QString("settings read failed for '%1' — showing an empty goal list read-only, "
                                          "leaving the stored goals untouched: %2")
                                      .arg(key, QString::fromStdString(res.error())));
            setProperty(kGoalsReadFailedProp, true);
            refresh_goals_list();
            return;
        }
        setProperty(kGoalsReadFailedProp, false);
        if (!res.value().isEmpty()) {
            // Goals of earlier versions have a number of years, counted from the day they were saved.
            QDate saved_on = QDate::currentDate();
            if (const auto all = SettingsRepository::instance().get_by_category(QStringLiteral("portfolio_insights"));
                all.is_ok())
                for (const auto& s : all.value())
                    if (const QDate d = QDate::fromString(s.updated_at.left(10), Qt::ISODate);
                        s.key == key && d.isValid())
                        saved_on = d;
            bool dated = false;
            goals_ = portfolio::goals_from_json(res.value(), saved_on, &dated);
            if (dated)
                save_goals(); // from now on they count down
        }
    } else {
        setProperty(kGoalsReadFailedProp, false);
    }
    refresh_goals_list();
}

void PlanningView::save_goals() {
    const QString pid = summary_.portfolio.id;
    if (pid.isEmpty())
        return;
    if (property(kGoalsReadFailedProp).toBool()) {
        // The read error itself was logged when the view loaded; say what the store answers now.
        const auto probe = SettingsRepository::instance().get(QStringLiteral("pi.goals.") + pid);
        LOG_WARN("Planning", logf("Skipping goal save — the stored goals could not be read, so the list on screen is "
                                  "empty rather than the user's goals",
                                  {{"portfolio", pid},
                                   {"key", QStringLiteral("pi.goals.") + pid},
                                   {"error", probe.is_err() ? QString::fromStdString(probe.error())
                                                            : QStringLiteral("read failed when the view loaded")}}));
        QMessageBox::warning(this, tr("Goals Not Saved"),
                             tr("Your saved goals could not be read from the database, so this change was not "
                                "saved — nothing stored was overwritten. Reopen this view to retry."));
        return;
    }
    const auto r = SettingsRepository::instance().set(
        QString("pi.goals.%1").arg(pid), portfolio::goals_to_json(goals_, QDate::currentDate()), "portfolio_insights");
    if (r.is_err())
        LOG_ERROR("Planning", "Goals not saved: " + QString::fromStdString(r.error()));
}

void PlanningView::refresh_goals_list() {
    if (!goals_list_)
        return;
    const QDate today = QDate::currentDate();
    goals_list_->setRowCount(goals_.size());
    for (int i = 0; i < goals_.size(); ++i) {
        const portfolio::SavingsGoal& g = goals_[i];
        const auto plan = portfolio::project_goal(g, summary_.total_market_value, goal_return(g), today);
        const bool on_track = plan.projected >= g.target;

        auto item = [&](const QString& t, const char* color = nullptr, int align = Qt::AlignLeft) {
            auto* it = new QTableWidgetItem(t);
            it->setTextAlignment(static_cast<Qt::Alignment>(align) | Qt::AlignVCenter);
            if (color)
                it->setForeground(QColor(QString(color)));
            return it;
        };
        goals_list_->setItem(i, 0, item(g.name.isEmpty() ? tr("(unnamed)") : g.name, ui::colors::TEXT_PRIMARY));
        goals_list_->setItem(i, 1,
                             item(ui::formatting::money(g.target, currency_, ui::formatting::Compact::None, 0),
                                  ui::colors::TEXT_SECONDARY, Qt::AlignRight));
        auto* due = item(pfmt::date(g.due, ui::formatting::DateStyle::Short),
                         plan.months > 0 ? ui::colors::TEXT_SECONDARY : ui::colors::WARNING, Qt::AlignRight);
        due->setToolTip(plan.months > 0 ? tr("%1 left").arg(planning_time_left(plan.months))
                                        : tr("No full month is left"));
        goals_list_->setItem(i, 2, due);
        auto* ret = item(ui::formatting::pct(goal_return(g), 1, false), ui::colors::TEXT_SECONDARY, Qt::AlignRight);
        if (!g.annual_return)
            ret->setToolTip(
                tr("This goal was saved without a return: the one typed at the left is used. Update the goal "
                   "to give it its own."));
        goals_list_->setItem(i, 3, ret);
        goals_list_->setItem(
            i, 4,
            item(QString("%1%").arg(ui::formatting::number(plan.funded_pct, 0)), ui::colors::CYAN, Qt::AlignRight));
        goals_list_->setItem(i, 5,
                             item(QString("%1%").arg(ui::formatting::number(std::min(plan.projected_pct, 999.0), 0)),
                                  on_track ? ui::colors::POSITIVE : ui::colors::WARNING, Qt::AlignRight));
    }
}

void PlanningView::add_or_update_goal() {
    if (!goal_name_)
        return;
    const portfolio::SavingsGoal g = typed_goal();
    if (g.name.isEmpty() || g.target <= 0)
        return;
    // Update existing goal with the same name, else append.
    bool updated = false;
    for (auto& existing : goals_) {
        if (existing.name.compare(g.name, Qt::CaseInsensitive) == 0) {
            existing = g;
            updated = true;
            break;
        }
    }
    if (!updated)
        goals_.append(g);
    save_goals();
    refresh_goals_list();
    recalculate_goals();
}

void PlanningView::remove_selected_goal() {
    if (!goals_list_)
        return;
    const int row = goals_list_->currentRow();
    if (row < 0 || row >= goals_.size())
        return;
    // Goals are persisted immediately and there is no undo — confirm first.
    const QString name = goals_[row].name.isEmpty() ? tr("(unnamed)") : goals_[row].name;
    const auto answer =
        QMessageBox::question(this, tr("Remove Goal"), tr("Remove the goal \"%1\"? This cannot be undone.").arg(name),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    goals_.removeAt(row);
    save_goals();
    refresh_goals_list();
    recalculate_goals();
}

void PlanningView::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void PlanningView::retranslateUi() {
    if (tabs_) {
        if (retirement_tab_index_ >= 0)
            tabs_->setTabText(retirement_tab_index_, tr("RETIREMENT"));
        if (goals_tab_index_ >= 0)
            tabs_->setTabText(goals_tab_index_, tr("GOALS"));
        if (savings_tab_index_ >= 0)
            tabs_->setTabText(savings_tab_index_, tr("SAVINGS"));
    }
    if (input_title_)
        input_title_->setText(tr("RETIREMENT CALCULATOR"));
    if (l_current_age_)
        l_current_age_->setText(tr("Current Age:"));
    if (l_retire_age_)
        l_retire_age_->setText(tr("Retire Age:"));
    if (l_annual_expense_)
        l_annual_expense_->setText(tr("Annual Expense:"));
    if (l_monthly_contrib_)
        l_monthly_contrib_->setText(tr("Monthly Savings:"));
    if (l_expected_return_)
        l_expected_return_->setText(tr("Exp. Return:"));
    if (l_inflation_)
        l_inflation_->setText(tr("Inflation:"));
    if (l_withdrawal_rate_)
        l_withdrawal_rate_->setText(tr("Withdrawal Rate:"));
    if (calc_btn_)
        calc_btn_->setText(tr("CALCULATE"));
    if (res_title_)
        res_title_->setText(tr("PROJECTION RESULTS"));
    if (years_card_label_)
        years_card_label_->setText(tr("YEARS TO RETIREMENT"));
    if (target_card_label_)
        target_card_label_->setText(tr("TARGET NEST EGG"));
    if (projected_card_label_)
        projected_card_label_->setText(tr("PROJECTED VALUE"));
    if (gap_card_label_)
        gap_card_label_->setText(tr("SURPLUS / GAP"));
    if (goals_title_)
        goals_title_->setText(tr("GOAL-BASED PLANNING"));
    if (l_goal_name_)
        l_goal_name_->setText(tr("Goal:"));
    if (l_goal_target_)
        l_goal_target_->setText(tr("Target Amount:"));
    if (l_goal_due_)
        l_goal_due_->setText(tr("Target Date:"));
    if (l_goal_return_)
        l_goal_return_->setText(tr("Exp. Return:"));
    if (l_goal_monthly_)
        l_goal_monthly_->setText(tr("Monthly Saving:"));
    if (l_goal_alloc_)
        l_goal_alloc_->setText(tr("% Portfolio Allocated:"));
    if (goals_calc_btn_)
        goals_calc_btn_->setText(tr("ADD / UPDATE GOAL"));
    if (goals_list_)
        goals_list_->setHorizontalHeaderLabels(
            {tr("GOAL"), tr("TARGET"), tr("DATE"), tr("RETURN"), tr("FUNDED NOW"), tr("ON TRACK")});
    if (goals_res_title_)
        goals_res_title_->setText(tr("GOAL PROJECTION"));
    if (goal_target_card_label_)
        goal_target_card_label_->setText(tr("TARGET AMOUNT"));
    if (goal_projected_card_label_)
        goal_projected_card_label_->setText(tr("PROJECTED VALUE"));
    if (goal_required_card_label_)
        goal_required_card_label_->setText(tr("REQUIRED MONTHLY"));
    if (goal_progress_card_label_)
        goal_progress_card_label_->setText(tr("PROGRESS"));

    if (savings_title_)
        savings_title_->setText(tr("SAVINGS RATE ANALYSIS"));
    if (savings_desc_)
        savings_desc_->setText(tr("Projects wealth accumulation across a range of savings rates, "
                                  "starting from your current portfolio value."));
    if (l_sav_income_)
        l_sav_income_->setText(tr("Annual Income:"));
    if (l_sav_rate_)
        l_sav_rate_->setText(tr("Savings Rate:"));
    if (l_sav_return_)
        l_sav_return_->setText(tr("Exp. Return:"));
    if (l_sav_years_)
        l_sav_years_->setText(tr("Years:"));
    if (savings_calc_btn_)
        savings_calc_btn_->setText(tr("CALCULATE"));
    if (savings_res_title_)
        savings_res_title_->setText(tr("WEALTH BY SAVINGS RATE"));
    if (savings_table_)
        savings_table_->setHorizontalHeaderLabels(
            {tr("SAVINGS RATE"), tr("ANNUAL SAVED"), tr("PROJECTED WEALTH"), tr("VS CURRENT RATE")});

    // re-run so status_label_ tr() strings pick up new locale
    if (has_data_) {
        recalculate();
        recalculate_goals();
        recalculate_savings();
    }
}

void PlanningView::recalculate() {
    double current_value = summary_.total_market_value;
    double age = current_age_->value();
    double retire = retire_age_->value();
    double years = retire - age;
    double annual_exp = annual_expense_->value();
    double monthly = monthly_contrib_->value();
    double ret = expected_return_->value() / 100.0;
    double inf = inflation_->value() / 100.0;
    // Fisher: (1+r)/(1+i) − 1. The r − i shortcut overstates the real return, more so at
    // high inflation (8% / 6% → 1.89%, not 2%), and that compounds over decades.
    double real_ret = (1.0 + ret) / (1.0 + inf) - 1.0;

    // Withdrawal rule target: corpus = annual_expense / withdrawal_rate
    double wr = withdrawal_rate_->value() / 100.0;
    double target = (wr > 1e-6) ? (annual_exp / wr) : annual_exp * 25.0;

    // Future value: current portfolio + monthly contributions, in today's money
    // FV = PV * (1+r)^n + PMT * [((1+r)^n - 1) / r]
    double monthly_rate = portfolio::monthly_rate_for(real_ret);
    int months = static_cast<int>(years * 12);
    double fv_portfolio = current_value * std::pow(1.0 + monthly_rate, months);
    double fv_contrib = monthly * portfolio::annuity_factor(monthly_rate, months);
    double projected = fv_portfolio + fv_contrib;
    double gap = projected - target;

    years_label_->setText(ui::formatting::number(years, 0));
    target_label_->setText(ui::formatting::money(target, currency_, ui::formatting::Compact::None, 0));
    projected_label_->setText(ui::formatting::money(projected, currency_, ui::formatting::Compact::None, 0));

    const char* gap_color = gap >= 0 ? ui::colors::POSITIVE : ui::colors::NEGATIVE;
    // Same money format as the tiles beside it ("+€765,393", not "+EUR 765,393").
    gap_label_->setText(ui::formatting::signed_money(gap, currency_, ui::formatting::Compact::None, 0));
    planning_set_css(gap_label_,
                     QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:700;").arg(gap_color));

    if (gap >= 0) {
        status_label_->setText(tr("\u2713 On track! Your projected retirement fund of %1 "
                                  "exceeds your target of %2 by %3.")
                                   .arg(planning_money(projected, currency_))
                                   .arg(planning_money(target, currency_))
                                   .arg(planning_money(gap, currency_)));
        planning_set_css(status_label_, QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:12px;")
                                            .arg(ui::colors::POSITIVE()));
    } else {
        // Annuity factor. Guard both degenerate inputs: a zero real return
        // (expected return == inflation, a perfectly plausible entry) made the
        // divisor 0/0 and printed "nan"; a zero horizon (retire age ==
        // current age) made it 0 as well.
        const double per_month = portfolio::annuity_factor(monthly_rate, months);
        const double needed_monthly = per_month > 1e-9 ? (-gap) / per_month : 0.0;
        status_label_->setText(tr("\u26A0 Shortfall of %1. Consider increasing monthly savings "
                                  "by %2 to close the gap.")
                                   .arg(planning_money(std::abs(gap), currency_))
                                   .arg(planning_money(needed_monthly, currency_)));
        planning_set_css(status_label_, QString("color:%1; font-size:" + fincept::ui::fonts::px(-2) + "px; padding:12px;")
                                            .arg(ui::colors::WARNING()));
    }

    // \u2500\u2500 Monte Carlo (probabilistic, calibrated to portfolio vol)
    // \u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500
    if (retire_mc_label_) {
        const double vol = have_history_ ? hist_vol_ : 0.15; // default 15% if uncalibrated
        const McResult mc = monte_carlo(current_value, monthly, static_cast<int>(years) * 12, real_ret, vol, target);
        if (mc.valid) {
            const char* pc = mc.success_prob >= 0.75  ? ui::colors::POSITIVE
                             : mc.success_prob >= 0.5 ? ui::colors::WARNING
                                                      : ui::colors::NEGATIVE;
            const auto m0 = [this](double v) {
                return ui::formatting::money(v, currency_, ui::formatting::Compact::None, 0).toHtmlEscaped();
            };
            retire_mc_label_->setText(
                tr("Monte Carlo (%1 paths, %2 volatility%3): <b><span style='color:%4'>%5 chance</span></b> of "
                   "reaching your target. 90 % of outcomes between %6 and %7 (median %8).")
                    .arg(ui::formatting::number(mc.paths, 0), ui::formatting::pct(vol * 100, 0, false),
                         have_history_ ? tr(", from the portfolio's history") : tr(", assumed \u2014 no history yet"), pc,
                         ui::formatting::pct(mc.success_prob * 100, 0, false), m0(mc.p5), m0(mc.p95), m0(mc.p50)));
            retire_mc_label_->setTextFormat(Qt::RichText);
            if (retire_fan_) {
                QVector<double> xs;
                for (int y = 0; y < mc.y_p50.size(); ++y)
                    xs.append(y);
                retire_fan_->set_fan(xs, {ui::FanBand{5, 95, mc.y_p5, mc.y_p95}, ui::FanBand{25, 75, mc.y_p25, mc.y_p75}},
                                     mc.y_p50);
                retire_fan_->clear_reference_lines();
                if (target > 0)
                    retire_fan_->add_reference_line(target, tr("Target"));
                const QString ccy = currency_;
                retire_fan_->set_value_formatter(
                    [ccy](double v) { return ui::formatting::money(v, ccy, ui::formatting::Compact::FromSettings); });
                retire_fan_->set_state(ui::PaintedChart::Ready);
            }
        } else if (retire_fan_) {
            retire_fan_->clear();
            retire_fan_->set_state(ui::PaintedChart::Empty, tr("Set the inputs to simulate the plan."));
        }
    }

    // \u2500\u2500 Drawdown stress (real metric)
    // \u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500
    if (retire_stress_label_) {
        const bool have_dd = metrics_.max_drawdown.has_value();
        const double dd_pct = have_dd ? std::abs(*metrics_.max_drawdown) : 30.0;
        const double shocked = projected * (1.0 - dd_pct / 100.0);
        const double shocked_funded = (target > 1e-6) ? (shocked / target * 100.0) : 0.0;
        // The label claimed "your historical max" even when no drawdown had
        // been measured and the 30% was an assumption.
        retire_stress_label_->setText(
            (have_dd ? tr("Stress: a %1% drawdown (your historical max) near retirement would cut the projection to "
                          "%2 \u2014 %3% of target.")
                     : tr("Stress: an assumed %1% drawdown (no measured history yet) near retirement would cut the "
                          "projection to %2 \u2014 %3% of target."))
                .arg(ui::formatting::number(dd_pct, 0))
                .arg(planning_money(shocked, currency_))
                .arg(ui::formatting::number(shocked_funded, 0)));
    }
}

} // namespace fincept::screens

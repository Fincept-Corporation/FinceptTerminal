// MAStartupPanel.cpp — startup valuation (Berkus / Scorecard / VC) sub-tab builder for MAModulePanel.
// Method definition split from MAModulePanel.cpp.

#include "screens/ma_analytics/MAModulePanel.h"
#include "services/ma_analytics/MAAnalyticsService.h"
#include "ui/theme/Theme.h"

#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>

using namespace fincept::services::ma;

namespace fincept::screens {

using namespace fincept::services::ma;

// ═══════════════════════════════════════════════════════════════════════════════

QWidget* MAModulePanel::build_startup_panel() {
    auto* w = new QWidget(this);
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(16, 16, 16, 16);
    vl->setSpacing(12);

    sub_tabs_ = new QTabWidget(w);
    apply_tab_stylesheet();

    // ── Berkus ──
    add_lazy_sub_tab(QT_TR_NOOP("Berkus"), [this](QWidget* berkus) {
        auto* bvl = new QVBoxLayout(berkus);
        bvl->setContentsMargins(12, 12, 12, 12);
        bvl->setSpacing(8);

        QStringList berkus_factors = {tr("Sound Idea"), tr("Prototype"), tr("Quality Team"), tr("Strategic Relationships"),
                                      tr("Product Rollout")};
        for (int i = 0; i < berkus_factors.size(); ++i) {
            auto* spin = make_double_spin(0, 100, 50, 0, "%", berkus);
            double_inputs_[QString("berkus_%1").arg(i)] = spin;
            bvl->addWidget(build_input_row(berkus_factors[i] + " (0-100%)", spin, berkus));
        }
        auto* berkus_max = make_double_spin(1, 1e12, 500000, 0, "", berkus);
        double_inputs_["berkus_max"] = berkus_max;
        bvl->addWidget(build_input_row(tr("Maximum per Factor") + " ($)", berkus_max, berkus));

        auto* berkus_run = make_run_button(tr("CALCULATE BERKUS"), berkus);
        connect(berkus_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Calculating Berkus..."));
            QJsonObject params;
            QJsonArray scores;
            for (int i = 0; i < 5; ++i)
                scores.append(double_inputs_[QString("berkus_%1").arg(i)]->value() / 100.0);
            params["scores"] = scores;
            params["max_value_per_factor"] = double_inputs_["berkus_max"]->value();
            MAAnalyticsService::instance().calculate_berkus(params);
        });
        bvl->addWidget(berkus_run);
        bvl->addStretch();
    });

    // ── Scorecard ──
    add_lazy_sub_tab(QT_TR_NOOP("Scorecard"), [this](QWidget* sc) {
        auto* scvl = new QVBoxLayout(sc);
        scvl->setContentsMargins(12, 12, 12, 12);
        scvl->setSpacing(8);

        // What the factors are a multiple of: it depends on the stage, the region and the year.
        auto* sc_baseline = make_double_spin(1, 1e12, 2e6, 0, "", sc);
        double_inputs_["sc_baseline"] = sc_baseline;
        scvl->addWidget(build_input_row(tr("Average Pre-Money of Similar Startups") + " ($)", sc_baseline, sc));

        QStringList sc_factors = {
            tr("Management Team"),  tr("Market Size"), tr("Product/Technology"), tr("Competition"), tr("Marketing/Sales"),
            tr("Need for Funding"), tr("Other")};
        for (int i = 0; i < sc_factors.size(); ++i) {
            auto* spin = make_double_spin(0.5, 1.5, 1.0, 1, "x", sc);
            double_inputs_[QString("sc_%1").arg(i)] = spin;
            scvl->addWidget(build_input_row(sc_factors[i], spin, sc));
        }

        auto* sc_run = make_run_button(tr("CALCULATE SCORECARD"), sc);
        connect(sc_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Calculating Scorecard..."));
            QJsonObject params;
            params["baseline"] = double_inputs_["sc_baseline"]->value();
            QJsonArray assessments;
            for (int i = 0; i < 7; ++i)
                assessments.append(double_inputs_[QString("sc_%1").arg(i)]->value());
            params["assessments"] = assessments;
            MAAnalyticsService::instance().calculate_scorecard(params);
        });
        scvl->addWidget(sc_run);
        scvl->addStretch();
    });

    // ── VC Method ──
    add_lazy_sub_tab(QT_TR_NOOP("VC Method"), [this](QWidget* vc) {
        auto* vc_vl = new QVBoxLayout(vc);
        vc_vl->setContentsMargins(12, 12, 12, 12);
        vc_vl->setSpacing(8);

        auto* vc_exit = make_double_spin(0, 1e12, 50e6, 0, "", vc);
        double_inputs_["vc_exit_metric"] = vc_exit;
        vc_vl->addWidget(build_input_row(tr("Exit Year Metric") + " ($)", vc_exit, vc));

        auto* vc_mult = make_double_spin(0, 100, 8, 1, "x", vc);
        double_inputs_["vc_multiple"] = vc_mult;
        vc_vl->addWidget(build_input_row(tr("Exit Multiple"), vc_mult, vc));

        auto* vc_years = make_int_spin(1, 20, 5, vc);
        int_inputs_["vc_years"] = vc_years;
        vc_vl->addWidget(build_input_row(tr("Years to Exit"), vc_years, vc));

        auto* vc_invest = make_double_spin(0, 1e12, 5e6, 0, "", vc);
        double_inputs_["vc_investment"] = vc_invest;
        vc_vl->addWidget(build_input_row(tr("Investment") + " ($)", vc_invest, vc));

        auto* vc_return = make_double_spin(1, 500, 50, 1, "%", vc);
        double_inputs_["vc_required_return"] = vc_return;
        vc_vl->addWidget(build_input_row(tr("Required Return (per year)"), vc_return, vc));

        auto* vc_run = make_run_button(tr("CALCULATE VC METHOD"), vc);
        connect(vc_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Calculating VC Method..."));
            QJsonObject params;
            params["exit_metric"] = double_inputs_["vc_exit_metric"]->value();
            params["exit_multiple"] = double_inputs_["vc_multiple"]->value();
            params["years"] = int_inputs_["vc_years"]->value();
            params["investment"] = double_inputs_["vc_investment"]->value();
            params["required_return"] = double_inputs_["vc_required_return"]->value() / 100.0;
            MAAnalyticsService::instance().calculate_vc_method(params);
        });
        vc_vl->addWidget(vc_run);
        vc_vl->addStretch();
    });

    // ── First Chicago ──
    add_lazy_sub_tab(QT_TR_NOOP("First Chicago"), [this](QWidget* fc) {
        auto* fc_vl = new QVBoxLayout(fc);
        fc_vl->setContentsMargins(12, 12, 12, 12);
        fc_vl->setSpacing(8);

        QStringList scenarios = {tr("BULL CASE"), tr("BASE CASE"), tr("BEAR CASE")};
        double defaults_prob[] = {25, 50, 25};
        double defaults_val[] = {100e6, 40e6, 10e6};
        for (int i = 0; i < 3; ++i) {
            auto* lbl = new QLabel(scenarios[i], fc);
            lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:700; font-family:%2;"
                                       "letter-spacing:1px;")
                                   .arg(ui::colors::legible(module_.color))
                                   .arg(ui::fonts::DATA_FAMILY));
            fc_vl->addWidget(lbl);

            auto* prob = make_double_spin(0, 100, defaults_prob[i], 0, "%", fc);
            double_inputs_[QString("fc_prob_%1").arg(i)] = prob;
            fc_vl->addWidget(build_input_row(tr("Probability"), prob, fc));

            auto* val = make_double_spin(0, 1e15, defaults_val[i], 0, "", fc);
            double_inputs_[QString("fc_value_%1").arg(i)] = val;
            fc_vl->addWidget(build_input_row(tr("Exit Value") + " ($)", val, fc));
        }
        auto* fc_years = make_int_spin(1, 20, 5, fc);
        int_inputs_["fc_years"] = fc_years;
        fc_vl->addWidget(build_input_row(tr("Years to Exit"), fc_years, fc));

        auto* fc_rate = make_double_spin(0, 500, 40, 1, "%", fc);
        double_inputs_["fc_discount_rate"] = fc_rate;
        fc_vl->addWidget(build_input_row(tr("Discount Rate (per year)"), fc_rate, fc));

        auto* fc_run = make_run_button(tr("CALCULATE FIRST CHICAGO"), fc);
        connect(fc_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Calculating First Chicago..."));
            QJsonObject params;
            QJsonArray scenarios;
            for (int i = 0; i < 3; ++i) {
                QJsonObject s;
                s["probability"] = double_inputs_[QString("fc_prob_%1").arg(i)]->value() / 100.0;
                s["exit_value"] = double_inputs_[QString("fc_value_%1").arg(i)]->value();
                scenarios.append(s);
            }
            params["scenarios"] = scenarios;
            params["years_to_exit"] = int_inputs_["fc_years"]->value();
            params["discount_rate"] = double_inputs_["fc_discount_rate"]->value() / 100.0;
            MAAnalyticsService::instance().calculate_first_chicago(params);
        });
        fc_vl->addWidget(fc_run);
        fc_vl->addStretch();
    });

    // ── Risk Factor ──
    add_lazy_sub_tab(QT_TR_NOOP("Risk Factor"), [this](QWidget* rf) {
        auto* rf_vl = new QVBoxLayout(rf);
        rf_vl->setContentsMargins(12, 12, 12, 12);
        rf_vl->setSpacing(8);

        auto* rf_base = make_double_spin(0, 1e12, 3e6, 0, "", rf);
        double_inputs_["rf_base"] = rf_base;
        rf_vl->addWidget(build_input_row(tr("Base Valuation") + " ($)", rf_base, rf));

        auto* rf_step = make_double_spin(0, 1e12, 250000, 0, "", rf);
        double_inputs_["rf_step"] = rf_step;
        rf_vl->addWidget(build_input_row(tr("Adjustment per Step") + " ($)", rf_step, rf));

        QStringList risk_factors = {
            tr("Management"),        tr("Stage"),         tr("Legislation"), tr("Manufacturing"),
            tr("Sales & Marketing"), tr("Funding"),       tr("Competition"), tr("Technology"),
            tr("Litigation"),        tr("International"), tr("Reputation"),  tr("Exit Opportunity")};
        for (int i = 0; i < risk_factors.size(); ++i) {
            auto* spin = make_int_spin(-2, 2, 0, rf);
            int_inputs_[QString("rf_%1").arg(i)] = spin;
            rf_vl->addWidget(build_input_row(tr("%1 (-2 to +2)").arg(risk_factors[i]), spin, rf));
        }

        auto* rf_run = make_run_button(tr("CALCULATE RISK FACTOR"), rf);
        connect(rf_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Calculating Risk Factor..."));
            QJsonObject params;
            params["base_valuation"] = double_inputs_["rf_base"]->value();
            QJsonArray assessments;
            for (int i = 0; i < 12; ++i)
                assessments.append(int_inputs_[QString("rf_%1").arg(i)]->value());
            params["assessments"] = assessments;
            params["adjustment_per_step"] = double_inputs_["rf_step"]->value();
            MAAnalyticsService::instance().calculate_risk_factor(params);
        });
        rf_vl->addWidget(rf_run);
        rf_vl->addStretch();
    });

    // ── Comprehensive ──
    add_lazy_sub_tab(QT_TR_NOOP("All Methods"), [this](QWidget* comp) {
        auto* comp_vl = new QVBoxLayout(comp);
        comp_vl->setContentsMargins(12, 12, 12, 12);
        comp_vl->setSpacing(8);

        auto* comp_hint = new QLabel(tr("Runs all 5 methods with the inputs of the other tabs. All values are before "
                                        "the new money (pre-money)."),
                                     comp);
        comp_hint->setWordWrap(true);
        comp_hint->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                                     .arg(ui::colors::TEXT_SECONDARY())
                                     .arg(ui::fonts::SMALL.get())
                                     .arg(ui::fonts::DATA_FAMILY));
        comp_vl->addWidget(comp_hint);

        auto* comp_run = make_run_button(tr("RUN ALL METHODS"), comp);
        connect(comp_run, &QPushButton::clicked, this, [this]() {
            status_label_->setText(tr("Running Comprehensive..."));
            QJsonObject params;
            // Gather all startup inputs
            QJsonArray berkus_scores;
            for (int i = 0; i < 5; ++i)
                berkus_scores.append(double_inputs_[QString("berkus_%1").arg(i)]->value() / 100.0);
            params["berkus_scores"] = berkus_scores;
            params["berkus_max_per_factor"] = double_inputs_["berkus_max"]->value();
            params["vc_exit_metric"] = double_inputs_["vc_exit_metric"]->value();
            params["vc_multiple"] = double_inputs_["vc_multiple"]->value();
            params["vc_years"] = int_inputs_["vc_years"]->value();
            params["vc_investment"] = double_inputs_["vc_investment"]->value();
            params["vc_required_return"] = double_inputs_["vc_required_return"]->value() / 100.0;
            params["rf_base"] = double_inputs_["rf_base"]->value();
            params["rf_step"] = double_inputs_["rf_step"]->value();
            // The hint promises ALL methods: also send the Scorecard, First Chicago and Risk Factor tab inputs
            // (only Berkus and the VC method were being valued, so the "consensus" covered 2 of 5).
            QJsonObject scorecard;
            scorecard["baseline"] = double_inputs_["sc_baseline"]->value();
            QJsonArray sc_assessments;
            for (int i = 0; i < 7; ++i)
                sc_assessments.append(double_inputs_[QString("sc_%1").arg(i)]->value());
            scorecard["assessments"] = sc_assessments;
            params["scorecard"] = scorecard;
            QJsonArray scenarios;
            for (int i = 0; i < 3; ++i) {
                QJsonObject s;
                s["probability"] = double_inputs_[QString("fc_prob_%1").arg(i)]->value() / 100.0;
                s["exit_value"] = double_inputs_[QString("fc_value_%1").arg(i)]->value();
                scenarios.append(s);
            }
            params["scenarios"] = scenarios;
            params["fc_years"] = int_inputs_["fc_years"]->value();
            params["fc_discount_rate"] = double_inputs_["fc_discount_rate"]->value() / 100.0;
            QJsonArray risk_assessments;
            for (int i = 0; i < 12; ++i)
                risk_assessments.append(int_inputs_[QString("rf_%1").arg(i)]->value());
            params["risk_assessments"] = risk_assessments;
            MAAnalyticsService::instance().calculate_comprehensive_startup(params);
        });
        comp_vl->addWidget(comp_run);
        comp_vl->addStretch();
    });

    vl->addWidget(sub_tabs_);

    results_container_ = new QWidget(w);
    results_layout_ = new QVBoxLayout(results_container_);
    results_layout_->setContentsMargins(0, 8, 0, 0);
    results_layout_->setSpacing(8);
    vl->addWidget(results_container_);

    return w;
}

} // namespace fincept::screens

// src/screens/economics/panels/FredAnalyticsPanel.cpp
// FRED Analytics panel — composite dataset views built from multiple FRED series.
// Requires FRED_API_KEY (same key as FredPanel).
//
// Response shapes vary per command (see fred_economic_data.py):
//   money_supply: { observations:[{date,value}], measure, ... }
//   credit:       { observations:[{date,value}], series_id }
//   yield_curve:  { yield_curve:{<tenor>:{series_id, observations:[{date,value}]}}, spreads:{...}, ... }
//   stress:       { stress_indices:{<name>:{series_id, observations:[{date,value}]}}, ... }
//   sentiment:    { sentiment:{<name>:{...}}, ... }
//   pce:          { pce:{<name>:{...}}, ... }
// Every series names its own "units", "frequency" and "seasonal_adjustment". The last four commands nest
// one series per key; FredGroupAnswer.h turns them into a table with a column per series.
#include "screens/economics/panels/FredAnalyticsPanel.h"

#include "core/logging/Logger.h"
#include "screens/economics/panels/FredGroupAnswer.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kFredAnalyticsScript = "fred_economic_data.py";
static constexpr const char* kFredAnalyticsSourceId = "fred_analytics";
static constexpr const char* kFredAnalyticsColor = "#F97316"; // orange (distinct from FredPanel red)
} // namespace

struct FredAnalDataset {
    QString label;
    QString command;
    QStringList args;
};

// "M3 Money Supply" was removed: the Fed discontinued M3 in March 2006, FRED has no current M3
// series, and the request ("m3") always failed.
static const QList<FredAnalDataset> kFredAnalDatasets = {
    {"Yield Curve (Treasury Rates)", "yield_curve", {}},
    {"M1 Money Supply (M1SL)", "money_supply", {"m1"}},
    {"M2 Money Supply (M2SL)", "money_supply", {"m2"}},
    {"Monetary Base (BOGMBASE)", "money_supply", {"monetary_base"}},
    {"M2 Velocity (M2V)", "money_supply", {"m2_velocity"}},
    {"Fed Funds Rate, effective (FEDFUNDS)", "credit", {"fed_funds_rate"}},
    {"Bank Prime Loan Rate (DPRIME)", "credit", {"prime_rate"}},
    {"Financial Stress Index", "stress", {}},
    {"Consumer Sentiment", "sentiment", {}},
    {"PCE Price Index", "pce", {}},
};

FredAnalyticsPanel::FredAnalyticsPanel(QWidget* parent)
    : EconPanelBase(kFredAnalyticsSourceId, kFredAnalyticsColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &FredAnalyticsPanel::on_result);
}

void FredAnalyticsPanel::activate() {
    // Nothing to prepare: the results pane runs the query on show — or, without a FRED key, shows the
    // page that names FRED_API_KEY and opens Settings > Credentials.
}

QList<ui::Requirement> FredAnalyticsPanel::load_requirements() const {
    return {ui::Requirement::api_key(QStringLiteral("FRED_API_KEY"), QStringLiteral("FRED"))};
}

void FredAnalyticsPanel::build_controls(QHBoxLayout* thl) {
    dataset_lbl_ = new QLabel(tr("DATASET"));
    dataset_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    dataset_combo_ = new QComboBox;
    for (const auto& d : kFredAnalDatasets)
        add_choice(dataset_combo_, d.label, d.command);
    dataset_combo_->setMinimumHeight(26);
    dataset_combo_->setMinimumWidth(240);

    thl->addWidget(dataset_lbl_);
    thl->addWidget(dataset_combo_);
}

void FredAnalyticsPanel::on_fetch() {
    const int idx = dataset_combo_->currentIndex();
    const auto& dataset = kFredAnalDatasets[idx];

    show_loading(tr("Fetching FRED Analytics: %1…").arg(shown_text(dataset.label)));

    // EconomicsService::execute() prepends `command` to the argv. Repeating it
    // here shifted the parameters by one: `money_supply money_supply m1` was
    // parsed as measure="money_supply", start_date="m1", so the M1/M2/M3
    // selection never reached FRED and every dataset got a junk start date.
    const QStringList args = dataset.args;

    const QString arg_suffix = dataset.args.isEmpty() ? "" : "_" + dataset.args.join("_");
    execute_query(kFredAnalyticsSourceId, kFredAnalyticsScript, dataset.command, args,
                  "fredan_" + dataset.command + arg_suffix);
}

void FredAnalyticsPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kFredAnalyticsSourceId)
        return;
    if (!request_id.startsWith("fredan_"))
        return;
    if (!result.success) {
        show_error(result.error); // names its cause ("[INVALID_API_KEY] …"): the base shows the page for it
        return;
    }

    // Identify the dataset from the request id ("fredan_<command>[_<args>]"), not the combo.
    const FredAnalDataset* ds = nullptr;
    for (const auto& d : kFredAnalDatasets) {
        if (request_id == "fredan_" + d.command + (d.args.isEmpty() ? QString() : "_" + d.args.join("_"))) {
            ds = &d;
            break;
        }
    }
    if (!ds)
        return;
    const QString title = "FRED Analytics: " + ds->label;

    // One series: { observations: [{date, value}], units, frequency, seasonal_adjustment, … }
    if (const QJsonArray rows = result.data["observations"].toArray(); !rows.isEmpty()) {
        SeriesMeta meta;
        meta.units = result.data["units"].toString();
        meta.frequency = result.data["frequency"].toString();
        meta.seasonal_adj = result.data["seasonal_adjustment"].toString();
        set_stats_visible(true);
        set_series_meta(meta);
        display(rows, title);
        LOG_DEBUG("FredAnalyticsPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(title));
        return;
    }

    // A group: thirteen daily series back to 1962 in the largest one.
    offload([command = ds->command, data = result.data]() { return fred_groups::shape(command, data); },
            [this, title](const fred_groups::Answer& answer) {
                if (answer.rows.isEmpty()) {
                    show_error(tr("FRED returned no figures for this group."));
                    return;
                }
                SeriesMeta meta;
                meta.units = answer.units;
                meta.frequency = answer.frequency;
                meta.seasonal_adj = answer.seasonal_adj;
                meta.percent = answer.percent;
                meta.value_column = answer.value_column;
                meta.chart_columns = answer.chart_columns;
                meta.mixed_units = answer.mixed_units;
                set_stats_visible(!answer.value_column.isEmpty());
                set_series_meta(meta);
                display(answer.rows, title, answer.order);
                // Say which series are missing instead of dropping them silently (after display(),
                // which clears the banner).
                if (!answer.missing.isEmpty())
                    set_banner(tr("%n series unavailable: %1", "", static_cast<int>(answer.missing.size()))
                                   .arg(answer.missing.join(QStringLiteral(", "))));
                LOG_DEBUG("FredAnalyticsPanel", QString("Displayed %1 rows: %2").arg(answer.rows.size()).arg(title));
            });
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void FredAnalyticsPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void FredAnalyticsPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

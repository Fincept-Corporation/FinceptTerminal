// src/screens/economics/panels/StatCanPanel.cpp
// Statistics Canada — GDP, CPI, unemployment, employment, population, housing starts.
// Script: statcan_data.py  |  No API key required.
//
// Response shape: { success, vector_id, table, label, unit, frequency, count, data:[{date, value}], series }
#include "screens/economics/panels/StatCanPanel.h"

#include "core/logging/Logger.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kStatCanScript = "statcan_data.py";
static constexpr const char* kStatCanSourceId = "statcan";
static constexpr const char* kStatCanColor = "#EF4444"; // Canada red

struct StatCanSeries {
    QString label;
    QString command;
    QString description;
};

static const QList<StatCanSeries> kStatCanSeries = {
    {"Real GDP (Chained 2017 $, SA)", "gdp", "Table 36-10-0434-01, v65201210, monthly"},
    {"CPI All-Items, Canada", "cpi", "Table 18-10-0004-01, v41690973, monthly"},
    {"Unemployment Rate", "unemployment", "Table 14-10-0287-01, v2062815, monthly"},
    {"Employment Rate", "employment", "Table 14-10-0287-01, v2062817, monthly"},
    {"Population Estimate (Canada)", "population", "Table 17-10-0005-01, v466668, annual (July 1)"},
    {"Housing Starts (SA, SAAR)", "housing", "Table 34-10-0158-01, v52300157, monthly"},
};

} // namespace

StatCanPanel::StatCanPanel(QWidget* parent) : EconPanelBase(kStatCanSourceId, kStatCanColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &StatCanPanel::on_result);
}

void StatCanPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void StatCanPanel::build_controls(QHBoxLayout* thl) {
    series_lbl_ = new QLabel(tr("SERIES"));
    series_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    series_combo_ = new QComboBox;
    for (const auto& s : kStatCanSeries)
        add_choice(series_combo_, s.label, s.command);
    series_combo_->setMinimumHeight(26);
    series_combo_->setMinimumWidth(240);

    // Show description as tooltip
    for (int i = 0; i < kStatCanSeries.size(); ++i)
        series_combo_->setItemData(i, kStatCanSeries[i].description, Qt::ToolTipRole);

    thl->addWidget(series_lbl_);
    thl->addWidget(series_combo_);
}

void StatCanPanel::on_fetch() {
    const int idx = series_combo_->currentIndex();
    const auto& series = kStatCanSeries[idx];

    show_loading(tr("Fetching StatCan: %1…").arg(shown_text(series.label)));
    execute_query(kStatCanSourceId, kStatCanScript, series.command, {},
                  "statcan_" + series.command);
}

void StatCanPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kStatCanSourceId)
        return;
    if (!request_id.startsWith("statcan_"))
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    const QString inline_err = result.data["error"].toString();
    if (!inline_err.isEmpty()) {
        show_error(inline_err);
        return;
    }

    const QJsonArray rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        show_error(tr("No data returned"));
        return;
    }

    // Build title from label or series name
    QString label = result.data["label"].toString().trimmed();
    const QString series_key = result.data["series"].toString();
    if (label.isEmpty()) {
        // Find display label from kStatCanSeries
        for (const auto& s : kStatCanSeries) {
            if (s.command == series_key) {
                label = s.label;
                break;
            }
        }
    }
    const QString title = "StatCan: " + (label.isEmpty() ? request_id.mid(8) : label);

    SeriesMeta meta;
    meta.units = result.data["unit"].toString();
    meta.frequency = result.data["frequency"].toString();
    set_series_meta(meta);
    display(rows, title);
    LOG_DEBUG("StatCanPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void StatCanPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void StatCanPanel::retranslateUi() {
    if (series_lbl_)
        series_lbl_->setText(tr("SERIES"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

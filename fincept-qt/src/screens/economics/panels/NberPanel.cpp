// src/screens/economics/panels/NberPanel.cpp
// NBER Business Cycle Dating Committee — US recession peaks/troughs.
// Script: nber_data.py | No API key required.
//
// Response shapes (the payload key differs per command):
//   cycles    → { source, url, total_cycles, known_to, latest_trough, current_status,
//                 statistics{…}, cycles:[{peak,trough,expansion_months,
//                                          contraction_months,recession}] }
//   recession → { start_date, end_date, indicator, source,
//                 data:[{date,recession}] }   1 = recession, 0 = expansion, monthly
//
// Only these two commands are exposed; nber_data.py also has macro / cps / unemployment / datasets.
#include "screens/economics/panels/NberPanel.h"

#include "core/logging/Logger.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kNberScript = "nber_data.py";
static constexpr const char* kNberSourceId = "nber";
static constexpr const char* kNberColor = "#7C3AED"; // violet

struct NberDataset {
    QString label;
    QString command;
    QString payload_key; // the array key in the response — differs per command
};

} // namespace

static const QList<NberDataset> kNberDatasets = {
    {"Business Cycles (Peaks & Troughs)", "cycles", "cycles"},
    {"Recession Indicator (Monthly)", "recession", "data"},
};

NberPanel::NberPanel(QWidget* parent) : EconPanelBase(kNberSourceId, kNberColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &NberPanel::on_result);
}

void NberPanel::activate() {
    // Nothing to prepare: the results pane loads the dates on show.
}

EconPanelBase::LoadPolicy NberPanel::load_policy() const {
    LoadPolicy p;
    p.max_age_s = 7 * 24 * 3600; // the dates change only with a new committee announcement
    p.timeout_s = 60;
    return p;
}

void NberPanel::build_controls(QHBoxLayout* thl) {
    dataset_lbl_ = new QLabel(tr("DATASET"));
    // Styled by the container stylesheet EconPanelBase applies (no per-label CSS parse).
    dataset_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    dataset_combo_ = new QComboBox;
    for (const auto& d : kNberDatasets)
        add_choice(dataset_combo_, d.label, d.command);
    dataset_combo_->setMinimumHeight(26);
    dataset_combo_->setMinimumWidth(260);
    dataset_combo_->setAccessibleName(tr("NBER dataset"));

    thl->addWidget(dataset_lbl_);
    thl->addWidget(dataset_combo_);
}

void NberPanel::on_fetch() {
    const int idx = dataset_combo_->currentIndex();
    if (idx < 0 || idx >= kNberDatasets.size())
        return;
    const auto& ds = kNberDatasets[idx];

    show_loading(tr("Fetching NBER: %1…").arg(shown_text(ds.label)));

    // EconomicsService::execute() prepends `command` to the argv — pass only
    // extra positional args here (these two commands take none). Getting this
    // wrong is not hypothetical: four economics panels shipped with the command
    // duplicated, which shifted every subsequent argument and made the script
    // answer a completely different query.
    execute_query(kNberSourceId, kNberScript, ds.command, {}, "nber_" + ds.command);
}

void NberPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kNberSourceId)
        return;
    if (!request_id.startsWith("nber_"))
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

    // Dataset from the request id ("nber_<command>"), not the combo.
    const NberDataset* found = nullptr;
    for (const auto& d : kNberDatasets)
        if (request_id == QLatin1String("nber_") + d.command)
            found = &d;
    if (!found)
        return;
    const auto& ds = *found;

    // nber_data.py emits no "success" key and no uniform "data" key — `cycles`
    // puts its rows under "cycles", `recession` under "data". Read the key this
    // dataset declares, then fall back so a future command still renders
    // something rather than silently showing "no data".
    QJsonArray rows = result.data[ds.payload_key].toArray();
    if (rows.isEmpty())
        rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        show_error(tr("No data returned"));
        return;
    }

    QString title = QStringLiteral("NBER: ") + ds.label;
    // The cycles response carries useful context the table itself cannot show.
    const QString status = result.data["current_status"].toString();
    const QString latest_trough = result.data["latest_trough"].toString();
    if (!status.isEmpty())
        title += QStringLiteral(" — ") + status;
    if (!latest_trough.isEmpty())
        title += tr(" (last trough %1)").arg(latest_trough);

    SeriesMeta meta;
    if (ds.payload_key == QLatin1String("data"))
        meta.units = tr("1 = recession, 0 = expansion");
    // Neither the list of cycles nor a yes/no series has a change, an average or an extreme to show.
    set_stats_visible(false);
    set_series_meta(meta);
    display(rows, title);
    LOG_DEBUG("NberPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(ds.label));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void NberPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void NberPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    if (dataset_combo_)
        dataset_combo_->setAccessibleName(tr("NBER dataset"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

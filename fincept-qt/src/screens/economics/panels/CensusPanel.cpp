// src/screens/economics/panels/CensusPanel.cpp
// US Census Bureau data panel.
//
// Response shape: { headers: ["NAME","B01003_001E","state"], data: [{...}, ...], count: N }
// Flatten: each data row is already a dict — pass directly to display().
// Headers are Census variable codes; we rename known ones for readability.
#include "screens/economics/panels/CensusPanel.h"

#include "core/logging/Logger.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kCensusScript = "census_data.py";
static constexpr const char* kCensusSourceId = "census";
static constexpr const char* kCensusColor = "#7C3AED"; // purple
} // namespace

struct CensusDataset {
    QString label;
    QString command;
    QString description;
};

static const QList<CensusDataset> kCensusDatasets = {
    {"Population by State (ACS)", "acs", "Total population estimate by US state"},
    {"Housing by State (ACS)", "housing", "Housing units, occupancy & tenure by state"},
};

// Rename Census variable codes to human-readable labels
static const QMap<QString, QString> kVarNames = {
    {"NAME", "State"},
    {"B01003_001E", "Total Population"},
    {"state", "State FIPS"},
    {"B25001_001E", "Total Housing Units"},
    {"B25002_002E", "Occupied Units"},
    {"B25002_003E", "Vacant Units"},
    {"B25003_002E", "Owner Occupied"},
    {"B25003_003E", "Renter Occupied"},
};

QJsonArray CensusPanel::flatten_census(const QJsonObject& response) {
    const QJsonArray headers = response["headers"].toArray();
    const QJsonArray data = response["data"].toArray();

    if (headers.isEmpty() || data.isEmpty())
        return {};

    // Each data row is already a flat object — rename keys to friendly labels
    QJsonArray rows;
    for (const auto& rv : data) {
        const QJsonObject orig = rv.toObject();
        QJsonObject renamed;
        for (auto it = orig.constBegin(); it != orig.constEnd(); ++it) {
            const QString friendly = kVarNames.value(it.key(), it.key());
            renamed[friendly] = it.value();
        }
        rows.append(renamed);
    }
    return rows;
}

CensusPanel::CensusPanel(QWidget* parent) : EconPanelBase(kCensusSourceId, kCensusColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &CensusPanel::on_result);
}

void CensusPanel::activate() {
    // Nothing to prepare: the results pane runs the query on show — or, without a Census key, shows
    // the page that names CENSUS_API_KEY (census_data.py requires it) and opens Settings > Credentials.
}

QList<ui::Requirement> CensusPanel::load_requirements() const {
    return {ui::Requirement::api_key(QStringLiteral("CENSUS_API_KEY"), QStringLiteral("US Census Bureau"))};
}

EconPanelBase::LoadPolicy CensusPanel::load_policy() const {
    LoadPolicy p;
    p.shape = ui::LoadingSkeleton::Shape::Table; // one row per state / county: a cross-section
    p.max_age_s = 24 * 3600;                     // ACS 5-year estimates change once a year
    return p;
}

void CensusPanel::build_controls(QHBoxLayout* thl) {
    dataset_lbl_ = new QLabel(tr("DATASET"));
    dataset_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    dataset_combo_ = new QComboBox;
    for (const auto& d : kCensusDatasets)
        add_choice(dataset_combo_, d.label, d.command);
    dataset_combo_->setMinimumHeight(26);
    dataset_combo_->setMinimumWidth(220);
    dataset_combo_->setToolTip(tr("ACS 5-year estimates, state level"));

    thl->addWidget(dataset_lbl_);
    thl->addWidget(dataset_combo_);
}

void CensusPanel::on_fetch() {
    const int idx = dataset_combo_->currentIndex();
    const auto& dataset = kCensusDatasets[idx];

    show_loading(tr("Fetching Census: %1…").arg(shown_text(dataset.label)));
    execute_query(kCensusSourceId, kCensusScript, dataset.command, {},
                  "census_" + dataset.command);
}

void CensusPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kCensusSourceId)
        return;
    if (!request_id.startsWith("census_"))
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    // Try Census-specific flatten first
    QJsonArray rows = flatten_census(result.data);

    // Fallback: service normalised to {data:[...]}
    if (rows.isEmpty())
        rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        const QString err = result.data["error"].toString();
        show_error(err.isEmpty() ? tr("No data returned") : err);
        return;
    }

    // Dataset from the request id ("census_<command>"), not the combo; the year from the answer.
    QString label = request_id.mid(7);
    for (const auto& d : kCensusDatasets)
        if (d.command == label)
            label = d.label;
    const QString year = result.data["year"].toVariant().toString();
    const QString title = "Census: " + label + (year.isEmpty() ? QString() : " — " + year);
    SeriesMeta meta;
    if (year.toInt() > 0)
        meta.note = tr("Estimates from the survey years %1 to %2").arg(year.toInt() - 4).arg(year);
    set_stats_visible(false); // a row per state, not a series
    set_series_meta(meta);
    display(rows, title);
    LOG_DEBUG("CensusPanel", QString("Displayed %1 rows for %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void CensusPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void CensusPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    if (dataset_combo_)
        dataset_combo_->setToolTip(tr("ACS 5-year estimates, state level"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

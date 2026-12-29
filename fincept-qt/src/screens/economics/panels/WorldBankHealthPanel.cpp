// src/screens/economics/panels/WorldBankHealthPanel.cpp
// World Bank health & development indicators panel.
//
// Response shape:
//   { indicator, country, total, records: [
//       { date:"2023", value:78.3, indicator:{id,value}, country:{id,value},
//         countryiso3code, unit, obs_status, decimal }
//   ]}
// Flatten: filter null values, extract date+value, sort oldest→newest.
#include "screens/economics/panels/WorldBankHealthPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kWorldBankHealthScript = "worldbank_health_data.py";
static constexpr const char* kWorldBankHealthSourceId = "wb_health";
static constexpr const char* kWorldBankHealthColor = "#16A34A"; // green
} // namespace

struct WbHealthIndicator {
    QString label;
    QString command;
    QString unit;
};

static const QList<WbHealthIndicator> kWbHealthIndicators = {
    {"Life Expectancy", "life_expectancy", "years"},
    {"Infant Mortality Rate", "infant_mortality", "per 1,000"},
    {"Literacy Rate (Adult)", "literacy", "%"},
    {"Gini Index (Inequality)", "gini", "index"},
    // WAS: {"Human Development Index", "hdi", "index"} — that was wrong in a way
    // that produced a confident, plausible, and completely different number.
    //
    // HDI is published by UNDP, not the World Bank, and the World Bank has no
    // HDI series. worldbank_health_data.py is honest about this internally: the
    // "hdi" command calls get_hdi_proxy(), which fetches NY.GNP.PCAP.PP.KD —
    // GNI per capita, PPP, in constant international dollars. The panel then
    // presented that five-figure dollar amount as "Human Development Index"
    // with unit "index". Real HDI is a 0–1 composite of life expectancy,
    // education and income, so a user comparing this against a published HDI
    // table would find no relationship whatsoever.
    //
    // Relabelled to what the data actually is. Real HDI is available from
    // scripts/undp_data.py (commands: hdi, gii, mpi) but is NOT wired here: it
    // requires UNDP_API_KEY and returns the UNDP HDR API's own shape, which
    // flatten_wb() — which expects World Bank's `records` array — cannot parse.
    // Wiring it needs a second flattener and a key, and is tracked separately.
    {"GNI per Capita (PPP, HDI proxy)", "hdi", "int'l $"},
    // SI.POV.DDAY was redefined to the $3.00/day (2021 PPP) line; the title follows the World
    // Bank's own indicator name (see on_result), so a future redefinition shows up there too.
    {"Poverty Rate ($3.00/day, 2021 PPP)", "poverty", "%"},
};

static const QList<QPair<QString, QString>> kWbHealthCountries = {
    {"United States", "US"},  {"China", "CN"},       {"Germany", "DE"},      {"Japan", "JP"},
    {"United Kingdom", "GB"}, {"France", "FR"},      {"India", "IN"},        {"Brazil", "BR"},
    {"Canada", "CA"},         {"South Korea", "KR"}, {"Australia", "AU"},    {"Russia", "RU"},
    {"Mexico", "MX"},         {"Indonesia", "ID"},   {"Spain", "ES"},        {"Italy", "IT"},
    {"Netherlands", "NL"},    {"Turkey", "TR"},      {"Saudi Arabia", "SA"}, {"South Africa", "ZA"},
    {"Nigeria", "NG"},        {"World", "WLD"},      {"Hong Kong", "HK"},    {"Vietnam", "VN"},
    {"Singapore", "SG"},      {"Malaysia", "MY"},
};

QJsonArray WorldBankHealthPanel::flatten_wb(const QJsonObject& response) {
    const QJsonArray records = response["records"].toArray();
    if (records.isEmpty())
        return {};

    QJsonArray rows;
    for (const auto& rv : records) {
        const QJsonObject r = rv.toObject();
        if (r["value"].isNull() || r["value"].isUndefined())
            continue;
        const double val = r["value"].toDouble();
        QJsonObject row;
        row["date"] = r["date"].toVariant().toString();
        row["value"] = val;
        rows.append(row);
    }

    // Sort oldest→newest — copy to QList to avoid QJsonValueRef swap issue on MSVC
    QList<QJsonValue> sorted(rows.begin(), rows.end());
    std::sort(sorted.begin(), sorted.end(), [](const QJsonValue& a, const QJsonValue& b) {
        return a.toObject()["date"].toVariant().toString() < b.toObject()["date"].toVariant().toString();
    });
    rows = QJsonArray();
    for (const auto& v : sorted)
        rows.append(v);

    return rows;
}

WorldBankHealthPanel::WorldBankHealthPanel(QWidget* parent)
    : EconPanelBase(kWorldBankHealthSourceId, kWorldBankHealthColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &WorldBankHealthPanel::on_result);
}

void WorldBankHealthPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void WorldBankHealthPanel::build_controls(QHBoxLayout* thl) {
    auto lbl = [](const QString& t) {
        auto* l = new QLabel(t);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    indicator_combo_ = new QComboBox;
    for (const auto& ind : kWbHealthIndicators)
        add_choice(indicator_combo_, ind.label, ind.command);
    indicator_combo_->setMinimumHeight(26);
    indicator_combo_->setMinimumWidth(200);

    country_combo_ = new QComboBox;
    for (const auto& c : kWbHealthCountries)
        add_choice(country_combo_, c.first, c.second);
    // The user's own country; the world for one the World Bank leaves out (Taiwan) or this list does.
    const int home = country_combo_->findData(core::market::data_country());
    country_combo_->setCurrentIndex(home >= 0 ? home : country_combo_->findData(QStringLiteral("WLD")));
    if (core::market::data_country() == QLatin1String("TW"))
        country_combo_->setToolTip(tr("The World Bank publishes no data for Taiwan."));
    country_combo_->setMinimumHeight(26);
    country_combo_->setMinimumWidth(130);

    thl->addWidget(indicator_lbl_ = lbl(tr("INDICATOR")));
    thl->addWidget(indicator_combo_);
    thl->addWidget(country_lbl_ = lbl(tr("COUNTRY")));
    thl->addWidget(country_combo_);
}

void WorldBankHealthPanel::on_fetch() {
    const QString command = indicator_combo_->currentData().toString();
    const QString country = country_combo_->currentData().toString();

    show_loading(
        tr("Fetching WB Health: %1 — %2…").arg(indicator_combo_->currentText(), country_combo_->currentText()));

    execute_query(kWorldBankHealthSourceId, kWorldBankHealthScript, command, {country},
                  "wbhealth_" + command + "_" + country);
}

void WorldBankHealthPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kWorldBankHealthSourceId)
        return;
    if (!request_id.startsWith("wbhealth_"))
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    QJsonArray rows = flatten_wb(result.data);

    if (rows.isEmpty())
        rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        show_error(tr("No data available for this selection"));
        return;
    }

    // What was asked for ("wbhealth_<command>_<country>"), whatever the controls say by now.
    const WbHealthIndicator* found = nullptr;
    for (const auto& ind : kWbHealthIndicators)
        if (request_id.startsWith("wbhealth_" + ind.command + "_"))
            found = &ind;
    if (!found)
        return;
    QString country = request_id.section(QLatin1Char('_'), -1);
    for (const auto& c : kWbHealthCountries)
        if (c.second == country)
            country = c.first;

    // The World Bank's own name for the indicator (it carries the current definition, e.g. the
    // poverty line in force); the label here is the fallback.
    const QString wb_name = result.data["records"][0]["indicator"]["value"].toString();
    const QString title =
        "WB Health: " + (wb_name.isEmpty() ? found->label + " (" + found->unit + ")" : wb_name) + " — " + country;

    SeriesMeta meta;
    meta.units = found->unit;
    meta.frequency = QStringLiteral("Annual");
    if (found->unit == QLatin1String("index"))
        meta.percent = 2; // the Gini index runs from 0 to 100: its changes are points
    set_series_meta(meta);
    display(rows, title);
    LOG_DEBUG("WorldBankHealthPanel", QString("Displayed %1 records: %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void WorldBankHealthPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void WorldBankHealthPanel::retranslateUi() {
    if (indicator_lbl_)
        indicator_lbl_->setText(tr("INDICATOR"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

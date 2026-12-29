// src/screens/economics/panels/OecdPanel.cpp
#include "screens/economics/panels/OecdPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QVBoxLayout>

namespace fincept::screens {
namespace {

static constexpr const char* kOecdScript = "oecd_data.py";
static constexpr const char* kOecdSourceId = "oecd";
static constexpr const char* kOecdColor = "#F59E0B"; // amber

static const QList<QPair<QString, QString>> kOecdDatasets = {
    {"GDP (Real)", "gdp_real"},       {"CPI / Inflation", "cpi"},           {"GDP Forecast", "gdp_forecast"},
    {"Unemployment", "unemployment"}, {"Interest Rates", "interest_rates"}, {"Trade Balance", "trade_balance"},
};

static const QList<QPair<QString, QString>> kOecdCountries = {
    {"United States", "US"}, {"Germany", "DE"},      {"Japan", "JP"},       {"France", "FR"}, {"United Kingdom", "GB"},
    {"Canada", "CA"},        {"Australia", "AU"},    {"South Korea", "KR"}, {"Italy", "IT"},  {"Spain", "ES"},
    {"G7", "G-7"},           {"OECD Total", "OECD"}, {"China", "CN"},       {"India", "IN"},  {"Brazil", "BR"},
    {"Indonesia", "ID"},     {"Turkey", "TR"},       {"Russia", "RU"},      {"Mexico", "MX"}, {"South Africa", "ZA"},
};

} // namespace

OecdPanel::OecdPanel(QWidget* parent) : EconPanelBase(kOecdSourceId, kOecdColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &OecdPanel::on_result);
}

void OecdPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void OecdPanel::build_controls(QHBoxLayout* thl) {
    auto lbl = [](const QString& t) {
        auto* l = new QLabel(t);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    dataset_combo_ = new QComboBox;
    for (const auto& p : kOecdDatasets)
        add_choice(dataset_combo_, p.first, p.second);
    dataset_combo_->setMinimumHeight(26);

    country_combo_ = new QComboBox;
    for (const auto& p : kOecdCountries)
        add_choice(country_combo_, p.first, p.second);
    // The user's own country; the OECD as a whole for one it does not publish (Hong Kong, Taiwan,
    // Vietnam, Singapore, Malaysia, …).
    const int home = country_combo_->findData(core::market::data_country());
    country_combo_->setCurrentIndex(home >= 0 ? home : country_combo_->findData(QStringLiteral("OECD")));
    if (home < 0)
        country_combo_->setToolTip(
            tr("The OECD publishes no data for %1.").arg(shown_text(core::market::data_country_name())));
    country_combo_->setMinimumHeight(26);

    frequency_combo_ = new QComboBox;
    frequency_combo_->addItem(tr("Annual"), "A");
    frequency_combo_->addItem(tr("Quarterly"), "Q");
    frequency_combo_->addItem(tr("Monthly"), "M");
    frequency_combo_->setMinimumHeight(26);

    thl->addWidget(dataset_lbl_ = lbl(tr("DATASET")));
    thl->addWidget(dataset_combo_);
    thl->addWidget(country_lbl_ = lbl(tr("COUNTRY")));
    thl->addWidget(country_combo_);
    thl->addWidget(freq_lbl_ = lbl(tr("FREQ")));
    thl->addWidget(frequency_combo_);
}

void OecdPanel::on_fetch() {
    const QString cmd = dataset_combo_->currentData().toString();
    const QString country = country_combo_->currentData().toString();
    const QString freq = frequency_combo_->currentData().toString();

    show_loading(tr("Fetching OECD data…"));
    execute_query(kOecdSourceId, kOecdScript, cmd, {country, freq},
                  "oecd_" + cmd + "_" + country);
}

void OecdPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kOecdSourceId)
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }
    if (!request_id.startsWith("oecd_"))
        return;
    // Data set and country of this answer ("oecd_<data set>_<country>"; a country has no underscore), not
    // what is selected by now.
    const QString tail = request_id.mid(5);
    const QString cmd = tail.section(QLatin1Char('_'), 0, -2);
    const QString country = tail.section(QLatin1Char('_'), -1);
    const auto label_of = [](const QList<QPair<QString, QString>>& list, const QString& code) {
        for (const auto& p : list)
            if (p.second == code)
                return p.first;
        return code;
    };
    const QString title = label_of(kOecdDatasets, cmd) + " — " + label_of(kOecdCountries, country);

    SeriesMeta meta;
    meta.units = result.data["unit"].toString();
    meta.seasonal_adj = result.data["seasonal_adj"].toString();
    meta.percent = cmd == QLatin1String("gdp_real") || cmd == QLatin1String("trade_balance") ? 0 : 1;

    // Columns named for what they hold; the first is the one the title and the cards are about.
    QList<QPair<QString, QString>> names;
    if (cmd == QLatin1String("interest_rates")) {
        names = {{QStringLiteral("value"), tr("3-month interbank rate")},
                 {QStringLiteral("overnight_rate"), tr("Overnight rate")},
                 {QStringLiteral("long_term_yield"), tr("10-year government bond yield")}};
        meta.units = tr("Percent per year");
    } else if (cmd == QLatin1String("trade_balance")) {
        names = {{QStringLiteral("value"), tr("Balance")},
                 {QStringLiteral("exports"), tr("Exports")},
                 {QStringLiteral("imports"), tr("Imports")}};
    }
    const int first_projection = result.data["projections_from"].toInt();
    if (first_projection > 0) {
        meta.stats_cutoff = QDate(first_projection - 1, 12, 31);
        meta.note = tr("Years from %1 on are OECD projections").arg(first_projection);
    }
    QStringList columns{QStringLiteral("date")};
    for (const auto& name : std::as_const(names))
        columns << name.second;
    if (!names.isEmpty()) {
        meta.value_column = names.first().second;
        meta.chart_columns = columns.mid(1);
    }

    QJsonArray rows;
    const QJsonArray data = result.data["data"].toArray();
    for (const auto& rv : data) {
        QJsonObject row = rv.toObject();
        for (const auto& name : std::as_const(names))
            if (row.contains(name.first))
                row.insert(name.second, row.take(name.first));
        if (row.contains(QStringLiteral("status")))
            row.insert(QStringLiteral("status"),
                       row.value(QStringLiteral("status")).toString() == QLatin1String("projection")
                           ? tr("Projection")
                           : tr("Actual or estimate"));
        rows.append(row);
    }
    set_series_meta(meta);
    display(rows, title, names.isEmpty() ? QStringList{} : columns);
    LOG_DEBUG("OecdPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void OecdPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void OecdPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    if (freq_lbl_)
        freq_lbl_->setText(tr("FREQ"));
    if (frequency_combo_) {
        frequency_combo_->setItemText(0, tr("Annual"));
        frequency_combo_->setItemText(1, tr("Quarterly"));
        frequency_combo_->setItemText(2, tr("Monthly"));
    }
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

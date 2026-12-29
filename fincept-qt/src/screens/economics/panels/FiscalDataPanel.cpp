// src/screens/economics/panels/FiscalDataPanel.cpp
// US Treasury FiscalData — debt to penny, interest rates, interest expense, exchange rates.
// Script: fiscal_data.py  |  No API key required.
//
// Response shape: { data:[{record_date, <value cols>}] }
#include "screens/economics/panels/FiscalDataPanel.h"

#include "core/logging/Logger.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kFiscalDataScript = "fiscal_data.py";
static constexpr const char* kFiscalDataSourceId = "fiscal_data";
static constexpr const char* kFiscalDataColor = "#0EA5E9"; // Treasury blue
} // namespace

struct FiscalSeries {
    QString label;
    QString command;
    QStringList args;
    QString units;
    QString frequency;
};

static const QList<FiscalSeries> kFiscalDataSeries = {
    {"Debt to the Penny", "debt-to-penny", {"--all"}, "US dollars", "Daily"},
    {"Avg Interest Rates", "avg-interest-rates", {"--all"}, "Percent per year", "Monthly"},
    {"Interest Expense", "interest-expense", {"--all"}, "US dollars", "Monthly"},
    {"US Treasury Exchange Rates",
     "exchange-rates",
     {"--limit=250"},
     "Foreign currency units per US dollar",
     "Quarterly"},
    {"Record-Setting Auction Debt", "record-debt", {}, "Rates in percent, amounts in US dollars", ""},
};

static QString fiscal_request_id(const FiscalSeries& series) {
    return "fiscal_" + QString(series.command).replace('-', '_');
}

FiscalDataPanel::FiscalDataPanel(QWidget* parent) : EconPanelBase(kFiscalDataSourceId, kFiscalDataColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &FiscalDataPanel::on_result);
}

void FiscalDataPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void FiscalDataPanel::build_controls(QHBoxLayout* thl) {
    dataset_lbl_ = new QLabel(tr("DATASET"));
    dataset_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    series_combo_ = new QComboBox;
    for (const auto& s : kFiscalDataSeries)
        add_choice(series_combo_, s.label, s.command);
    series_combo_->setMinimumHeight(26);
    series_combo_->setMinimumWidth(240);

    thl->addWidget(dataset_lbl_);
    thl->addWidget(series_combo_);
}

void FiscalDataPanel::on_fetch() {
    const int idx = series_combo_->currentIndex();
    const auto& series = kFiscalDataSeries[idx];

    show_loading(tr("Fetching FiscalData: %1…").arg(shown_text(series.label)));

    // EconomicsService::execute() prepends `command` to the argv — pass only
    // the extra flags here.
    execute_query(kFiscalDataSourceId, kFiscalDataScript, series.command, series.args, fiscal_request_id(series));
}

void FiscalDataPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kFiscalDataSourceId)
        return;
    if (!request_id.startsWith("fiscal_"))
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

    // Response: { data:[{record_date, ...}] }
    QJsonArray rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        show_error(tr("No data returned"));
        return;
    }

    // The data set this answer belongs to (its request id), not the one selected by now.
    const FiscalSeries* series = nullptr;
    for (const auto& s : kFiscalDataSeries)
        if (request_id == fiscal_request_id(s))
            series = &s;
    const QString title = "FiscalData: " + (series ? series->label : request_id.mid(7));

    SeriesMeta meta;
    QStringList columns;
    if (series) {
        meta.units = series->units;
        meta.frequency = series->frequency;
        if (series->command == QLatin1String("debt-to-penny")) {
            meta.percent = 0;
            meta.value_column = QStringLiteral("tot_pub_debt_out_amt");
            meta.value_label = tr("Total public debt");
            // With its two parts: held by the public, held by government accounts.
            meta.chart_columns = {QStringLiteral("tot_pub_debt_out_amt"), QStringLiteral("debt_held_public_amt"),
                                  QStringLiteral("intragov_hold_amt")};
            columns = QStringList{QStringLiteral("record_date")} + meta.chart_columns;
        } else if (series->command == QLatin1String("exchange-rates")) {
            meta.percent = 0;
        }
    }
    set_series_meta(meta);
    display(rows, title, columns);
    LOG_DEBUG("FiscalDataPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void FiscalDataPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void FiscalDataPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

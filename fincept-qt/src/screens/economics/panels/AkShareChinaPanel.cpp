// src/screens/economics/panels/AkShareChinaPanel.cpp
// AkShare China macroeconomic data panel. No API key required.
//
// Response shape: { success:true, columns:[...], data:[{...}], count, timestamp }; the column names are
// Chinese, ChinaMacroAnswer.h puts them into words.
// Working commands: cpi, ppi, gdp, pmi
#include "screens/economics/panels/AkShareChinaPanel.h"

#include "core/logging/Logger.h"
#include "screens/economics/panels/ChinaMacroAnswer.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

namespace fincept::screens {
namespace {

static constexpr const char* kAkShareChinaScript = "akshare_economics_china.py";
static constexpr const char* kAkShareChinaSourceId = "akshare_cn";
static constexpr const char* kAkShareChinaColor = "#DC2626"; // China red
} // namespace

struct AkCnSeries {
    QString label;
    QString command;
};

static const QList<AkCnSeries> kAkShareSeries = {
    {"CPI (Consumer Price Index)", "cpi"},
    {"PPI (Producer Price Index)", "ppi"},
    {"GDP (Gross Domestic Product)", "gdp"},
    {"PMI (Manufacturing & Services)", "pmi"},
};

AkShareChinaPanel::AkShareChinaPanel(QWidget* parent)
    : EconPanelBase(kAkShareChinaSourceId, kAkShareChinaColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &AkShareChinaPanel::on_result);
}

void AkShareChinaPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void AkShareChinaPanel::build_controls(QHBoxLayout* thl) {
    series_lbl_ = new QLabel(tr("SERIES"));
    series_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    series_combo_ = new QComboBox;
    for (const auto& s : kAkShareSeries)
        add_choice(series_combo_, s.label, s.command);
    series_combo_->setMinimumHeight(26);
    series_combo_->setMinimumWidth(260);
    series_combo_->setToolTip(tr("Data from China National Bureau of Statistics via AkShare"));

    thl->addWidget(series_lbl_);
    thl->addWidget(series_combo_);
}

void AkShareChinaPanel::on_fetch() {
    const int idx = series_combo_->currentIndex();
    const auto& series = kAkShareSeries[idx];

    show_loading(tr("Fetching AkShare China: %1…").arg(shown_text(series.label)));
    execute_query(kAkShareChinaSourceId, kAkShareChinaScript, series.command, {},
                  "akcn_" + series.command);
}

void AkShareChinaPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kAkShareChinaSourceId)
        return;
    if (!request_id.startsWith("akcn_"))
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    // The command asked for, whatever the box says by now.
    const QString command = request_id.mid(5);
    const china_macro::Answer answer = china_macro::shape(command, result.data);
    if (answer.rows.isEmpty()) {
        const QString err = result.data["error"].toString();
        show_error(err.isEmpty() ? tr("No data returned") : err);
        return;
    }

    QString title = command.toUpper();
    for (const auto& s : kAkShareSeries)
        if (s.command == command)
            title = s.label;
    title = QStringLiteral("China: ") + title;

    SeriesMeta meta;
    meta.units = answer.units;
    meta.percent = answer.percent;
    meta.value_column = answer.value_column;
    meta.chart_columns = answer.chart_columns;
    if (command == QLatin1String("gdp"))
        meta.note = tr("Each quarter's figures cover the year so far");
    set_series_meta(meta);
    display(answer.rows, title, answer.order);
    LOG_DEBUG("AkShareChinaPanel", QString("Displayed %1 rows: %2").arg(answer.rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void AkShareChinaPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void AkShareChinaPanel::retranslateUi() {
    if (series_lbl_)
        series_lbl_->setText(tr("SERIES"));
    if (series_combo_)
        series_combo_->setToolTip(tr("Data from China National Bureau of Statistics via AkShare"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

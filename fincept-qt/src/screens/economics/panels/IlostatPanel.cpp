// src/screens/economics/panels/IlostatPanel.cpp
// ILO ILOSTAT — unemployment rate, labour force participation, employment-to-population.
// Script: ilostat_data.py  |  No API key required.
//
// Response shape: { success, indicator, source, note, parameters:{end_period},
//   data:[{TIME_PERIOD, OBS_VALUE, REF_AREA, COUNTRY, OBS_STATUS ("Projection", "Break in series"), SOURCE}] }
#include "screens/economics/panels/IlostatPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "services/economics/EconomicsService.h"

#include <QDate>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QSet>

namespace fincept::screens {
namespace {

static constexpr const char* kIlostatScript = "ilostat_data.py";
static constexpr const char* kIlostatSourceId = "ilostat";
static constexpr const char* kIlostatColor = "#3B82F6"; // ILO blue
} // namespace

struct IloSeries {
    QString label;
    QString command;
    QString description;
};

static const QList<IloSeries> kIlostatSeries = {
    {"Unemployment Rate", "unemployment", "UNE_DEAP_SEX_AGE_RT — annual, total, 15+"},
    {"Labour Force Participation Rate", "lfpr", "EAP_DWAP_SEX_AGE_RT — annual, total, 15+"},
    {"Employment-to-Population Ratio", "emp_to_pop", "EMP_DWAP_SEX_AGE_RT — annual, total, 15+"},
};

IlostatPanel::IlostatPanel(QWidget* parent) : EconPanelBase(kIlostatSourceId, kIlostatColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &IlostatPanel::on_result);
}

void IlostatPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void IlostatPanel::build_controls(QHBoxLayout* thl) {
    auto mk_lbl = [](const QString& t) {
        auto* l = new QLabel(t);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    series_combo_ = new QComboBox;
    for (const auto& s : kIlostatSeries)
        add_choice(series_combo_, s.label, s.command);
    series_combo_->setMinimumHeight(26);
    series_combo_->setMinimumWidth(220);

    for (int i = 0; i < kIlostatSeries.size(); ++i)
        series_combo_->setItemData(i, kIlostatSeries[i].description, Qt::ToolTipRole);

    country_edit_ = new QLineEdit(core::market::data_country_iso3());
    country_edit_->setMinimumHeight(26);
    set_text_width(country_edit_, 120);
    // ILOSTAT uses ISO-3166 alpha-3 (USA/GBR/DEU) — the field was
    // mislabelled "ISO-2" while every example it gave was alpha-3.
    country_edit_->setPlaceholderText(tr("ISO-3 code…"));
    country_edit_->setToolTip(tr("ISO-3 country code, e.g. USA, GBR, DEU\n"
                                 "Multiple: CAN+USA+GBR\n"
                                 "World: X01 · All countries: ALL"));
    country_edit_->setAccessibleName(tr("ILOSTAT country code"));

    start_edit_ = new QLineEdit("2010");
    start_edit_->setMinimumHeight(26);
    set_text_width(start_edit_, 52);

    // Current year: a fixed "2023" hid every newer observation from the default query.
    end_edit_ = new QLineEdit(QString::number(QDate::currentDate().year()));
    end_edit_->setMinimumHeight(26);
    set_text_width(end_edit_, 52);

    thl->addWidget(series_lbl_ = mk_lbl(tr("SERIES")));
    thl->addWidget(series_combo_);
    thl->addSpacing(6);
    thl->addWidget(country_lbl_ = mk_lbl(tr("COUNTRY")));
    thl->addWidget(country_edit_);
    thl->addSpacing(6);
    thl->addWidget(from_lbl_ = mk_lbl(tr("FROM")));
    thl->addWidget(start_edit_);
    thl->addWidget(to_lbl_ = mk_lbl(tr("TO")));
    thl->addWidget(end_edit_);
}

void IlostatPanel::on_fetch() {
    const int idx = series_combo_->currentIndex();
    const auto& series = kIlostatSeries[idx];

    const QString country = country_edit_->text().trimmed().toUpper();
    const QString start = start_edit_->text().trimmed();
    const QString end = end_edit_->text().trimmed();

    if (country.isEmpty()) {
        show_empty(tr("Please enter a country code (e.g. %1)").arg(core::market::data_country_iso3()));
        return;
    }
    if (country == QLatin1String("TWN")) {
        show_empty(tr("The ILO publishes no data for Taiwan. Enter another country code."));
        return;
    }

    show_loading(tr("Fetching ILO: %1 — %2…").arg(shown_text(series.label), country));

    execute_query(kIlostatSourceId, kIlostatScript, series.command,
                  {country, "A", "SEX_T", "AGE_YTHADULT_YGE15", start, end},
                  "ilostat_" + series.command + ":" + country);
}

void IlostatPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kIlostatSourceId)
        return;
    if (!request_id.startsWith("ilostat_"))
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

    // "ilostat_<command>:<countries>" — what was asked for, not what the controls show by now.
    const QString asked = request_id.mid(8);
    const QString cmd = asked.section(QLatin1Char(':'), 0, 0);
    QString label = cmd;
    for (const auto& s : kIlostatSeries)
        if (s.command == cmd)
            label = s.label;

    QJsonArray rows;
    QSet<QString> countries;
    int first_projected = 0; // the first year ILO projects; 0: none
    const QJsonArray data = result.data["data"].toArray();
    for (const auto& rv : data) {
        const QJsonObject r = rv.toObject();
        const QString country = r["COUNTRY"].toString(r["REF_AREA"].toString());
        const QString status = r["OBS_STATUS"].toString();
        const int year = r["TIME_PERIOD"].toString().toInt();
        if (status.contains(QLatin1String("Projection")) && (first_projected == 0 || year < first_projected))
            first_projected = year;
        countries.insert(country);
        rows.append(QJsonObject{{"date", r["TIME_PERIOD"]},
                                {"country", country},
                                {label, r["OBS_VALUE"]},
                                {"status", status},
                                {"source", r["SOURCE"]}});
    }
    if (rows.isEmpty()) {
        show_error(tr("No data returned — try a different country code or year range"));
        return;
    }
    const QString title =
        "ILO: " + label + " — " + (countries.size() == 1 ? *countries.cbegin() : asked.section(QLatin1Char(':'), 1));

    // Most countries report their own survey; for the world, regions and some countries ILO estimates.
    SeriesMeta meta;
    meta.units = tr("Percent");
    meta.frequency = tr("Annual");
    meta.value_column = label;
    if (first_projected > 0)
        meta.stats_cutoff = QDate(first_projected, 1, 1).addDays(-1);
    if (const int end = result.data["parameters"]["end_period"].toString().left(4).toInt(); end > 0)
        meta.requested_to = QDate(end, 12, 31);
    QStringList note{tr("Both sexes, age 15+")};
    for (const char* key : {"source", "note"})
        if (const QString text = result.data[QLatin1String(key)].toString(); !text.isEmpty())
            note << text;
    meta.note = note.join(QStringLiteral(" · "));
    set_series_meta(meta);
    display(rows, title, {"date", "country", label, "status", "source"});
    LOG_DEBUG("IlostatPanel", QString("Displayed %1 rows: %2").arg(rows.size()).arg(title));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void IlostatPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void IlostatPanel::retranslateUi() {
    if (series_lbl_)
        series_lbl_->setText(tr("SERIES"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    if (from_lbl_)
        from_lbl_->setText(tr("FROM"));
    if (to_lbl_)
        to_lbl_->setText(tr("TO"));
    if (country_edit_) {
        country_edit_->setPlaceholderText(tr("ISO-3 code…"));
        country_edit_->setToolTip(tr("ISO-3 country code, e.g. USA, GBR, DEU\n"
                                     "Multiple: CAN+USA+GBR\n"
                                     "World: X01 · All countries: ALL"));
    }
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

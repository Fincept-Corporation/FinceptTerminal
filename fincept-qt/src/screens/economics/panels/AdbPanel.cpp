// src/screens/economics/panels/AdbPanel.cpp
// ADB (Asian Development Bank) — Key Indicators Database (KIDB), SDMX API v5.
// No API key required. 14 Asia-Pacific economies, 4 dataflow categories.
// Commands: get_gdp, get_population, get_financial, get_trade,
//           get_multiple_indicators
// Response: { "data": [...], "metadata": {...}, "error": null }
// data[] rows (SDMX parsed): { "date": "YYYY", "value": 1.23, "unit": "Philippine Peso, billions",
//                              "status": "Provisional value" (when it is), "time_period": "YYYY", "series_key":
//                              "0.0.0", "indicator": "NGDP_XDC", "indicator_name": "GDP at current prices", "economy":
//                              "PHI", "economy_name": "Philippines" }
#include "screens/economics/panels/AdbPanel.h"

#include "core/logging/Logger.h"
#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/economics/EconomicsService.h"

#include <QCompleter>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QSet>
#include <QVBoxLayout>

namespace fincept::screens {
namespace {

static constexpr const char* kAdbScript = "adb_data.py";
static constexpr const char* kAdbSourceId = "adb";
static constexpr const char* kAdbColor = "#0072BC"; // ADB blue
} // namespace

struct AdbCategory {
    QString label;
    QString command;
    QString default_indicator;
    QString indicator_hint;
    bool uses_indicator;
    QString headline; ///< of a category with all its indicators: the one the cards describe
};

static const QList<AdbCategory> kAdbCategories = {
    {"GDP / National Accounts", "get_gdp", "NGDP_XDC", "e.g. NGDP_XDC, NGDPPC_XDC", true, {}},
    {"Population", "get_population", "LP_PE_NUM_MOP", "e.g. LP_PE_NUM_MOP", true, {}},
    {"Financial Indicators", "get_financial", "", "(all indicators)", false, {}},
    {"Trade Data", "get_trade", "", "(all indicators)", false, "TGB_XDC"}, // the trade balance
};

static const QList<QPair<QString, QString>> kEconomies = {
    {"Philippines (PHI)", "PHI"}, {"Singapore (SGP)", "SGP"},   {"Japan (JPN)", "JPN"},     {"China (CHN)", "CHN"},
    {"India (IND)", "IND"},       {"Korea (KOR)", "KOR"},       {"Thailand (THA)", "THA"},  {"Malaysia (MYS)", "MYS"},
    {"Indonesia (IDN)", "IDN"},   {"Vietnam (VNM)", "VNM"},     {"Hong Kong (HKG)", "HKG"}, {"Taiwan (TWN)", "TWN"},
    {"Australia (AUS)", "AUS"},   {"New Zealand (NZL)", "NZL"}, {"All Economies", "all"},
};

// Common GDP/National Accounts indicators (codes verified against the live KIDB DF_NA dataflow)
static const QList<QPair<QString, QString>> kAdbGdpIndicators = {
    {"GDP, current prices (NGDP_XDC)", "NGDP_XDC"},
    {"GDP, constant prices (NGDP_R_XDC)", "NGDP_R_XDC"},
    {"GDP growth, % annual (NGDP_R_PTX_PS)", "NGDP_R_PTX_PS"},
    {"GDP per capita (NGDPPC_XDC)", "NGDPPC_XDC"},
    {"GNI, current prices (NYG_XDC)", "NYG_XDC"},
    {"Gross fixed capital formation (NFI_XDC_PS)", "NFI_XDC_PS"},
    {"Exports of goods & services (NEGS_XDC_PS)", "NEGS_XDC_PS"},
    {"Imports of goods & services (NIGS_XDC_PS)", "NIGS_XDC_PS"},
    {"Government final consumption (NCGG_XDC)", "NCGG_XDC"},
    {"GDP, current US$ million (NY_GDP_MKTP_CD)", "NY_GDP_MKTP_CD"},
};

// ── Constructor ───────────────────────────────────────────────────────────────

AdbPanel::AdbPanel(QWidget* parent) : EconPanelBase(kAdbSourceId, kAdbColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &AdbPanel::on_result);
}

void AdbPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

// ── Controls ──────────────────────────────────────────────────────────────────

void AdbPanel::build_controls(QHBoxLayout* thl) {
    auto make_lbl = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    economy_combo_ = new QComboBox;
    for (const auto& e : kEconomies)
        add_choice(economy_combo_, e.first, e.second);
    economy_combo_->setMinimumHeight(26);
    economy_combo_->setMinimumWidth(165);

    category_combo_ = new QComboBox;
    for (const auto& c : kAdbCategories)
        add_choice(category_combo_, c.label);
    category_combo_->setMinimumHeight(26);
    category_combo_->setMinimumWidth(185);
    connect(category_combo_, &QComboBox::currentIndexChanged, this, &AdbPanel::on_category_changed);

    indicator_input_ = new QLineEdit;
    indicator_input_->setPlaceholderText(shown_text(kAdbCategories[0].indicator_hint));
    indicator_input_->setText(kAdbCategories[0].default_indicator);
    indicator_input_->setMinimumHeight(26);
    set_text_width(indicator_input_, 130);
    indicator_input_->setAccessibleName(tr("ADB indicator code"));
    // The curated KIDB indicator list existed but was never surfaced anywhere —
    // expose it as an inline completer (code and human label both match) so the
    // free-text field is discoverable instead of guess-only.
    {
        QStringList completions;
        QString tips;
        for (const auto& gi : kAdbGdpIndicators) {
            completions << gi.second;
            tips += shown_text(gi.first) + "\n";
        }
        auto* completer = new QCompleter(completions, indicator_input_);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        indicator_input_->setCompleter(completer);
        indicator_input_->setToolTip(tr("Common KIDB indicator codes:\n%1").arg(tips.trimmed()));
    }

    start_input_ = new QLineEdit;
    start_input_->setPlaceholderText(tr("Start year"));
    start_input_->setMinimumHeight(26);
    set_text_width(start_input_, 70);

    end_input_ = new QLineEdit;
    end_input_->setPlaceholderText(tr("End year"));
    end_input_->setMinimumHeight(26);
    set_text_width(end_input_, 70);

    thl->addWidget(economy_lbl_ = make_lbl(tr("ECONOMY")));
    thl->addWidget(economy_combo_);
    thl->addWidget(category_lbl_ = make_lbl(tr("CATEGORY")));
    thl->addWidget(category_combo_);
    thl->addWidget(indicator_lbl_ = make_lbl(tr("INDICATOR")));
    thl->addWidget(indicator_input_);
    thl->addWidget(from_lbl_ = make_lbl(tr("FROM")));
    thl->addWidget(start_input_);
    thl->addWidget(to_lbl_ = make_lbl(tr("TO")));
    thl->addWidget(end_input_);
}

void AdbPanel::on_category_changed(int index) {
    if (index < 0 || index >= kAdbCategories.size())
        return;
    const auto& cat = kAdbCategories[index];
    indicator_input_->setPlaceholderText(shown_text(cat.indicator_hint));
    indicator_input_->setText(cat.default_indicator);
    indicator_input_->setEnabled(cat.uses_indicator);
}

// ── Fetch ─────────────────────────────────────────────────────────────────────

void AdbPanel::on_fetch() {
    const int cat_idx = category_combo_->currentIndex();
    if (cat_idx < 0 || cat_idx >= kAdbCategories.size())
        return;
    const auto& cat = kAdbCategories[cat_idx];

    const QString economy = economy_combo_->currentData().toString();
    const QString indicator = indicator_input_->text().trimmed().toUpper();
    const QString start = start_input_->text().trimmed();
    const QString end = end_input_->text().trimmed();

    if (economy.isEmpty()) {
        show_empty(tr("Select an economy"));
        return;
    }
    if (cat.uses_indicator && indicator.isEmpty()) {
        show_empty(tr("Enter an indicator code (e.g. %1)").arg(cat.default_indicator));
        return;
    }

    // START / END are positional script arguments: END cannot be sent alone (it used to be dropped
    // silently).
    if (start.isEmpty() && !end.isEmpty()) {
        show_empty(tr("Enter a START period to use END"));
        return;
    }
    QStringList args;
    args << economy;
    if (cat.uses_indicator)
        args << indicator;
    if (!start.isEmpty())
        args << start;
    if (!start.isEmpty() && !end.isEmpty())
        args << end;

    show_loading(tr("Fetching ADB %1 for %2…").arg(shown_text(cat.label), economy));
    execute_query(kAdbSourceId, kAdbScript, cat.command, args,
                  "adb_" + cat.command + "_" + economy + "_" + indicator);
}

// ── Result ────────────────────────────────────────────────────────────────────

void AdbPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kAdbSourceId)
        return;

    if (!result.success) {
        // ADB uses "error" key at top level
        const QString err = result.error.isEmpty() ? result.data["error"].toString() : result.error;
        show_error(err.isEmpty() ? tr("Unknown error from ADB API") : err);
        return;
    }

    const QJsonArray raw = result.data["data"].toArray();

    // Tidy the SDMX rows: `time_period` duplicates `date` and `series_key` is a positional index
    // ("0.2.0") that means nothing to a user. One economy with several indicators (Financial / Trade)
    // gets a column per indicator, named with its unit; several economies keep a row each.
    QSet<QString> distinct_indicators;
    QSet<QString> distinct_economies;
    QSet<QString> distinct_units;
    bool has_status = false;
    for (const auto& rv : raw) {
        const QJsonObject r = rv.toObject();
        distinct_indicators.insert(r.value("indicator").toString());
        distinct_economies.insert(r.value("economy").toString());
        distinct_units.insert(r.value("unit").toString());
        has_status = has_status || r.contains("status");
    }
    const bool multi_indicator = distinct_indicators.size() > 1;
    const bool multi_economy = distinct_economies.size() > 1;
    const bool multi_unit = distinct_units.size() > 1;
    QJsonArray rows;
    for (const auto& rv : raw) {
        const QJsonObject r = rv.toObject();
        const QString name = r.value("indicator_name").toString(r.value("indicator").toString()).simplified();
        const QString unit = r.value("unit").toString();
        QJsonObject row;
        row["date"] = r.value("date");
        row["value"] = r.value("value");
        if (multi_economy)
            row["economy"] = r.value("economy_name").toString(r.value("economy").toString());
        if (multi_indicator) {
            row["indicator"] = name + (unit.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(unit));
            row["indicator_code"] = r.value("indicator"); // tells the series apart, not shown
        } else {
            if (multi_unit)
                row["unit"] = unit; // GDP of several economies: each in its own currency
            if (has_status)
                row["status"] = r.value("status").toString();
        }
        rows.append(row);
    }

    if (rows.isEmpty()) {
        // Check for error embedded in data field
        const QString emb_err = result.data["error"].toString();
        if (!emb_err.isEmpty()) {
            show_error(emb_err);
            return;
        }
        show_empty(tr("No data returned — try a different economy, indicator or date range"));
        return;
    }

    // What was asked for ("adb_<command>_<economy>_<indicator>"), whatever the controls say by now.
    const AdbCategory* cat = nullptr;
    QString economy;
    for (const auto& c : kAdbCategories) {
        const QString prefix = "adb_" + c.command + "_";
        if (request_id.startsWith(prefix)) {
            cat = &c;
            economy = request_id.mid(prefix.size()).section(QLatin1Char('_'), 0, 0);
        }
    }
    if (!cat)
        return;
    const QJsonObject first = raw.first().toObject();
    if (!multi_economy) {
        economy = first.value("economy_name").toString(economy);
    } else {
        for (const auto& e : kEconomies)
            if (e.second == economy)
                economy = e.first;
    }
    const QString indicator = first.value("indicator_name").toString().simplified();
    const QString title = "ADB: " + (multi_indicator || indicator.isEmpty() ? cat->label : indicator) + " — " + economy;

    SeriesMeta meta;
    meta.mixed_units = multi_unit;
    if (!multi_unit)
        meta.units = first.value("unit").toString();
    meta.requested_to = econ_table::period_end(result.data["metadata"].toObject().value("end_period").toString());
    QStringList order{QStringLiteral("date"), QStringLiteral("value")};
    if (multi_indicator && !multi_economy) {
        const auto columns =
            econ_table::columns_per_series(rows, QStringLiteral("date"), QStringLiteral("indicator_code"),
                                           QStringLiteral("indicator"), QStringLiteral("value"));
        if (!columns.rows.isEmpty()) {
            rows = columns.rows;
            order = {QStringLiteral("date")};
            meta.value_column = columns.names.value(cat->headline);
            if (!meta.value_column.isEmpty())
                order << meta.value_column;
            for (const auto& key : columns.keys)
                if (const QString column = columns.names.value(key); !order.contains(column))
                    order << column;
        }
    }
    // Cards need one series: a single indicator, or the one its category is known for.
    set_stats_visible((!multi_indicator && !multi_economy) || !meta.value_column.isEmpty());
    set_series_meta(meta);
    display(rows, title, order);
    LOG_DEBUG("AdbPanel", QString("Displayed %1 rows for %2").arg(rows.size()).arg(request_id));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void AdbPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void AdbPanel::retranslateUi() {
    if (economy_lbl_)
        economy_lbl_->setText(tr("ECONOMY"));
    if (category_lbl_)
        category_lbl_->setText(tr("CATEGORY"));
    if (indicator_lbl_)
        indicator_lbl_->setText(tr("INDICATOR"));
    if (from_lbl_)
        from_lbl_->setText(tr("FROM"));
    if (to_lbl_)
        to_lbl_->setText(tr("TO"));
    // indicator_input_ placeholder is a per-category hint (data), not re-applied.
    if (start_input_)
        start_input_->setPlaceholderText(tr("Start year"));
    if (end_input_)
        end_input_->setPlaceholderText(tr("End year"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

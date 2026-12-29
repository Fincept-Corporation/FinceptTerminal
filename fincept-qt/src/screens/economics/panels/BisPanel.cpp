// src/screens/economics/panels/BisPanel.cpp
// BIS SDMX API — statistical domains (dataflows), no API key required.
// Command: fetch_series <dataflow> <country> [start_year] [end_year]
//          (WS_CBPOL, WS_EER, WS_XRU, WS_TC, WS_DSR, WS_CREDIT_GAP, WS_SPP, WS_LONG_CPI)
// Response: { "success": true, "data": [...], "metadata": { "unit", "note", … } }
// data[] rows: { "date": "YYYY-MM", "value": 1.23, "series": "P.A.C", "name": "Credit-to-GDP gaps…" } —
// `series` is empty when the dataflow holds a single series, otherwise what is left of its key: the
// table then has a column per series and the cards describe the one the dataset is called after.
// The older get_* commands return raw SDMX-JSON (no flat rows) and some target dataflows BIS has
// retired (WS_LTINT / WS_STINT / WS_CRD / WS_HP), so they are not used here.
#include "screens/economics/panels/BisPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "core/market/MarketProfile.h"
#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QVBoxLayout>

#include <utility>

namespace fincept::screens {
namespace {

static constexpr const char* kBisScript = "bis_data.py";
static constexpr const char* kBisSourceId = "bis";
static constexpr const char* kBisColor = "#9D4EDD"; // purple
} // namespace

struct BisDataset {
    QString label;
    QString flow; ///< BIS dataflow
    QString country_hint;
    /// Of a dataflow with several series: the one the cards describe, then those drawn with it (same
    /// unit). Written as the end of the series key: "A" is the average rate of any currency.
    QStringList series;
    QString unit; ///< of those series, where the dataflow mixes units; empty: what the answer says
};

static const QList<BisDataset> kBisDatasets = {
    {"Central Bank Policy Rates", "WS_CBPOL", "e.g. US, GB, JP, XM", {}, {}},
    {"Effective Exchange Rates (nominal, broad)", "WS_EER", "e.g. US, GB, JP", {}, {}},
    {"Exchange Rates vs USD", "WS_XRU", "e.g. GB, JP, DE, AU", {"A", "E"}, {}},
    // Total credit, market value, adjusted for breaks: all non-financial borrowers, then households,
    // companies and government.
    {"Total Credit to Non-Financial Sector",
     "WS_TC",
     "e.g. US, CN, JP",
     {"C.A.M.770.A", "H.A.M.770.A", "N.A.M.770.A", "G.A.M.770.A"},
     "% of GDP"},
    // The private non-financial sector, then households and companies.
    {"Debt Service Ratios", "WS_DSR", "e.g. US, GB, DE", {"P", "H", "N"}, {}},
    {"Credit-to-GDP Gaps", "WS_CREDIT_GAP", "e.g. US, CN, JP", {"C"}, "Percentage points of GDP"},
    // Change from a year earlier, nominal then real.
    {"Selected Property Prices",
     "WS_SPP",
     "e.g. US, GB, DE, AU",
     {"N.771", "R.771"},
     "Percent, change from a year earlier"},
    {"Long Consumer Price Series", "WS_LONG_CPI", "e.g. US, GB, DE", {"771"}, "Percent, change from a year earlier"},
};

/// The country a dataset opens on: the user's own. The euro area has one policy rate ("XM", the
/// ECB's), and the dollar has no rate against itself.
static QString bis_default_country(const QString& flow) {
    const QString home = core::market::data_country();
    if (flow == QLatin1String("WS_CBPOL") && core::market::currency_of_country(home) == QLatin1String("EUR"))
        return QStringLiteral("XM");
    if (flow == QLatin1String("WS_XRU") && home == QLatin1String("US"))
        return QStringLiteral("GB");
    return home;
}

// ── Constructor ───────────────────────────────────────────────────────────────

BisPanel::BisPanel(QWidget* parent) : EconPanelBase(kBisSourceId, kBisColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &BisPanel::on_result);
}

void BisPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

// ── Controls ──────────────────────────────────────────────────────────────────

void BisPanel::build_controls(QHBoxLayout* thl) {
    auto make_lbl = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    dataset_combo_ = new QComboBox;
    for (const auto& d : kBisDatasets)
        add_choice(dataset_combo_, d.label);
    dataset_combo_->setMinimumHeight(26);
    dataset_combo_->setMinimumWidth(230);
    connect(dataset_combo_, &QComboBox::currentIndexChanged, this, &BisPanel::on_dataset_changed);

    country_input_ = new QLineEdit;
    country_input_->setPlaceholderText(tr("Country code"));
    country_input_->setText(country_default_ = bis_default_country(kBisDatasets.first().flow));
    country_input_->setMinimumHeight(26);
    set_text_width(country_input_, 70);

    start_input_ = new QLineEdit;
    start_input_->setPlaceholderText(tr("Start year"));
    start_input_->setMinimumHeight(26);
    set_text_width(start_input_, 70);

    end_input_ = new QLineEdit;
    end_input_->setPlaceholderText(tr("End year"));
    end_input_->setMinimumHeight(26);
    set_text_width(end_input_, 70);

    thl->addWidget(dataset_lbl_ = make_lbl(tr("DATASET")));
    thl->addWidget(dataset_combo_);
    thl->addWidget(country_lbl_ = make_lbl(tr("COUNTRY")));
    thl->addWidget(country_input_);
    thl->addWidget(from_lbl_ = make_lbl(tr("FROM")));
    thl->addWidget(start_input_);
    thl->addWidget(to_lbl_ = make_lbl(tr("TO")));
    thl->addWidget(end_input_);
}

void BisPanel::on_dataset_changed(int index) {
    if (index < 0 || index >= kBisDatasets.size())
        return;
    const auto& ds = kBisDatasets[index];
    country_input_->setPlaceholderText(shown_text(ds.country_hint));
    // If user hasn't typed anything custom, fill in default
    const bool untouched = country_input_->text().isEmpty() || country_input_->text() == country_default_;
    country_default_ = bis_default_country(ds.flow);
    if (untouched)
        country_input_->setText(country_default_);
}

// ── Fetch ─────────────────────────────────────────────────────────────────────

void BisPanel::on_fetch() {
    const int idx = dataset_combo_->currentIndex();
    if (idx < 0 || idx >= kBisDatasets.size())
        return;
    const auto& ds = kBisDatasets[idx];

    const QString country = country_input_->text().trimmed().toUpper();
    const QString start = start_input_->text().trimmed();
    const QString end = end_input_->text().trimmed();

    if (country.isEmpty()) {
        show_empty(tr("Enter a country code (e.g. US, GB, JP)"));
        return;
    }

    // CLI: fetch_series <dataflow> <country> [start_year] [end_year] — positional, so END cannot be
    // sent without START (it used to be dropped silently).
    if (start.isEmpty() && !end.isEmpty()) {
        show_empty(tr("Enter a START period to use END"));
        return;
    }
    QStringList args{ds.flow, country};
    if (!start.isEmpty())
        args << start;
    if (!start.isEmpty() && !end.isEmpty())
        args << end;

    show_loading(tr("Fetching BIS %1…").arg(shown_text(ds.label)));
    // Dataflow names hold underscores, so the parts are set apart by colons.
    execute_query(kBisSourceId, kBisScript, "fetch_series", args,
                  QStringLiteral("bis_%1:%2:%3").arg(ds.flow, country, end));
}

// ── Result ────────────────────────────────────────────────────────────────────

void BisPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kBisSourceId)
        return;

    if (!result.success) {
        show_error(result.error);
        return;
    }

    // What was asked for ("bis_<dataflow>:<country>:<end>"), whatever the controls say by now.
    const QStringList asked = request_id.mid(4).split(QLatin1Char(':'));
    const BisDataset* found = nullptr;
    for (const auto& d : kBisDatasets)
        if (d.flow == asked.value(0))
            found = &d;
    if (!found)
        return;

    const QJsonArray raw = result.data["data"].toArray();
    if (raw.isEmpty()) {
        show_empty(tr("No data returned — try a different country or date range"));
        return;
    }

    const QJsonObject about = result.data["metadata"].toObject();
    SeriesMeta meta;
    meta.units = found->unit.isEmpty() ? about["unit"].toString() : found->unit;
    meta.note = about["note"].toString();
    meta.requested_to = econ_table::period_end(asked.value(2));
    const QString title = QStringLiteral("BIS: %1 — %2").arg(found->label, asked.value(1));

    // A column per series: total credit alone is 25 series of 300 quarters.
    offload(
        [raw]() {
            return econ_table::columns_per_series(raw, QStringLiteral("date"), QStringLiteral("series"),
                                                  QStringLiteral("name"), QStringLiteral("value"));
        },
        [this, raw, meta, title, wanted = found->series, request_id](const econ_table::Columns& columns) {
            SeriesMeta described = meta;
            QJsonArray rows = columns.rows;
            QStringList order{QStringLiteral("date")};
            const bool one_series = columns.keys.isEmpty(); // no row names its series
            if (one_series) {
                for (const auto& rv : raw) {
                    const QJsonObject r = rv.toObject();
                    rows.append(QJsonObject{{"date", r["date"]}, {"value", r["value"]}});
                }
            } else if (rows.isEmpty()) {
                rows = raw; // two figures for one date and series: shown as they came
            } else {
                const QStringList together = columns.pick(wanted);
                if (!together.isEmpty()) {
                    described.value_column = together.first();
                    if (together.size() > 1)
                        described.chart_columns = together;
                    order << together;
                }
                for (const auto& key : columns.keys)
                    if (const QString column = columns.names.value(key); !order.contains(column))
                        order << column;
            }
            // Without the dataset's own series the cards would describe any of the others.
            set_stats_visible(one_series || !described.value_column.isEmpty());
            set_series_meta(described);
            display(rows, title, order);
            LOG_DEBUG("BisPanel", QString("Displayed %1 rows for %2").arg(rows.size()).arg(request_id));
        });
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void BisPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void BisPanel::retranslateUi() {
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("DATASET"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    if (from_lbl_)
        from_lbl_->setText(tr("FROM"));
    if (to_lbl_)
        to_lbl_->setText(tr("TO"));
    // country_input_ placeholder is replaced with a per-dataset hint (data) on
    // selection, so it is not re-applied here.
    if (start_input_)
        start_input_->setPlaceholderText(tr("Start year"));
    if (end_input_)
        end_input_->setPlaceholderText(tr("End year"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

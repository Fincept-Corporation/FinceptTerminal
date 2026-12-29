// src/screens/economics/panels/ImfPanel.cpp
// IMF DataMapper panel — nested pivot {values.INDICATOR.COUNTRY.YEAR}
#include "screens/economics/panels/ImfPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "screens/economics/panels/EconComparable.h"
#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/economics/EconomicsService.h"

#include <QDate>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QVBoxLayout>

namespace fincept::screens {
namespace {

static constexpr const char* kImfScript = "imf_datamapper_data.py";
static constexpr const char* kImfSourceId = "imf";
static constexpr const char* kImfColor = "#3B82F6"; // blue

// Curated indicator list: display name → IMF DataMapper code. Every code is in the live
// DataMapper /indicators list (checked 2026-11). WEO codes the DataMapper does not serve
// (PCPIE, GGR_NGDP, NID_NGDP, NGSD_NGDP, TM_RPCH, TX_RPCH, TT) always came back without "values".
static const QList<QPair<QString, QString>> kImfIndicators = {
    {"Real GDP Growth (%)", "NGDP_RPCH"},
    {"Nominal GDP (USD billions)", "NGDPD"},
    {"GDP per capita (USD)", "NGDPDPC"},
    {"GDP, PPP (intl $ billions)", "PPPGDP"},
    {"GDP per capita, PPP (intl $)", "PPPPC"},
    {"Inflation, End of Period (%)", "PCPIEPCH"},
    {"Inflation, Average (%)", "PCPIPCH"},
    {"Unemployment Rate (%)", "LUR"},
    {"Current Account Balance (USD billions)", "BCA"},
    {"Current Account Balance (% GDP)", "BCA_NGDPD"},
    {"General Gov. Gross Debt (% GDP)", "GGXWDG_NGDP"},
    {"General Gov. Net Lending (% GDP)", "GGXCNL_NGDP"},
    {"Government Revenue (% GDP)", "rev"},
    {"Government Expenditure (% GDP)", "exp"},
    {"Government Primary Balance (% GDP)", "pb"},
    {"Population (millions)", "LP"},
};

// Not from the World Economic Outlook but from the IMF's history of public finances: no projections.
static const QStringList kImfPublicFinances = {"rev", "exp", "pb"};

// Curated country list
static const QList<QPair<QString, QString>> kImfCountries = {
    {"All Countries", ""}, {"United States", "USA"},  {"China", "CHN"},       {"Japan", "JPN"},
    {"Germany", "DEU"},    {"United Kingdom", "GBR"}, {"France", "FRA"},      {"India", "IND"},
    {"Brazil", "BRA"},     {"Canada", "CAN"},         {"South Korea", "KOR"}, {"Australia", "AUS"},
    {"Russia", "RUS"},     {"Mexico", "MEX"},         {"Indonesia", "IDN"},   {"Saudi Arabia", "SAU"},
    {"Turkey", "TUR"},     {"Netherlands", "NLD"},    {"Switzerland", "CHE"}, {"Argentina", "ARG"},
    {"Italy", "ITA"},      {"Spain", "ESP"},          {"Hong Kong", "HKG"},   {"Taiwan", "TWN"},
    {"Vietnam", "VNM"},    {"Singapore", "SGP"},      {"Malaysia", "MYS"},
};

} // namespace

// ── Constructor ───────────────────────────────────────────────────────────────

ImfPanel::ImfPanel(QWidget* parent) : EconPanelBase(kImfSourceId, kImfColor, parent) {

    auto* main = new QHBoxLayout(this);
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);

    // Left: indicator list
    auto* left = new QWidget(this);
    left->setFixedWidth(240);
    left->setStyleSheet(sidebar_style());
    auto* lvl = new QVBoxLayout(left);
    lvl->setContentsMargins(0, 0, 0, 0);
    lvl->setSpacing(0);

    indicator_hdr_ = new QLabel(tr("IMF INDICATOR"));
    indicator_hdr_->setStyleSheet(section_lbl_style() + section_hdr_style());
    lvl->addWidget(indicator_hdr_);

    indicator_search_ = new QLineEdit;
    indicator_search_->setPlaceholderText(tr("Filter indicators…"));
    indicator_search_->setStyleSheet(search_input_style());
    mark_local_input(indicator_search_); // filters the list: not part of the query
    connect(indicator_search_, &QLineEdit::textChanged, this, &ImfPanel::on_indicator_filter);
    lvl->addWidget(indicator_search_);

    indicator_list_ = new QListWidget;
    indicator_list_->setStyleSheet(list_style());
    for (const auto& pair : kImfIndicators)
        add_choice(indicator_list_, pair.first, pair.second);
    indicator_list_->setCurrentRow(0);
    lvl->addWidget(indicator_list_, 1);

    main->addWidget(left);

    auto* right = new QWidget(this);
    main->addWidget(right, 1);
    build_base_ui(right);

    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &ImfPanel::on_result);
}

// ── Activate ──────────────────────────────────────────────────────────────────

void ImfPanel::activate() {
    // Nothing to prepare: the results pane loads the selected indicator on show.
}

// ── Controls ──────────────────────────────────────────────────────────────────

void ImfPanel::build_controls(QHBoxLayout* thl) {
    country_lbl_ = new QLabel(tr("COUNTRY"));
    country_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));
    country_combo_ = new QComboBox;
    for (const auto& pair : kImfCountries)
        add_choice(country_combo_, pair.first, pair.second);
    country_combo_->setMinimumHeight(26);
    country_combo_->setMinimumWidth(140);
    // Default: the user's own country — a series with a chart and stat cards; "All Countries" stays
    // available, and is what a country outside this short list starts with.
    country_combo_->setCurrentIndex(qMax(0, country_combo_->findData(core::market::data_country_iso3())));
    thl->addWidget(country_lbl_);
    thl->addWidget(country_combo_);
}

// ── Fetch ─────────────────────────────────────────────────────────────────────

void ImfPanel::on_fetch() {
    auto* ind_item = indicator_list_->currentItem();
    if (!ind_item) {
        show_empty(tr("Select an indicator"));
        return;
    }

    const QString code = ind_item->data(Qt::UserRole).toString();
    const QString country = country_combo_->currentData().toString();

    show_loading(tr("Fetching IMF DataMapper data…"));
    execute_query(kImfSourceId, kImfScript, "data", {code},
                  "imf_data_" + code + "_" + country);
}

// ── Result ────────────────────────────────────────────────────────────────────

void ImfPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kImfSourceId)
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    if (request_id.startsWith("imf_data_")) {
        // Response: {values: {CODE: {COUNTRY: {YEAR: value}}}}
        const QJsonObject values = result.data["values"].toObject();
        if (values.isEmpty()) {
            show_error(tr("No data in response"));
            return;
        }

        // Take the indicator / country from the request id ("imf_data_<code>_<country>"; the code
        // itself contains underscores, the country never does) rather than from the widgets: the
        // user may have clicked another indicator while this request was in flight, which used to
        // look the data up under the wrong code ("No data" / wrong title).
        const QString tail = request_id.mid(QStringLiteral("imf_data_").size());
        const int cut = tail.lastIndexOf(QLatin1Char('_'));
        const QString code = cut > 0 ? tail.left(cut) : values.keys().first();
        const QString country = cut > 0 ? tail.mid(cut + 1) : QString();

        QString indicator_name = code;
        for (const auto& pair : kImfIndicators)
            if (pair.second == code)
                indicator_name = pair.first;
        QString country_name = country;
        for (const auto& pair : kImfCountries)
            if (pair.second == country)
                country_name = pair.first;

        const QJsonArray rows = flatten_pivot(values, code, country);
        const QString title = indicator_name + (country.isEmpty() ? tr(" — All Countries") : " — " + country_name);
        // "All Countries" produces a wide cross-section (one row per country,
        // one column per year). LATEST/CHANGE/MIN/MAX/AVG would then be computed
        // over an arbitrary single year column across unrelated countries — hide
        // them rather than show a number nobody can interpret.
        set_stats_visible(!country.isEmpty());
        // DataMapper serves the World Economic Outlook, whose current and future years are IMF
        // projections, not observations. They stay in the table (flagged) but never become "LATEST".
        SeriesMeta meta;
        meta.frequency = tr("Annual");
        if (kImfPublicFinances.contains(code)) {
            meta.source = tr("IMF — Public Finances in Modern History (DataMapper)");
        } else {
            const int first_projection = econ_table::weo_first_projection_year(QDate::currentDate());
            meta.stats_cutoff = QDate(first_projection - 1, 12, 31);
            meta.note = tr("Years from %1 on are IMF WEO projections").arg(first_projection);
        }
        const int open = static_cast<int>(indicator_name.lastIndexOf(QLatin1Char('(')));
        if (open > 0 && indicator_name.endsWith(QLatin1Char(')')))
            meta.units = indicator_name.mid(open + 1, indicator_name.size() - open - 2);
        if (country.isEmpty()) // the table shows ten years; COMPARE asks for five and ten years ago
            meta.history = econ_table::yearly_history(values[code].toObject());
        set_series_meta(meta);
        display(rows, title);
        LOG_DEBUG("ImfPanel", QString("Displayed %1 rows").arg(rows.size()));
    }
}

QJsonArray ImfPanel::flatten_pivot(const QJsonObject& values, const QString& indicator_code,
                                   const QString& country_filter) const {
    const QJsonObject by_country = values[indicator_code].toObject();
    QJsonArray rows;

    // Collect all years across all countries for sorting
    // If country_filter is set, only include that country
    const QStringList countries = country_filter.isEmpty() ? by_country.keys() : QStringList{country_filter};

    // Collect all years
    QSet<QString> year_set;
    for (const auto& c : countries) {
        for (const auto& y : by_country[c].toObject().keys())
            year_set.insert(y);
    }
    QStringList years = year_set.values();
    std::sort(years.begin(), years.end());

    // WEO: the current year and later are projections.
    const int first_projection_year = econ_table::weo_first_projection_year(QDate::currentDate());
    if (country_filter.isEmpty()) {
        // Wide format: one row per country, columns = years (last 10). Projection years are marked
        // in the column header ("2027 (proj.)") so they can't be read as reported data.
        const QStringList recent_years = years.mid(qMax(0, years.size() - 10));
        for (const auto& c : countries) {
            const QJsonObject y_map = by_country[c].toObject();
            QJsonObject row;
            row["country"] = c;
            for (const auto& y : recent_years) {
                const QJsonValue v = y_map[y];
                const QString col = y.toInt() >= first_projection_year ? tr("%1 (proj.)").arg(y) : y;
                row[col] = v.isNull() ? QJsonValue() : v;
            }
            rows.append(row);
        }
    } else {
        // Long format: one row per year for selected country.
        // `years` is already sorted ascending, and rows carrying no observation
        // are dropped entirely (never emitted as 0) so gaps stay gaps.
        const QJsonObject y_map = by_country[country_filter].toObject();
        for (const auto& y : years) {
            const QJsonValue v = y_map[y];
            if (v.isNull() || v.isUndefined())
                continue;
            QJsonObject row;
            row["year"] = y;
            row["value"] = v;
            row["status"] = y.toInt() >= first_projection_year ? tr("IMF projection") : tr("Actual / estimate");
            rows.append(row);
        }
    }
    return rows;
}

void ImfPanel::on_indicator_filter(const QString& text) {
    filter_list(indicator_list_, text);
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void ImfPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void ImfPanel::retranslateUi() {
    if (indicator_hdr_)
        indicator_hdr_->setText(tr("IMF INDICATOR"));
    if (indicator_search_)
        indicator_search_->setPlaceholderText(tr("Filter indicators…"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

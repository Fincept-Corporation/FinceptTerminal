// src/screens/economics/panels/UnescoPanel.cpp
// UNESCO UIS (Institute for Statistics) — No API key required.
//
// Primary command: fetch <indicator_code> <country_code> [start_year] [end_year]
//   Response: { "success": true,
//               "data": [{"date": "2022", "value": 95.2}],
//               "metadata": {"indicator": "GER.1", "indicator_name": "Gross enrolment ratio, …(%)",
//                            "unit": "%", "country": "USA", "source": "UNESCO UIS"} }
//
// list_indicators command (the UIS /definitions/indicators body, passed through):
//   Response: { "success": true, "data": [{"indicatorCode": "GER.1", "name": "...",
//               "theme": "EDUCATION" | "SCIENCE_TECHNOLOGY_INNOVATION" | "CULTURE" | ..., ...}] }
//
// education_overview [country_codes...]:
//   Response: { "success": true, "data": { ... complex nested object ... } }
//   — we use fetch for simplicity, education_overview as fallback overview
#include "screens/economics/panels/UnescoPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/economics/EconomicsService.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QSplitter>
#include <QVBoxLayout>

#include <utility>

namespace fincept::screens {
namespace {

static constexpr const char* kUnescoScript = "unesco_data.py";
static constexpr const char* kUnescoSourceId = "unesco";
static constexpr const char* kUnescoColor = "#00ACC1"; // cyan
} // namespace

// Curated preset indicators per theme — used before live list loads
struct UnescoIndicatorDef {
    QString name;
    QString code;
};

static const QList<UnescoIndicatorDef> kEducationIndicators = {
    {"Gross Enrolment Ratio, Primary", "GER.1"},
    {"Gross Enrolment Ratio, Secondary", "GER.2T3"},
    {"Gross Enrolment Ratio, Tertiary", "GER.5T8"},
    {"Total Net Enrolment Rate, Primary", "NERT.1.CP"},
    {"Total Net Enrolment Rate, Lower Secondary", "NERT.2.CP"},
    {"Youth Literacy Rate (15-24)", "LR.AG15T24"},
    {"Adult Literacy Rate (15+)", "LR.AG15T99"},
    {"Out-of-School Rate, Primary", "ROFST.1.CP"},
    {"Out-of-School Rate, Lower Secondary", "ROFST.2.CP"},
    {"Government Expenditure on Education (% GDP)", "XGDP.FSGOV"},
    {"Pupil-Teacher Ratio, Primary", "PTRHC.1"},
    {"Trained Teachers, Primary (%)", "TRTP.1"},
    {"Completion Rate, Primary", "CR.1"},
    {"Completion Rate, Lower Secondary", "CR.2"},
};

// The institute has no patents, journal articles, high-tech exports, museums, films or books.
static const QList<UnescoIndicatorDef> kScienceIndicators = {
    {"R&D Expenditure (% GDP)", "EXPGDP.TOT"},
    {"Researchers per million inhabitants (FTE)", "RESDEN.INHAB.TFTE"},
    {"Researchers per million inhabitants (headcount)", "RESDEN.INHAB.THC"},
    {"R&D by Business Enterprises (% GDP)", "EXPGDP.SP.BUSENTSP"},
    {"R&D by Higher Education (% GDP)", "EXPGDP.SP.HIEDUSP"},
    {"R&D by Government (% GDP)", "EXPGDP.SP.GOVSP"},
};

static const QList<UnescoIndicatorDef> kCultureIndicators = {
    {"Cultural Employment (% total employment)", "CE.RA.CULOCC1.1.O.CULIND1.1.OV.ILOSTAT.1"},
    {"Cultural Occupations (% total employment)", "CE.RA.CULOCC1.1.OV.ILOSTAT.1"},
    {"Heritage Expenditure per Capita (PPP$ 2017)", "HEXPCSTPPPCAP.HER"},
    {"Indoor Cinemas", "220174"},
};

// ── Constructor ───────────────────────────────────────────────────────────────

UnescoPanel::UnescoPanel(QWidget* parent) : EconPanelBase(kUnescoSourceId, kUnescoColor, parent) {

    // Outer layout: left selector | right base UI
    auto* main = new QHBoxLayout(this);
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);

    // Left: theme + indicator selector
    auto* left = new QWidget(this);
    left->setFixedWidth(210);
    left->setStyleSheet(sidebar_style());
    auto* lvl = new QVBoxLayout(left);
    lvl->setContentsMargins(0, 0, 0, 0);
    lvl->setSpacing(0);

    // Theme header
    auto* theme_hdr = new QWidget(this);
    theme_hdr->setStyleSheet(section_hdr_style());
    theme_hdr->setMinimumHeight(32);
    auto* thl = new QHBoxLayout(theme_hdr);
    thl->setContentsMargins(8, 0, 8, 0);
    theme_lbl_ = new QLabel(tr("THEME"));
    theme_lbl_->setStyleSheet(ctrl_label_style()); // sidebar: outside the panel_style() container
    theme_combo_ = new QComboBox;
    theme_combo_->addItem(tr("Education"), "education");
    theme_combo_->addItem(tr("Science & Tech"), "science");
    theme_combo_->addItem(tr("Culture"), "culture");
    theme_combo_->setMinimumHeight(22);
    connect(theme_combo_, &QComboBox::currentIndexChanged, this, &UnescoPanel::on_theme_changed);
    thl->addWidget(theme_lbl_);
    thl->addWidget(theme_combo_, 1);
    lvl->addWidget(theme_hdr);

    // Indicator search
    indicator_search_ = new QLineEdit;
    indicator_search_->setPlaceholderText(tr("Filter indicators…"));
    indicator_search_->setStyleSheet(search_input_style());
    mark_local_input(indicator_search_); // filters the list: not part of the query
    indicator_search_->setMinimumHeight(28);
    connect(indicator_search_, &QLineEdit::textChanged, this, &UnescoPanel::on_indicator_filter);
    lvl->addWidget(indicator_search_);

    // Indicator list
    indicator_list_ = new QListWidget;
    indicator_list_->setStyleSheet(list_style());
    indicator_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    lvl->addWidget(indicator_list_, 1);

    main->addWidget(left);

    // Right: base UI (toolbar + stat cards + table)
    auto* right = new QWidget(this);
    right->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    build_base_ui(right);
    main->addWidget(right, 1);

    // Populate initial indicator list
    on_theme_changed(0);

    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &UnescoPanel::on_result);
}

void UnescoPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
    // Replace the curated fallback list with the live UIS indicator catalogue
    // once per session. load_indicators() existed but was never called, so the
    // `unesco_list_indicators` branch in on_result() was unreachable and the
    // panel could only ever offer the ~26 hard-coded presets.
    if (!indicators_loaded_)
        load_indicators();
}

// ── Controls ──────────────────────────────────────────────────────────────────

void UnescoPanel::build_controls(QHBoxLayout* thl) {
    auto make_lbl = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    country_input_ = new QLineEdit;
    country_input_->setPlaceholderText(tr("Country (e.g. USA, GBR, IND)"));
    country_input_->setText(core::market::data_country_iso3());
    country_input_->setMinimumHeight(26);
    set_text_width(country_input_, 140);

    start_input_ = new QLineEdit;
    start_input_->setPlaceholderText(tr("Start year"));
    start_input_->setMinimumHeight(26);
    set_text_width(start_input_, 70);

    end_input_ = new QLineEdit;
    end_input_->setPlaceholderText(tr("End year"));
    end_input_->setMinimumHeight(26);
    set_text_width(end_input_, 70);

    thl->addWidget(country_lbl_ = make_lbl(tr("COUNTRY")));
    thl->addWidget(country_input_);
    thl->addWidget(from_lbl_ = make_lbl(tr("FROM")));
    thl->addWidget(start_input_);
    thl->addWidget(to_lbl_ = make_lbl(tr("TO")));
    thl->addWidget(end_input_);
}

// Repopulate the indicator list from the live UIS catalogue for the given
// theme index. Returns false (leaving the list untouched) when the catalogue
// has nothing for that theme, so the curated presets stay in place.
bool UnescoPanel::populate_indicators_from_records(int theme_index, const QString& keep_code) {
    if (all_records_.isEmpty())
        return false;
    static const char* kThemeKeys[] = {"EDUCATION", "SCIENCE", "CULTURE"};
    const QString theme_key =
        QLatin1String(kThemeKeys[(theme_index >= 0 && theme_index < 3) ? theme_index : 0]);

    QList<IndicatorDef> found;
    for (const auto& v : std::as_const(all_records_)) {
        const auto obj = v.toObject();
        if (!obj["theme"].toString().contains(theme_key, Qt::CaseInsensitive))
            continue;
        const QString id = obj["indicatorCode"].toString();
        if (id.isEmpty())
            continue;
        found.append({obj["name"].toString(id), id});
    }
    if (found.isEmpty())
        return false;

    current_indicators_ = found;
    // The live catalogue has thousands of indicators; filling the list with repaints on held the
    // window for about a second. Paint once, after the last row.
    indicator_list_->setUpdatesEnabled(false);
    indicator_list_->clear();
    int restore_row = -1;
    for (int i = 0; i < found.size(); ++i) {
        auto* item = new QListWidgetItem(found[i].name);
        item->setData(Qt::UserRole, found[i].code);
        item->setToolTip(found[i].code);
        indicator_list_->addItem(item);
        if (!keep_code.isEmpty() && found[i].code == keep_code)
            restore_row = i;
    }
    indicator_list_->setUpdatesEnabled(true);
    indicator_list_->setCurrentRow(restore_row >= 0 ? restore_row : 0);
    // Re-apply any active text filter to the freshly built list.
    on_indicator_filter(indicator_search_->text());
    return true;
}

void UnescoPanel::on_theme_changed(int index) {
    // Prefer the live catalogue once it has loaded.
    if (populate_indicators_from_records(index, QString()))
        return;

    current_indicators_.clear();
    indicator_list_->clear();
    indicator_search_->clear();

    QList<UnescoIndicatorDef> list;
    if (index == 0)
        list = kEducationIndicators;
    else if (index == 1)
        list = kScienceIndicators;
    else
        list = kCultureIndicators;

    for (const auto& ind : list) {
        current_indicators_.append({ind.name, ind.code});
        auto* item = add_choice(indicator_list_, ind.name, ind.code);
        item->setToolTip(ind.code + " — " + item->text());
    }

    if (indicator_list_->count() > 0)
        indicator_list_->setCurrentRow(0);
}

void UnescoPanel::on_indicator_filter(const QString& text) {
    for (int i = 0; i < indicator_list_->count(); ++i) {
        auto* item = indicator_list_->item(i);
        const bool match = text.isEmpty() || item->text().contains(text, Qt::CaseInsensitive) ||
                           english_text(item).contains(text, Qt::CaseInsensitive) ||
                           item->data(Qt::UserRole).toString().contains(text, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void UnescoPanel::load_indicators() {
    // Fetch live indicator list from API — fires once per session
    indicators_loaded_ = true;
    services::EconomicsService::instance().execute(kUnescoSourceId, kUnescoScript, "list_indicators", {},
                                                   "unesco_list_indicators");
}

// ── Fetch ─────────────────────────────────────────────────────────────────────

void UnescoPanel::on_fetch() {
    const auto* sel_item = indicator_list_->currentItem();
    if (!sel_item) {
        show_empty(tr("Select an indicator from the list"));
        return;
    }
    const QString indicator_code = sel_item->data(Qt::UserRole).toString();
    const QString country = country_input_->text().trimmed().toUpper();
    const QString start = start_input_->text().trimmed();
    const QString end = end_input_->text().trimmed();

    if (country.isEmpty()) {
        show_empty(tr("Enter a 3-letter country code (e.g. %1)").arg(core::market::data_country_iso3()));
        return;
    }

    // START / END are positional script arguments: END cannot be sent alone (it used to be dropped
    // silently).
    if (start.isEmpty() && !end.isEmpty()) {
        show_empty(tr("Enter a START period to use END"));
        return;
    }
    QStringList args = {indicator_code, country};
    if (!start.isEmpty())
        args << start;
    if (!start.isEmpty() && !end.isEmpty())
        args << end;

    show_loading(tr("Fetching UNESCO: %1 for %2…").arg(sel_item->text(), country));
    execute_query(kUnescoSourceId, kUnescoScript, "fetch", args,
                  "unesco_fetch_" + indicator_code + ":" + country + ":" + end);
}

// ── Result ────────────────────────────────────────────────────────────────────

void UnescoPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kUnescoSourceId)
        return;

    // Handle live indicator list load
    if (request_id == "unesco_list_indicators") {
        // data: [{"indicatorCode": "GER.1", "name": "...", "theme": "EDUCATION"}, ...]
        if (!result.success)
            return; // keep the curated preset list as the fallback
        const QJsonArray records = result.data["data"].toArray();
        if (records.isEmpty())
            return;

        all_records_ = records;
        // Remember what the user had selected so a background catalogue load
        // doesn't silently move their selection.
        const QString keep_code =
            indicator_list_->currentItem() ? indicator_list_->currentItem()->data(Qt::UserRole).toString() : QString();
        populate_indicators_from_records(theme_combo_->currentIndex(), keep_code);
        return;
    }

    if (!request_id.startsWith("unesco_fetch_"))
        return;

    if (!result.success) {
        show_error(result.error);
        return;
    }

    QJsonArray rows = result.data["data"].toArray();

    if (rows.isEmpty()) {
        show_empty(tr("No data found for this indicator and country\n"
                      "Try a different country code or check the indicator is available"));
        return;
    }

    // The answer names the indicator, its unit and the country; what was asked for
    // ("unesco_fetch_<indicator>:<country>:<end>") is the fallback.
    const QStringList asked = request_id.mid(13).split(QLatin1Char(':'));
    const QJsonObject about = result.data["metadata"].toObject();
    const QString title = "UNESCO: " + about["indicator_name"].toString(asked.value(0)) + " — " +
                          about["country"].toString(asked.value(1));
    SeriesMeta meta;
    meta.units = about["unit"].toString();
    meta.frequency = QStringLiteral("Annual");
    meta.requested_to = econ_table::period_end(asked.value(2));
    set_series_meta(meta);
    display(rows, title);

    LOG_DEBUG("UnescoPanel", QString("Displayed %1 data points for %2").arg(rows.size()).arg(request_id));
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void UnescoPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void UnescoPanel::retranslateUi() {
    if (theme_lbl_)
        theme_lbl_->setText(tr("THEME"));
    if (theme_combo_ && theme_combo_->count() >= 3) {
        theme_combo_->setItemText(0, tr("Education"));
        theme_combo_->setItemText(1, tr("Science & Tech"));
        theme_combo_->setItemText(2, tr("Culture"));
    }
    if (indicator_search_)
        indicator_search_->setPlaceholderText(tr("Filter indicators…"));
    if (country_lbl_)
        country_lbl_->setText(tr("COUNTRY"));
    if (from_lbl_)
        from_lbl_->setText(tr("FROM"));
    if (to_lbl_)
        to_lbl_->setText(tr("TO"));
    if (country_input_)
        country_input_->setPlaceholderText(tr("Country (e.g. USA, GBR, IND)"));
    if (start_input_)
        start_input_->setPlaceholderText(tr("Start year"));
    if (end_input_)
        end_input_->setPlaceholderText(tr("End year"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

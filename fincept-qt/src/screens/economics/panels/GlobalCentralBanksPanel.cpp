// src/screens/economics/panels/GlobalCentralBanksPanel.cpp
// Global Central Banks — fourteen central banks, no API key for any of them.
//
// Every script and command answers in its own shape: CentralBankAnswer.h turns an answer into rows with
// plain names and units; kBanks says which series a menu entry's title promises.
#include "screens/economics/panels/GlobalCentralBanksPanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "screens/economics/panels/CentralBankAnswer.h"
#include "services/economics/EconomicsService.h"

#include <QDate>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QList>

namespace fincept::screens {
namespace {

static constexpr const char* kGlobalCentralBanksSourceId = "global_cb";
static constexpr const char* kGlobalCentralBanksColor = "#6366F1"; // indigo
} // namespace

// ── Per-bank descriptor ──────────────────────────────────────────────────────

struct CbSeries {
    QString label;
    QString command;
    QString value_column{}; // code of the series the cards describe; empty: the answer's only one
    bool all_lines = false; // draw every series in that one's unit (a curve, a corridor)
    QString value_label{};  // short words for it where the bank's own title is long
};

struct CbBank {
    QString label;      // display name
    QString script;     // python script filename
    QString req_prefix; // request_id prefix
    QList<CbSeries> series;
};

static const QList<CbBank> kBanks = {
    {"BOE — Bank of England",
     "boe_data.py",
     "boe",
     {
         {"Bank Rate", "bank_rate"},
         {"SONIA Overnight Rate", "sonia"},
         {"Exchange Rates (GBP)", "exchange_rates", "XUDLUSS"},
         {"Monetary Aggregates (M4, Notes and Coin)", "monetary_aggregates", "LPMAUYN"},
         {"Quoted Interest Rates", "quoted_rates", "IUMBV34"},
     }},
    {"RBA — Reserve Bank of Australia",
     "rba_data.py",
     "rba",
     {
         {"Cash Rate (F1)", "cash_rate", "FIRMMCRTD"},
         {"Bond Yields (F2)", "bond_yields", "FCMYGBAG10D", true},
         {"Exchange Rates, End of Month (F11)", "exchange_rates", "FXRUSD"},
         {"Inflation / CPI", "inflation", "GCPIAGYP"},
         {"Lending Rates", "lending_rates", "FILRHLBVS", false, "Home loan, standard variable, owner-occupier"},
         {"Monetary Aggregates", "monetary", "DMABMS"},
     }},
    {"BOC — Bank of Canada",
     "boc_data.py",
     "boc",
     {
         {"Overnight Policy Rate", "policy_rate"},
         {"CORRA", "corra"},
         {"Prime Rate", "prime"},
         {"USD/CAD", "usd"},
         {"EUR/CAD", "eur"},
     }},
    {"Riksbank — Sweden",
     "riksbank_data.py",
     "riksbank",
     {
         {"Policy Rate", "policy_rate"},
         {"Policy + Deposit + Lending", "policy_all", "SECBREPOEFF", true},
         {"T-Bills (1M-6M)", "tbills", "SETB3MBENCH", true},
         {"Mortgage Bond Yields", "mortgage", "SEMB5YCACOMB", true},
     }},
    {"SNB — Swiss National Bank",
     "snb_data.py",
     "snb",
     {
         {"Policy Rate + SARON", "policy_rate", "LZ", true},
         {"Bond Yields (Monthly)", "bond_yields", "10J", true},
         {"Bond Yields (Daily)", "bond_yields_d", "10J0", true},
         {"CHF Exchange Rates", "exchange_rates", "M0__EUR1"},
     }},
    {"Norges Bank — Norway",
     "norges_bank_data.py",
     "norges",
     {
         {"Policy Rate Announcements", "policy_rate", "KPRA_2", true},
         {"Exchange Rates (NOK)", "exchange_rates", "B_EUR_NOK_SP_4_0_C"},
         {"Policy, Lending and Reserve Rate (Daily)", "interest_rates", "B_KPRA_SD_R_2_End of day", true},
     }},
    // ── Central & Eastern Europe, Middle East, SE Asia ───────────────────────
    // These eight connectors ship in scripts/ and are also exposed to the AI
    // as data-connector MCP tools; this panel gives humans the same access.
    // None requires an API key. Commands match each script's dispatcher.
    {"CNB — Czech National Bank",
     "cnb_data.py",
     "cnb",
     {
         {"PRIBOR (History)", "pribor_history"},
         {"PRIBOR (Year)", "pribor_year"},
         {"PRIBOR (Latest)", "pribor", "THREE_MONTH"},
         {"CZEONIA (Year)", "czeonia_year", "rate"},
         {"CZEONIA (Latest)", "czeonia", "rate"},
         {"Exchange Rates (Year)", "exchange_rates_y", "EUR"},
         {"Exchange Rates (Latest)", "exchange_rates"},
         {"Monthly Average FX", "monthly_avg", "EUR"},
         {"Open Market Operations", "omo", "marginalRateInPercent"},
         {"Overview", "overview"},
     }},
    {"NBP — National Bank of Poland",
     "nbp_data.py",
     "nbp",
     {
         {"Exchange Rates (Range)", "range", "EUR"},
         {"Major Currencies", "major", "EUR"},
         {"USD/PLN", "usd"},
         {"EUR/PLN", "eur"},
         {"Bid/Ask Spreads", "bid_ask"},
         {"Single Currency", "currency"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"MNB — National Bank of Hungary",
     "mnb_data.py",
     "mnb",
     {
         {"Exchange Rates (Range)", "range", "EUR"},
         {"Major Currencies", "major", "EUR"},
         {"USD/HUF", "usd"},
         {"EUR/HUF", "eur"},
         {"Single Currency", "currency"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"BNR — National Bank of Romania",
     "bnr_data.py",
     "bnr",
     {
         {"Exchange Rates (Year)", "year", "EUR"},
         {"Exchange Rates (Range)", "range", "EUR"},
         {"Single Currency", "currency"},
         {"Major Currencies", "major", "EUR"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"HNB — Croatian National Bank",
     "hnb_data.py",
     "hnb",
     {
         {"Exchange Rates (Range)", "range", "USD_mid"},
         {"Single Currency", "currency", "mid"},
         {"EUR/USD", "usd", "mid"},
         {"EUR/GBP", "gbp", "mid"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"TCMB — Central Bank of Türkiye",
     "tcmb_data.py",
     "tcmb",
     {
         {"Exchange Rates (Range)", "range", "USD"},
         {"Major Currencies", "major", "USD"},
         {"Single Currency", "currency", "forex_buying"},
         {"By Date", "date"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"BOI — Bank of Israel",
     "boi_data.py",
     "boi",
     {
         {"All Exchange Rates", "all", "RER_USD_ILS"},
         {"USD/ILS", "usd"},
         {"EUR/ILS", "eur"},
         {"Today", "today"},
         {"Overview", "overview"},
     }},
    {"BNM — Bank Negara Malaysia",
     "bnm_data.py",
     "bnm",
     {
         {"Overnight Policy Rate (OPR)", "opr", "new_opr_level"},
         {"Major Currencies", "major"},
         {"ASEAN Currencies", "asean"},
         {"Single Currency", "currency", "middle"},
         {"Trading Sessions", "sessions", "middle"},
         {"Overview", "overview"},
     }},
};

// ── Per-series extra arguments ───────────────────────────────────────────────
// Several connector commands cannot run without an argument ("range requires <start> <end>",
// "currency requires <CCY>", "date requires <YYYY-MM-DD>") and the panel used to call them with
// none, so those series always answered with a usage error.
enum class CbArgKind { None, Ccy, Range, CcyRange, Date };

static CbArgKind cb_arg_kind(const QString& script, const QString& command) {
    if (command == "range")
        return script == "hnb_data.py" ? CbArgKind::None // HNB defaults to the last 20 bulletins
                                       : CbArgKind::Range;
    if (command == "currency")
        return (script == "hnb_data.py" || script == "bnm_data.py") ? CbArgKind::Ccy : CbArgKind::CcyRange;
    if (command == "sessions" && script == "bnm_data.py")
        return CbArgKind::Ccy;
    if (command == "date" && script == "tcmb_data.py")
        return CbArgKind::Date;
    return CbArgKind::None;
}

// Interest-rate series are compared in percentage points (a 5.25 → 5.50 hike is +0.25 pp, not
// "+4.8%"); exchange rates, aggregates and operations are levels. The unit decides; without one, the
// command.
static int cb_percent_hint(const QString& units, const QString& command) {
    if (!units.isEmpty())
        return econ_table::text_says_percent(units) ? 1 : 0;
    static const QStringList kRateCommands = {
        "bank_rate", "sonia",     "quoted_rates",  "cash_rate",      "bond_yields",
        "lending_rates", "policy_rate", "corra",    "prime",          "policy_all",   "tbills",
        "mortgage",  "bond_yields_d", "interest_rates", "pribor_history", "pribor_year", "pribor",
        "czeonia_year", "czeonia", "opr"};
    static const QStringList kLevelCommands = {
        "exchange_rates", "monetary_aggregates", "monetary", "usd", "eur", "range", "major", "currency",
        "today", "gbp", "all", "asean", "sessions", "date", "year", "monthly_avg", "exchange_rates_y"};
    if (kRateCommands.contains(command))
        return 1;
    if (kLevelCommands.contains(command))
        return 0;
    return -1;
}

/// Words for the plain fields of exchange-rate answers.
static QHash<QString, QString> cb_field_names() {
    const QString middle = GlobalCentralBanksPanel::tr("Middle rate");
    const QString buying = GlobalCentralBanksPanel::tr("Buying rate");
    const QString selling = GlobalCentralBanksPanel::tr("Selling rate");
    return {{"mid", middle},
            {"middle", middle},
            {"buy", buying},
            {"buying", buying},
            {"bid", buying},
            {"forex_buying", buying},
            {"sell", selling},
            {"selling", selling},
            {"ask", selling},
            {"forex_selling", selling},
            {"banknote_buying", GlobalCentralBanksPanel::tr("Buying rate, banknotes")},
            {"banknote_selling", GlobalCentralBanksPanel::tr("Selling rate, banknotes")}};
}

// ── Panel ────────────────────────────────────────────────────────────────────

GlobalCentralBanksPanel::GlobalCentralBanksPanel(QWidget* parent)
    : EconPanelBase(kGlobalCentralBanksSourceId, kGlobalCentralBanksColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &GlobalCentralBanksPanel::on_result);
}

void GlobalCentralBanksPanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void GlobalCentralBanksPanel::build_controls(QHBoxLayout* thl) {
    bank_lbl_ = new QLabel(tr("BANK"));
    bank_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    bank_combo_ = new QComboBox;
    for (const auto& b : kBanks)
        add_choice(bank_combo_, b.label);
    bank_combo_->setMinimumHeight(26);
    bank_combo_->setMinimumWidth(230);

    series_lbl_ = new QLabel(tr("SERIES"));
    series_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));

    series_combo_ = new QComboBox;
    series_combo_->setMinimumHeight(26);
    series_combo_->setMinimumWidth(200);

    ccy_lbl_ = new QLabel(tr("CCY"));
    ccy_lbl_->setObjectName(QStringLiteral("econCtrlLabel")); // styled by the panel stylesheet (no per-label parse)
    ccy_edit_ = new QLineEdit(QStringLiteral("USD"));
    ccy_edit_->setMaxLength(3);
    set_text_width(ccy_edit_, 52);
    ccy_edit_->setMinimumHeight(26);
    ccy_edit_->setToolTip(tr("ISO currency code for the single-currency series (e.g. USD, EUR, GBP)"));
    ccy_edit_->setAccessibleName(tr("Currency code"));

    days_lbl_ = new QLabel(tr("DAYS"));
    days_lbl_->setObjectName(QStringLiteral("econCtrlLabel")); // styled by the panel stylesheet (no per-label parse)
    days_spin_ = new QSpinBox;
    days_spin_->setRange(1, 365);
    days_spin_->setValue(30);
    days_spin_->setMinimumHeight(26);
    days_spin_->setToolTip(tr("Look-back window for date-range series"));
    days_spin_->setAccessibleName(tr("Look-back days"));

    // The user's own central bank first, where the panel has it. Its list quotes foreign money: the
    // dollar, or the euro at the Bank of England.
    static const QHash<QString, QString> kHomeBanks = {
        {QStringLiteral("GB"), QStringLiteral("boe")}, {QStringLiteral("AU"), QStringLiteral("rba")},
        {QStringLiteral("CA"), QStringLiteral("boc")}, {QStringLiteral("TR"), QStringLiteral("tcmb")},
        {QStringLiteral("MY"), QStringLiteral("bnm")}, {QStringLiteral("SE"), QStringLiteral("riksbank")},
        {QStringLiteral("CH"), QStringLiteral("snb")}, {QStringLiteral("NO"), QStringLiteral("norges")},
        {QStringLiteral("CZ"), QStringLiteral("cnb")}, {QStringLiteral("PL"), QStringLiteral("nbp")},
        {QStringLiteral("HU"), QStringLiteral("mnb")}, {QStringLiteral("RO"), QStringLiteral("bnr")},
        {QStringLiteral("HR"), QStringLiteral("hnb")}, {QStringLiteral("IL"), QStringLiteral("boi")},
    };
    const QString home_bank = kHomeBanks.value(core::market::data_country());
    int first_bank = 0;
    for (int i = 0; i < kBanks.size(); ++i)
        if (!home_bank.isEmpty() && kBanks[i].req_prefix.startsWith(home_bank))
            first_bank = i;
    bank_combo_->setCurrentIndex(first_bank);
    // Populate series for the initial bank
    update_series_for_bank(first_bank);

    connect(bank_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &GlobalCentralBanksPanel::update_series_for_bank);
    connect(series_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { update_arg_controls(); });

    thl->addWidget(bank_lbl_);
    thl->addWidget(bank_combo_);
    thl->addSpacing(8);
    thl->addWidget(series_lbl_);
    thl->addWidget(series_combo_);
    thl->addSpacing(8);
    thl->addWidget(ccy_lbl_);
    thl->addWidget(ccy_edit_);
    thl->addWidget(days_lbl_);
    thl->addWidget(days_spin_);
    update_arg_controls();
}

void GlobalCentralBanksPanel::update_series_for_bank(int bank_idx) {
    if (bank_idx < 0 || bank_idx >= kBanks.size())
        return;
    series_combo_->clear();
    for (const auto& s : kBanks[bank_idx].series)
        add_choice(series_combo_, s.label, s.command);
    update_arg_controls();
}

void GlobalCentralBanksPanel::update_arg_controls() {
    if (!ccy_edit_ || !days_spin_)
        return;
    const int bi = bank_combo_ ? bank_combo_->currentIndex() : -1;
    const QString command = series_combo_ ? series_combo_->currentData().toString() : QString();
    CbArgKind kind = CbArgKind::None;
    if (bi >= 0 && bi < kBanks.size())
        kind = cb_arg_kind(kBanks[bi].script, command);
    const bool needs_ccy = kind == CbArgKind::Ccy || kind == CbArgKind::CcyRange;
    const bool needs_days = kind == CbArgKind::Range || kind == CbArgKind::CcyRange;
    ccy_edit_->setEnabled(needs_ccy);
    ccy_lbl_->setEnabled(needs_ccy);
    days_spin_->setEnabled(needs_days);
    days_lbl_->setEnabled(needs_days);
}

void GlobalCentralBanksPanel::on_fetch() {
    const int bi = bank_combo_->currentIndex();
    const int si = series_combo_->currentIndex();
    if (bi < 0 || bi >= kBanks.size())
        return;
    if (si < 0 || si >= kBanks[bi].series.size())
        return;

    const auto& bank = kBanks[bi];
    const auto& series = bank.series[si];

    // Arguments the selected command cannot run without (see cb_arg_kind()).
    QStringList args;
    const CbArgKind kind = cb_arg_kind(bank.script, series.command);
    const QString ccy = ccy_edit_ ? ccy_edit_->text().trimmed().toUpper() : QString();
    if ((kind == CbArgKind::Ccy || kind == CbArgKind::CcyRange) && ccy.size() != 3) {
        show_empty(tr("Enter a 3-letter currency code (e.g. USD)"));
        return;
    }
    if (kind == CbArgKind::Ccy || kind == CbArgKind::CcyRange)
        args << ccy;
    if (kind == CbArgKind::Range || kind == CbArgKind::CcyRange) {
        const QDate end = QDate::currentDate();
        args << end.addDays(-(days_spin_ ? days_spin_->value() : 30)).toString(Qt::ISODate)
             << end.toString(Qt::ISODate);
    }
    if (kind == CbArgKind::Date) {
        QDate d = QDate::currentDate();
        while (d.dayOfWeek() >= 6) // bulletins are published on business days only
            d = d.addDays(-1);
        args << d.toString(Qt::ISODate);
    }

    show_loading(tr("Fetching %1: %2…").arg(shown_text(bank.label), shown_text(series.label)));
    // "<bank>_<command>[:<currency>]": what was asked for, whatever the controls show when it arrives.
    QString request_id = bank.req_prefix + "_" + series.command;
    if (kind == CbArgKind::Ccy || kind == CbArgKind::CcyRange)
        request_id += ":" + ccy;
    execute_query(kGlobalCentralBanksSourceId, bank.script, series.command, args, request_id);
}

void GlobalCentralBanksPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kGlobalCentralBanksSourceId)
        return;

    const QString asked = request_id.section(QLatin1Char(':'), 0, 0);
    const QString currency = request_id.section(QLatin1Char(':'), 1);
    const CbBank* bank = nullptr;
    const CbSeries* series = nullptr;
    for (const auto& b : kBanks)
        for (const auto& s : b.series)
            if (asked == b.req_prefix + "_" + s.command) {
                bank = &b;
                series = &s;
            }
    if (!series)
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

    // Shaping walks every row (the BoE bank rate has 13,000): on a worker.
    const QJsonObject data = result.data;
    const central_banks::Wanted wanted{series->value_column, series->all_lines, cb_field_names()};
    offload([data, wanted]() { return central_banks::shape(data, wanted); },
            [this, data, bank, series, currency](const central_banks::Answer& answer) {
                if (answer.rows.isEmpty()) {
                    show_error(answer.missing.isEmpty() ? tr("No data returned") : answer.missing.join("; "));
                    return;
                }
                QString title = bank->label + ": " + series->label;
                if (!currency.isEmpty())
                    title += " " + currency;

                SeriesMeta meta;
                meta.source = bank->label;
                meta.units = answer.units;
                meta.frequency = answer.frequency;
                meta.note = answer.note;
                meta.percent = cb_percent_hint(answer.units, series->command);
                meta.value_column = answer.value_column;
                meta.value_label = series->value_label;
                meta.chart_columns = answer.chart_columns;
                // What the connector says about the data's age: an earlier bulletin shown because the one
                // asked for is not published (tcmb "date"), or a cube the SNB stopped updating. For that
                // one the panel has a warning of its own, so the bank's dates go to the provenance line.
                QStringList banner;
                if (const QString notice = data["notice"].toString(); data["stale"].toBool())
                    meta.note = notice;
                else if (!notice.isEmpty())
                    banner << notice;
                if (!answer.missing.isEmpty())
                    banner << tr("Not available: %1").arg(answer.missing.join("; "));

                set_series_meta(meta);
                display(answer.rows, title,
                        QStringList{"date", "currency", "session", "series", "field", answer.value_column} +
                            answer.chart_columns);
                if (!banner.isEmpty())
                    set_banner(banner.join(" · ")); // after display(), which clears the banner
                LOG_DEBUG("GlobalCentralBanksPanel",
                          QString("Displayed %1 rows: %2").arg(answer.rows.size()).arg(title));
            });
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void GlobalCentralBanksPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void GlobalCentralBanksPanel::retranslateUi() {
    if (bank_lbl_)
        bank_lbl_->setText(tr("BANK"));
    if (series_lbl_)
        series_lbl_->setText(tr("SERIES"));
    if (ccy_lbl_)
        ccy_lbl_->setText(tr("CCY"));
    if (days_lbl_)
        days_lbl_->setText(tr("DAYS"));
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

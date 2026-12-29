// src/screens/economics/panels/CftcPanel.cpp
// CFTC (Commodity Futures Trading Commission) — Commitments of Traders.
// No API key required. Covers 40+ futures markets.
// Commands: cot_data, market_sentiment, cot_historical_trend
// cot_data answer: { "data": [{flat CFTC record}], "speculators": class key, "note",
//                    "trader_classes": [{"key", "name", "long": column, "short": column}] }
// sentiment answer: { "data": { "commercial_positions": {"key", "name", "long", "short", "net", ...},
//                     "non_commercial_positions": {...}, "trader_classes": [...], "overall_sentiment": {...} }, "note"
//                     }
// trend answer: { "data": [{ "date", "open_interest", "commercial_net", "non_commercial_net", ... }],
//                 "series_names": {column: name}, "note" }
// The trader classes differ per report (legacy: commercial / non-commercial, disaggregated: producers,
// swap dealers, managed money, …): the answer names them and the panel shows each under its own name.
#include "screens/economics/panels/CftcPanel.h"

#include "core/logging/Logger.h"
#include "screens/economics/panels/EconTableAnalysis.h"
#include "services/economics/EconomicsService.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QStandardItemModel>
#include <QStyle>
#include <QVBoxLayout>

namespace fincept::screens {
namespace {

static constexpr const char* kCftcScript = "cftc_data.py";
static constexpr const char* kCftcSourceId = "cftc";
static constexpr const char* kCftcColor = "#FF5722"; // deep orange
} // namespace

static const QList<QPair<QString, QString>> kMarkets = {
    // Metals
    {"Gold", "gold"},
    {"Silver", "silver"},
    {"Copper", "copper"},
    {"Platinum", "platinum"},
    {"Palladium", "palladium"},
    // Energy
    {"Crude Oil (WTI)", "crude_oil"},
    {"Natural Gas", "natural_gas"},
    {"Gasoline", "gasoline"},
    {"Heating Oil", "heating_oil"},
    // Agricultural
    {"Corn", "corn"},
    {"Wheat", "wheat"},
    {"Soybeans", "soybeans"},
    {"Cotton", "cotton"},
    {"Coffee", "coffee"},
    {"Sugar", "sugar"},
    {"Cocoa", "cocoa"},
    {"Live Cattle", "live_cattle"},
    {"Lean Hogs", "lean_hogs"},
    // FX
    {"Euro (EUR/USD)", "euro"},
    {"Japanese Yen", "jpy"},
    {"British Pound", "british_pound"},
    {"Swiss Franc", "swiss_franc"},
    {"Canadian Dollar", "canadian_dollar"},
    {"Australian Dollar", "australian_dollar"},
    // Indices
    {"S&P 500", "s&p_500"},
    {"Nasdaq 100", "nasdaq_100"},
    {"Dow Jones", "dow_jones"},
    {"Nikkei 225", "nikkei"},
    {"VIX", "vix"},
    // Rates
    {"T-Bonds (30Y)", "treasury_bonds"},
    {"T-Notes (10Y)", "treasury_notes_10y"},
    {"T-Notes (5Y)", "treasury_notes_5y"},
    {"T-Notes (2Y)", "treasury_notes_2y"},
    {"Fed Funds", "fed_funds"},
    // Crypto
    {"Bitcoin", "bitcoin"},
    {"Ethereum", "ether"},
    // FX
    {"US Dollar Index", "us_dollar_index"},
};

static const QList<QPair<QString, QString>> kReportTypes = {
    {"Legacy", "legacy"},
    {"Disaggregated", "disaggregated"},
    {"Financial (TFF)", "financial"},
};

static const QList<QPair<QString, QString>> kViews = {
    {"COT Table", "cot"},
    {"Market Sentiment", "sentiment"},
    {"Historical Trend", "trend"},
};

// Which report carries which market: Legacy covers every market, Disaggregated only physical
// commodities, Financial (TFF) only currencies / indices / rates / crypto. A mismatch used to end in
// "No COT data found for identifier: bitcoin".
static bool cftc_is_financial_market(const QString& code) {
    static const QStringList kFinancial = {
        "euro",         "jpy",       "british_pound", "swiss_franc", "canadian_dollar", "australian_dollar",
        "s&p_500",      "nasdaq_100", "dow_jones",    "nikkei",      "vix",             "treasury_bonds",
        "treasury_notes_10y", "treasury_notes_5y", "treasury_notes_2y", "fed_funds", "bitcoin", "ether",
        "us_dollar_index"};
    return kFinancial.contains(code);
}

/// Grey out the report type the selected market is not published in, and move off it if selected
/// (Disaggregated ↔ Financial are each other's detailed counterpart).
static void cftc_sync_report_types(QComboBox* market_combo, QComboBox* report_combo) {
    if (!market_combo || !report_combo)
        return;
    const bool financial = cftc_is_financial_market(market_combo->currentData().toString());
    const QString invalid = financial ? QStringLiteral("disaggregated") : QStringLiteral("financial");
    const QString counterpart = financial ? QStringLiteral("financial") : QStringLiteral("disaggregated");
    if (auto* model = qobject_cast<QStandardItemModel*>(report_combo->model())) {
        for (int i = 0; i < report_combo->count(); ++i)
            if (QStandardItem* item = model->item(i))
                item->setEnabled(report_combo->itemData(i).toString() != invalid);
    }
    if (report_combo->currentData().toString() == invalid) {
        const int idx = report_combo->findData(counterpart);
        if (idx >= 0)
            report_combo->setCurrentIndex(idx);
    }
}

/// What a query asked for travels in its request id, "cftc|<view>|<report>|<market>": the combos may
/// show something else by the time the answer arrives.
static QString cftc_request_id(const QString& view, const QString& report, const QString& market) {
    return QStringLiteral("cftc|%1|%2|%3").arg(view, report, market);
}

/// The words the combo shows for a code.
static QString cftc_label(const QComboBox* combo, const QString& code) {
    const int i = combo->findData(code);
    return i >= 0 ? combo->itemText(i) : code;
}

// ── Constructor ───────────────────────────────────────────────────────────────

CftcPanel::CftcPanel(QWidget* parent) : EconPanelBase(kCftcSourceId, kCftcColor, parent) {
    build_base_ui(this);
    // Localize fixed combo item text (report types / views) to the active language.
    retranslateUi();
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &CftcPanel::on_result);
    // VIEW switches what is shown for the same market — like a tab, it loads at once.
    connect(view_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (isVisible())
            run_query();
    });
}

void CftcPanel::activate() {
    // Nothing to prepare: the results pane loads the COT report on show (free, no key).
}

EconPanelBase::LoadPolicy CftcPanel::load_policy() const {
    LoadPolicy p;
    p.max_age_s = 12 * 3600; // weekly report (Tuesday positions, published Friday)
    return p;
}

QJsonValue CftcPanel::page_payload(int page) const {
    return page == sentiment_page_ ? QJsonValue(last_sentiment_) : QJsonValue();
}

bool CftcPanel::restore_page(int page, const QJsonValue& payload) {
    build_sentiment_widget();
    // An answer remembered by an earlier version does not say whose positions it holds: ask again.
    if (page != sentiment_page_ || !payload.toObject().contains(QStringLiteral("trader_classes")))
        return false;
    show_sentiment(payload.toObject());
    return true;
}

// ── Controls ──────────────────────────────────────────────────────────────────

void CftcPanel::build_controls(QHBoxLayout* thl) {
    auto make_lbl = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    market_combo_ = new QComboBox;
    for (const auto& m : kMarkets)
        add_choice(market_combo_, m.first, m.second);
    market_combo_->setMinimumHeight(26);
    market_combo_->setMinimumWidth(160);

    // Report types and views are fixed UI labels — text set in retranslateUi();
    // only the code is meaningful as item data here.
    report_type_combo_ = new QComboBox;
    for (const auto& r : kReportTypes)
        report_type_combo_->addItem(r.first, r.second);
    report_type_combo_->setMinimumHeight(26);
    report_type_combo_->setMinimumWidth(130);

    view_combo_ = new QComboBox;
    for (const auto& v : kViews)
        view_combo_->addItem(v.first, v.second);
    view_combo_->setMinimumHeight(26);
    view_combo_->setMinimumWidth(145);

    cftc_sync_report_types(market_combo_, report_type_combo_);
    connect(market_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { cftc_sync_report_types(market_combo_, report_type_combo_); });

    thl->addWidget(market_lbl_ = make_lbl(tr("MARKET")));
    thl->addWidget(market_combo_);
    thl->addWidget(report_lbl_ = make_lbl(tr("REPORT")));
    thl->addWidget(report_type_combo_);
    thl->addWidget(view_lbl_ = make_lbl(tr("VIEW")));
    thl->addWidget(view_combo_);
}

// ── Sentiment widget ──────────────────────────────────────────────────────────

void CftcPanel::build_sentiment_widget() {
    if (sentiment_widget_)
        return;
    using namespace ui::colors;

    // One selector stylesheet, set before the children exist (ThemeManager's re-style pass keeps it
    // in step with theme and font changes); the bias values use the panel's econStatPos / Neg.
    sentiment_widget_ = new QWidget(content_host());
    sentiment_widget_->setObjectName(QStringLiteral("cftcSentiment"));
    sentiment_widget_->setStyleSheet(
        QString("QWidget#cftcSentiment { background:%1; }"
                "QWidget#cftcCard { background:%2; border:1px solid %3; }"
                "QLabel#cftcCardTitle { color:%4; font-size:%7px; font-weight:700; letter-spacing:1px;"
                "  background:transparent; border:none; }"
                "QLabel#cftcTitle { color:%5; font-size:%8px; font-weight:700; background:transparent; border:none; }"
                "QLabel#cftcMarket { color:%9; font-size:%10px; font-weight:700; background:transparent; border:none; }"
                "QLabel#cftcMuted { color:%6; font-size:%11px; background:transparent; border:none; }"
                "QLabel#cftcDesc { color:%6; font-size:%7px; background:transparent; border:none; }"
                "QLabel#cftcOi { color:%5; font-size:%12px; font-weight:700; background:transparent; border:none; }")
            .arg(BG_BASE(), BG_SURFACE(), BORDER_DIM(), TEXT_SECONDARY(), TEXT_PRIMARY(), TEXT_TERTIARY())
            .arg(ui::fonts::px(-5), ui::fonts::px(-2), legible(QColor(color_)), ui::fonts::px(-3), ui::fonts::px(-4),
                 ui::fonts::px(-1)));
    sentiment_widget_->setAttribute(Qt::WA_StyledBackground, true);
    auto* root = new QVBoxLayout(sentiment_widget_);
    root->setContentsMargins(20, 16, 20, 16);
    root->setSpacing(12);

    // Header
    auto* hdr = new QWidget(sentiment_widget_);
    hdr->setObjectName(QStringLiteral("cftcCard"));
    hdr->setAttribute(Qt::WA_StyledBackground, true);
    auto* hdr_hl = new QHBoxLayout(hdr);
    hdr_hl->setContentsMargins(14, 10, 14, 10);

    sent_title_lbl_ = new QLabel(tr("COT MARKET SENTIMENT"), hdr);
    sent_title_lbl_->setObjectName(QStringLiteral("cftcTitle"));

    sent_market_lbl_ = new QLabel(QStringLiteral("—"), hdr);
    sent_market_lbl_->setObjectName(QStringLiteral("cftcMarket"));
    sent_date_lbl_ = new QLabel(QStringLiteral("—"), hdr);
    sent_date_lbl_->setObjectName(QStringLiteral("cftcMuted"));

    hdr_hl->addWidget(sent_title_lbl_);
    hdr_hl->addStretch(1);
    hdr_hl->addWidget(sent_market_lbl_);
    hdr_hl->addWidget(sent_date_lbl_);
    root->addWidget(hdr);

    // Bias cards
    auto* cards_hl = new QHBoxLayout;
    cards_hl->setContentsMargins(0, 0, 0, 0);
    cards_hl->setSpacing(10);

    auto make_card = [&](SideCard& out) {
        auto* card = new QWidget(sentiment_widget_);
        card->setObjectName(QStringLiteral("cftcCard"));
        card->setAttribute(Qt::WA_StyledBackground, true);
        auto* cvl = new QVBoxLayout(card);
        cvl->setContentsMargins(14, 12, 14, 12);
        cvl->setSpacing(4);

        out.title = new QLabel(card);
        out.title->setObjectName(QStringLiteral("cftcCardTitle"));
        out.bias = new QLabel(QStringLiteral("—"), card);
        out.bias->setObjectName("econStatVal");
        out.net = new QLabel(card);
        out.net->setObjectName(QStringLiteral("cftcMuted"));
        out.desc = new QLabel(card);
        out.desc->setObjectName(QStringLiteral("cftcDesc"));
        out.desc->setWordWrap(true);

        cvl->addWidget(out.title);
        cvl->addWidget(out.bias);
        cvl->addWidget(out.net);
        cvl->addStretch(1);
        cvl->addWidget(out.desc);
        cards_hl->addWidget(card, 1);
    };

    make_card(hedgers_);
    make_card(speculators_);

    // OI & trend row
    auto* oi_row = new QWidget(sentiment_widget_);
    oi_row->setObjectName(QStringLiteral("cftcCard"));
    oi_row->setAttribute(Qt::WA_StyledBackground, true);
    auto* oi_hl = new QHBoxLayout(oi_row);
    oi_hl->setContentsMargins(14, 8, 14, 8);
    oi_hl->setSpacing(20);

    sent_oi_caption_ = new QLabel(tr("OPEN INTEREST"), oi_row);
    sent_oi_caption_->setObjectName(QStringLiteral("cftcCardTitle"));
    sent_oi_lbl_ = new QLabel(QStringLiteral("—"), oi_row);
    sent_oi_lbl_->setObjectName(QStringLiteral("cftcOi"));

    sent_oi_trend_caption_ = new QLabel(tr("OI TREND"), oi_row);
    sent_oi_trend_caption_->setObjectName(QStringLiteral("cftcCardTitle"));
    sent_oi_trend_ = new QLabel(QStringLiteral("—"), oi_row);
    sent_oi_trend_->setObjectName("econStatVal");

    oi_hl->addWidget(sent_oi_caption_);
    oi_hl->addWidget(sent_oi_lbl_);
    oi_hl->addWidget(sent_oi_trend_caption_);
    oi_hl->addWidget(sent_oi_trend_);
    oi_hl->addStretch(1);

    root->addLayout(cards_hl);
    root->addWidget(oi_row);
    root->addStretch(1);

    // Register the sentiment card view as a real page of the shared content
    // stack. Previously this whole widget tree was built, parented to the panel
    // and then never added to any layout — it floated at (0,0) over the toolbar
    // and the Market Sentiment view silently degraded to a one-row table.
    sentiment_page_ = add_content_page(sentiment_widget_);
}

// ── Fetch ─────────────────────────────────────────────────────────────────────

void CftcPanel::on_fetch() {
    // A restored session can pair a market with a report it is not published in.
    cftc_sync_report_types(market_combo_, report_type_combo_);
    const QString market = market_combo_->currentData().toString();
    const QString report_type = report_type_combo_->currentData().toString();
    const QString view = view_combo_->currentData().toString();

    if (market.isEmpty()) {
        show_empty(tr("Select a futures market"));
        return;
    }

    show_loading(tr("Fetching CFTC data for %1…").arg(market_combo_->currentText()));

    const QString command = view == QLatin1String("cot")         ? QStringLiteral("cot_data")
                            : view == QLatin1String("sentiment") ? QStringLiteral("market_sentiment")
                                                                 : QStringLiteral("cot_historical_trend");
    execute_query(kCftcSourceId, kCftcScript, command, {market, report_type},
                  cftc_request_id(view, report_type, market));
}

// ── Result ────────────────────────────────────────────────────────────────────

void CftcPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kCftcSourceId)
        return;

    const QStringList asked = request_id.split(QLatin1Char('|'));
    if (asked.size() != 4)
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }
    const QString view = asked[1];
    const QString report = cftc_label(report_type_combo_, asked[2]);
    QString market = asked[3];
    for (const auto& m : kMarkets)
        if (m.second == asked[3])
            market = m.first;

    // Sentiment view: data is an object, not an array
    if (view == QLatin1String("sentiment")) {
        QJsonObject sentiment = result.data["data"].toObject();
        if (sentiment.isEmpty()) {
            show_error(tr("No sentiment data returned"));
            return;
        }
        sentiment.insert(QStringLiteral("report"), report);
        sentiment.insert(QStringLiteral("note"), result.data["note"]);
        show_sentiment(sentiment);
        return;
    }
    // Table/trend views are time series — restore the aggregate stat row that
    // the sentiment view hides.
    set_stats_visible(true);

    const QJsonArray data = result.data["data"].toArray();
    if (data.isEmpty()) {
        show_empty(tr("No data returned — try a different market or report type"));
        return;
    }

    SeriesMeta meta;
    meta.units = tr("Contracts");
    meta.frequency = tr("Weekly");
    meta.percent = 0;
    // The report date is a Tuesday except around holidays; the table shows the exact one.
    meta.note =
        tr("%1 · positions usually as of Tuesday, published on Friday").arg(shown_text(result.data["note"].toString()));

    const QString date = QStringLiteral("date");
    const QString open_interest = tr("Open interest");
    QJsonArray rows;
    QStringList nets;  // net positions, speculators first: what a COT reader tracks from week to week
    QStringList gross; // long and short positions
    if (view == QLatin1String("cot")) {
        // The raw records have over a hundred fields: the positions of every trader class are shown.
        struct TraderClass {
            QString net, long_name, short_name, long_column, short_column;
        };
        QVector<TraderClass> classes;
        const QString speculators = result.data["speculators"].toString();
        for (const auto& cv : result.data["trader_classes"].toArray()) {
            const QJsonObject o = cv.toObject();
            const QString name = shown_text(o["name"].toString());
            const TraderClass c{tr("%1 net").arg(name), tr("%1 long").arg(name), tr("%1 short").arg(name),
                                o["long"].toString(), o["short"].toString()};
            classes.append(c);
            nets << c.net;
            gross << c.long_name << c.short_name;
            if (o["key"].toString() == speculators)
                meta.value_column = c.net;
        }
        const QString market_column = tr("Market");
        for (const auto& v : data) {
            const QJsonObject obj = v.toObject();
            QJsonObject row{{date, obj["report_date_as_yyyy_mm_dd"]},
                            {open_interest, obj["open_interest_all"]},
                            {market_column, obj["market_and_exchange_names"]}};
            for (const auto& c : std::as_const(classes)) {
                const QJsonValue l = obj[c.long_column];
                const QJsonValue s = obj[c.short_column];
                double held_long = 0.0;
                double held_short = 0.0;
                const bool known = econ_table::to_number(l, &held_long) && econ_table::to_number(s, &held_short);
                row.insert(c.long_name, l);
                row.insert(c.short_name, s);
                row.insert(c.net, known ? QJsonValue(held_long - held_short) : QJsonValue());
            }
            rows.append(row);
        }
    } else {
        // Historical trend: the same positions, with the net of every class on the chart.
        const QJsonObject names = result.data["series_names"].toObject();
        const auto name_of = [&](const QString& column) {
            if (column == QLatin1String("open_interest"))
                return open_interest;
            // "Managed money net"
            const QString name = names[column].toString(column);
            const QString traders = shown_text(name.section(QLatin1Char(' '), 0, -2));
            return column.endsWith(QLatin1String("_net"))     ? tr("%1 net").arg(traders)
                   : column.endsWith(QLatin1String("_long"))  ? tr("%1 long").arg(traders)
                   : column.endsWith(QLatin1String("_short")) ? tr("%1 short").arg(traders)
                                                              : name;
        };
        for (const auto& v : data) {
            const QJsonObject obj = v.toObject();
            QJsonObject row;
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                const QString name = it.key() == date ? date : name_of(it.key());
                row.insert(name, it.value());
                if (it.key().endsWith(QLatin1String("_net")) && !nets.contains(name))
                    nets << name;
                else if ((it.key().endsWith(QLatin1String("_long")) || it.key().endsWith(QLatin1String("_short"))) &&
                         !gross.contains(name))
                    gross << name;
            }
            rows.append(row);
        }
        meta.value_column = name_of(QStringLiteral("non_commercial_net"));
        nets.removeAll(meta.value_column);
        nets.prepend(meta.value_column);
        meta.chart_columns = nets;
    }
    set_series_meta(meta);
    display(rows,
            (view == QLatin1String("cot") ? QStringLiteral("CFTC COT: %1 (%2)")
                                          : QStringLiteral("CFTC Historical Trend: %1 (%2)"))
                .arg(market, report),
            QStringList{date} + nets + gross + QStringList{open_interest});

    LOG_DEBUG("CftcPanel", QString("Displayed %1 rows for %2").arg(rows.size()).arg(request_id));
}

// ── Sentiment display ─────────────────────────────────────────────────────────

/// What sets a trader class apart, after the CFTC's explanatory notes.
static QString cftc_class_description(const QString& key) {
    if (key == QLatin1String("commercial"))
        return CftcPanel::tr("Traders who hedge a business in the underlying market");
    if (key == QLatin1String("non_commercial"))
        return CftcPanel::tr("Large traders without such a business: funds and other speculators");
    if (key == QLatin1String("producer_merchant"))
        return CftcPanel::tr("Producers, merchants, processors and users of the commodity, who hedge that business");
    if (key == QLatin1String("managed_money"))
        return CftcPanel::tr("Commodity trading advisors, commodity pools and funds that trade for clients");
    if (key == QLatin1String("dealers"))
        return CftcPanel::tr("The sell side: banks and dealers who make markets for clients and offset that risk");
    if (key == QLatin1String("leveraged_funds"))
        return CftcPanel::tr("Hedge funds and other money managers");
    return {};
}

/// Re-applies the panel stylesheet after the object name chose another tone.
static void cftc_set_tone(QLabel* label, double sign) {
    label->setObjectName(sign > 0 ? "econStatPos" : sign < 0 ? "econStatNeg" : "econStatVal");
    label->style()->unpolish(label);
    label->style()->polish(label);
}

void CftcPanel::fill_side(const SideCard& card, const QJsonObject& position, const QString& previous_report) {
    card.title->setText(shown_text(position["name"].toString()).toUpper());
    card.desc->setText(cftc_class_description(position["key"].toString()));
    if (!position["net"].isDouble()) {
        card.bias->setText(QStringLiteral("—"));
        card.net->setText(tr("The report has no positions of this group"));
        cftc_set_tone(card.bias, 0);
        return;
    }
    const double net = position["net"].toDouble();
    card.bias->setText(net > 0 ? tr("NET LONG") : net < 0 ? tr("NET SHORT") : tr("FLAT"));
    cftc_set_tone(card.bias, net);
    const QString contracts = ui::formatting::signed_number(net, 0);
    card.net->setText(
        position["net_change"].isDouble() && !previous_report.isEmpty()
            ? tr("Net: %1 contracts (%2 since %3)")
                  .arg(contracts, ui::formatting::signed_number(position["net_change"].toDouble(), 0), previous_report)
            : tr("Net: %1 contracts").arg(contracts));
}

void CftcPanel::fill_sentiment() {
    const QJsonObject& s = last_sentiment_;
    if (!sentiment_widget_ || s.isEmpty())
        return;
    sent_market_lbl_->setText(
        QStringLiteral("%1 (%2)").arg(shown_text(s["market_name"].toString()), s["report"].toString()));
    sent_date_lbl_->setText(tr("Report: %1").arg(s["latest_report"].toString("—")) + QStringLiteral(" · ") +
                            shown_text(s["note"].toString()));

    const QString previous = s["previous_report"].toString();
    fill_side(hedgers_, s["commercial_positions"].toObject(), previous);
    fill_side(speculators_, s["non_commercial_positions"].toObject(), previous);

    sent_oi_lbl_->setText(s["open_interest"].isDouble() ? ui::formatting::number(s["open_interest"].toDouble(), 0)
                                                        : QStringLiteral("—"));
    const QJsonValue change = s["change_in_oi"];
    sent_oi_trend_->setText(!change.isDouble()      ? QStringLiteral("—")
                            : change.toDouble() > 0 ? tr("INCREASING")
                            : change.toDouble() < 0 ? tr("DECREASING")
                                                    : tr("UNCHANGED"));
    cftc_set_tone(sent_oi_trend_, change.toDouble());
}

void CftcPanel::show_sentiment(const QJsonObject& s) {
    build_sentiment_widget();
    last_sentiment_ = s;
    fill_sentiment();

    // Fill the shared table too (a row per trader class), so that the CSV export has every class of the
    // report, then switch the stack to the sentiment card view.
    QJsonArray rows;
    for (const auto& cv : s["trader_classes"].toArray()) {
        const QJsonObject c = cv.toObject();
        rows.append(QJsonObject{{QStringLiteral("report_date"), s["latest_report"]},
                                {QStringLiteral("market"), s["market_name"]},
                                {QStringLiteral("trader_class"), c["name"]},
                                {QStringLiteral("long"), c["long"]},
                                {QStringLiteral("short"), c["short"]},
                                {QStringLiteral("net"), c["net"]},
                                {QStringLiteral("net_change"), c["net_change"]},
                                {QStringLiteral("open_interest"), s["open_interest"]}});
    }
    // One report has no meaningful LATEST/CHANGE/MIN/MAX/AVG.
    set_stats_visible(false);
    SeriesMeta meta;
    meta.units = tr("Contracts");
    meta.percent = 0;
    meta.note = s["note"].toString();
    set_series_meta(meta);
    display(rows, QStringLiteral("CFTC Sentiment: %1 (%2)").arg(s["market_name"].toString(), s["report"].toString()),
            {QStringLiteral("report_date"), QStringLiteral("trader_class"), QStringLiteral("net"),
             QStringLiteral("net_change"), QStringLiteral("long"), QStringLiteral("short"),
             QStringLiteral("open_interest"), QStringLiteral("market")});
    show_content_page(sentiment_page_);
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void CftcPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void CftcPanel::retranslateUi() {
    // Toolbar labels
    if (market_lbl_)
        market_lbl_->setText(tr("MARKET"));
    if (report_lbl_)
        report_lbl_->setText(tr("REPORT"));
    if (view_lbl_)
        view_lbl_->setText(tr("VIEW"));

    // Fixed combo items (report types / views) — markets stay as data.
    if (report_type_combo_ && report_type_combo_->count() >= 3) {
        report_type_combo_->setItemText(0, tr("Legacy"));
        report_type_combo_->setItemText(1, tr("Disaggregated"));
        report_type_combo_->setItemText(2, tr("Financial (TFF)"));
    }
    if (view_combo_ && view_combo_->count() >= 3) {
        view_combo_->setItemText(0, tr("COT Table"));
        view_combo_->setItemText(1, tr("Market Sentiment"));
        view_combo_->setItemText(2, tr("Historical Trend"));
    }

    // Sentiment widget static labels
    if (sent_title_lbl_)
        sent_title_lbl_->setText(tr("COT MARKET SENTIMENT"));
    if (sent_oi_caption_)
        sent_oi_caption_->setText(tr("OPEN INTEREST"));
    if (sent_oi_trend_caption_)
        sent_oi_trend_caption_->setText(tr("OI TREND"));
    fill_sentiment();

    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

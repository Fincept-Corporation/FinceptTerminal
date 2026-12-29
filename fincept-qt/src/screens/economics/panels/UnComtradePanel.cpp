// src/screens/economics/panels/UnComtradePanel.cpp
#include "screens/economics/panels/UnComtradePanel.h"

#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "services/economics/EconomicsService.h"

#include <QDate>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {
namespace {

static constexpr const char* kUnComtradeScript = "un_comtrade_data.py";
static constexpr const char* kUnComtradeSourceId = "un_comtrade";
static constexpr const char* kUnComtradeColor = "#0891B2"; // cyan
} // namespace

// ISO numeric reporter codes for major economies
static const QList<QPair<QString, QString>> kReporters =
    {
        {"United States", "842"},  {"China", "156"},       {"Germany", "276"},   {"Japan", "392"},
        {"United Kingdom", "826"}, {"France", "251"},      {"India", "699"},     {"Brazil", "76"},
        {"Canada", "124"},         {"South Korea", "410"}, {"Australia", "36"},  {"Russia", "643"},
        {"Mexico", "484"}, // the world is a partner, it does not report
        {"Indonesia", "360"},      {"Hong Kong", "344"},   {"Turkey", "792"},    {"Vietnam", "704"},
        {"Italy", "380"},          {"Spain", "724"},       {"Singapore", "702"}, {"Malaysia", "458"},
        {"Taiwan", "490"}, // Comtrade reports it as "Other Asia, nes"
};

UnComtradePanel::UnComtradePanel(QWidget* parent) : EconPanelBase(kUnComtradeSourceId, kUnComtradeColor, parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &UnComtradePanel::on_result);
}

EconPanelBase::LoadPolicy UnComtradePanel::load_policy() const {
    LoadPolicy p;
    p.shape = ui::LoadingSkeleton::Shape::Table; // one row per partner / commodity
    p.max_age_s = 24 * 3600;                     // annual data; the public preview is rate-limited
    return p;
}

void UnComtradePanel::activate() {
    // The results pane shows the remembered result or loads the selection on show.
}

void UnComtradePanel::build_controls(QHBoxLayout* thl) {
    auto lbl = [](const QString& t) {
        auto* l = new QLabel(t);
        l->setObjectName(QStringLiteral("econCtrlLabel"));
        return l;
    };

    reporter_combo_ = new QComboBox;
    const QString home = core::market::data_country_name();
    for (const auto& p : kReporters) {
        add_choice(reporter_combo_, p.first, p.second);
        if (p.first == home)
            reporter_combo_->setCurrentIndex(reporter_combo_->count() - 1);
    }
    reporter_combo_->setMinimumHeight(26);

    flow_combo_ = new QComboBox;
    flow_combo_->addItem(tr("Exports"), "X");
    flow_combo_->addItem(tr("Imports"), "M");
    flow_combo_->addItem(tr("Re-exports"), "RX");
    flow_combo_->addItem(tr("Re-imports"), "RM");
    flow_combo_->setMinimumHeight(26);

    // Last 5 years
    period_combo_ = new QComboBox;
    int cur_year = QDate::currentDate().year();
    for (int y = cur_year; y >= cur_year - 5; --y)
        period_combo_->addItem(QString::number(y), QString::number(y));
    period_combo_->setMinimumHeight(26);
    // Annual merchandise trade is published with a lag of about 18 months: the default year is the
    // latest one that is complete for most reporters (the current year returned nothing).
    period_combo_->setCurrentIndex(2);

    cmd_combo_ = new QComboBox;
    cmd_combo_->addItem(tr("Total (all commodities)"), "TOTAL");
    cmd_combo_->addItem(tr("HS 2-digit chapters"), "AG2");
    cmd_combo_->setMinimumHeight(26);

    thl->addWidget(reporter_lbl_ = lbl(tr("REPORTER")));
    thl->addWidget(reporter_combo_);
    thl->addWidget(flow_lbl_ = lbl(tr("FLOW")));
    thl->addWidget(flow_combo_);
    thl->addWidget(year_lbl_ = lbl(tr("YEAR")));
    thl->addWidget(period_combo_);
    // The commodity selector used to be built but never added to the toolbar —
    // an unreachable, un-parented widget that also leaked.
    thl->addWidget(cmd_lbl_ = lbl(tr("COMMODITY")));
    thl->addWidget(cmd_combo_);
}

void UnComtradePanel::on_fetch() {
    const QString reporter = reporter_combo_->currentData().toString();
    const QString period = period_combo_->currentData().toString();
    const QString flow = flow_combo_->currentData().toString();
    const QString cmd_code = cmd_combo_->currentData().toString();

    // Was: `trade_balance <reporter> <period>` — that endpoint takes NO flow
    // argument (so the FLOW selector only changed the title, never the data)
    // and it requires a UN_COMTRADE_API_KEY, so the key-free default path
    // always errored. `trade_data` honours flow + commodity and works on the
    // free preview tier.
    // CLI: trade_data <reporter> <period> [flow] [cmd] [freq] [classification] [max_records] [partner]
    // Chapters are asked for trade with the world (partner 0): 97 chapters times 200 partners would stop
    // at the 500 rows of the free preview, a few partners in.
    show_loading(tr("Fetching UN Comtrade: %1 %2 %3…")
                     .arg(reporter_combo_->currentText(), flow_combo_->currentText(), period));
    QStringList args{reporter, period, flow, cmd_code};
    if (cmd_code == QLatin1String("AG2"))
        args << QString() << QString() << QString() << QStringLiteral("0");
    execute_query(kUnComtradeSourceId, kUnComtradeScript, "trade_data", args,
                  "comtrade_" + reporter + "_" + period + "_" + flow + "_" + cmd_code);
}

void UnComtradePanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    if (result.source_id != kUnComtradeSourceId)
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }

    if (request_id.startsWith("comtrade_")) {
        const QJsonArray arr = result.data["data"].toArray();
        if (arr.isEmpty()) {
            show_empty(tr("Nothing reported for this selection. Countries report a year up to 18 months after "
                          "it ends: try an earlier year."));
            return;
        }
        // Largest first: the trade with the world, then the partners (or chapters) it is made of.
        QList<QJsonValue> sorted(arr.begin(), arr.end());
        std::stable_sort(sorted.begin(), sorted.end(), [](const QJsonValue& a, const QJsonValue& b) {
            return a["primaryValue"].toDouble() > b["primaryValue"].toDouble();
        });
        QJsonArray rows;
        for (const auto& r : sorted)
            rows.append(r);

        // What was asked for ("comtrade_<reporter>_<year>_<flow>_<commodity>"), whatever the controls say.
        const QStringList asked = request_id.split(QLatin1Char('_'));
        const auto label_of = [](const QComboBox* combo, const QString& code) {
            const int at = combo->findData(code);
            return at < 0 ? code : combo->itemText(at);
        };
        QString reporter = asked.value(1);
        for (const auto& p : kReporters)
            if (p.second == reporter)
                reporter = p.first;
        const bool chapters = asked.value(4) == QLatin1String("AG2");
        const QString title = QStringLiteral("UN Comtrade: %1 — %2 %3 (%4)")
                                  .arg(reporter, label_of(flow_combo_, asked.value(3)), asked.value(2),
                                       label_of(cmd_combo_, asked.value(4)));
        SeriesMeta meta;
        meta.units = tr("US dollars");
        meta.note = chapters ? tr("Trade with the world, by chapter") : tr("\"World\" is the total of all partners");
        set_stats_visible(false); // one year by partner or chapter: there is no latest or previous value
        set_series_meta(meta);
        display(rows, title,
                {QStringLiteral("partnerDesc"), QStringLiteral("cmdCode"), QStringLiteral("cmdDesc"),
                 QStringLiteral("primaryValue"), QStringLiteral("fobvalue"), QStringLiteral("cifvalue"),
                 QStringLiteral("netWgt")},
                /*keep_row_order=*/true);
        if (result.data["truncated"].toBool()) // after display(), which clears the banner
            set_banner(result.data["note"].toString());
        LOG_DEBUG("UnComtradePanel", QString("Displayed %1 rows").arg(arr.size()));
    }
}

// ── i18n ──────────────────────────────────────────────────────────────────────

void UnComtradePanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    EconPanelBase::changeEvent(event);
}

void UnComtradePanel::retranslateUi() {
    if (reporter_lbl_)
        reporter_lbl_->setText(tr("REPORTER"));
    if (flow_lbl_)
        flow_lbl_->setText(tr("FLOW"));
    if (year_lbl_)
        year_lbl_->setText(tr("YEAR"));
    if (cmd_lbl_)
        cmd_lbl_->setText(tr("COMMODITY"));
    if (flow_combo_ && flow_combo_->count() >= 4) {
        flow_combo_->setItemText(0, tr("Exports"));
        flow_combo_->setItemText(1, tr("Imports"));
        flow_combo_->setItemText(2, tr("Re-exports"));
        flow_combo_->setItemText(3, tr("Re-imports"));
    }
    if (cmd_combo_ && cmd_combo_->count() >= 2) {
        cmd_combo_->setItemText(0, tr("Total (all commodities)"));
        cmd_combo_->setItemText(1, tr("HS 2-digit chapters"));
    }
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens

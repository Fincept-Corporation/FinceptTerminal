// src/screens/equity_research/EquityEarningsTab.cpp
#include "screens/equity_research/EquityEarningsTab.h"

#include "screens/equity_research/EquityResearchFormat.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "screens/equity_research/EquityStatementModel.h"
#include "screens/equity_research/EquitySurprisePanel.h"
#include "services/equity/EquityResearchService.h"
#include "services/equity/EquityTechnicalMath.h"
#include "services/equity/ReportReactions.h"
#include "ui/charts/BarChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLocale>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace earnings_tab_detail {

namespace en_uf = fincept::ui::formatting;
namespace en_tm = fincept::services::equity::tmath;

bool en_ok(double v) {
    return std::isfinite(v);
}

QTableWidgetItem* en_cell(const QString& t, Qt::Alignment a = Qt::AlignRight | Qt::AlignVCenter) {
    auto* it = new QTableWidgetItem(t);
    it->setTextAlignment(a);
    return it;
}

/// The move around a report day, and what is left of it without the index's own over the same days.
struct EnReaction {
    double move = std::nan("");
    double beyond_index = std::nan("");
};
EnReaction en_reaction(const en_tm::Bars& daily, const en_tm::Bars& index, const QDate& report, int days) {
    const auto w = en_tm::move_around(daily, report, days, days);
    return {w.move, w.move - en_tm::return_between(index, w.from, w.to)};
}

} // namespace earnings_tab_detail

using namespace earnings_tab_detail;

EquityEarningsTab::EquityEarningsTab(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = services::equity::EquityResearchService::instance();
    connect(&svc, &services::equity::EquityResearchService::events_loaded, this,
            [this](const services::equity::EquityEvents& e) {
                if (e.symbol != current_symbol_)
                    return;
                events_ = e;
                events_loaded_ = true;
                status_->clear();
                render();
            });
    connect(&svc, &services::equity::EquityResearchService::historical_loaded, this,
            [this](const QString& s, const QString& p, const QVector<services::equity::Candle>& c) {
                const bool share = s == current_symbol_;
                if (p != QLatin1String("max") || c.isEmpty() ||
                    (!share && s != er_ui::benchmark_for(current_symbol_).symbol))
                    return;
                (share ? daily_ : index_) = en_tm::bars_from_candles(en_tm::normalize_daily(c));
                if (events_loaded_)
                    render();
            });
    connect(&svc, &services::equity::EquityResearchService::load_failed, this,
            [this](const services::equity::LoadFailure& f) {
                if (f.symbol != current_symbol_ || f.leg != QLatin1String("Events") || events_loaded_)
                    return;
                status_->show_error(tr("Earnings data unavailable for %1: %2").arg(current_symbol_, f.message.left(160)),
                                    f.message);
            });
    // Re-render what is held once a theme / font change has settled, and for a currency /
    // number-format change (no new request).
    const auto rerender = [this]() {
        if (events_loaded_)
            render();
    };
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, rerender);
    ui::formatting::on_format_changed(this, rerender);
}

void EquityEarningsTab::set_symbol(const QString& symbol) {
    if (symbol == current_symbol_)
        return;
    current_symbol_ = symbol;
    events_ = {};
    daily_ = {};
    index_ = {};
    events_loaded_ = false;
    render();
    request(false);
}

void EquityEarningsTab::request(bool force) {
    if (current_symbol_.isEmpty())
        return;
    status_->show_loading(tr("Loading earnings for %1…").arg(current_symbol_));
    auto& svc = services::equity::EquityResearchService::instance();
    svc.fetch_events(current_symbol_, force);
    svc.load_historical_only(current_symbol_, QStringLiteral("max"));
    if (const auto index = er_ui::benchmark_for(current_symbol_); !index.symbol.isEmpty())
        svc.load_historical_only(index.symbol, QStringLiteral("max"));
}

void EquityEarningsTab::build_ui() {
    setObjectName(QStringLiteral("equityEarningsTab"));
    er_ui::apply_style(this, []() {
        return QStringLiteral("#equityEarningsTab, QWidget#earnContent { background:%1; }"
                              "QScrollArea#earnScroll { background:transparent; border:0; }")
                   .arg(ui::colors::BG_BASE()) +
               er_ui::stylesheet();
    });
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("earnScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("earnContent"));
    auto* vl = new QVBoxLayout(content);
    vl->setContentsMargins(8, 8, 8, 8);
    vl->setSpacing(6);
    status_ = new er_ui::StatusStrip(content);
    connect(status_, &er_ui::StatusStrip::retry_requested, this, [this]() { request(true); });
    vl->addWidget(status_);
    kpis_ = new ui::KpiStrip(content);
    kpis_->set_max_columns(6);
    vl->addWidget(kpis_);
    auto* charts = new QHBoxLayout;
    QVBoxLayout* b1 = nullptr;
    auto* p1 = er_ui::panel(QString(), &b1, &eps_title_, content);
    eps_chart_ = new ui::BarChart(p1);
    eps_chart_->setMinimumHeight(ui::metrics::height(240));
    b1->addWidget(eps_chart_);
    charts->addWidget(p1, 3);
    QVBoxLayout* b2 = nullptr;
    auto* p2 = er_ui::panel(QString(), &b2, &surprise_title_, content);
    surprise_chart_ = new ui::BarChart(p2);
    surprise_chart_->set_signed_colors(true);
    surprise_chart_->set_show_values(true);
    surprise_chart_->setMinimumHeight(ui::metrics::height(240));
    b2->addWidget(surprise_chart_);
    charts->addWidget(p2, 2);
    vl->addLayout(charts);
    reaction_map_ = new EquitySurprisePanel(content);
    vl->addWidget(reaction_map_);
    QVBoxLayout* b3 = nullptr;
    auto* p3 = er_ui::panel(QString(), &b3, &table_title_, content);
    table_ = new QTableWidget(p3);
    table_->setObjectName(QStringLiteral("erTable"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    ui::metrics::follow_row_height(table_, 22);
    table_->setMinimumHeight(ui::metrics::height(260));
    b3->addWidget(table_);
    vl->addWidget(p3);
    note_ = new QLabel(content);
    note_->setObjectName(QStringLiteral("erNote"));
    note_->setWordWrap(true);
    vl->addWidget(note_);
    vl->addStretch();
    scroll->setWidget(content);
    retranslateUi();
}

void EquityEarningsTab::render() {
    kpis_->clear();
    eps_chart_->clear();
    surprise_chart_->clear();
    table_->setRowCount(0);
    reaction_map_->set_data(daily_, index_, er_ui::benchmark_for(current_symbol_).name, events_.earnings);
    if (!events_loaded_) {
        eps_chart_->set_state(ui::PaintedChart::Loading);
        surprise_chart_->set_state(ui::PaintedChart::Loading);
        note_->clear();
        return;
    }
    // Two measures that never share a column, a bar or a surprise: the analysts' adjusted EPS
    // per quoted share (estimate and actual), and the diluted EPS of the accounts, per ordinary
    // share in the currency they are filed in — shown where the analysts' actual is missing.
    const QString eps_ccy = equity_fmt::analyst_eps_currency(events_);
    const QString filed_ccy =
        events_.statement_currency.isEmpty() ? QString() : en_uf::major_currency(events_.statement_currency);
    bool any_filed = false;
    const int fy = events_.last_fiscal_year_end.isValid()
                       ? events_.last_fiscal_year_end.addDays(-7LL * (events_.last_fiscal_year_end.day() <= 7)).month()
                       : 12;
    auto fiscal = [fy](const services::equity::EarningsEvent& e) {
        if (e.quarter.isValid())
            return fin_model::fiscal_quarter_label(e.quarter, fy);
        return QStringLiteral("~%1").arg(en_uf::calendar_date(e.report_date, en_uf::DateStyle::Short));
    };
    auto eps = [&eps_ccy](double v) { return equity_fmt::eps(v, eps_ccy); };

    // KPIs.
    auto tile = [&](const QString& label, const QString& value, const QString& sub = {}, const QString& tip = {}) {
        auto* t = kpis_->add_tile(label);
        t->set_compact(true);
        t->set_value(value);
        if (!sub.isEmpty())
            t->set_sub_label(sub);
        if (!tip.isEmpty())
            t->set_tooltip_text(tip);
        return t;
    };
    // Yahoo keeps the last report date as "next" until the following one is announced.
    if (events_.next_earnings.isValid() && events_.next_earnings < QDate::currentDate()) {
        tile(tr("LAST REPORT"), en_uf::calendar_date(events_.next_earnings), tr("next date not announced yet"),
             tr("%n day(s) ago", "", static_cast<int>(events_.next_earnings.daysTo(QDate::currentDate()))));
    } else if (events_.next_earnings.isValid()) {
        QString sub;
        if (en_ok(events_.est_eps_avg))
            sub = tr("EPS est. %1").arg(eps(events_.est_eps_avg));
        if (en_ok(events_.est_eps_low) && en_ok(events_.est_eps_high))
            sub += tr(" (%1 – %2)").arg(eps(events_.est_eps_low), eps(events_.est_eps_high));
        tile(tr("NEXT REPORT"), en_uf::calendar_date(events_.next_earnings), sub,
             tr("%n day(s) away", "", static_cast<int>(QDate::currentDate().daysTo(events_.next_earnings))));
    }
    int beats = 0, scored = 0;
    QVector<services::equity::ReportReaction> reactions;
    QStringList cats;
    ui::BarSeries est_s, act_s, sur_s;
    est_s.name = tr("Estimate");
    act_s.name = tr("Actual");
    sur_s.name = tr("Surprise");
    const QString index_name = er_ui::benchmark_for(current_symbol_).name;
    QStringList heads{tr("QUARTER"),  tr("REPORTED"),  tr("EPS ESTIMATE"), tr("EPS ACTUAL"),
                      tr("SURPRISE"), tr("−1/+1 DAY"), tr("−5/+5 DAYS")};
    if (!index_name.isEmpty())
        heads << tr("−1/+1 VS INDEX") << tr("−5/+5 VS INDEX");
    table_->setColumnCount(static_cast<int>(heads.size()));
    table_->setHorizontalHeaderLabels(heads);
    for (int c = 7; c < heads.size(); ++c)
        table_->horizontalHeaderItem(c)->setToolTip(
            tr("The share's move less the %1's over the same days").arg(index_name));
    const auto& rows = events_.earnings;
    table_->setRowCount(rows.size());
    auto signed_item = [](double v) {
        auto* c = en_cell(en_ok(v) ? en_uf::fraction_pct(v, 1, true) : equity_fmt::dash());
        if (en_ok(v) && v != 0.0)
            c->setForeground(QColor(v > 0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
        return c;
    };
    auto points_item = [](double v) { // a difference of two percentages
        auto* c = en_cell(en_ok(v) ? en_uf::pp(v * 100.0, 1) : equity_fmt::dash());
        if (en_ok(v) && v != 0.0)
            c->setForeground(QColor(v > 0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
        return c;
    };
    for (int i = 0; i < rows.size(); ++i) {
        const auto& e = rows[rows.size() - 1 - i]; // newest first in the table
        double surprise = e.surprise_pct;
        if (!en_ok(surprise) && en_ok(e.eps_actual) && en_ok(e.eps_estimate) && e.eps_estimate != 0.0)
            surprise = (e.eps_actual - e.eps_estimate) / std::fabs(e.eps_estimate) * 100.0;
        const auto [r1, r1x] = en_reaction(daily_, index_, e.report_date, 1);
        const auto [r5, r5x] = en_reaction(daily_, index_, e.report_date, 5);
        table_->setItem(i, 0, en_cell(fiscal(e), Qt::AlignLeft | Qt::AlignVCenter));
        auto* rep = en_cell(e.report_date.isValid() ? en_uf::calendar_date(e.report_date) + (e.date_estimated ? QStringLiteral(" *") : QString())
                                                    : equity_fmt::dash(),
                            Qt::AlignLeft | Qt::AlignVCenter);
        if (e.date_estimated)
            rep->setToolTip(tr("Estimated from the trading volume — Yahoo no longer serves this report date"));
        table_->setItem(i, 1, rep);
        table_->setItem(i, 2, en_cell(eps(e.eps_estimate)));
        const bool filed = !en_ok(e.eps_actual) && en_ok(e.eps_reported);
        auto* actual = en_cell(filed ? tr("%1 †").arg(equity_fmt::eps(e.eps_reported, filed_ccy)) : eps(e.eps_actual));
        if (filed) {
            any_filed = true;
            actual->setToolTip(
                tr("Diluted EPS from the company's accounts, per ordinary share. Analysts estimate adjusted "
                   "EPS, so this is not compared with the estimate."));
        }
        table_->setItem(i, 3, actual);
        auto* s = en_cell(en_ok(surprise) ? en_uf::pct(surprise, 1, true) : equity_fmt::dash());
        if (en_ok(surprise))
            s->setForeground(QColor(surprise >= 0 ? ui::colors::SUCCESS() : ui::colors::DANGER()));
        table_->setItem(i, 4, s);
        table_->setItem(i, 5, signed_item(r1));
        table_->setItem(i, 6, signed_item(r5));
        if (!index_name.isEmpty()) {
            table_->setItem(i, 7, points_item(r1x));
            table_->setItem(i, 8, points_item(r5x));
        }
        if (en_ok(surprise)) {
            ++scored;
            beats += surprise > 0 ? 1 : 0;
        }
        reactions.append({r1, r1x, r5, e.date_estimated});
    }
    // Charts: oldest → newest, up to 12 quarters with an EPS figure.
    for (const auto& e : rows) {
        if (!en_ok(e.eps_actual) && !en_ok(e.eps_estimate))
            continue;
        cats << fiscal(e);
        est_s.values << e.eps_estimate;
        act_s.values << e.eps_actual;
        double surprise = e.surprise_pct;
        if (!en_ok(surprise) && en_ok(e.eps_actual) && en_ok(e.eps_estimate) && e.eps_estimate != 0.0)
            surprise = (e.eps_actual - e.eps_estimate) / std::fabs(e.eps_estimate) * 100.0;
        sur_s.values << surprise;
    }
    if (cats.size() > 12) {
        const int drop = static_cast<int>(cats.size()) - 12;
        cats = cats.mid(drop);
        est_s.values = est_s.values.mid(drop);
        act_s.values = act_s.values.mid(drop);
        sur_s.values = sur_s.values.mid(drop);
    }
    if (scored > 0)
        tile(tr("BEAT RATE"), tr("%1 of %2").arg(beats).arg(scored), en_uf::fraction_pct(static_cast<double>(beats) / scored, 0, false),
             tr("Quarters whose reported EPS beat the consensus estimate"));
    if (!rows.isEmpty()) {
        const auto& last = rows.last();
        double s = last.surprise_pct;
        if (!en_ok(s) && en_ok(last.eps_actual) && en_ok(last.eps_estimate) && last.eps_estimate != 0.0)
            s = (last.eps_actual - last.eps_estimate) / std::fabs(last.eps_estimate) * 100.0;
        if (en_ok(s))
            tile(tr("LAST SURPRISE"), en_uf::pct(s, 1, true), fiscal(last))
                ->set_tone(s >= 0 ? ui::StatTile::Tone::Positive : ui::StatTile::Tone::Negative);
    }
    const services::equity::ReactionAverages avg = services::equity::average_reactions(reactions);
    const QString left_out =
        avg.left_out > 0
            ? QLatin1Char('\n') + tr("%n report(s) with a day inferred from the volume (*) left out: such a "
                                     "day is picked for its unusual trading.",
                                     "", avg.left_out)
            : QString();
    if (avg.day.count > 0)
        tile(tr("AVG MOVE −1/+1 DAY"), en_uf::fraction_pct(avg.day.mean, 1, true),
             tr("avg absolute %1").arg(en_uf::fraction_pct(avg.day.mean_size, 1, false)),
             tr("Close the day before the report to the close the day after, averaged over %n report(s)", "",
                avg.day.count) +
                 left_out);
    else if (avg.left_out > 0)
        tile(tr("AVG MOVE −1/+1 DAY"), equity_fmt::dash(), tr("no report day on file"), left_out.trimmed());
    if (avg.week.count > 0)
        tile(tr("AVG MOVE −5/+5 DAYS"), en_uf::fraction_pct(avg.week.mean, 1, true), QString(),
             tr("Averaged over %n report(s)", "", avg.week.count) + left_out);
    if (avg.day_less_index.count > 0)
        tile(tr("AVG −1/+1 VS INDEX"), en_uf::pp(avg.day_less_index.mean * 100.0, 1), index_name,
             tr("The share's move around a report less the %1's over the same days, averaged over %n report(s)", "",
                avg.day_less_index.count)
                     .arg(index_name) +
                 left_out);

    if (cats.isEmpty() && any_filed) {
        // No analyst covers it: the accounts' own EPS, alone.
        ui::BarSeries filed_s;
        filed_s.name = tr("Diluted EPS in the accounts");
        for (const auto& e : rows)
            if (en_ok(e.eps_reported)) {
                cats << fiscal(e);
                filed_s.values << e.eps_reported;
            }
        const int drop = std::max(0, static_cast<int>(cats.size()) - 12);
        cats = cats.mid(drop);
        filed_s.values = filed_s.values.mid(drop);
        eps_chart_->set_categories(cats);
        eps_chart_->set_series({filed_s});
        eps_chart_->set_state(ui::PaintedChart::Ready);
        eps_chart_->set_value_formatter([filed_ccy](double v) { return equity_fmt::eps(v, filed_ccy); });
        surprise_chart_->set_state(ui::PaintedChart::Empty, tr("No estimates on record"));
    } else if (cats.isEmpty()) {
        eps_chart_->set_state(ui::PaintedChart::Empty, tr("No quarterly EPS history (half-yearly reporters have none)"));
        surprise_chart_->set_state(ui::PaintedChart::Empty, tr("No estimates on record"));
    } else {
        eps_chart_->set_categories(cats);
        eps_chart_->set_series({est_s, act_s});
        eps_chart_->set_state(ui::PaintedChart::Ready);
        eps_chart_->set_value_formatter([eps_ccy](double v) { return equity_fmt::eps(v, eps_ccy); });
        surprise_chart_->set_categories(cats);
        surprise_chart_->set_series({sur_s});
        surprise_chart_->set_state(ui::PaintedChart::Ready);
        surprise_chart_->set_value_formatter([](double v) { return en_uf::pct(v, 1, true); });
    }
    QStringList note;
    note
        << (eps_ccy.isEmpty()
                ? tr("estimate and actual are adjusted EPS as analysts count it, per quoted share; the source does not "
                     "name their currency")
                : tr("estimate and actual are adjusted EPS as analysts count it, per quoted share in %1").arg(eps_ccy));
    if (any_filed)
        note << (filed_ccy.isEmpty() ? tr("† diluted EPS from the accounts, per ordinary share")
                                     : tr("† diluted EPS from the accounts, per ordinary share in %1").arg(filed_ccy));
    note << tr("* report date estimated from the trading volume after the quarter end; not in the averages");
    note << tr("reactions from daily closes; fiscal quarters follow the fiscal year ending in %1")
                .arg(QLocale().monthName(fy));
    note_->setText(note.join(QStringLiteral(" · ")));
}

void EquityEarningsTab::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void EquityEarningsTab::retranslateUi() {
    eps_title_->setText(tr("EPS — ESTIMATE VS ACTUAL"));
    surprise_title_->setText(tr("SURPRISE (%)"));
    table_title_->setText(tr("EARNINGS HISTORY AND PRICE REACTION"));
    if (events_loaded_)
        render();
}

} // namespace fincept::screens

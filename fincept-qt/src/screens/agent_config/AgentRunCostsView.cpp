// src/screens/agent_config/AgentRunCostsView.cpp
#include "screens/agent_config/AgentRunCostsView.h"

#include "services/analytics/RateRange.h"
#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QBoxLayout>
#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace economics = fincept::agent_tasks::economics;
using economics::CostSpread;
using economics::GroupStats;
using economics::RunCostFact;
using economics::Spending;

namespace {

constexpr int kArcWide = 1100; // from here on there are two columns
constexpr int kArcRows = 8;    // engines and models listed

QString arc_sheet() {
    return QStringLiteral("#arcRoot{background:%1;}#arcCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#arcPage{background:transparent;border:none;}"
                          "QWidget#arcBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

/// "$0.021", "$1.32", "12.5 cr": enough digits to compare, not more.
QString arc_money(double v, bool credits, bool at_least = false) {
    if (!std::isfinite(v))
        return fmt::placeholder();
    const QString text = credits ? AgentRunCostsView::tr("%1 cr").arg(fmt::number(v, v >= 100 ? 0
                                                                                     : v >= 1 ? 1
                                                                                              : 2))
                                 : fmt::vendor_cost(v, v >= 100    ? 0
                                                       : v >= 1    ? 2
                                                       : v >= 0.01 ? 3
                                                                   : 4);
    return at_least ? QStringLiteral("≥ ") + text : text;
}

QString arc_pct(double fraction) {
    return fmt::fraction_pct(fraction, 0, false);
}

QString arc_minutes(double v) {
    if (!std::isfinite(v))
        return fmt::placeholder();
    return v < 1    ? AgentRunCostsView::tr("%1 s").arg(fmt::number(60 * v, 0))
           : v < 90 ? AgentRunCostsView::tr("%1 min").arg(fmt::number(v, v < 10 ? 1 : 0))
                    : AgentRunCostsView::tr("%1 h").arg(fmt::number(v / 60, 1));
}

} // namespace

QString AgentRunCostsView::group_of(const agent_runs::RunRow& row) {
    static const QRegularExpression version(QStringLiteral("\\s+v?\\d[\\w.\\-]*$"));
    QString engine = row.engine_label;
    engine.remove(version);
    // The model column of an agentic task shows its step.
    if (row.engine == agent_runs::Engine::Agentic || row.model.isEmpty())
        return engine;
    return engine + QStringLiteral(" · ") + row.model;
}

AgentRunCostsView::AgentRunCostsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("arcRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(arc_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    tiles_->set_spacing(4);
    tiles_->set_min_tile_width(ui::metrics::width(140));
    for (const char* key : {"runs", "rate", "dollars", "credits", "result", "lost", "time"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* page = new QScrollArea(this);
    page->setObjectName(QStringLiteral("arcPage"));
    page->setWidgetResizable(true);
    page->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("arcBody"));
    page->setWidget(body);
    root->addWidget(page, 1);

    const auto card = [body](ui::PanelHeader** header, QWidget* inside) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("arcCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        v->addWidget(inside);
        v->addStretch(1);
        return frame;
    };
    halves_ = new QBoxLayout(QBoxLayout::TopToBottom, body);
    halves_->setContentsMargins(0, 0, 0, 0);
    halves_->setSpacing(4);
    const auto column = [this]() {
        auto* v = new QVBoxLayout;
        v->setSpacing(4);
        halves_->addLayout(v, 1);
        return v;
    };
    QVBoxLayout* left = column();
    readings_ = new ui::InsightList(body);
    left->addWidget(card(&readings_header_, readings_));
    success_ = new ui::RangeRows(body);
    success_->set_scale(ui::RangeRows::Scale::Shared);
    success_->set_axis_range(0, 100);
    success_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    left->addWidget(card(&success_header_, success_));
    left->addStretch(1);
    QVBoxLayout* right = column();
    dollars_ = new ui::RangeRows(body);
    dollars_->set_scale(ui::RangeRows::Scale::Shared);
    dollars_card_ = card(&dollars_header_, dollars_);
    right->addWidget(dollars_card_);
    credits_ = new ui::RangeRows(body);
    credits_->set_scale(ui::RangeRows::Scale::Shared);
    credits_card_ = card(&credits_header_, credits_);
    right->addWidget(credits_card_);
    right->addStretch(1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void AgentRunCostsView::set_runs(const QVector<agent_runs::RunRow>& rows) {
    using economics::Outcome;
    QVector<economics::FinishedRun> runs;
    runs.reserve(rows.size());
    unfinished_ = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const agent_runs::RunRow& r : rows) {
        if (!agent_runs::is_finished_status(r.status)) {
            ++unfinished_;
            continue;
        }
        economics::FinishedRun f;
        f.group = group_of(r);
        f.outcome = r.status == QLatin1String("succeeded") ? Outcome::Succeeded
                    : r.status == QLatin1String("failed")  ? Outcome::Failed
                                                           : Outcome::Stopped;
        f.cost = r.cost < 0 ? economics::kUnknown : r.cost;
        f.credits = r.cost_in_credits;
        f.at_least = r.cost_partial;
        if (r.has_duration())
            f.minutes = double(r.duration_ms(now)) / 60'000;
        f.error = r.error;
        runs.append(f);
    }
    economics_ = economics::run_economics(runs);
    render();
}

void AgentRunCostsView::render() {
    render_tiles();
    render_readings();
    render_success();
    render_costs(dollars_, false);
    render_costs(credits_, true);
    dollars_card_->setVisible(economics_.all.dollars.runs > 0 || economics_.all.credits.runs == 0);
    credits_card_->setVisible(economics_.all.credits.runs > 0);
}

void AgentRunCostsView::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto set = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const GroupStats& all = economics_.all;
    set("runs", QString::number(all.runs()), unfinished_ > 0 ? tr("still open: %1").arg(unfinished_) : QString());
    set("rate", all.decided() > 0 ? arc_pct(all.rate()) : fmt::placeholder(),
        all.decided() > 0 ? tr("%1 of %2").arg(all.succeeded).arg(all.decided()) : tr("no run is over"));
    const auto spent = [&](const Spending& s, bool credits) {
        return s.runs > 0 ? arc_money(s.total, credits, s.at_least) : fmt::placeholder();
    };
    const auto known = [&](const Spending& s) {
        return s.runs > 0 ? tr("known for %1 of %2").arg(s.runs).arg(all.runs()) : tr("none reported");
    };
    set("dollars", spent(all.dollars, false), known(all.dollars));
    set("credits", spent(all.credits, true), known(all.credits));
    // One figure needs one unit: the one more runs were paid in.
    const bool in_credits = all.credits.runs > all.dollars.runs;
    const Spending& main = in_credits ? all.credits : all.dollars;
    set("result", arc_money(main.per_result(), in_credits, main.at_least), tr("failures included"));
    const double lost = main.lost_share();
    set("lost", std::isfinite(lost) ? arc_pct(lost) : fmt::placeholder(),
        main.runs > 0 ? arc_money(main.lost, in_credits, main.at_least) : tr("none reported"),
        lost >= 0.25 ? Tone::Warning : Tone::Neutral);
    set("time", arc_minutes(all.median_minutes), tr("median"));
}

void AgentRunCostsView::render_success() {
    QVector<ui::RangeRow> rows;
    int left_out = 0;
    for (const GroupStats& g : std::as_const(economics_.groups)) {
        if (g.decided() == 0)
            continue;
        if (rows.size() >= kArcRows) {
            ++left_out;
            continue;
        }
        const services::analytics::RateRange band = services::analytics::rate_range(g.succeeded, g.decided());
        ui::RangeRow r;
        r.label = g.name;
        r.low = 100 * band.low;
        r.high = 100 * band.high;
        r.current = 100 * g.rate();
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = arc_pct(g.rate());
        r.note = tr("%1 of %2").arg(g.succeeded).arg(g.decided());
        if (g.stopped > 0)
            r.details.append({tr("Stopped, not counted"), QString::number(g.stopped)});
        r.details.append({tr("Median time"), arc_minutes(g.median_minutes)});
        rows.append(r);
    }
    success_->set_rows(rows);
    success_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                        tr("No run in the list has succeeded or failed yet."));
    success_header_->set_badge(left_out > 0 ? tr("not shown: %1").arg(left_out) : QString());
}

void AgentRunCostsView::render_costs(ui::RangeRows* list, bool credits) {
    QVector<ui::RangeRow> rows;
    double most = 0;
    for (const GroupStats& g : std::as_const(economics_.groups)) {
        const Spending& s = credits ? g.credits : g.dollars;
        const CostSpread& c = credits ? g.credit_runs : g.dollar_runs;
        if (s.runs == 0 || rows.size() >= kArcRows)
            continue;
        ui::RangeRow r;
        r.label = g.name;
        r.low = c.low;
        r.high = c.high;
        r.box_low = c.q1;
        r.box_high = c.q3;
        r.current = c.median;
        r.format = [credits](double v) { return arc_money(v, credits); };
        r.value_text = arc_money(s.per_result(), credits, s.at_least);
        r.note = s.runs < g.runs() ? tr("%1 of %2").arg(s.runs).arg(g.runs()) : QString::number(s.runs);
        r.details.append({tr("Median run"), arc_money(c.median, credits)});
        r.details.append({tr("Spent in all"), arc_money(s.total, credits, s.at_least)});
        r.details.append({tr("On runs without a result"), arc_money(s.lost, credits, s.at_least)});
        most = std::max(most, c.high);
        rows.append(r);
    }
    // One precision for the whole axis.
    const int decimals = credits ? (most >= 10 ? 0 : 1) : most >= 100 ? 0 : most >= 1 ? 2 : most >= 0.01 ? 3 : 4;
    list->set_value_formatter([credits, decimals](double v) {
        return credits ? tr("%1 cr").arg(fmt::number(v, decimals)) : fmt::vendor_cost(v, decimals);
    });
    list->set_axis_range(0, most > 0 ? 1.04 * most : 1);
    list->set_rows(rows);
    list->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                    economics_.all.runs() > 0 ? tr("None of these runs reported what it cost.")
                                              : tr("No run in the list is over yet."));
}

QString AgentRunCostsView::sentence(const RunCostFact& f, QString* basis) const {
    using Kind = RunCostFact::Kind;
    switch (f.kind) {
        case Kind::FewRuns:
            *basis = tr("Every share here can still change a lot.");
            return tr("Runs that succeeded or failed so far: %1, too few to compare.").arg(f.n);
        case Kind::CheaperResult:
            *basis = tr("%1 against %2 with %3, failures included.")
                         .arg(arc_money(f.a, f.credits), arc_money(f.b, f.credits, f.at_least), f.other);
            return (f.credits ? tr("In credits, a result costs least with %1.")
                              : tr("In dollars, a result costs least with %1."))
                .arg(f.name);
        case Kind::MoreReliable:
            *basis = tr("%1 against %2 with %3: more than chance explains. The tasks may differ, too.")
                         .arg(arc_pct(f.a), arc_pct(f.b), f.other);
            return tr("Succeeds most often: %1.").arg(f.name);
        case Kind::NoneMoreReliable:
            *basis = tr("%1 compared; their shares differ by no more than chance explains.").arg(f.n);
            return tr("None succeeds clearly more often than the others.");
        case Kind::Lost:
            *basis =
                tr("%1 in all, spent on runs that failed or were stopped.").arg(arc_money(f.b, f.credits, f.at_least));
            return (f.credits ? tr("%1 of the credits went to runs without a result.")
                              : tr("%1 of the dollars went to runs without a result."))
                .arg(arc_pct(f.a));
        case Kind::CommonError:
            *basis = f.name;
            return tr("One error is behind %1 of %2 failures.").arg(f.n).arg(f.m);
        case Kind::CostUnknown:
            *basis = tr("%1. They are left out of every cost here, not counted as free.").arg(f.name);
            return tr("Runs that did not report a cost: %1 of %2.").arg(f.n).arg(f.m);
    }
    return {};
}

void AgentRunCostsView::render_readings() {
    using Kind = RunCostFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<RunCostFact> facts = economics::run_cost_facts(economics_);
    for (const RunCostFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Kind::Lost || f.kind == Kind::CommonError || f.kind == Kind::CostUnknown ||
            f.kind == Kind::FewRuns)
            i.tone = Tone::Caution;
        else if (f.kind == Kind::MoreReliable || f.kind == Kind::CheaperResult)
            i.tone = Tone::Good;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(economics_.all.runs() > 0 ? tr("Nothing stands out.")
                                                        : tr("The readings follow when a run in the list is over."));
}

void AgentRunCostsView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    halves_->setDirection(width() >= ui::metrics::width(kArcWide) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void AgentRunCostsView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void AgentRunCostsView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("runs", tr("RUNS OVER"), tr("Runs in the list that have ended. The filters above the list apply here too."));
    tile("rate", tr("SUCCEED"),
         tr("Of the runs that succeeded or failed. Cancelled and interrupted ones are neither."));
    tile("dollars", tr("IN DOLLARS"),
         tr("What the runs themselves reported in US dollars, which is no bill. Dollars and credits are never added."));
    tile("credits", tr("IN CREDITS"), tr("What the runs reported in credits. Dollars and credits are never added."));
    tile("result", tr("COST PER RESULT"),
         tr("Everything spent on runs with a known cost, failures included, for each run that succeeded."));
    tile("lost", tr("WITHOUT RESULT"), tr("Share of the money spent on runs that failed or were stopped."));
    tile("time", tr("TIME PER RUN"),
         tr("Of the runs that succeeded; half of them took longer. Waiting counts where the engine does not leave it "
            "out."));
    readings_header_->set_title(tr("What stands out"));
    success_header_->set_title(tr("How often they succeed"));
    dollars_header_->set_title(tr("What a run costs, dollars"));
    credits_header_->set_title(tr("What a run costs, credits"));
    readings_->setAccessibleName(tr("What stands out"));
    success_->setAccessibleName(tr("Share of runs that succeed, by engine and model"));
    dollars_->setAccessibleName(tr("Cost of a run in dollars, by engine and model"));
    credits_->setAccessibleName(tr("Cost of a run in credits, by engine and model"));
    success_->set_headings(tr("Engine and model"), tr("Share, with its 95% range"), tr("Succeed"), tr("Runs"));
    success_->set_range_names(tr("95% range"), {});
    success_->set_value_name(tr("Succeed"));
    for (ui::RangeRows* list : {dollars_, credits_}) {
        list->set_headings(tr("Engine and model"), tr("Cheapest … dearest run"), tr("Per result"), tr("Known"));
        list->set_range_names(tr("Cheapest … dearest"), tr("Middle half"));
        list->set_value_name(tr("Per result"));
    }
    render();
}

} // namespace fincept::screens

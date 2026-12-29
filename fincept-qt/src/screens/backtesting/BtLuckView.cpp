// src/screens/backtesting/BtLuckView.cpp
#include "screens/backtesting/BtLuckView.h"

#include "ui/charts/RangeRows.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QBoxLayout>
#include <QEvent>
#include <QResizeEvent>

#include <cmath>

namespace fincept::screens::bt {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;
using services::backtest::RunFact;

namespace {

constexpr int kBtlWide = 900;      // from here on the readings stand beside the rows
constexpr double kBtlForever = 50; // years nobody waits for

QString btl_ratio(double v) {
    return fmt::number(v, 2);
}

} // namespace

QString BtLuckView::odds(double chance) {
    if (chance < 0.001)
        return tr("less than 1 time in %1").arg(fmt::number(1000, 0));
    if (chance >= 0.15)
        return tr("about %1 times in 10").arg(std::lround(10 * chance));
    const double one_in = 1 / chance;
    const double step = one_in < 20 ? 1 : one_in < 100 ? 5 : 50;
    return tr("about 1 time in %1").arg(fmt::number(step * std::round(one_in / step), 0));
}

QString BtLuckView::chance_text(double chance) {
    // Never "0%" or "100%", which would say impossible or certain.
    return chance < 0.005   ? QStringLiteral("< ") + fmt::pct(1, 0, false)
           : chance > 0.995 ? QStringLiteral("> ") + fmt::pct(99, 0, false)
                            : fmt::fraction_pct(chance, 0, false);
}

QString BtLuckView::length(double years) {
    return years < 1 ? tr("%1 months").arg(fmt::number(12 * years, 0)) : tr("%1 years").arg(fmt::number(years, 1));
}

QString BtLuckView::time_needed(double years) {
    if (!std::isfinite(years))
        return {};
    return years > kBtlForever
               ? tr("At this rate it takes over %1 years to get to 1 in 20.").arg(fmt::number(kBtlForever, 0))
               : tr("At this rate it takes %1 to get to 1 in 20.").arg(length(years));
}

BtLuckView::BtLuckView(QWidget* parent) : QWidget(parent) {
    layout_ = new QBoxLayout(QBoxLayout::TopToBottom, this);
    layout_->setContentsMargins(0, 0, 0, 0);
    layout_->setSpacing(6);
    rows_ = new ui::RangeRows(this);
    rows_->set_scale(ui::RangeRows::Scale::Shared);
    rows_->set_reference(0);
    rows_->set_value_formatter([](double v) { return fmt::number(v, 1); });
    layout_->addWidget(rows_, 1);
    readings_ = new ui::InsightList(this);
    readings_->set_max_items(4);
    layout_->addWidget(readings_, 1);
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void BtLuckView::show_run(const services::backtest::BtRunPtr& run) {
    if (run == run_)
        return;
    run_ = run;
    evidence_ = run ? services::backtest::run_evidence(run->returns, run->benchmark, run->assumptions.risk_free_rate,
                                                       run->periods_per_year)
                    : services::backtest::RunEvidence();
    render();
}

QString BtLuckView::benchmark_name() const {
    return run_ && !run_->benchmark_symbol.isEmpty() ? run_->benchmark_symbol : tr("the benchmark");
}

void BtLuckView::render() {
    const services::backtest::RunEvidence& e = evidence_;
    QVector<ui::RangeRow> rows;
    if (e.judged()) {
        const auto measured = [&rows](const QString& name, const an::SharpeEvidence& s, double reported) {
            ui::RangeRow r;
            r.label = name;
            r.low = s.sharpe - 2 * s.error;
            r.high = s.sharpe + 2 * s.error;
            r.box_low = s.sharpe - s.error;
            r.box_high = s.sharpe + s.error;
            r.current = s.sharpe;
            r.tone = ui::RangeRow::Tone::Accent;
            r.value_text = btl_ratio(s.sharpe);
            r.note = chance_text(1 - s.above_zero);
            r.format = btl_ratio;
            if (std::isfinite(reported))
                r.details.append({tr("As the engine reports it"), btl_ratio(reported)});
            rows.append(r);
        };
        const auto lucky = [&rows, &e](const QString& name, double ratio, int tries) {
            ui::RangeRow r;
            r.label = name;
            r.current = ratio;
            r.value_text = btl_ratio(ratio);
            r.note = chance_text(services::backtest::lucky_best_chance(e.over_cash, tries));
            r.format = btl_ratio;
            r.details.append({tr("As good as this run"), r.note});
            rows.append(r);
        };
        if (e.over_benchmark.n > 0)
            measured(tr("Above %1").arg(benchmark_name()), e.over_benchmark, services::backtest::kNoEvidence);
        const double reported =
            run_->metrics.value(QStringLiteral("performance.sharpeRatio"), services::backtest::kNoEvidence);
        measured(run_->assumptions.risk_free_rate > 0 ? tr("Above cash") : tr("Above zero"), e.over_cash, reported);
        lucky(tr("Best of 10, by luck"), e.lucky_10, 10);
        lucky(tr("Best of 100, by luck"), e.lucky_100, 100);
    }
    rows_->set_rows(rows);
    rows_->set_state(
        rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
        run_ ? tr("Needs %1 returns that move, the run has %2.").arg(services::backtest::kMinRunReturns).arg(e.returns)
             : tr("No run yet."));

    using Kind = RunFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<RunFact> facts = run_ ? services::backtest::run_facts(e, run_->synthetic) : QVector<RunFact>();
    for (const RunFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        const bool rare = f.a <= 0.05;
        switch (f.kind) {
            case Kind::ByLuck:
            case Kind::LeadByLuck:
                i.tone = rare ? Tone::Good : Tone::Neutral;
                break;
            case Kind::ManyTries:
                i.tone = f.b <= 0.05 ? Tone::Good : rare ? Tone::Neutral : Tone::Caution;
                break;
            case Kind::LagBeyondLuck:
                i.tone = Tone::Bad;
                break;
            case Kind::MadeUpPrices:
            case Kind::TooShort:
            case Kind::NoReturn:
                i.tone = Tone::Caution;
                break;
            default:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
}

QString BtLuckView::sentence(const RunFact& f, QString* basis) const {
    using Kind = RunFact::Kind;
    switch (f.kind) {
        case Kind::MadeUpPrices:
            *basis = tr("Use it to test the rules, not to judge them.");
            return tr("The prices are made up: the run says nothing about the market.");
        case Kind::TooShort:
            *basis = tr("From %1 returns on a run is judged.").arg(services::backtest::kMinRunReturns);
            return tr("Too short to tell skill from luck: %1 returns.").arg(f.n);
        case Kind::ByLuck:
            *basis = tr("%1 of returns.").arg(length(f.b));
            if (f.a > 0.05)
                *basis += QLatin1Char(' ') + time_needed(f.c);
            if (evidence_.repeats)
                *basis +=
                    QLatin1Char(' ') + tr("They follow each other (%1): allowed for.").arg(btl_ratio(evidence_.repeat));
            return tr("Luck alone gives a ratio this good %1.").arg(odds(f.a));
        case Kind::NoReturn:
            *basis = tr("%1 of returns: there is no lead to test.").arg(length(f.b));
            return tr("The run has not earned more than cash.");
        case Kind::LeadByLuck:
            *basis = f.a > 0.05 ? time_needed(f.c) : tr("Measured on the growth above it, bar by bar.");
            return tr("Luck alone gives a lead over %1 this steady %2.").arg(benchmark_name(), odds(f.a));
        case Kind::NoLead:
            *basis = tr("The gap is within what chance explains.");
            return tr("No lead over %1: bar by bar the run did no better.").arg(benchmark_name());
        case Kind::LagBeyondLuck:
            *basis = tr("Measured on the growth below it, bar by bar.");
            return tr("Bad luck alone gives a lag behind %1 this steady %2.").arg(benchmark_name(), odds(f.a));
        case Kind::ManyTries:
            *basis = tr("Count the variants you tried. The best of 10 worthless ones shows %1 on average, of 100 %2.")
                         .arg(btl_ratio(evidence_.lucky_10), btl_ratio(evidence_.lucky_100));
            return tr("By luck the best of 10 variants does this in %1 of cases, of 100 in %2.")
                .arg(chance_text(f.a), chance_text(f.b));
        default:
            break;
    }
    return {};
}

void BtLuckView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    layout_->setDirection(width() >= ui::metrics::width(kBtlWide) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void BtLuckView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void BtLuckView::retranslate() {
    rows_->setAccessibleName(tr("Sharpe ratio with its margin of error, and what luck alone shows"));
    readings_->setAccessibleName(tr("Skill or luck"));
    rows_->set_headings(tr("Sharpe ratio"), tr("With its margin of error"), tr("Ratio"), tr("By luck"));
    rows_->set_range_names(tr("95% range"), tr("68% range"));
    rows_->set_value_name(tr("Ratio"));
    render();
}

} // namespace fincept::screens::bt

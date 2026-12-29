// src/screens/backtesting/BtRunSetView.cpp
#include "screens/backtesting/BtRunSetView.h"

#include "screens/backtesting/BtLuckView.h"
#include "ui/charts/MatrixHeatmap.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QBoxLayout>
#include <QEvent>
#include <QResizeEvent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fincept::screens::bt {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;
using services::backtest::RunFact;

namespace {

constexpr int kBrsWide = 1100;  // from here on the pictures stand beside the words
constexpr int kBrsHeight = 250; // of a picture

QString brs_ratio(double v) {
    return fmt::number(v, 2);
}

} // namespace

BtRunSetView::BtRunSetView(QWidget* parent) : QWidget(parent) {
    halves_ = new QBoxLayout(QBoxLayout::TopToBottom, this);
    halves_->setContentsMargins(0, 0, 0, 0);
    halves_->setSpacing(10);
    auto* words = new QVBoxLayout;
    words->setSpacing(6);
    halves_->addLayout(words, 6); // a run's name is its whole recipe
    readings_ = new ui::InsightList(this);
    readings_->set_max_items(4);
    words->addWidget(readings_);
    lead_ = new ui::RangeRows(this);
    lead_->set_scale(ui::RangeRows::Scale::Shared);
    lead_->set_reference(0);
    lead_->set_value_formatter([](double v) { return fmt::number(v, 1); });
    words->addWidget(lead_);
    words->addStretch(1);
    auto* pictures = new QHBoxLayout;
    pictures->setSpacing(8);
    halves_->addLayout(pictures, 5);
    matrix_ = new ui::MatrixHeatmap(this);
    matrix_->set_sequential_scale(0, 1); // faint = unrelated, strong = the same
    matrix_->set_show_legend(false);
    matrix_->set_value_formatter(brs_ratio);
    pictures->addWidget(matrix_, 2);
    map_ = new ui::ScatterChart(this);
    pictures->addWidget(map_, 3);
    // As tall as the words beside them, not the other way round.
    for (QWidget* picture : {static_cast<QWidget*>(matrix_), static_cast<QWidget*>(map_)}) {
        picture->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        picture->setMinimumHeight(ui::metrics::height(kBrsHeight));
    }
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void BtRunSetView::show_runs(const QVector<Entry>& runs, int baseline) {
    runs_ = runs;
    baseline_ = baseline;
    QVector<services::backtest::ComparedRun> compared;
    double risk_free = services::backtest::kNoEvidence;
    for (const Entry& e : std::as_const(runs_)) {
        compared.append(e.run ? services::backtest::ComparedRun{e.run->t, e.run->equity}
                              : services::backtest::ComparedRun());
        if (e.run && !std::isfinite(risk_free))
            risk_free = e.run->assumptions.risk_free_rate;
    }
    comparison_ = services::backtest::compare_runs(compared, baseline, risk_free);
    render();
}

QString BtRunSetView::letter(int run) {
    return QString(QChar(static_cast<char16_t>(u'A' + run)));
}

void BtRunSetView::render() {
    render_readings();
    render_lead();
    render_matrix();
    render_map();
    const bool some = comparison_.valid();
    lead_->setVisible(some);
    matrix_->setVisible(some && runs_.size() > 2);
    map_->setVisible(some);
}

void BtRunSetView::render_lead() {
    QVector<ui::RangeRow> rows;
    for (int i = 0; i < static_cast<int>(comparison_.versus_baseline.size()); ++i) {
        const an::SharpeEvidence& e = comparison_.versus_baseline.at(i);
        ui::RangeRow r;
        r.label = letter(i) + QStringLiteral("  ") + runs_.at(i).name;
        if (e.n > 0) {
            r.low = e.sharpe - 2 * e.error;
            r.high = e.sharpe + 2 * e.error;
            r.box_low = e.sharpe - e.error;
            r.box_high = e.sharpe + e.error;
            r.current = e.sharpe;
            r.tone = ui::RangeRow::Tone::Accent;
            r.value_text = brs_ratio(e.sharpe);
            r.note = BtLuckView::chance_text(1 - e.above_zero);
            r.format = brs_ratio;
        } else {
            r.note = i == baseline_ ? tr("baseline") : tr("the same");
        }
        rows.append(r);
    }
    lead_->set_rows(rows);
}

void BtRunSetView::render_matrix() {
    QStringList names;
    for (int i = 0; i < runs_.size(); ++i)
        names.append(letter(i));
    matrix_->set_matrix(names, names, comparison_.correlation);
}

void BtRunSetView::render_map() {
    // Under a year on record a yearly return would be a guess: the return over the days is shown then.
    const bool yearly = std::isfinite(comparison_.mix.annual);
    const auto point = [&](const QString& label, const services::backtest::RunOutcome& o, int group) {
        ui::ScatterPoint p;
        p.id = label;
        p.label = label;
        p.x = 100 * o.volatility;
        p.y = 100 * (yearly ? o.annual : o.total);
        p.group = group;
        p.details.append({tr("Sharpe ratio"), brs_ratio(o.sharpe)});
        p.details.append({tr("Deepest fall"), fmt::fraction_pct(o.max_drawdown, 1)});
        return p;
    };
    QVector<ui::ScatterPoint> points;
    for (int i = 0; i < static_cast<int>(comparison_.runs.size()); ++i)
        points.append(point(letter(i), comparison_.runs.at(i), i));
    if (comparison_.valid()) {
        points.append(point(tr("Equal mix"), comparison_.mix, static_cast<int>(points.size())));
        points.last().emphasis = true;
    }
    // Runs of one recipe lie close together: whole percents would name two ticks alike.
    const auto decimals = [&points](double ui::ScatterPoint::*field) {
        double lo = std::numeric_limits<double>::infinity();
        double hi = -lo;
        for (const ui::ScatterPoint& p : std::as_const(points)) {
            lo = std::min(lo, p.*field);
            hi = std::max(hi, p.*field);
        }
        return hi - lo < 6 ? 1 : 0;
    };
    const int across = decimals(&ui::ScatterPoint::x);
    const int up = decimals(&ui::ScatterPoint::y);
    map_->set_axis_formatters([across](double v) { return fmt::pct(v, across, false); },
                              [up](double v) { return fmt::pct(v, up); });
    map_->set_points(points);
    map_->set_axis_titles(tr("Volatility, a year"), yearly ? tr("Return, a year") : tr("Return over these days"));
}

void BtRunSetView::render_readings() {
    using Kind = RunFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<RunFact> facts =
        runs_.size() < 2 ? QVector<RunFact>() : services::backtest::comparison_facts(comparison_, baseline_);
    for (const RunFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        if (f.kind == Kind::FewDays || f.kind == Kind::AsOne)
            i.tone = Tone::Caution;
        else if (f.kind == Kind::MixHelps || (f.kind == Kind::BestVersusBase && f.a <= 0.05))
            i.tone = Tone::Good;
        out.append(i);
    }
    readings_->set_insights(out);
}

QString BtRunSetView::sentence(const RunFact& f, QString* basis) const {
    using Kind = RunFact::Kind;
    switch (f.kind) {
        case Kind::FewDays:
            *basis = tr("Needs 21 of them. Runs over the same period share more.");
            return tr("Too few days are in every run to compare them: %1.").arg(f.n > 0 ? f.n + 1 : 0);
        case Kind::BestVersusBase:
            *basis = tr("%1 of common days.").arg(BtLuckView::length(f.b));
            if (f.a > 0.05)
                *basis += QLatin1Char(' ') + BtLuckView::time_needed(f.c);
            if (f.tries > 1)
                return tr("Luck alone gives the best of %1 runs the lead %2 has over %3 %4.")
                    .arg(QString::number(f.tries), letter(f.n), letter(f.m), BtLuckView::odds(f.a));
            return tr("Luck alone gives %1 its lead over %2 %3.").arg(letter(f.n), letter(f.m), BtLuckView::odds(f.a));
        case Kind::NoneBeatsBase:
            *basis = tr("Growth on the days that are in every run.");
            return tr("No run has done better than %1.").arg(letter(f.m));
        case Kind::HowMany:
            *basis = tr("By the correlation of their returns; %1 if they shared nothing.").arg(f.m);
            return tr("The %1 runs amount to %2 different strategies.").arg(f.m).arg(fmt::number(f.a, 1));
        case Kind::AsOne:
            *basis = tr("Correlation %1: comparing them tells little.").arg(brs_ratio(f.a));
            return tr("One and the same strategy: %1 and %2.").arg(letter(f.n), letter(f.m));
        case Kind::Pair:
            *basis = tr("1 would mean one and the same strategy, 0 that they share nothing.");
            return tr("Correlation of the two: %1.").arg(brs_ratio(f.a));
        case Kind::MixHelps:
            *basis =
                tr("Ratio %1 against %2: equal parts every day, before costs.").arg(brs_ratio(f.a), brs_ratio(f.b));
            return tr("An equal mix beats the best single run, %1.").arg(letter(f.n));
        case Kind::MixDoesNot:
            *basis =
                tr("Ratio %1 against %2: equal parts every day, before costs.").arg(brs_ratio(f.a), brs_ratio(f.b));
            return tr("An equal mix does not beat the best single run, %1.").arg(letter(f.n));
        default:
            break;
    }
    return {};
}

void BtRunSetView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    halves_->setDirection(width() >= ui::metrics::width(kBrsWide) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
}

void BtRunSetView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void BtRunSetView::retranslate() {
    readings_->setAccessibleName(tr("How different the runs are"));
    lead_->setAccessibleName(tr("Lead of each run over the baseline, with its margin of error"));
    matrix_->setAccessibleName(tr("Correlation of the runs' daily returns"));
    map_->setAccessibleName(tr("Volatility and return of each run and of an equal mix"));
    lead_->set_headings(tr("Run"), tr("Lead over the baseline"), tr("Ratio"), tr("By luck"));
    lead_->set_range_names(tr("95% range"), tr("68% range"));
    lead_->set_value_name(tr("Ratio"));
    render();
}

} // namespace fincept::screens::bt

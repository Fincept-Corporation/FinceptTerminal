// src/ui/widgets/algo/TradeEvidencePanel.cpp
#include "ui/widgets/algo/TradeEvidencePanel.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui::algo {

namespace fmt = fincept::ui::formatting;
namespace tr_an = fincept::services::analytics::trades;
using fincept::services::analytics::quantile;

namespace {

constexpr int kTepWide = 1'100; // three cards in a row from this width on, else two

QString tep_sheet() {
    return QStringLiteral("#tepRoot{background:%1;}#tepCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#tepScroll{background:transparent;border:none;}"
                          "QWidget#tepBody{background:transparent;}")
        .arg(colors::BG_BASE(), colors::BG_SURFACE(), colors::BORDER_DIM());
}

QString tep_share(double fraction) {
    return fmt::pct(fraction * 100, 0, false);
}

/// How often luck does it. Never 0 % or 100 %: those are roundings.
QString tep_luck(double p) {
    if (p > 0.99)
        return QStringLiteral("> 99%");
    if (p < 0.01)
        return QStringLiteral("< 1%");
    return tep_share(p);
}

StatTile::Tone tep_tone(double v) {
    return v > 0 ? StatTile::Tone::Positive : v < 0 ? StatTile::Tone::Negative : StatTile::Tone::Neutral;
}

} // namespace

TradeEvidencePanel::TradeEvidencePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("tepRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(tep_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void TradeEvidencePanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("tepScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("tepBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);

    tiles_ = new KpiStrip(body);
    for (const char* key : {"luck", "average", "sharpe", "win", "carry", "costs"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(metrics::width(128)); // six in one row of a narrow report
    column->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);

    // Cards take their size from the grid alone: what a chart would like to have must not make the
    // panel wider than the report it sits in.
    const auto card = [this, body](PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("tepCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        content->setMinimumSize(80, 80);
        v->addWidget(content, 1);
        cards_.append(frame);
    };
    const auto percent = [](double v) { return fmt::pct(v, 1, false); };
    const auto cash = [this](double v) { return money(v); };

    scatter_ = new ScatterChart(this);
    scatter_->set_center(std::numeric_limits<double>::quiet_NaN(), 0);
    scatter_->set_color_clamp(1);
    scatter_->set_max_labels(0);
    scatter_->set_axis_formatters(percent, [](double v) { return fmt::pct(v, 1); });
    connect(scatter_, &ScatterChart::point_clicked, this,
            [this](const QString& id) { emit trade_clicked(id.toInt()); });
    card(&scatter_header_, scatter_);

    stops_ = new TimeSeriesChart(this);
    stops_->set_x_is_time(false);
    stops_->set_zoom_enabled(false);
    stops_->set_show_legend(false);
    stops_->set_transparent_background(true);
    stops_->set_tick_time_formatter(percent);
    stops_->set_time_formatter([](double v) { return tr("Stop at %1").arg(fmt::pct(v, 2, false)); });
    stops_->set_value_formatter(TimeSeriesChart::Axis::Left, cash);
    card(&stops_header_, stops_);

    readings_ = new InsightList(this);
    card(&readings_header_, scrolling(readings_));

    best_ = new BarChart(this);
    best_->set_signed_colors(true);
    best_->set_show_values(true);
    best_->set_value_formatter(cash);
    card(&best_header_, best_);

    groups_ = new RangeRows(this);
    groups_->set_scale(RangeRows::Scale::Shared);
    groups_->set_value_formatter(cash);
    card(&groups_header_, scrolling(groups_));

    course_ = new RangeRows(this);
    course_->set_scale(RangeRows::Scale::Shared);
    course_->set_value_formatter([](double v) { return fmt::pct(v, 1); });
    card(&course_header_, scrolling(course_));

    root->addWidget(scrolling(body));
    place_cards();
}

void TradeEvidencePanel::place_cards() {
    const int columns = width() >= kTepWide ? 3 : 2;
    if (columns == columns_)
        return;
    columns_ = columns;
    // cards_: 0 scatter, 1 stops, 2 readings, 3 best trades, 4 exits and sides, 5 course. With two
    // in a row the readings move up beside the scatter.
    static constexpr int kTepThree[] = {0, 1, 2, 3, 4, 5};
    static constexpr int kTepTwo[] = {0, 2, 1, 5, 3, 4};
    const int* order = columns == 3 ? kTepThree : kTepTwo;
    const int row_height = QFontMetrics(fonts::font()).height() * 12;
    for (int i = 0; i < 3; ++i) {
        const bool used = i < 6 / columns;
        grid_->setColumnStretch(i, i < columns ? 1 : 0);
        grid_->setRowMinimumHeight(i, used ? row_height : 0);
        grid_->setRowStretch(i, used ? (i < 4 - columns ? 3 : 2) : 0); // more height for the rows with the pictures
    }
    for (int i = 0; i < 6; ++i) {
        QFrame* f = cards_.at(order[i]);
        grid_->removeWidget(f);
        grid_->addWidget(f, i / columns, i % columns);
    }
}

void TradeEvidencePanel::set_trades(const QVector<tr_an::TradeOutcome>& trades, double years, const QString& currency) {
    trades_ = trades;
    years_ = years;
    currency_ = currency;
    stale_ = true;
    if (isVisible())
        render();
}

void TradeEvidencePanel::clear() {
    set_trades({}, services::analytics::kNoStat, currency_);
}

void TradeEvidencePanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        render();
}

void TradeEvidencePanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void TradeEvidencePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void TradeEvidencePanel::render() {
    if (stale_)
        evidence_ = tr_an::trade_evidence(trades_, years_);
    stale_ = false;
    render_tiles();
    render_scatter();
    render_stops();
    render_best();
    render_groups();
    render_course();
    render_readings();
}

QString TradeEvidencePanel::money(double v) const {
    return fmt::money(v, currency_, std::abs(v) >= 10'000 ? fmt::Compact::FromSettings : fmt::Compact::None,
                      std::abs(v) >= 100 && std::abs(v) < 10'000 ? 0 : -1);
}

QString TradeEvidencePanel::exit_name(const QString& key) const {
    const QString k = key.trimmed().toLower();
    if (k.isEmpty())
        return tr("Not stated");
    if (k == QLatin1String("signal") || k == QLatin1String("exit_signal"))
        return tr("Signal");
    if (k == QLatin1String("stop_loss"))
        return tr("Stop loss");
    if (k == QLatin1String("trailing_stop"))
        return tr("Trailing stop");
    if (k == QLatin1String("take_profit"))
        return tr("Take profit");
    if (k == QLatin1String("end_of_data"))
        return tr("End of data");
    if (k == QLatin1String("rebalance"))
        return tr("Rebalance");
    QString text = k;
    text.replace(QLatin1Char('_'), QLatin1Char(' '));
    text[0] = text.at(0).toUpper();
    return text;
}

void TradeEvidencePanel::render_tiles() {
    const tr_an::TradeEdge& e = evidence_.edge;
    const auto put = [this](const char* key, const QString& value, const QString& sub,
                            StatTile::Tone tone = StatTile::Tone::Neutral) {
        StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const QString none = fmt::placeholder();
    if (e.n == 0) {
        for (int i = 0; i < tiles_->count(); ++i) {
            tiles_->tile(i)->set_value(none);
            tiles_->tile(i)->set_sub_label(QString());
            tiles_->tile(i)->set_tone(StatTile::Tone::Neutral);
        }
        return;
    }
    const bool judged = std::isfinite(e.luck());
    put("luck", judged ? tep_luck(e.luck()) : none,
        judged ? tr("of cases; convincing below %1").arg(tep_share(0.05)) : tr("%1 of 20 trades").arg(e.n));
    put("average", fmt::pct(e.average), tr("± %1").arg(fmt::pct(e.average_error, 2, false)), tep_tone(e.average));
    const bool yearly = years_ > 0;
    put("sharpe", judged ? fmt::number(e.sharpe.sharpe, 2) : none,
        judged ? (yearly ? tr("± %1, per year") : tr("± %1, per trade")).arg(fmt::number(e.sharpe.error, 2))
               : QString());
    put("win", tep_share(e.win_rate()),
        std::isfinite(e.win_rate_needed()) ? tr("needs %1").arg(tep_share(e.win_rate_needed())) : QString());
    if (evidence_.carry > 0)
        put("carry", tr("%1 of %2").arg(evidence_.carry).arg(e.n), tr("best trades"));
    else
        put("carry", none, tr("no profit"));
    const tr_an::CostRoom& c = evidence_.costs;
    if (c.break_even > 0)
        put("costs", fmt::pct(c.break_even, 2, false),
            std::isfinite(c.now) ? tr("now %1").arg(fmt::pct(c.now, 2, false)) : tr("on top of any paid"));
    else
        put("costs", none, std::isfinite(c.break_even) ? tr("loses without any") : QString());
}

void TradeEvidencePanel::render_scatter() {
    QVector<ScatterPoint> points;
    points.reserve(trades_.size());
    for (int i = 0; i < static_cast<int>(trades_.size()); ++i) {
        const tr_an::TradeOutcome& t = trades_.at(i);
        if (!std::isfinite(t.worst) || !std::isfinite(t.percent))
            continue;
        ScatterPoint p;
        p.id = QString::number(i);
        p.x = -t.worst;
        p.y = t.percent;
        p.value = t.percent > 0 ? 1 : t.percent < 0 ? -1 : 0;
        p.details = {
            {tr("Trade"), QString::number(i + 1)}, {tr("Net result"), money(t.net)}, {tr("Exit"), exit_name(t.exit)}};
        points.append(p);
    }
    scatter_->set_points(points);
    scatter_->set_state(points.isEmpty() ? PaintedChart::Empty : PaintedChart::Ready,
                        trades_.isEmpty() ? tr("No closed trades.")
                                          : tr("This run does not say how far its trades went against it."));
}

void TradeEvidencePanel::render_stops() {
    using Role = ChartColorRole;
    const tr_an::StopCurve& c = evidence_.stops;
    stops_->clear();
    if (c.points.isEmpty()) {
        stops_->set_state(ChartState::Empty, c.trades > 0 ? tr("Needs ten trades that were under water.")
                                                          : tr("Needs the worst open result of each trade."));
        stops_header_->set_badge(QString());
        return;
    }
    QVector<QPointF> line;
    line.reserve(c.points.size());
    for (const tr_an::StopPoint& p : c.points)
        line.append({p.distance, p.total});
    // Green where the stop does better than the trades did without it, red where it does worse.
    stops_total_ = stops_->add_series(
        {.name = tr("Total"), .points = line, .style = TimeSeriesChart::Style::Baseline, .baseline = c.actual});
    stops_->add_hline(c.actual, tr("as it was"), Role::Text);
    if (std::isfinite(c.own_distance) && c.own_distance < line.last().x())
        stops_->add_band(c.own_distance, line.last().x(), Role::Muted); // named in the header
    if (c.best >= 0 && c.points.at(c.best).total > c.actual) {
        const tr_an::StopPoint& best = c.points.at(c.best);
        stops_->add_marker(
            {.x = best.distance,
             .series = stops_total_,
             .kind = ChartMarkerKind::Custom,
             .tooltip = tr("Best in hindsight: a stop at %1 closes %2 of %3 trades, winners among them: %4.")
                            .arg(fmt::pct(best.distance, 2, false))
                            .arg(best.stopped)
                            .arg(c.trades)
                            .arg(best.winners),
             .color = Role::Accent});
    }
    stops_->set_state(ChartState::Ready);
    const QString how = tr("hindsight, no gaps");
    stops_header_->set_badge(std::isfinite(c.own_distance)
                                 ? how + QStringLiteral(" · ") +
                                       tr("own stop %1").arg(fmt::pct(c.own_distance, 1, false))
                                 : how);
}

void TradeEvidencePanel::render_best() {
    QStringList names;
    QVector<double> totals;
    if (evidence_.edge.n > 0) {
        names.append(tr("All"));
        totals.append(tr_an::total_without_best(trades_, 0));
        for (const int k : {1, 3, 5, 10}) {
            if (evidence_.edge.n < 4 * k)
                break; // taking away more than a quarter of the trades says nothing about luck
            names.append(tr("without %1").arg(k));
            totals.append(tr_an::total_without_best(trades_, k));
        }
    }
    best_->set_data(names, totals);
    best_->set_state(names.isEmpty() ? PaintedChart::Empty : PaintedChart::Ready, tr("No closed trades."));
}

void TradeEvidencePanel::render_groups() {
    QVector<RangeRow> rows;
    const auto add = [&](const QVector<tr_an::TradeGroup>& groups, const auto& name_of) {
        for (const tr_an::TradeGroup& g : groups) {
            RangeRow r;
            r.id = r.label = name_of(g.key);
            r.sublabel = QString::number(g.n);
            r.box_low = std::min(0.0, g.total); // a bar from zero to the total
            r.box_high = std::max(0.0, g.total);
            r.low = r.box_low;
            r.high = r.box_high;
            r.tone = g.total > 0 ? RangeRow::Tone::Up : g.total < 0 ? RangeRow::Tone::Down : RangeRow::Tone::Neutral;
            r.value_text = money(g.total);
            r.note = tep_share(g.win_rate());
            r.details = {{tr("Trades"), QString::number(g.n)}, {tr("Average trade"), fmt::pct(g.average)}};
            rows.append(r);
        }
    };
    if (evidence_.exits.size() > 1)
        add(evidence_.exits, [this](const QString& k) { return exit_name(k); });
    add(evidence_.sides, [](const QString& k) { return k == QLatin1String("short") ? tr("Short") : tr("Long"); });
    groups_->set_rows(rows);
    groups_->set_state(rows.isEmpty() ? PaintedChart::Empty : PaintedChart::Ready, tr("No closed trades."));
}

void TradeEvidencePanel::render_course() {
    QVector<RangeRow> rows;
    const auto add = [&](const QString& label, bool winners, bool worst) {
        QVector<double> v;
        for (const tr_an::TradeOutcome& t : std::as_const(trades_)) {
            const double x = worst ? t.worst : t.best;
            if (std::isfinite(t.net) && t.net != 0 && (t.net > 0) == winners && std::isfinite(x))
                v.append(x);
        }
        if (v.size() < 5)
            return;
        RangeRow r;
        r.id = r.label = label;
        r.low = quantile(v, 0.05);
        r.high = quantile(v, 0.95);
        r.box_low = quantile(v, 0.25);
        r.box_high = quantile(v, 0.75);
        r.current = quantile(v, 0.5);
        r.tone = winners ? RangeRow::Tone::Up : RangeRow::Tone::Down;
        r.value_text = fmt::pct(r.current, 1);
        r.note = QString::number(v.size());
        rows.append(r);
    };
    add(tr("Winners, lowest"), true, true);
    add(tr("Losers, lowest"), false, true);
    add(tr("Winners, highest"), true, false);
    add(tr("Losers, highest"), false, false);
    course_->set_rows(rows);
    course_->set_state(rows.isEmpty() ? PaintedChart::Empty : PaintedChart::Ready,
                       tr("Needs the best and worst open result of five trades."));
}

QString TradeEvidencePanel::sentence(const tr_an::TradeFact& f, QString* basis) const {
    using Kind = tr_an::TradeFact::Kind;
    const QString independent =
        tr("Trades are taken as independent. If this is the best of several versions you tried, luck "
           "does it more often.");
    // "25 of 100 cases": a frequency reads better than a probability.
    const auto cases = [](double p) { return p < 0.01 ? tr("fewer than 1") : fmt::number(std::round(p * 100), 0); };
    switch (f.kind) {
        case Kind::TooFew:
            *basis = tr("Statements start at 20 trades.");
            return tr("Closed trades: %1. Too few to tell an edge from luck.").arg(f.n);
        case Kind::EdgeLikely:
            *basis = independent;
            return tr("Probably a real edge: luck alone gives an average trade this good in %1 of 100 cases.")
                .arg(cases(f.a));
        case Kind::EdgeUnproven:
            *basis = std::isfinite(f.b)
                         ? tr("At this rate it takes about %1 trades to bring that below 5; there are %2.")
                               .arg(fmt::number(std::ceil(f.b), 0))
                               .arg(f.n)
                         : independent;
            return tr("Not proven: luck alone gives an average trade this good in %1 of 100 cases.").arg(cases(f.a));
        case Kind::LossLikely:
            *basis = tr("Trades: %1, taken as independent.").arg(f.n);
            return tr("It loses, and not by bad luck: luck alone gives an average trade this bad in %1 of 100 cases.")
                .arg(cases(f.a));
        case Kind::HangsOnFew:
            *basis = tr("The next period may not bring trades like these.");
            return f.n == 1 ? tr("One trade of %1 made the whole profit.").arg(f.m)
                            : tr("Without its best %1 of %2 trades there is no profit.").arg(f.n).arg(f.m);
        case Kind::BroadBase:
            return tr("The profit rests on many trades: without the five best, %1 of it is left.").arg(tep_share(f.a));
        case Kind::StopHoldsUp:
            *basis = tr("The distance was picked on the first half of the trades. Gaps would make it worse.");
            return tr("A stop at %1 passed the check: it adds %2 in the second half of the trades.")
                .arg(fmt::pct(f.a, 1, false), money(f.b));
        case Kind::StopHindsight:
            *basis = f.n > 0 ? tr("The best distance of the first half of the trades did not help in the second.")
                             : tr("Picked with the outcome known, and too few trades to check it on a second half.");
            return tr("In hindsight a stop at %1 adds %2; do not expect it again.")
                .arg(fmt::pct(f.a, 1, false), money(f.b));
        case Kind::StopHurts:
            *basis = tr("Tried on the trades as they ran, filled exactly at the stop.");
            return tr("No stop distance would have improved the total.");
        case Kind::OwnStop:
            *basis = tr("The picture of other stops says nothing beyond it: those trades were already over.");
            return tr("Its own stop, about %1 from the entry, closed %2 of %3 trades.")
                .arg(fmt::pct(f.a, 1, false))
                .arg(f.n)
                .arg(f.m);
        case Kind::CostsTight:
            if (f.a < f.b) {
                *basis = tr("Per round trip, in percent of the entry value.");
                return tr("Costs turn it into a loss: it earns %1 before costs and pays %2.")
                    .arg(fmt::pct(f.a, 2, false), fmt::pct(f.b, 2, false));
            }
            *basis = tr("Per round trip, in percent of the entry value. Real fills are often worse than assumed ones.");
            return tr("Little room for costs: it pays %1 and breaks even at %2.")
                .arg(fmt::pct(f.b, 2, false), fmt::pct(f.a, 2, false));
        case Kind::LosesBeforeCosts:
            *basis = tr("Cheaper execution would not turn it around.");
            return tr("It loses even before costs.");
        case Kind::SideLoses:
            return (f.n > 0 ? tr("Long trades lose %1 while short ones earn.")
                            : tr("Short trades lose %1 while long ones earn."))
                .arg(money(std::abs(f.a)));
        case Kind::ExitLoses:
            *basis = tr("Trades with this exit: %1. More than bad luck explains.").arg(f.n);
            return tr("Exits by \"%1\" lose on average: %2.").arg(exit_name(f.key), fmt::pct(f.a));
        case Kind::GivesBack:
            *basis = tr("Median of the winners; the rest is given back before the exit.");
            return tr("Winners keep %1 of their best open profit.").arg(tep_share(f.a));
        case Kind::LosersAhead:
            *basis = tr("That is half of an average win.");
            return tr("Losing trades that were once %1 or more ahead: %2 of %3.")
                .arg(fmt::pct(f.a, 1, false))
                .arg(f.n)
                .arg(f.m);
        case Kind::LosersHeld:
            *basis = tr("Median of the bars held.");
            return tr("Losers are held %1 times as long as winners.").arg(fmt::number(f.a, 1));
        case Kind::WinnersShallow:
            *basis = tr("Share of the losers that went deeper: %1.").arg(tep_share(f.b));
            return tr("Winners rarely go deep: 19 of 20 stayed within %1 of the entry.").arg(fmt::pct(f.a, 1, false));
    }
    return {};
}

void TradeEvidencePanel::render_readings() {
    using Kind = tr_an::TradeFact::Kind;
    using Tone = Insight::Tone;
    QVector<Insight> out;
    const QVector<tr_an::TradeFact> facts = tr_an::trade_facts(evidence_);
    for (const tr_an::TradeFact& f : facts) {
        Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::EdgeLikely:
            case Kind::BroadBase:
                i.tone = Tone::Good;
                break;
            case Kind::LossLikely:
            case Kind::LosesBeforeCosts:
                i.tone = Tone::Bad;
                break;
            case Kind::TooFew:
            case Kind::EdgeUnproven:
            case Kind::HangsOnFew:
            case Kind::CostsTight:
            case Kind::SideLoses:
            case Kind::ExitLoses:
                i.tone = Tone::Caution;
                break;
            case Kind::StopHoldsUp:
            case Kind::StopHindsight:
            case Kind::StopHurts:
            case Kind::OwnStop:
            case Kind::GivesBack:
            case Kind::LosersAhead:
            case Kind::LosersHeld:
            case Kind::WinnersShallow:
                break;
        }
        out.append(i);
    }
    readings_->set_max_items(8);
    readings_->set_insights(out);
    readings_->set_empty_text(tr("No closed trades."));
}

void TradeEvidencePanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("luck", tr("LUCK DOES THIS IN"),
         tr("How often trades that earn nothing in truth would show an average this good by luck alone, given how much "
            "the "
            "results differ, their skew and their extremes. It takes the trades as independent and does not know how "
            "many other versions were tried."));
    tile("average", tr("AVERAGE TRADE"), tr("Net result in percent of the entry value, with its standard error."));
    tile("sharpe", tr("TRADE SHARPE"),
         tr("Average result over its spread, scaled by the trades of a year, with its standard error. It differs from "
            "the "
            "Sharpe ratio of the equity curve, which also counts the days without a position."));
    tile("win", tr("WIN RATE"), tr("And the win rate at which the average win and the average loss cancel out."));
    tile("carry", tr("PROFIT RESTS ON"), tr("The fewest best trades whose removal takes away the whole profit."));
    tile("costs", tr("BREAK-EVEN COST"),
         tr("Costs per round trip, in percent of the entry value, that would use up the whole result."));

    scatter_header_->set_title(tr("How deep, how it ended"));
    stops_header_->set_title(tr("Total with a stop"));
    readings_header_->set_title(tr("What stands out"));
    best_header_->set_title(tr("Without its best trades"));
    groups_header_->set_title(tr("What earns the money"));
    course_header_->set_title(tr("On the way to the exit"));
    scatter_->set_axis_titles(tr("Furthest below the entry"), tr("Net result"));
    scatter_->setAccessibleName(tr("Worst open result against final result, one mark per trade"));
    stops_->setAccessibleName(tr("Total result if every trade had been closed at a stop, by distance"));
    readings_->setAccessibleName(tr("What stands out in these trades"));
    best_->setAccessibleName(tr("Total result without the best trades"));
    groups_->setAccessibleName(tr("Total result by exit and by side"));
    course_->setAccessibleName(tr("Lowest and highest open result of winners and losers"));
    course_->set_headings(tr("Open result"), tr("Against the entry"), tr("Median"), tr("Trades"));
    course_->set_reference(0);
    groups_->set_headings(tr("Exit, side"), tr("Lost, earned"), tr("Total"), tr("Win rate"));
    groups_->set_range_names(tr("Total"), QString());
    groups_->set_reference(0);
    render();
}

} // namespace fincept::ui::algo

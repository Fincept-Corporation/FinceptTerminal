#include "screens/markets/MarketsTrendView.h"

#include "core/instrument/VenueSymbols.h"
#include "ui/charts/DistributionChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

/// Below this height the right column holds two cards, not three.
constexpr int kMtvTall = 760;

QString mtv_sheet() {
    return QStringLiteral("#mtvRoot{background:%1;}#mtvCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#mtvScroll{background:transparent;border:none;}"
                          "QWidget#mtvScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString mtv_label(const an::TrendPosition& t) {
    const QString d = core::instrument::display_symbol(t.symbol);
    return d.isEmpty() ? t.symbol : d;
}

QString mtv_share(double percent) {
    return std::isfinite(percent) ? fmt::pct(percent, 0, false) : fmt::placeholder();
}

} // namespace

MarketsTrendView::MarketsTrendView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mtvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(mtv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"long", "short", "high", "low", "today", "median"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("mtvCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };

    QVBoxLayout* inner = nullptr;
    row->addWidget(card(&map_header_, &inner), 3);
    map_ = new ui::ScatterChart(this);
    map_->set_center(0, 0);
    map_->set_color_clamp(3);
    map_->set_max_labels(45);
    const auto distance = [](double v) { return fmt::pct(v, 0); };
    map_->set_axis_formatters(distance, distance);
    inner->addWidget(map_, 1);
    connect(map_, &ui::ScatterChart::point_clicked, this, [this](const QString& symbol) {
        selected_ = symbol;
        render_map();
        emit symbol_selected(symbol);
    });
    connect(map_, &ui::ScatterChart::point_double_clicked, this, &MarketsTrendView::symbol_activated);

    auto* side = new QVBoxLayout;
    side->setSpacing(4);
    row->addLayout(side, 2);
    side->addWidget(card(&readings_header_, &inner), 3);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("mtvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("mtvScrollBody"));
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    bl->addWidget(readings_);
    bl->addStretch(1);
    scroll->setWidget(body);
    inner->addWidget(scroll, 1);

    moves_card_ = card(&moves_header_, &inner);
    side->addWidget(moves_card_, 2);
    moves_ = new ui::DistributionChart(this);
    moves_->set_signed_colors(true);
    moves_->set_show_percent(false);
    moves_->set_value_formatter([](double v) { return fmt::pct(v, 1); });
    inner->addWidget(moves_, 1);

    side->addWidget(card(&groups_header_, &inner), 3);
    groups_ = new ui::RangeRows(this);
    groups_->set_scale(ui::RangeRows::Scale::Shared);
    groups_->set_axis_range(0, 100); // 0 = at the low, 100 = at the high of the year
    groups_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    inner->addWidget(groups_, 1);
    connect(groups_, &ui::RangeRows::row_clicked, this, [this](const QString& group) {
        focus_ = focus_ == group ? QString() : group;
        render_map();
    });

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void MarketsTrendView::set_members(const QVector<an::InternalsMember>& members) {
    internals_ = an::market_internals(members);
    bool known = focus_.isEmpty();
    for (const an::GroupInternals& g : std::as_const(internals_.groups))
        known = known || g.group == focus_;
    if (!known)
        focus_.clear(); // the panel was renamed or removed
    render();
}

void MarketsTrendView::export_table(QStringList* headers, QVector<QStringList>* rows) const {
    *headers = {tr("Panel"),
                tr("Symbol"),
                tr("Name"),
                tr("Today (%)"),
                tr("Against the 50-day average (%)"),
                tr("Against the 200-day average (%)"),
                tr("Position in the 52-week range (%)"),
                tr("From the 52-week high (%)")};
    const auto cell = [](double v) { return std::isfinite(v) ? QString::number(v, 'f', 4) : QString(); };
    for (const an::TrendPosition& t : std::as_const(internals_.names)) {
        if (focus_.isEmpty() || t.group == focus_)
            rows->append({t.group, t.symbol, t.name, cell(t.change), cell(t.vs_50), cell(t.vs_200), cell(t.range_at),
                          cell(t.from_high)});
    }
}

void MarketsTrendView::render() {
    render_tiles();
    render_map();
    render_moves();
    render_groups();
    render_readings();
}

void MarketsTrendView::render_tiles() {
    const an::Internals& in = internals_;
    if (in.quoted == 0) {
        for (int i = 0; i < tiles_->count(); ++i) {
            tiles_->tile(i)->set_value(fmt::placeholder());
            tiles_->tile(i)->set_sub_label(QString());
            tiles_->tile(i)->set_tone(ui::StatTile::Tone::Neutral);
        }
        return;
    }
    const auto of = [](int n, int m) { return tr("%1 of %2 names").arg(n).arg(m); };
    const auto trend_tone = [](double share) {
        return !std::isfinite(share) ? ui::StatTile::Tone::Neutral
               : share >= 60         ? ui::StatTile::Tone::Positive
               : share <= 40         ? ui::StatTile::Tone::Negative
                                     : ui::StatTile::Tone::Neutral;
    };
    ui::StatTile* t = tiles_->tile(QStringLiteral("long"));
    t->set_value(mtv_share(in.share_above_200()));
    t->set_sub_label(of(in.above_200, in.with_200));
    t->set_tone(trend_tone(in.share_above_200()));
    t = tiles_->tile(QStringLiteral("short"));
    t->set_value(mtv_share(in.share_above_50()));
    t->set_sub_label(of(in.above_50, in.with_50));
    t->set_tone(trend_tone(in.share_above_50()));
    t = tiles_->tile(QStringLiteral("high"));
    t->set_value(QString::number(in.near_high));
    t->set_sub_label(of(in.near_high, in.with_range));
    t = tiles_->tile(QStringLiteral("low"));
    t->set_value(QString::number(in.near_low));
    t->set_sub_label(of(in.near_low, in.with_range));
    t = tiles_->tile(QStringLiteral("today"));
    t->set_value(QStringLiteral("%1 / %2").arg(in.up).arg(in.down));
    t->set_sub_label(tr("unchanged: %1").arg(in.flat));
    t = tiles_->tile(QStringLiteral("median"));
    t->set_value(fmt::pct(in.median_change));
    t->set_sub_label(std::isfinite(in.spread) ? tr("half within %1").arg(fmt::pp(in.spread, 1, false)) : QString());
    t->set_tone(!(std::abs(in.median_change) > 0.005) ? ui::StatTile::Tone::Neutral
                : in.median_change > 0                ? ui::StatTile::Tone::Positive
                                                      : ui::StatTile::Tone::Negative);
}

void MarketsTrendView::render_map() {
    QVector<ui::ScatterPoint> points;
    int missing = 0;
    int quarter[2][2] = {{0, 0}, {0, 0}}; // [above the 50-day average][above the 200-day average]
    for (const an::TrendPosition& t : std::as_const(internals_.names)) {
        if (!t.has_trend()) {
            ++missing;
            continue;
        }
        ui::ScatterPoint p;
        p.id = t.symbol;
        p.label = mtv_label(t);
        p.x = t.vs_200;
        p.y = t.vs_50;
        p.value = t.change;
        p.muted = !focus_.isEmpty() && t.group != focus_;
        p.emphasis = !p.muted && t.symbol == selected_;
        if (!p.muted)
            ++quarter[t.vs_50 > 0 ? 1 : 0][t.vs_200 > 0 ? 1 : 0];
        if (!t.name.isEmpty() && t.name != p.label)
            p.details.append({tr("Name"), t.name});
        p.details.append({tr("Panel"), t.group});
        if (std::isfinite(t.from_high))
            p.details.append({tr("From the 52-week high"), fmt::pct(t.from_high, 1)});
        points.append(p);
    }
    map_->set_points(points);
    const auto corner = [](const QString& name, int n) { return QStringLiteral("%1 · %2").arg(name).arg(n); };
    map_->set_quadrants(corner(tr("Recovery"), quarter[1][0]), corner(tr("Uptrend"), quarter[1][1]),
                        corner(tr("Downtrend"), quarter[0][0]), corner(tr("Pullback"), quarter[0][1]));
    map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                    internals_.quoted > 0 ? tr("No 50- and 200-day averages are reported for these symbols yet.")
                                          : tr("The map fills as the quotes of your panel symbols arrive."));
    QString badge = focus_.isEmpty() ? QString::number(points.size()) : focus_;
    if (missing > 0)
        badge += QStringLiteral("  ·  ") + tr("without averages: %1").arg(missing);
    map_header_->set_badge(points.isEmpty() ? QString() : badge);
}

void MarketsTrendView::render_moves() {
    QVector<double> moves;
    for (const an::TrendPosition& t : std::as_const(internals_.names)) {
        if (t.counts)
            moves.append(t.change);
    }
    moves_->clear_markers();
    const bool enough = moves.size() >= 10;
    moves_->set_samples(enough ? moves : QVector<double>(), 0);
    if (enough)
        moves_->add_marker(internals_.median_change, tr("Median"), ui::DistributionChart::MarkerRole::Median);
    moves_->set_state(enough ? ui::PaintedChart::Ready : ui::PaintedChart::Empty, tr("Needs ten quoted names."));
}

void MarketsTrendView::render_groups() {
    QVector<ui::RangeRow> rows;
    for (const an::GroupInternals& g : std::as_const(internals_.groups)) {
        if (!std::isfinite(g.range_mid))
            continue;
        ui::RangeRow r;
        r.id = g.group;
        r.label = g.group;
        r.low = g.range_low;
        r.high = g.range_high;
        r.box_low = g.range_q1;
        r.box_high = g.range_q3;
        r.current = g.range_mid;
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = fmt::pct(g.range_mid, 0, false);
        r.note = std::isfinite(g.median_vs_50) ? fmt::pct(g.median_vs_50, 1) : QString();
        r.details.append({tr("Names"), QString::number(g.members)});
        if (g.assets > 0) {
            r.details.append({tr("Up today"), QString::number(g.up)});
            r.details.append({tr("Median move today"), fmt::pct(g.median_change)});
        }
        rows.append(r);
    }
    groups_->set_rows(rows);
    groups_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       tr("Needs a panel with three quoted names."));
}

QString MarketsTrendView::sentence(const an::InternalsFact& f, QString* basis) const {
    using Kind = an::InternalsFact::Kind;
    const auto averages = [&]() { return tr("%1 of %2 names, each against its own average.").arg(f.n).arg(f.m); };
    switch (f.kind) {
        case Kind::LongUptrend:
            *basis = averages();
            return tr("Most of the list is in a long-term uptrend: %1 trade above their 200-day average.")
                .arg(mtv_share(f.a));
        case Kind::LongDowntrend:
            *basis = averages();
            return tr("Most of the list is in a long-term downtrend: only %1 trade above their 200-day average.")
                .arg(mtv_share(f.a));
        case Kind::Split:
            *basis = averages();
            return tr("The list is split: %1 trade above their 200-day average.").arg(mtv_share(f.a));
        case Kind::Pullback:
            *basis = tr("The short trend has turned before the long one: a pause, or the start of a change.");
            return tr("A pullback inside an uptrend: %1 are above their 200-day average, but only %2 above the 50-day "
                      "one.")
                .arg(mtv_share(f.a), mtv_share(f.b));
        case Kind::Weakening:
            *basis = tr("The short trend is weaker than the long one, and the long one is not clear.");
            return tr("The list is losing strength: %1 are above their 200-day average, but only %2 above the 50-day "
                      "one.")
                .arg(mtv_share(f.a), mtv_share(f.b));
        case Kind::Recovery:
            *basis = tr("The short trend has turned before the long one: early strength is not yet an uptrend.");
            return tr("An early recovery: %1 are above their 50-day average, but only %2 above the 200-day one.")
                .arg(mtv_share(f.b), mtv_share(f.a));
        case Kind::Strengthening:
            *basis = tr("The short trend is stronger than the long one.");
            return tr("The list is gaining strength: %1 are above their 50-day average, %2 above the 200-day one.")
                .arg(mtv_share(f.b), mtv_share(f.a));
        case Kind::NearHighs:
            *basis = tr("Near a 52-week low: %1.").arg(f.m);
            return tr("Within 5% of a 52-week high: %1 of %2 names.").arg(f.n).arg(internals_.with_range);
        case Kind::NearLows:
            *basis = tr("Near a 52-week high: %1.").arg(f.m);
            return tr("Within 5% of a 52-week low: %1 of %2 names.").arg(f.n).arg(internals_.with_range);
        case Kind::Leader:
            *basis = tr("Median distance from the 50-day average; names in the panel: %1.").arg(f.n);
            return tr("Strongest panel: %1, %2.").arg(f.name, fmt::pct(f.a, 1));
        case Kind::Laggard:
            *basis = tr("Median distance from the 50-day average; names in the panel: %1.").arg(f.n);
            return tr("Weakest panel: %1, %2.").arg(f.name, fmt::pct(f.a, 1));
        case Kind::Stretched:
            *basis = f.n > 3 ? tr("The furthest: %1.").arg(f.name) : f.name;
            return tr("More than 25% above the 50-day average: %1 of %2 names.").arg(f.n).arg(internals_.with_50);
        case Kind::OneSidedDay:
            *basis = tr("%1 of %2 names up.").arg(f.n).arg(f.m);
            return tr("A one-sided day: %1 rise, the median move is %2.").arg(mtv_share(f.a), fmt::pct(f.b));
        case Kind::QuietDay:
            *basis = tr("The middle half of all moves lies within %1.").arg(fmt::pp(f.a, 1, false));
            return tr("A quiet day: the median move is %1.").arg(fmt::pct(f.b));
    }
    return {};
}

void MarketsTrendView::render_readings() {
    using Kind = an::InternalsFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<an::InternalsFact> facts = an::internals_facts(internals_);
    for (const an::InternalsFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::LongUptrend:
            case Kind::NearHighs:
            case Kind::Leader:
            case Kind::Recovery:
            case Kind::Strengthening:
                i.tone = Tone::Up;
                break;
            case Kind::LongDowntrend:
            case Kind::NearLows:
            case Kind::Laggard:
                i.tone = Tone::Down;
                break;
            case Kind::Pullback:
            case Kind::Weakening:
            case Kind::Stretched:
                i.tone = Tone::Caution;
                break;
            case Kind::OneSidedDay:
                i.tone = f.a >= 50 ? Tone::Up : Tone::Down;
                break;
            case Kind::Split:
            case Kind::QuietDay:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(internals_.quoted > 0
                                  ? tr("Fewer than ten quoted names: too few to speak of a market.")
                                  : tr("The readings follow when the quotes of your panel symbols are in."));
}

void MarketsTrendView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const bool tall = height() >= kMtvTall;
    if (moves_card_->isVisibleTo(this) != tall)
        moves_card_->setVisible(tall);
}

void MarketsTrendView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void MarketsTrendView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("long", tr("ABOVE 200-DAY AVG"),
         tr("Share of names in a long-term uptrend. Yields, volatility indices and currency pairs do not count."));
    tile("short", tr("ABOVE 50-DAY AVG"), tr("Share of names whose short-term trend points up."));
    tile("high", tr("NEAR 52-WEEK HIGH"), tr("Names within 5% of their highest price of the past year."));
    tile("low", tr("NEAR 52-WEEK LOW"), tr("Names within 5% of their lowest price of the past year."));
    tile("today", tr("UP / DOWN TODAY"),
         tr("Names that rise and fall today, without yields, volatility indices and currency pairs."));
    tile("median", tr("MEDIAN MOVE"),
         tr("Half of the names did better today, half worse. The middle half of all moves lies within the range below "
            "it."));
    map_header_->set_title(tr("Trend map"));
    readings_header_->set_title(tr("What stands out"));
    moves_header_->set_title(tr("Today's moves"));
    groups_header_->set_title(tr("Position in the 52-week range"));
    map_->setAccessibleName(tr("Trend map"));
    readings_->setAccessibleName(tr("What stands out"));
    moves_->setAccessibleName(tr("How today's moves are spread"));
    groups_->setAccessibleName(tr("Position in the 52-week range by panel"));
    map_->set_axis_titles(tr("Against the 200-day average"), tr("Against the 50-day average"));
    map_->set_value_info(tr("Today"), [](double v) { return fmt::pct(v, 1); });
    groups_->set_headings(tr("Panel"), tr("Lowest … highest name"), tr("Median"), tr("vs 50-day"));
    groups_->set_range_names(tr("Lowest … highest name"), tr("Middle half"));
    render();
}

} // namespace fincept::screens

#include "SurfaceBasketPanel.h"

#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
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
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace fincept::surface {

namespace fmt = fincept::ui::formatting;
namespace bkt = fincept::services::analytics::basket;

namespace {

constexpr int kSbkpWide = 1'000; // three cards in the lower row from this width on, else two
constexpr int kSbkpPairs = 3;    // closest, and as many most opposite

QString sbkp_sheet() {
    return QStringLiteral("#sbkpRoot{background:%1;}#sbkpCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#sbkpScroll{background:transparent;border:none;}"
                          "QWidget#sbkpBody{background:transparent;}"
                          "QLabel#sbkpNote{background:transparent;color:%4;font-size:%5px;padding:2px 8px;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::px(-4));
}

QString sbkp_share(double fraction, int decimals = 0) {
    return fmt::fraction_pct(fraction, decimals, false);
}

/// A bar from zero to `share`.
ui::RangeRow sbkp_bar(const QString& name, double share) {
    ui::RangeRow r;
    r.id = r.label = name;
    r.low = r.box_low = std::min(0.0, share);
    r.high = r.box_high = std::max(0.0, share);
    r.value_text = sbkp_share(share);
    return r;
}

} // namespace

SurfaceBasketPanel::SurfaceBasketPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("sbkpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(sbkp_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void SurfaceBasketPanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("sbkpScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("sbkpBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);
    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"worth", "correlation", "calmer", "beta", "bad", "fall"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128));
    column->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);

    // Cards take their size from the grid alone, so the panel never gets wider than the screen.
    const auto card = [this, body](ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("sbkpCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        content->setMinimumSize(80, 80);
        v->addWidget(content, 1);
        cards_.append(frame);
    };
    map_ = new ui::ScatterChart(this);
    map_->set_center(std::numeric_limits<double>::quiet_NaN(), 0);
    map_->set_axis_formatters([](double v) { return fmt::pct(v, 0, false); },
                              [](double v) { return fmt::number(v, 1); });
    card(&map_header_, map_);
    readings_ = new ui::InsightList(this);
    readings_->set_max_items(8);
    card(&readings_header_, scrolling(readings_));

    const auto rows = [this](const std::function<QString(double)>& text) {
        auto* w = new ui::RangeRows(this);
        w->set_scale(ui::RangeRows::Scale::Shared);
        w->set_value_formatter(text);
        return w;
    };
    pairs_ = rows([](double v) { return fmt::number(v, 1); });
    pairs_->set_axis_range(-1, 1);
    pairs_->set_reference(0);
    card(&pairs_header_, scrolling(pairs_));
    risk_ = rows([](double v) { return sbkp_share(v); });
    card(&risk_header_, scrolling(risk_));
    components_ = rows([](double v) { return sbkp_share(v); });
    card(&components_header_, scrolling(components_));

    note_ = new QLabel(body);
    note_->setObjectName(QStringLiteral("sbkpNote"));
    note_->setWordWrap(true);
    column->addWidget(note_);
    root->addWidget(scrolling(body));
    place_cards();
}

void SurfaceBasketPanel::place_cards() {
    const int columns = width() >= kSbkpWide ? 3 : 2;
    if (columns == columns_)
        return;
    columns_ = columns;
    // cards_: 0 map, 1 readings, 2 pairs, 3 risk, 4 components; {row, column, span}
    static constexpr int kSbkpThree[5][3] = {{0, 0, 2}, {0, 2, 1}, {1, 0, 1}, {1, 1, 1}, {1, 2, 1}};
    static constexpr int kSbkpTwo[5][3] = {{0, 0, 1}, {0, 1, 1}, {1, 0, 1}, {1, 1, 1}, {2, 0, 2}};
    const auto& place = columns == 3 ? kSbkpThree : kSbkpTwo;
    const int row_height = QFontMetrics(ui::fonts::font()).height() * 11;
    for (int i = 0; i < 3; ++i) {
        const bool used = i < 2 || columns == 2;
        grid_->setRowMinimumHeight(i, used ? row_height : 0);
        grid_->setRowStretch(i, used ? 1 : 0);
        grid_->setColumnStretch(i, i < columns ? 1 : 0);
    }
    for (int i = 0; i < 5; ++i) {
        grid_->removeWidget(cards_.at(i));
        grid_->addWidget(cards_.at(i), place[i][0], place[i][1], 1, place[i][2]);
    }
}

void SurfaceBasketPanel::set_input(const SurfaceBasketInput& in) {
    in_ = in;
    refresh();
}

void SurfaceBasketPanel::refresh() {
    stale_ = !isVisible(); // behind another view: when it is opened
    if (stale_)
        return;
    diversity_ = bkt::diversity(in_.returns, in_.benchmark);
    if (diversity_.usable() && !in_.components.isEmpty())
        diversity_.first_share = in_.components.first();
    render();
}

QString SurfaceBasketPanel::nothing() const {
    return in_.names.isEmpty()
               ? tr("Waiting for the daily closes of the basket.")
               : tr("Needs %1 common trading days of two names or more that move; there are %2 days. A longer date "
                    "range helps.")
                     .arg(bkt::kEnoughDays)
                     .arg(diversity_.days);
}

void SurfaceBasketPanel::render() {
    render_tiles();
    render_map();
    render_pairs();
    render_risk();
    render_components();
    render_readings();
    note_->setText(tr("The mix: equal parts of every name, put back to equal parts every day, without costs, over %1 "
                      "common trading days. This describes those days and forecasts nothing.")
                       .arg(diversity_.days));
    note_->setVisible(diversity_.usable());
}

void SurfaceBasketPanel::render_tiles() {
    const bkt::Diversity& d = diversity_;
    const bool ok = d.usable();
    const QString none = fmt::placeholder();
    const auto put = [&](const char* key, bool known, const QString& value, const QString& sub) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(ok && known ? value : none);
        t->set_sub_label(ok ? sub : QString());
    };
    put("worth", std::isfinite(d.independent), tr("%1 of %2").arg(fmt::number(d.independent, 1)).arg(d.names),
        tr("independent names"));
    put("correlation", std::isfinite(d.average_correlation), fmt::number(d.average_correlation, 2),
        tr("pairs: %1").arg(d.pairs.size()));
    put("calmer", std::isfinite(d.calmer()), sbkp_share(d.calmer()), tr("than its names"));
    put("beta", std::isfinite(d.mix_beta), fmt::number(d.mix_beta, 2),
        std::isfinite(d.mix_beta) ? tr("against %1").arg(in_.names.value(in_.benchmark)) : tr("add SPY"));
    put("bad", true, fmt::fraction_pct(d.mix_bad_day, 1),
        tr("its names %1").arg(fmt::fraction_pct(d.average_bad_day, 1)));
    put("fall", true, fmt::fraction_pct(d.mix_fall, 1), tr("its names %1").arg(fmt::fraction_pct(d.average_fall, 1)));
}

void SurfaceBasketPanel::render_map() {
    QVector<ui::ScatterPoint> points;
    for (const bkt::Member& m : std::as_const(diversity_.members)) {
        ui::ScatterPoint p;
        p.id = p.label = in_.names.value(m.at);
        p.x = m.volatility * 100;
        p.y = m.with_others;
        p.size = std::abs(m.risk_share);
        p.details = {{tr("Share of the risk"), sbkp_share(m.risk_share)}};
        points.append(p);
    }
    map_->set_points(points);
    map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
}

void SurfaceBasketPanel::render_pairs() {
    QVector<ui::RangeRow> rows;
    const QVector<bkt::Pair>& all = diversity_.pairs;
    for (int i = 0; i < all.size(); ++i) {
        if (i >= kSbkpPairs && i < all.size() - kSbkpPairs)
            continue;
        const bkt::Pair& p = all.at(i);
        ui::RangeRow r;
        r.id = r.label = tr("%1 / %2").arg(in_.names.value(p.a), in_.names.value(p.b));
        r.low = r.box_low = p.low;
        r.high = r.box_high = p.high;
        r.current = p.r;
        r.value_text = fmt::number(p.r, 2);
        r.note = tr("%1, %2").arg(fmt::number(p.low, 2), fmt::number(p.high, 2));
        rows.append(r);
    }
    pairs_->set_rows(rows);
    pairs_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
}

void SurfaceBasketPanel::render_risk() {
    QVector<ui::RangeRow> rows;
    for (const bkt::Member& m : std::as_const(diversity_.members)) {
        ui::RangeRow r = sbkp_bar(in_.names.value(m.at), m.risk_share);
        r.note = fmt::number(m.beta, 2);
        r.details = {{tr("Moves in a year"), sbkp_share(m.volatility, 1)}};
        rows.append(r);
    }
    risk_->set_reference(diversity_.usable() ? 1.0 / diversity_.names : 0);
    risk_header_->set_badge(diversity_.usable() ? tr("dashed: equal share") : QString());
    risk_->set_rows(rows);
    risk_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
}

void SurfaceBasketPanel::render_components() {
    QVector<ui::RangeRow> rows;
    double sum = 0;
    for (int i = 0; diversity_.usable() && i < in_.components.size(); ++i) {
        sum += in_.components.at(i);
        ui::RangeRow r = sbkp_bar(tr("PC%1").arg(i + 1), in_.components.at(i));
        r.note = sbkp_share(sum);
        rows.append(r);
    }
    components_->set_reference(diversity_.usable() ? diversity_.by_luck : 0);
    components_header_->set_badge(rows.isEmpty() ? QString() : tr("dashed: by luck"));
    components_->set_rows(rows);
    components_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
}

QString SurfaceBasketPanel::sentence(const bkt::DiversityFact& f, QString* basis) const {
    using Kind = bkt::DiversityFact::Kind;
    const QString i = in_.names.value(f.i);
    const QString j = in_.names.value(f.j);
    switch (f.kind) {
        case Kind::OneForce:
            *basis = tr("The more one force explains, the less the names protect each other.");
            return tr("One common force explains %1 of all movement; luck alone would explain %2 at most.")
                .arg(sbkp_share(f.a), sbkp_share(f.b));
        case Kind::NoCommonForce:
            return tr("No common force stands out: the strongest explains %1, luck alone up to %2.")
                .arg(sbkp_share(f.a), sbkp_share(f.b));
        case Kind::SameThing:
            *basis = tr("Both together protect hardly better than one of them.");
            return tr("%1 and %2 are nearly the same position: correlation %3.").arg(i, j, fmt::number(f.a, 2));
        case Kind::Offset:
            *basis = tr("On many days one gained what the other lost.");
            return tr("%1 and %2 move against each other: correlation %3.").arg(i, j, fmt::number(f.a, 2));
        case Kind::NoOffset:
            *basis = tr("When one name fell, no other could be counted on to rise.");
            return tr("No pair clearly moves against each other.");
        case Kind::OneCarries:
            *basis = tr("In a mix of equal parts.");
            return tr("%1 carries %2 of the risk with %3 of the money.").arg(i, sbkp_share(f.a), sbkp_share(f.b));
        case Kind::Lowers:
            *basis = tr("It tends to move against the rest.");
            return tr("%1 lowers the risk of the mix: its share is %2.").arg(i, sbkp_share(f.a));
        case Kind::FallTogether:
            return tr("On the %1 worst days of the mix %2 of %3 names fell on average.")
                .arg(QString::number(f.n), fmt::number(f.a, 1), fmt::number(f.b, 0));
        case Kind::ShortHistory:
            *basis = tr("A longer date range makes every figure here firmer.");
            return tr("Only %1 trading days: the margins are wide.").arg(f.n);
    }
    return {};
}

void SurfaceBasketPanel::render_readings() {
    using Kind = bkt::DiversityFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<bkt::DiversityFact> facts = bkt::diversity_facts(diversity_);
    for (const bkt::DiversityFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        i.tone = f.kind == Kind::SameThing || f.kind == Kind::OneCarries || f.kind == Kind::ShortHistory
                     ? Tone::Caution
                     : Tone::Neutral;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(nothing());
}

void SurfaceBasketPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void SurfaceBasketPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        refresh();
}

void SurfaceBasketPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SurfaceBasketPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("worth", tr("WORTH"),
         tr("So many names without any relation would be as diverse as this list (from the entropy of the correlation "
            "matrix)."));
    tile("correlation", tr("AVERAGE CORRELATION"),
         tr("Of the daily returns of all pairs: 1 = they move as one, 0 = they have nothing in common."));
    tile("calmer", tr("MIX IS CALMER BY"), tr("How much less the mix fluctuates than its names do on average."));
    tile("beta", tr("BETA OF THE MIX"),
         tr("How far the mix moves when the benchmark moves by 1. Needs the benchmark, SPY, in the basket."));
    tile("bad", tr("A BAD DAY"),
         tr("One day in 20 was this bad or worse for the mix; below it the average of its names."));
    tile("fall", tr("DEEPEST FALL"), tr("Of the mix from its highest point; below it the average of its names."));
    map_header_->set_title(tr("Who moves how much, and with whom"));
    readings_header_->set_title(tr("What stands out"));
    pairs_header_->set_title(tr("Closest and most opposite"));
    risk_header_->set_title(tr("Who carries the risk"));
    components_header_->set_title(tr("How many forces move them"));
    map_->set_axis_titles(tr("Moves in a year"), tr("Correlation with the others"));
    map_->set_size_info(tr("Share of the risk"), [](double v) { return sbkp_share(v); });
    pairs_->set_headings(tr("Pair"), tr("Measured \u00B1 luck"), tr("Value"), tr("From, to"));
    pairs_->set_range_names(tr("Luck allows"), tr("19 of 20 lucky ones"));
    risk_->set_headings(tr("Name"), tr("Share of the risk"), tr("Risk"), tr("Beta"));
    risk_->set_range_names(tr("Share"), tr("Share"));
    components_->set_headings(tr("Force"), tr("Share of all movement"), tr("Share"), tr("Together"));
    components_->set_range_names(tr("Share"), tr("Share"));
    map_->setAccessibleName(tr("Names by how much they move and how closely they follow the others"));
    readings_->setAccessibleName(tr("What stands out in this basket"));
    pairs_->setAccessibleName(tr("The closest and the most opposite pairs"));
    risk_->setAccessibleName(tr("Share of the risk by name"));
    components_->setAccessibleName(tr("Share of all movement by common force"));
    render();
}

} // namespace fincept::surface

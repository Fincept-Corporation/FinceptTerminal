#include "screens/trade_viz/TradeDependencePanel.h"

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
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace tf = fincept::services::trade_flows;

namespace {

constexpr int kTdvWide = 1'100; // three cards in the lower row from this width on, else two
constexpr int kTdvOnMap = 40;   // partners in the picture; the rest sits on the origin
constexpr int kTdvRows = 8;

QString tdv_sheet() {
    return QStringLiteral("#tdvRoot{background:%1;}#tdvCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#tdvScroll{background:transparent;border:none;}"
                          "QWidget#tdvBody{background:transparent;}"
                          "QLabel#tdvNote{background:transparent;color:%4;font-size:%5px;padding:2px 8px;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::px(-4));
}

QString tdv_money(double usd_millions, bool with_sign = false) {
    const double usd = usd_millions * 1e6;
    return with_sign ? fmt::signed_money(usd, QStringLiteral("USD"), fmt::Compact::FromSettings)
                     : fmt::money(usd, QStringLiteral("USD"), fmt::Compact::FromSettings);
}

QString tdv_share(double fraction, int decimals = 0) {
    return fmt::pct(fraction * 100, decimals, false);
}

QString tdv_key(const QString& country, int year) {
    return country + QLatin1Char('|') + QString::number(year);
}

/// A bar from zero to `value` with the number beside it.
ui::RangeRow tdv_bar(const QString& label, double value) {
    ui::RangeRow r;
    r.id = r.label = label;
    r.low = r.box_low = std::min(0.0, value);
    r.high = r.box_high = std::max(0.0, value);
    r.tone = value > 0 ? ui::RangeRow::Tone::Up : value < 0 ? ui::RangeRow::Tone::Down : ui::RangeRow::Tone::Neutral;
    r.value_text = tdv_money(value, true);
    return r;
}

} // namespace

TradeDependencePanel::TradeDependencePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("tdvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(tdv_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void TradeDependencePanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("tdvScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("tdvBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);

    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"sell5", "buy5", "customer", "supplier", "balance", "spread"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128));
    column->addWidget(tiles_);

    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);
    // Cards take their size from the grid alone, so the panel never gets wider than the screen.
    const auto card = [this, body](ui::PanelHeader** header, QWidget* content) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("tdvCard"));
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
    map_->set_color_clamp(60);
    map_->set_max_labels(30);
    const auto share = [](double v) { return fmt::pct(v, std::abs(v - std::round(v)) < 1e-6 ? 0 : 1, false); };
    map_->set_axis_formatters(share, share);
    card(&map_header_, map_);

    readings_ = new ui::InsightList(this);
    readings_->set_max_items(8);
    card(&readings_header_, scrolling(readings_));

    adds_ = new ui::TimeSeriesChart(this);
    adds_->set_x_is_time(false);
    adds_->set_zoom_enabled(false);
    adds_->set_transparent_background(true);
    adds_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return fmt::pct(v, 0, false); });
    adds_->set_tick_time_formatter(
        [](double v) { return std::abs(v - std::round(v)) < 1e-6 ? QString::number(std::llround(v)) : QString(); });
    adds_->set_time_formatter([](double v) { return tr("The largest %1").arg(std::llround(v)); });
    adds_exports_ = adds_->add_series({.color = ui::ChartColorRole::Accent});
    adds_imports_ = adds_->add_series({.color = ui::ChartColorRole::Info});
    card(&adds_header_, adds_);

    const auto axis = [](double v) { return tdv_money(v); };
    balance_ = new ui::RangeRows(this);
    balance_->set_scale(ui::RangeRows::Scale::Shared);
    balance_->set_reference(0);
    balance_->set_value_formatter(axis);
    card(&balance_header_, scrolling(balance_));
    changes_ = new ui::RangeRows(this);
    changes_->set_scale(ui::RangeRows::Scale::Shared);
    changes_->set_reference(0);
    changes_->set_value_formatter(axis);
    card(&changes_header_, scrolling(changes_));

    note_ = new QLabel(body);
    note_->setObjectName(QStringLiteral("tdvNote"));
    note_->setWordWrap(true);
    column->addWidget(note_);

    root->addWidget(scrolling(body));
    place_cards();
}

void TradeDependencePanel::place_cards() {
    const int columns = width() >= kTdvWide ? 3 : 2;
    if (columns == columns_)
        return;
    columns_ = columns;
    // cards_: 0 map, 1 readings, 2 how it adds up, 3 balance, 4 changes; {row, column, span}
    static constexpr int kTdvThree[5][3] = {{0, 0, 2}, {0, 2, 1}, {1, 0, 1}, {1, 1, 1}, {1, 2, 1}};
    static constexpr int kTdvTwo[5][3] = {{0, 0, 1}, {0, 1, 1}, {2, 0, 2}, {1, 0, 1}, {1, 1, 1}};
    const auto& place = columns == 3 ? kTdvThree : kTdvTwo;
    const int row_height = QFontMetrics(ui::fonts::font()).height() * 13;
    for (int i = 0; i < 3; ++i) {
        const bool used = i < 2 || columns == 2;
        grid_->setRowMinimumHeight(i, used ? row_height : 0);
        grid_->setRowStretch(i, used ? (i == 0 ? 3 : 2) : 0);
        grid_->setColumnStretch(i, i < columns ? 1 : 0);
    }
    for (int i = 0; i < 5; ++i) {
        grid_->removeWidget(cards_.at(i));
        grid_->addWidget(cards_.at(i), place[i][0], place[i][1], 1, place[i][2]);
    }
}

void TradeDependencePanel::set_data(const QString& country, int year, const QVector<tf::Partner>& partners) {
    country_ = country;
    year_ = year;
    why_not_.clear();
    now_ = partners;
    if (!partners.isEmpty())
        seen_.insert(tdv_key(country, year), partners);
    before_ = seen_.value(tdv_key(country, year - 1));
    sells_ = tf::concentration(now_, tf::Direction::Exports);
    buys_ = tf::concentration(now_, tf::Direction::Imports);
    refresh();
}

void TradeDependencePanel::set_unavailable(const QString& why) {
    now_.clear();
    before_.clear();
    sells_ = {};
    buys_ = {};
    why_not_ = why;
    refresh();
}

void TradeDependencePanel::refresh() {
    stale_ = !isVisible(); // behind the other view: when it is opened
    if (!stale_)
        render();
}

void TradeDependencePanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_)
        refresh();
}

QString TradeDependencePanel::nothing() const {
    return why_not_.isEmpty() ? tr("Waiting for the trade data.") : why_not_;
}

void TradeDependencePanel::render() {
    render_tiles();
    render_map();
    render_adds_up();
    render_balance();
    render_changes();
    render_readings();
    note_->setVisible(!now_.isEmpty());
}

void TradeDependencePanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto put = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const auto five = [&](const char* key, const tf::Concentration& c, const QString& of) {
        put(key, c.partners == 0 ? fmt::placeholder() : tdv_share(c.five), c.partners == 0 ? QString() : of);
    };
    const auto leader = [&](const char* key, const tf::Concentration& c) {
        put(key, c.partners == 0 ? fmt::placeholder() : tdv_share(c.first, 1), c.leader);
    };
    five("sell5", sells_, tr("of the exports"));
    five("buy5", buys_, tr("of the imports"));
    leader("customer", sells_);
    leader("supplier", buys_);
    if (now_.isEmpty()) {
        put("balance", fmt::placeholder(), QString());
        put("spread", fmt::placeholder(), QString());
        return;
    }
    const double balance = sells_.total - buys_.total;
    put("balance", tdv_money(balance, true), tr("exports %1").arg(tdv_money(sells_.total)),
        balance > 0   ? Tone::Positive
        : balance < 0 ? Tone::Negative
                      : Tone::Neutral);
    const auto equal = [](const tf::Concentration& c) {
        return c.partners == 0 ? fmt::placeholder() : fmt::number(c.equal_partners(), 0);
    };
    put("spread", QStringLiteral("%1 / %2").arg(equal(sells_), equal(buys_)), tr("equal partners"));
}

void TradeDependencePanel::render_map() {
    QVector<tf::Partner> largest = now_;
    std::stable_sort(largest.begin(), largest.end(),
                     [](const tf::Partner& a, const tf::Partner& b) { return a.total() > b.total(); });
    if (largest.size() > kTdvOnMap)
        largest.resize(kTdvOnMap);
    QVector<ui::ScatterPoint> points;
    points.reserve(largest.size());
    for (const tf::Partner& p : std::as_const(largest)) {
        ui::ScatterPoint s;
        s.id = p.code;
        s.label = p.name;
        s.x = buys_.total > 0 ? p.imports / buys_.total * 100 : 0;
        s.y = sells_.total > 0 ? p.exports / sells_.total * 100 : 0;
        s.size = p.total();
        s.value = p.total() > 0 ? p.balance() / p.total() * 100 : 0;
        s.details = {{tr("Sold to it"), tdv_money(p.exports)}, {tr("Bought from it"), tdv_money(p.imports)}};
        points.append(s);
    }
    map_->set_points(points);
    map_->set_identity_line(!points.isEmpty(), tr("as much customer as supplier"));
    map_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
    map_header_->set_badge(now_.isEmpty() ? QString() : tr("%1, %2").arg(country_).arg(year_));
}

void TradeDependencePanel::render_adds_up() {
    adds_header_->set_badge(now_.isEmpty() ? QString()
                                           : tr("80%: %1 / %2 partners").arg(sells_.for_80).arg(buys_.for_80));
    adds_->clear_annotations();
    // Far enough to see both lines bend: twice the partners that make up 80 %.
    const int reach = std::max(10, 2 * std::max(sells_.for_80, buys_.for_80));
    const auto line = [reach](const tf::Concentration& c) {
        QVector<QPointF> out{{0, 0}};
        for (int i = 0; i < std::min(reach, static_cast<int>(c.adds_up.size())); ++i)
            out.append({double(i + 1), c.adds_up.at(i) * 100});
        return out;
    };
    adds_->set_series_data(adds_exports_, sells_.partners > 0 ? line(sells_) : QVector<QPointF>{});
    adds_->set_series_data(adds_imports_, buys_.partners > 0 ? line(buys_) : QVector<QPointF>{});
    if (now_.isEmpty()) {
        adds_->set_state(ui::ChartState::Empty, nothing());
        return;
    }
    adds_->set_y_range(0, ui::TimeSeriesChart::Axis::Left, 0, 102);
    adds_->add_hline(80, QString(), ui::ChartColorRole::Muted);
    adds_->set_state(ui::ChartState::Ready);
}

void TradeDependencePanel::render_balance() {
    const double all = sells_.total + buys_.total;
    const QVector<tf::Partner> largest = tf::largest_balances(now_, kTdvRows);
    QVector<ui::RangeRow> rows;
    for (const tf::Partner& p : largest) {
        ui::RangeRow r = tdv_bar(p.name, p.balance());
        r.note = tdv_share(all > 0 ? p.total() / all : 0, 1);
        r.details = {{tr("Sold to it"), tdv_money(p.exports)}, {tr("Bought from it"), tdv_money(p.imports)}};
        rows.append(r);
    }
    balance_->set_rows(rows);
    balance_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready, nothing());
}

void TradeDependencePanel::render_changes() {
    QVector<ui::RangeRow> rows;
    QVector<tf::Change> changes = tf::largest_changes(now_, before_, kTdvRows);
    std::stable_sort(changes.begin(), changes.end(),
                     [](const tf::Change& a, const tf::Change& b) { return a.delta() > b.delta(); });
    for (const tf::Change& c : std::as_const(changes)) {
        ui::RangeRow r = tdv_bar(c.name, c.delta());
        r.note = fmt::pct(c.percent(), 0);
        r.details = {{QString::number(year_ - 1), tdv_money(c.before)}, {QString::number(year_), tdv_money(c.after)}};
        rows.append(r);
    }
    changes_->set_rows(rows);
    changes_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                        now_.isEmpty()      ? nothing()
                        : before_.isEmpty() ? tr("Look at %1 as well, then this shows what changed.").arg(year_ - 1)
                                            : tr("Nothing changed since %1.").arg(year_ - 1));
    changes_header_->set_badge(before_.isEmpty() ? QString() : tr("since %1").arg(year_ - 1));
}

QString TradeDependencePanel::sentence(const tf::DependenceFact& f, QString* basis) const {
    using Kind = tf::DependenceFact::Kind;
    switch (f.kind) {
        case Kind::ExportsHang:
            *basis =
                tr("Without it, goods worth %1 a year would need other buyers.").arg(tdv_money(sells_.total * f.a));
            return tr("Exports hang on one customer: %1 takes %2.").arg(f.name, tdv_share(f.a));
        case Kind::ImportsHang:
            *basis =
                tr("Without it, goods worth %1 a year would need another source.").arg(tdv_money(buys_.total * f.a));
            return tr("Imports hang on one supplier: %1 provides %2.").arg(f.name, tdv_share(f.a));
        case Kind::BothWays:
            *basis = tr("A dispute with it would hit both sides of the trade.");
            return tr("%1 is the largest customer and the largest supplier at once.").arg(f.name);
        case Kind::FewCustomers:
            *basis = tr("Led by %1. Below 12 equal ones counts as few here.").arg(f.name);
            return tr("Exports go to few customers: as concentrated as with %1 equal ones.").arg(fmt::number(f.a, 0));
        case Kind::FewSuppliers:
            *basis = tr("Led by %1. Below 12 equal ones counts as few here.").arg(f.name);
            return tr("Imports come from few suppliers: as concentrated as with %1 equal ones.")
                .arg(fmt::number(f.a, 0));
        case Kind::WellSpread:
            *basis = tr("From 12 equal partners on a trade counts as spread here.");
            return tr("Trade is well spread: like %1 equal customers and %2 equal suppliers.")
                .arg(fmt::number(f.a, 0), fmt::number(f.b, 0));
        case Kind::DeficitWith:
            *basis = tr("Counting every partner it buys more from than it sells to.");
            return tr("%1 accounts for %2 of the deficits.").arg(f.name, tdv_share(f.a));
        case Kind::MoreDependent:
            return tr("Exports depend more on the five largest customers than the year before: %1 after %2.")
                .arg(tdv_share(f.a, 1), tdv_share(f.b, 1));
        case Kind::LessDependent:
            return tr("Exports depend less on the five largest customers than the year before: %1 after %2.")
                .arg(tdv_share(f.a, 1), tdv_share(f.b, 1));
        case Kind::GrewMost:
            return tr("Trade grew most with %1: %2.").arg(f.name, tdv_money(f.a, true));
        case Kind::FellMost:
            return tr("Trade fell most with %1: %2.").arg(f.name, tdv_money(f.a, true));
    }
    return {};
}

void TradeDependencePanel::render_readings() {
    using Kind = tf::DependenceFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<tf::DependenceFact> facts = tf::dependence_facts(now_, before_);
    for (const tf::DependenceFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        i.tone = f.kind == Kind::ExportsHang || f.kind == Kind::ImportsHang || f.kind == Kind::BothWays ? Tone::Caution
                 : f.kind == Kind::GrewMost                                                             ? Tone::Up
                 : f.kind == Kind::FellMost                                                             ? Tone::Down
                                                                                                        : Tone::Neutral;
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(nothing());
}

void TradeDependencePanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void TradeDependencePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void TradeDependencePanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("sell5", tr("TOP 5 CUSTOMERS"), tr("Share of the exports that the five largest customers take."));
    tile("buy5", tr("TOP 5 SUPPLIERS"), tr("Share of the imports that the five largest suppliers provide."));
    tile("customer", tr("LARGEST CUSTOMER"), tr("Its share of the exports."));
    tile("supplier", tr("LARGEST SUPPLIER"), tr("Its share of the imports."));
    tile("balance", tr("TRADE BALANCE"), tr("Exports less imports of goods."));
    tile("spread", tr("SPREAD LIKE"),
         tr("Exports / imports are as concentrated as if they were split evenly between this many partners (one over "
            "the "
            "Herfindahl-Hirschman index). Fewer = more dependent."));
    map_header_->set_title(tr("Customers and suppliers"));
    readings_header_->set_title(tr("What stands out"));
    adds_header_->set_title(tr("How fast it adds up"));
    balance_header_->set_title(tr("Surplus and deficit"));
    changes_header_->set_title(tr("What changed"));
    map_->set_axis_titles(tr("Share of the imports"), tr("Share of the exports"));
    map_->set_value_info(tr("Surplus with it"), [](double v) { return fmt::pct(v, 0); });
    map_->set_size_info(tr("Trade"), [](double v) { return tdv_money(v); });
    adds_->set_series_name(adds_exports_, tr("Exports, by customers"));
    adds_->set_series_name(adds_imports_, tr("Imports, by suppliers"));
    balance_->set_headings(tr("Partner"), tr("Deficit, surplus"), tr("Balance"), tr("Of trade"));
    balance_->set_range_names(tr("Balance"), tr("Balance"));
    changes_->set_headings(tr("Partner"), tr("Less, more trade"), tr("Change"), tr("In %"));
    changes_->set_range_names(tr("Change"), tr("Change"));
    note_->setText(
        tr("Goods only, in US dollars, as the country itself reports them. Trade with areas it does not name is left "
           "out, so shares are a little too high."));
    map_->setAccessibleName(tr("Partners by their share of the exports and of the imports"));
    readings_->setAccessibleName(tr("What stands out in this country's trade"));
    adds_->setAccessibleName(tr("Share of the trade that the largest partners add up to"));
    balance_->setAccessibleName(tr("Largest surpluses and deficits by partner"));
    changes_->setAccessibleName(tr("Largest changes since the year before by partner"));
    render();
}

} // namespace fincept::screens

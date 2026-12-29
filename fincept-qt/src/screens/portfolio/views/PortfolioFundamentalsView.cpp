// src/screens/portfolio/views/PortfolioFundamentalsView.cpp
#include "screens/portfolio/views/PortfolioFundamentalsView.h"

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

#include <QBoxLayout>
#include <QEvent>
#include <QFrame>
#include <QResizeEvent>
#include <QScrollArea>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kPfvWide = 1100;   // from here on the cards stand side by side
constexpr int kPfvRows = 8;      // holdings a card can hold
constexpr double kPfvEdge = 100; // percent; what lies beyond is drawn at the edge of the map

QString pfv_sheet() {
    return QStringLiteral("#pfvRoot{background:%1;}#pfvCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#pfvPage,QScrollArea#pfvScroll{background:transparent;border:none;}"
                          "QWidget#pfvBody,QWidget#pfvScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString pfv_pct(double fraction, int decimals = 0, bool with_sign = false) {
    return fmt::fraction_pct(fraction, decimals, with_sign);
}

/// A percentage in a tile: from 100 up its decimals say nothing.
QString pfv_figure(double fraction, bool with_sign = false) {
    return pfv_pct(fraction, std::abs(fraction) < 1 ? 1 : 0, with_sign);
}

/// Not "loading" while the figures are on their way: offline they never come, and its bar would run for ever.
ui::PaintedChart::State pfv_state(bool empty) {
    return empty ? ui::PaintedChart::Empty : ui::PaintedChart::Ready;
}

/// A percentage on the map; the ends of it stand for everything beyond them.
QString pfv_edge(double percent) {
    const QString text = fmt::pct(percent, 0);
    return percent >= kPfvEdge    ? QStringLiteral("≥ ") + text
           : percent <= -kPfvEdge ? QStringLiteral("≤ ") + text
                                  : text;
}

} // namespace

PortfolioFundamentalsView::PortfolioFundamentalsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pfvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(pfv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    tiles_ = new ui::KpiStrip(this);
    tiles_->set_spacing(4);
    tiles_->set_min_tile_width(ui::metrics::width(150));
    for (const char* key : {"price", "next", "margin", "growth", "debt", "dividends", "targets", "sell"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    // The cards keep a readable height; a page too small for them scrolls.
    page_ = new QScrollArea(this);
    page_->setObjectName(QStringLiteral("pfvPage"));
    page_->setWidgetResizable(true);
    page_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body_ = new QWidget;
    body_->setObjectName(QStringLiteral("pfvBody"));
    page_->setWidget(body_);
    root->addWidget(page_, 1);
    auto* column = new QVBoxLayout(body_);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(body_);
        frame->setObjectName(QStringLiteral("pfvCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    QVBoxLayout* inner = nullptr;

    top_ = new QBoxLayout(QBoxLayout::LeftToRight);
    top_->setSpacing(4);
    column->addLayout(top_, 5);
    top_->addWidget(card(&map_header_, &inner), 5);
    map_ = new ui::ScatterChart(body_);
    map_->set_center(0, 0);
    map_->set_max_labels(30);
    map_->set_axis_formatters(pfv_edge, pfv_edge);
    inner->addWidget(map_, 1);

    top_->addWidget(card(&readings_header_, &inner), 3);
    auto* scroll = new QScrollArea(body_);
    scroll->setObjectName(QStringLiteral("pfvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* lines = new QWidget;
    lines->setObjectName(QStringLiteral("pfvScrollBody"));
    auto* ll = new QVBoxLayout(lines);
    ll->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(lines);
    readings_->set_max_items(9);
    ll->addWidget(readings_);
    ll->addStretch(1);
    scroll->setWidget(lines);
    inner->addWidget(scroll, 1);

    bottom_ = new QBoxLayout(QBoxLayout::LeftToRight);
    bottom_->setSpacing(4);
    column->addLayout(bottom_, 4);
    const auto rows = [&](ui::PanelHeader** header) {
        bottom_->addWidget(card(header, &inner), 1);
        auto* list = new ui::RangeRows(body_);
        inner->addWidget(list, 1);
        return list;
    };
    buys_ = rows(&buys_header_);
    buys_->set_scale(ui::RangeRows::Scale::Shared);
    buys_->set_value_formatter([](double v) { return fmt::number(v, 0); });
    earners_ = rows(&earners_header_);
    earners_->set_scale(ui::RangeRows::Scale::Shared);
    earners_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    spread_ = rows(&spread_header_);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
    arrange();
}

// ── Data ─────────────────────────────────────────────────────────────────────

void PortfolioFundamentalsView::set_data(const portfolio::PortfolioSummary& summary,
                                         const QHash<QString, services::InfoData>& info) {
    summary_ = summary;
    info_ = info;
    recompute();
}

void PortfolioFundamentalsView::set_info(const QHash<QString, services::InfoData>& info) {
    info_ = info;
    recompute();
}

void PortfolioFundamentalsView::recompute() {
    book_ = portfolio::book_fundamentals(summary_.holdings, info_);
    render();
}

bool PortfolioFundamentalsView::waiting() const {
    return info_.isEmpty() && !book_.holdings.isEmpty();
}

QString PortfolioFundamentalsView::waiting_text() const {
    if (book_.holdings.isEmpty())
        return tr("The book has no holding with a value yet.");
    return waiting() ? tr("Waiting for the companies' figures.") : tr("Nothing is reported for these holdings.");
}

// ── Pictures ─────────────────────────────────────────────────────────────────

void PortfolioFundamentalsView::render() {
    render_tiles();
    render_map();
    render_readings();
    render_buys();
    render_earners();
    render_spread();
}

void PortfolioFundamentalsView::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto set = [this](const char* key, bool known, const QString& value, const QString& sub,
                            Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(known ? value : fmt::placeholder());
        t->set_sub_label(known                      ? sub
                         : book_.holdings.isEmpty() ? tr("no holding yet")
                         : waiting()                ? tr("on the way")
                                                    : tr("not reported"));
        t->set_tone(known ? tone : Tone::Neutral);
    };
    const portfolio::BookFundamentals& b = book_;
    const auto covers = [](double coverage) { return tr("covers %1").arg(pfv_pct(coverage)); };
    set("price", b.earnings.holdings > 0, b.earnings.value > 0 ? fmt::ratio(b.price_to_earnings(), 1) : tr("at a loss"),
        covers(b.earnings.coverage));
    set("next", b.next_earnings.holdings > 0,
        b.next_earnings.value > 0 ? fmt::ratio(b.next_price_to_earnings(), 1) : tr("at a loss"),
        covers(b.next_earnings.coverage));
    set("margin", std::isfinite(b.margin.value), pfv_figure(b.margin.value), covers(b.margin.coverage));
    set("growth", b.sales_growth.holdings > 0, pfv_figure(b.sales_growth.median, true),
        covers(b.sales_growth.coverage));
    set("debt", b.debt.holdings > 0, fmt::ratio(b.debt.median, 1), covers(b.debt.coverage));
    set("dividends", b.dividends.holdings > 0, pfv_pct(b.dividends.value, 1),
        std::isfinite(b.payout.value) ? tr("%1 of earnings").arg(pfv_pct(b.payout.value))
                                      : covers(b.dividends.coverage),
        b.payout.value > 1 ? Tone::Warning : Tone::Neutral);
    set("targets", b.target_gap.holdings > 0, pfv_figure(b.target_gap.value, true), covers(b.target_gap.coverage));
    set("sell", !b.slowest.isEmpty(),
        b.slowest_days <= 1 ? tr("1 day") : tr("%1 days").arg(fmt::number(std::ceil(b.slowest_days), 0)), b.slowest,
        b.slowest_days > 5 ? Tone::Warning : Tone::Neutral);
}

void PortfolioFundamentalsView::render_map() {
    QVector<ui::ScatterPoint> points;
    int companies = 0;
    for (const portfolio::OwnedHolding& h : std::as_const(book_.holdings)) {
        companies += h.kind == portfolio::OwnedHolding::Kind::Company ? 1 : 0;
        if (!std::isfinite(h.sales_growth) || !std::isfinite(h.margin))
            continue;
        const double growth = 100 * h.sales_growth;
        const double margin = 100 * h.margin;
        ui::ScatterPoint p;
        p.id = h.symbol;
        p.label = h.symbol;
        p.x = std::clamp(growth, -kPfvEdge, kPfvEdge);
        p.y = std::clamp(margin, -kPfvEdge, kPfvEdge);
        p.size = 100 * h.weight;
        if (!h.name.isEmpty() && h.name != h.symbol)
            p.details.append({tr("Name"), h.name});
        if (p.x != growth)
            p.details.append({tr("Sales growth exactly"), fmt::pct(growth, 0)});
        if (p.y != margin)
            p.details.append({tr("Net margin exactly"), fmt::pct(margin, 0)});
        if (std::isfinite(h.earnings))
            p.details.append(
                {tr("Price / earnings"), h.earnings > 0 ? fmt::ratio(1 / h.earnings, 1) : tr("at a loss")});
        points.append(p);
    }
    map_->set_points(points);
    map_->set_state(pfv_state(points.isEmpty()),
                    book_.companies > 0 && !waiting()
                        ? tr("Sales growth and margin are not reported for these companies.")
                        : waiting_text());
    const int missing = companies - static_cast<int>(points.size());
    QString badge = tr("%1 companies").arg(points.size());
    if (missing > 0)
        badge += QStringLiteral("  ·  ") + tr("not reported: %1").arg(missing);
    map_header_->set_badge(points.isEmpty() ? QString() : badge);
}

void PortfolioFundamentalsView::render_buys() {
    QVector<ui::RangeRow> rows;
    double lo = 0;
    double hi = 0;
    const auto add = [&](const QString& name, const portfolio::BookFigure& f) {
        if (f.holdings == 0)
            return;
        const double v = 100 * f.value;
        ui::RangeRow r;
        r.label = name;
        r.box_low = std::min(0.0, v);
        r.box_high = std::max(0.0, v);
        r.value_text = fmt::number(v, 1);
        r.note = pfv_pct(f.coverage);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        rows.append(r);
    };
    add(tr("Sales"), book_.sales);
    add(tr("Book value"), book_.book);
    add(tr("Earnings"), book_.earnings);
    add(tr("Next year's earnings"), book_.next_earnings);
    add(tr("Dividends"), book_.dividends);
    const double pad = std::max(1e-6, 0.04 * (hi - lo));
    buys_->set_axis_range(lo < 0 ? lo - pad : 0, hi + pad);
    buys_->set_rows(rows);
    buys_->set_state(pfv_state(rows.isEmpty()), waiting_text());
}

void PortfolioFundamentalsView::render_earners() {
    const QVector<portfolio::EarningsPart> parts = portfolio::earnings_parts(book_);
    QVector<ui::RangeRow> rows;
    double lo = 0;
    double hi = 0;
    const auto add = [&](const portfolio::EarningsPart& p) {
        const double share = 100 * p.share;
        const double money = 100 * p.weight;
        ui::RangeRow r;
        r.label = p.symbol;
        r.box_low = std::min(0.0, share);
        r.box_high = std::max(0.0, share);
        r.current = money;
        r.value_text = fmt::pct(share, 0, false);
        r.note = fmt::pct(money, 0, false);
        lo = std::min(lo, share);
        hi = std::max({hi, share, money});
        rows.append(r);
    };
    // The largest earners, and the largest loss when it would fall off the list.
    const int n = static_cast<int>(parts.size());
    const bool loss = n > kPfvRows && parts.last().share < 0;
    for (int i = 0; i < std::min(n, loss ? kPfvRows - 1 : kPfvRows); ++i)
        add(parts.at(i));
    if (loss)
        add(parts.last());
    const double pad = std::max(1e-6, 0.04 * (hi - lo));
    earners_->set_axis_range(lo < 0 ? lo - pad : 0, hi + pad);
    earners_->set_rows(rows);
    earners_->set_state(pfv_state(rows.isEmpty()),
                        book_.earnings.holdings > 0
                            ? tr("Together the holdings earn nothing: the losses are larger than the profits.")
                            : waiting_text());
    earners_header_->set_badge(n > kPfvRows ? tr("%1 of %2").arg(rows.size()).arg(n) : QString());
}

void PortfolioFundamentalsView::render_spread() {
    QVector<ui::RangeRow> rows;
    const auto add = [&rows](const QString& name, const portfolio::MoneySpread& s,
                             const ui::RangeRows::Formatter& text) {
        if (s.holdings < 3) // one or two holdings are not a spread
            return;
        ui::RangeRow r;
        r.label = name;
        r.low = s.low;
        r.high = s.high;
        r.box_low = s.q1;
        r.box_high = s.q3;
        r.current = s.median;
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = text(s.median);
        r.note = pfv_pct(s.coverage);
        r.format = text;
        rows.append(r);
    };
    const auto plain = [](double v) { return pfv_pct(v, 1); };
    const auto with_sign = [](double v) { return pfv_pct(v, 0, true); };
    add(tr("Earnings yield"), book_.earnings_spread, plain);
    add(tr("Net margin"), book_.margin_spread, plain);
    add(tr("Sales growth"), book_.sales_growth, with_sign);
    add(tr("Earnings growth"), book_.earnings_growth, with_sign);
    add(tr("Debt / equity"), book_.debt, [](double v) { return fmt::ratio(v, 1); });
    add(tr("To the target"), book_.target_spread, with_sign);
    spread_->set_rows(rows);
    spread_->set_state(pfv_state(rows.isEmpty()), waiting() || book_.holdings.isEmpty()
                                                      ? waiting_text()
                                                      : tr("Needs three companies that report."));
}

// ── Words ────────────────────────────────────────────────────────────────────

QString PortfolioFundamentalsView::sentence(const portfolio::FundamentalFact& f, QString* basis) const {
    using Kind = portfolio::FundamentalFact::Kind;
    const auto one = [](double v) { return fmt::number(v, 1); };
    switch (f.kind) {
        case Kind::Price:
            *basis = tr("100 invested earn %1. Losses counted; covers %2 of the money.").arg(one(f.b), pfv_pct(f.c));
            return tr("The book costs %1 times what it earns in a year.").arg(one(f.a));
        case Kind::TogetherLose:
            *basis = tr("100 invested lose %1 a year. Covers %2 of the money.").arg(one(f.b), pfv_pct(f.c));
            return tr("Together the holdings lose more than they earn.");
        case Kind::NextYear:
            *basis = tr("Covers %1 of the money. Estimates tend to start too high.").arg(pfv_pct(f.c));
            if (f.a > 1)
                return tr("Analysts expect earnings to rise to %1 times today's.").arg(one(1 + f.a));
            return f.a >= 0 ? tr("Analysts expect earnings to grow %1 in the next year.").arg(pfv_pct(f.a))
                            : tr("Analysts expect earnings to fall %1 in the next year.").arg(pfv_pct(-f.a));
        case Kind::LossMakers:
            *basis = f.n > 3 ? tr("The largest: %1.").arg(f.name) : f.name;
            return tr("Holdings that lose money: %1, with %2 of the book.").arg(f.n).arg(pfv_pct(f.a));
        case Kind::FewEarners:
            *basis = tr("Together %1 of the earnings with %2 of the money.").arg(pfv_pct(f.b), pfv_pct(f.a));
            return tr("Half of the earnings come from few holdings: %1.").arg(f.name);
        case Kind::SalesGrow:
            *basis = tr("Latest quarter against a year ago. Sales shrink for %1 of it.").arg(pfv_pct(f.b));
            return tr("Half of the money is in companies that grow %1 or more.").arg(pfv_pct(f.a, f.a < 1 ? 1 : 0));
        case Kind::SalesShrink:
            *basis = tr("Latest quarter against a year ago. The middle of the money: %1.").arg(pfv_pct(f.a, 1, true));
            return tr("Sales shrink for %1 of the money.").arg(pfv_pct(f.b));
        case Kind::Indebted:
            *basis = f.name;
            return tr("More than twice their equity in debt: %1 of the money.").arg(pfv_pct(f.a));
        case Kind::Payout:
            *basis = tr("Dividends against the earnings of the last twelve months.");
            return tr("The companies pay out more than they earn: %1 of it.").arg(pfv_pct(f.a));
        case Kind::Targets:
            *basis = tr("Covers %1 of the money. Targets look a year ahead and run high.").arg(pfv_pct(f.c));
            return f.a >= 0 ? tr("At the analysts' targets the book would be worth %1 more.").arg(pfv_pct(f.a))
                            : tr("At the analysts' targets the book would be worth %1 less.").arg(pfv_pct(-f.a));
        case Kind::SlowToSell:
            *basis = tr("At a fifth of its usual volume. %1 of the money is out in a day.").arg(pfv_pct(f.b));
            return tr("Selling %1 takes about %2 days.").arg(f.name, fmt::number(std::ceil(f.a), 0));
        case Kind::QuickToSell:
            *basis = tr("At a fifth of the usual volume of each.");
            return tr("Every holding can be sold within a day.");
        case Kind::LittleKnown:
            *basis = f.b > 0 ? tr("%1 of it funds without a P/E; the rest coins, or not reported.").arg(pfv_pct(f.b))
                             : tr("Coins, or companies that report no earnings figure.");
            return tr("No earnings figure for %1 of the book.").arg(pfv_pct(f.a));
    }
    return {};
}

void PortfolioFundamentalsView::render_readings() {
    using Kind = portfolio::FundamentalFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<portfolio::FundamentalFact> facts =
        info_.isEmpty() ? QVector<portfolio::FundamentalFact>() : portfolio::fundamental_facts(book_);
    for (const portfolio::FundamentalFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::TogetherLose:
            case Kind::LossMakers:
            case Kind::SalesShrink:
            case Kind::Indebted:
            case Kind::Payout:
            case Kind::SlowToSell:
            case Kind::LittleKnown:
                i.tone = Tone::Caution;
                break;
            case Kind::NextYear:
            case Kind::Targets:
                i.tone = f.a >= 0 ? Tone::Up : Tone::Down;
                break;
            default:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(
        waiting() ? tr("The figures of the companies are on their way. They come with the positions table.")
                  : waiting_text());
}

// ── Frame ────────────────────────────────────────────────────────────────────

void PortfolioFundamentalsView::arrange() {
    const bool wide = width() >= ui::metrics::width(kPfvWide);
    const auto direction = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
    top_->setDirection(direction);
    bottom_->setDirection(direction);
    body_->setMinimumHeight(ui::metrics::height(wide ? 600 : 1280));
}

void PortfolioFundamentalsView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    arrange();
}

void PortfolioFundamentalsView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void PortfolioFundamentalsView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("price", tr("PRICE / EARNINGS"),
         tr("What the book costs for each unit its holdings earned in the last twelve months. Losses count against the "
            "profits of the others; funds count where a P/E is reported for them."));
    tile("next", tr("NEXT YEAR'S P/E"), tr("The same on analysts' estimates of the next year's earnings."));
    tile("margin", tr("NET MARGIN"), tr("What is left of the companies' sales as profit, all of them taken together."));
    tile("growth", tr("SALES GROWTH"),
         tr("Half of the money is in companies that grow faster than this: latest quarter against a year ago."));
    tile("debt", tr("DEBT / EQUITY"),
         tr("Half of the money is in companies that owe more than this for each unit of equity."));
    tile("dividends", tr("DIVIDENDS"),
         tr("Dividends a year for the money invested, and the share of the earnings they take."));
    tile("targets", tr("TO THE TARGETS"),
         tr("What the holdings would gain if the mean target of the analysts were met for every one of them."));
    tile("sell", tr("SLOWEST TO SELL"),
         tr("Days it takes to sell the slowest holding at a fifth of its usual volume, so that the price is not "
            "pushed."));

    map_header_->set_title(tr("Growth against profit"));
    readings_header_->set_title(tr("What stands out"));
    buys_header_->set_title(tr("What 100 invested buys"));
    earners_header_->set_title(tr("Who earns the money"));
    spread_header_->set_title(tr("How the money is spread"));
    map_->setAccessibleName(tr("Sales growth and net margin of each company"));
    readings_->setAccessibleName(tr("What stands out"));
    buys_->setAccessibleName(tr("Sales, earnings, dividends and book value for 100 invested"));
    earners_->setAccessibleName(tr("Share of the earnings beside the share of the money, by holding"));
    spread_->setAccessibleName(tr("Spread of the money over yield, margin, growth, debt and targets"));
    map_->set_axis_titles(tr("Sales growth, a year"), tr("Net margin"));
    map_->set_quadrants(tr("Shrinking, profitable"), tr("Growing, profitable"), tr("Shrinking, at a loss"),
                        tr("Growing, at a loss"));
    map_->set_size_info(tr("Share of the book"), [](double v) { return fmt::pct(v, 1, false); });
    buys_->set_headings(tr("Per 100 invested"), {}, tr("Amount"), tr("Covers"));
    buys_->set_value_name(tr("Amount"));
    earners_->set_headings(tr("Holding"), tr("Earnings, dot: money"), tr("Earnings"), tr("Money"));
    earners_->set_value_name(tr("Share of the earnings"));
    spread_->set_headings(tr("Holding by holding"), tr("Middle half, four fifths"), tr("Median"), tr("Covers"));
    spread_->set_range_names(tr("Four fifths of the money"), tr("Middle half"));
    spread_->set_value_name(tr("Median"));
    render();
}

} // namespace fincept::screens

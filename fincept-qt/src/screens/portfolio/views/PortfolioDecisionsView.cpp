// src/screens/portfolio/views/PortfolioDecisionsView.cpp
#include "screens/portfolio/views/PortfolioDecisionsView.h"

#include "services/analytics/RateRange.h"
#include "services/analytics/SeriesStats.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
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
#include <QResizeEvent>
#include <QScrollArea>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

constexpr int kPdvWide = 1180;                         // from here on four cards stand side by side
constexpr int kPdvRows = 8;                            // rows a card can hold
constexpr int kPdvMinPattern = 5;                      // sales before their middle divides the picture
constexpr double kPdvForever = 50;                     // years nobody waits for
constexpr qint64 kPdvMonthSpan = qint64{365} * 86'400; // axis_label_daily() names months over a span like this

QString pdv_sheet() {
    return QStringLiteral("#pdvRoot{background:%1;}#pdvCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#pdvPage,QScrollArea#pdvScroll{background:transparent;border:none;}"
                          "QWidget#pdvBody,QWidget#pdvScrollBody{background:transparent;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

QString pdv_pct(double fraction, int decimals = 0) {
    return fmt::fraction_pct(fraction, decimals, false);
}

QString pdv_day(const QDate& d) {
    return fmt::calendar_date(d);
}

double pdv_ms(const QDate& d) {
    return static_cast<double>(QDateTime(d, QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch());
}

/// Whole units from 100 up, abbreviated from a million up: a tile and a sentence need no cents.
QString pdv_money(double v, const QString& ccy, bool with_sign = false) {
    const double size = std::abs(v);
    const auto scheme = size >= 1e6 ? fmt::Compact::FromSettings : fmt::Compact::None;
    const int decimals = size >= 1e6 || size < 100 ? -1 : 0;
    return with_sign ? fmt::signed_money(v, ccy, scheme, decimals) : fmt::money(v, ccy, scheme, decimals);
}

/// A chance in a column: never "0%" or "100%", which would say impossible or certain.
QString pdv_chance(double p) {
    return p < 0.005   ? QStringLiteral("< ") + pdv_pct(0.01)
           : p > 0.995 ? QStringLiteral("> ") + pdv_pct(0.99)
                       : pdv_pct(p);
}

/// A chance in words: "about 1 time in 20", "about 4 times in 10".
QString pdv_odds(double p) {
    if (p < 0.001)
        return PortfolioDecisionsView::tr("less than 1 time in %1").arg(fmt::number(1000, 0));
    if (p >= 0.15)
        return PortfolioDecisionsView::tr("about %1 times in 10").arg(std::lround(10 * p));
    const double one_in = 1 / p;
    const double step = one_in < 20 ? 1 : one_in < 100 ? 5 : 50;
    return PortfolioDecisionsView::tr("about 1 time in %1").arg(fmt::number(step * std::round(one_in / step), 0));
}

} // namespace

PortfolioDecisionsView::PortfolioDecisionsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pdvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(pdv_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    tiles_ = new ui::KpiStrip(this);
    tiles_->set_spacing(4);
    tiles_->set_min_tile_width(ui::metrics::width(150));
    for (const char* key : {"against", "sharpe", "skill", "winners", "held", "deepest", "below", "risk"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    // The cards keep a readable height; a page too small for them scrolls.
    page_ = new QScrollArea(this);
    page_->setObjectName(QStringLiteral("pdvPage"));
    page_->setWidgetResizable(true);
    page_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body_ = new QWidget;
    body_->setObjectName(QStringLiteral("pdvBody"));
    page_->setWidget(body_);
    root->addWidget(page_, 1);
    auto* column = new QVBoxLayout(body_);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);

    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(body_);
        frame->setObjectName(QStringLiteral("pdvCard"));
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
    top_->addWidget(card(&mirror_header_, &inner), 5);
    mirror_ = new ui::TimeSeriesChart(body_);
    mirror_->set_utc(true); // calendar days, not instants
    mirror_->set_show_mode_buttons(false);
    mirror_->set_export_name(QStringLiteral("portfolio_against_benchmark"));
    mirror_->set_time_formatter([](double x) { return fmt::bar_date(static_cast<qint64>(x / 1000)); });
    gap_pane_ = mirror_->add_pane(0.45);
    const auto axis = [this](double v) { return fmt::axis_money(v, currency_); };
    mirror_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, axis);
    mirror_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, axis, gap_pane_);
    inner->addWidget(mirror_, 1);

    words_ = new QBoxLayout(QBoxLayout::TopToBottom);
    words_->setSpacing(4);
    top_->addLayout(words_, 3);
    words_->addWidget(card(&readings_header_, &inner), 1);
    auto* scroll = new QScrollArea(body_);
    scroll->setObjectName(QStringLiteral("pdvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* lines = new QWidget;
    lines->setObjectName(QStringLiteral("pdvScrollBody"));
    auto* ll = new QVBoxLayout(lines);
    ll->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(lines);
    readings_->set_max_items(9);
    ll->addWidget(readings_);
    ll->addStretch(1);
    scroll->setWidget(lines);
    inner->addWidget(scroll, 1);
    words_->addWidget(card(&skill_header_, &inner), 0);
    skill_ = new ui::RangeRows(body_);
    skill_->set_scale(ui::RangeRows::Scale::Shared);
    skill_->set_reference(0);
    skill_->set_value_formatter([](double v) { return fmt::number(v, 1); });
    inner->addWidget(skill_, 1);

    bottom_ = new QBoxLayout(QBoxLayout::LeftToRight);
    bottom_->setSpacing(4);
    column->addLayout(bottom_, 4);
    auto* risk_row = new QHBoxLayout;
    risk_row->setSpacing(4);
    bottom_->addLayout(risk_row, 1);
    risk_row->addWidget(card(&risk_header_, &inner), 1);
    risk_ = new ui::ScatterChart(body_);
    risk_->set_max_labels(16);
    const auto share = [](double v) { return fmt::pct(v, 0, false); };
    risk_->set_axis_formatters(share, share);
    inner->addWidget(risk_, 1);
    risk_row->addWidget(card(&trim_header_, &inner), 1);
    trim_ = new ui::RangeRows(body_);
    trim_->set_scale(ui::RangeRows::Scale::Shared);
    trim_->set_reference(0);
    trim_->set_value_formatter([](double v) { return fmt::pp(v, 2); });
    inner->addWidget(trim_, 1);

    auto* past_row = new QHBoxLayout;
    past_row->setSpacing(4);
    bottom_->addLayout(past_row, 1);
    past_row->addWidget(card(&sales_header_, &inner), 1);
    sales_ = new ui::ScatterChart(body_);
    sales_->set_color_clamp(10);
    sales_->set_max_labels(8);
    sales_->set_axis_formatters([](double v) { return fmt::number(v, 0); }, [](double v) { return fmt::pct(v, 0); });
    inner->addWidget(sales_, 1);
    past_row->addWidget(card(&falls_header_, &inner), 1);
    falls_ = new ui::RangeRows(body_);
    falls_->set_scale(ui::RangeRows::Scale::Shared);
    falls_->set_value_formatter([](double v) { return fmt::number(v, 0); });
    inner->addWidget(falls_, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
    arrange();
}

// ── Data ─────────────────────────────────────────────────────────────────────

void PortfolioDecisionsView::set_data(const portfolio::PortfolioSummary& summary, const QString& currency,
                                      const portfolio::ComputedMetrics& metrics,
                                      const portfolio::MarketAnalytics& analytics,
                                      const QVector<portfolio::RealizedLot>& realized) {
    summary_ = summary;
    currency_ = summary.base_currency.isEmpty() ? currency : summary.base_currency;
    const QString id = summary.portfolio.id;
    metrics_ = metrics.portfolio_id == id ? metrics : portfolio::ComputedMetrics();
    analytics_ = analytics.portfolio_id == id ? analytics : portfolio::MarketAnalytics();
    realized_ = realized;
    recompute();
}

void PortfolioDecisionsView::set_metrics(const portfolio::ComputedMetrics& metrics) {
    if (metrics.portfolio_id != summary_.portfolio.id)
        return; // the figures of the portfolio the user has left
    metrics_ = metrics;
    recompute();
}

void PortfolioDecisionsView::set_analytics(const portfolio::MarketAnalytics& analytics) {
    if (analytics.portfolio_id != summary_.portfolio.id)
        return;
    analytics_ = analytics;
    recompute();
}

void PortfolioDecisionsView::recompute() {
    const QVector<portfolio::PerfObservation>& obs = metrics_.observations;
    const QStringList& dates = analytics_.benchmark_dates;
    const QVector<double>& levels = analytics_.benchmark_closes;
    in_ = {};
    in_.benchmark = analytics_.benchmark.isEmpty() ? metrics_.benchmark_symbol : analytics_.benchmark;
    in_.observations = static_cast<int>(obs.size());
    in_.mirror = portfolio::benchmark_mirror(metrics_.twr_series, dates, levels);
    in_.over_cash = portfolio::evidence_over_cash(obs, metrics_.risk_free_rate, metrics_.periods_per_year);
    in_.over_benchmark = portfolio::evidence_over_benchmark(obs, portfolio::benchmark_returns(obs, dates, levels),
                                                            metrics_.periods_per_year);
    in_.falls = portfolio::fall_record(obs, dates, levels);
    in_.sales = portfolio::sale_record(realized_);
    in_.trims = portfolio::trim_effects(summary_.holdings, analytics_);
    in_.coverage = analytics_.coverage;
    for (const portfolio::TwrPoint& p : std::as_const(metrics_.twr_series)) {
        if (!p.suspect)
            continue;
        if (in_.suspect++ == 0)
            in_.suspect_on = QDate::fromString(p.date, Qt::ISODate);
    }
    render();
}

// ── Pictures ─────────────────────────────────────────────────────────────────

void PortfolioDecisionsView::render() {
    render_tiles();
    render_mirror();
    render_readings();
    render_skill();
    render_risk();
    render_sales();
    render_falls();
}

QString PortfolioDecisionsView::benchmark_text() const {
    const QVector<portfolio::BenchmarkLeg> legs = portfolio::benchmark_legs(in_.benchmark);
    if (legs.isEmpty())
        return tr("the benchmark");
    if (legs.size() == 1)
        return legs.first().symbol;
    QStringList parts;
    for (const portfolio::BenchmarkLeg& leg : legs)
        parts.append(pdv_pct(leg.share) + QLatin1Char(' ') + leg.symbol);
    return parts.join(QStringLiteral(" + "));
}

QString PortfolioDecisionsView::no_mirror_reason() const {
    using Stop = portfolio::BenchmarkMirror::Stop;
    if (metrics_.twr_series.size() < 2)
        return tr("Needs the value of the book on two days. One is stored every day.");
    if (analytics_.benchmark_dates.isEmpty())
        return tr("The benchmark's prices have not arrived. They come with the risk figures of the book.");
    if (in_.mirror.stop == Stop::UnknownFlow)
        return tr("Money moved at the start in a currency whose rate that day is not known.");
    return tr("There is no price of the benchmark for the days of this record.");
}

void PortfolioDecisionsView::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto set = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value.isEmpty() ? fmt::placeholder() : value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const portfolio::BenchmarkMirror& mirror = in_.mirror;
    const bool early = in_.observations < portfolio::kEarlyRecord;
    if (mirror.valid()) {
        const portfolio::MirrorPoint& end = mirror.points.last();
        const double gap = mirror.value_added();
        set("against", pdv_money(gap, currency_, true), tr("benchmark %1").arg(pdv_money(end.mirror, currency_)),
            gap > 0   ? Tone::Positive
            : gap < 0 ? Tone::Negative
                      : Tone::Neutral);
    } else {
        set("against", {}, metrics_.twr_series.size() < 2 ? tr("needs %1 days").arg(2) : tr("no comparison"));
    }
    if (in_.over_cash.n > 0)
        set("sharpe", fmt::number(in_.over_cash.sharpe, 2),
            tr("give or take %1").arg(fmt::number(2 * in_.over_cash.error, 1)));
    else
        set("sharpe", {}, tr("needs %1 days").arg(20));
    const an::SharpeEvidence& edge = in_.over_benchmark.n > 0 ? in_.over_benchmark : in_.over_cash;
    const double by_luck = 1 - edge.above_zero;
    if (edge.n > 0 && !early && by_luck < 0.005)
        set("skill", pdv_chance(by_luck), tr("of cases"), Tone::Success);
    else if (edge.n > 0 && !early)
        set("skill", tr("%1 of cases").arg(pdv_chance(by_luck)), tr("convincing below %1").arg(pdv_pct(0.05)),
            by_luck <= 0.05 ? Tone::Success : Tone::Neutral);
    else
        set("skill", {}, tr("needs %1 days").arg(portfolio::kEarlyRecord));

    const portfolio::SaleRecord& s = in_.sales;
    const int decided = s.wins + s.losses;
    if (decided > 0) {
        const double rate = double(s.wins) / decided;
        const bool judged = s.wins > 0 && s.losses > 0;
        if (decided < portfolio::kHabitSales) // a percentage of a handful pretends to know something
            set("winners", tr("%1 of %2").arg(s.wins).arg(decided), tr("too few to judge"));
        else
            set("winners", pdv_pct(rate),
                judged ? tr("needed: %1").arg(pdv_pct(s.break_even_rate())) : tr("%1 sales").arg(decided),
                judged && rate < s.break_even_rate() ? Tone::Warning : Tone::Neutral);
        const auto days = [](double v) { return std::isfinite(v) ? fmt::number(v, 0) : fmt::placeholder(); };
        set("held", days(s.median_days_won) + QStringLiteral(" / ") + days(s.median_days_lost), tr("winners / losers"),
            s.holds_losers_longer() ? Tone::Warning : Tone::Neutral);
    } else {
        set("winners", {}, tr("no closed position"));
        set("held", {}, tr("no closed position"));
    }

    const portfolio::FallRecord& falls = in_.falls;
    if (falls.valid()) {
        if (falls.falls.isEmpty()) {
            set("deepest", {}, tr("none above %1").arg(pdv_pct(0.01)));
        } else {
            const portfolio::BookFall& worst = falls.falls.first();
            set("deepest", fmt::fraction_pct(worst.depth, 1),
                worst.open() ? tr("not back yet") : tr("back after %1 days").arg(worst.days_total));
        }
        const bool at_high = falls.below_high > -0.0005;
        set("below", at_high ? tr("At it") : fmt::fraction_pct(falls.below_high, 1),
            at_high ? pdv_day(falls.high_on) : tr("since %1").arg(pdv_day(falls.high_on)));
    } else {
        set("deepest", {}, tr("needs %1 days").arg(5));
        set("below", {}, tr("needs %1 days").arg(5));
    }

    if (in_.trims.isEmpty()) {
        set("risk", {}, tr("no risk figures"));
    } else {
        const portfolio::TrimEffect& first = in_.trims.first();
        set("risk", first.symbol, tr("%1 money, %2 risk").arg(pdv_pct(first.weight), pdv_pct(first.risk_share)));
    }
}

void PortfolioDecisionsView::render_mirror() {
    using Chart = ui::TimeSeriesChart;
    mirror_->clear();
    const portfolio::BenchmarkMirror& m = in_.mirror;
    if (!m.valid()) {
        mirror_->set_state(ui::ChartState::Empty, no_mirror_reason());
        mirror_header_->set_badge(QString());
        return;
    }
    QVector<QPointF> book;
    QVector<QPointF> other;
    QVector<QPointF> gap;
    book.reserve(m.points.size());
    other.reserve(m.points.size());
    gap.reserve(m.points.size());
    for (const portfolio::MirrorPoint& p : m.points) {
        const double x = pdv_ms(p.date);
        book.append({x, p.book});
        other.append({x, p.mirror});
        gap.append({x, p.book - p.mirror});
    }
    const auto exact = [this](double v) { return pdv_money(v, currency_); };
    Chart::SeriesSpec spec;
    spec.name = tr("Same money in %1").arg(benchmark_text());
    spec.points = other;
    spec.color = Chart::ColorRole::Muted;
    spec.formatter = exact;
    mirror_->add_series(spec);
    spec.name = tr("Your book");
    spec.points = book;
    spec.color = Chart::ColorRole::Accent;
    spec.line_width = 2;
    mirror_->add_series(spec);
    Chart::SeriesSpec difference;
    difference.name = tr("Difference");
    difference.points = gap;
    difference.pane = gap_pane_;
    difference.style = Chart::Style::Baseline;
    difference.baseline = 0;
    difference.formatter = [this](double v) { return pdv_money(v, currency_, true); };
    mirror_->add_series(difference);
    mirror_->set_state(ui::ChartState::Ready);
    mirror_header_->set_badge(tr("%1 to %2").arg(pdv_day(m.points.first().date), pdv_day(m.points.last().date)));
}

void PortfolioDecisionsView::render_skill() {
    const auto row = [](const QString& name, const an::SharpeEvidence& e) {
        ui::RangeRow r;
        r.label = name;
        r.low = e.sharpe - 2 * e.error;
        r.high = e.sharpe + 2 * e.error;
        r.box_low = e.sharpe - e.error;
        r.box_high = e.sharpe + e.error;
        r.current = e.sharpe;
        r.tone = ui::RangeRow::Tone::Accent;
        r.value_text = fmt::number(e.sharpe, 2);
        r.note = pdv_chance(1 - e.above_zero);
        r.format = [](double v) { return fmt::number(v, 2); };
        return r;
    };
    QVector<ui::RangeRow> rows;
    if (in_.over_benchmark.n > 0)
        rows.append(row(benchmark_text(), in_.over_benchmark));
    if (in_.over_cash.n > 0)
        rows.append(row(metrics_.risk_free_known ? tr("Cash") : tr("Zero"), in_.over_cash));
    skill_->set_rows(rows);
    skill_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      tr("Needs 20 daily returns, the book has %1.").arg(in_.observations));
    skill_header_->set_badge(rows.isEmpty() ? QString() : tr("%1 returns").arg(in_.over_cash.n));
}

void PortfolioDecisionsView::render_risk() {
    QVector<ui::ScatterPoint> points;
    QVector<ui::RangeRow> rows;
    double lo = 0;
    double hi = 0;
    for (const portfolio::TrimEffect& t : std::as_const(in_.trims)) {
        ui::ScatterPoint p;
        p.id = t.symbol;
        p.label = t.symbol;
        p.x = 100 * t.weight;
        p.y = 100 * t.risk_share;
        p.emphasis = points.isEmpty() && t.intensity() >= 1.25;
        p.details.append({tr("Risk per unit of money"), fmt::ratio(t.intensity())});
        points.append(p);
        if (rows.size() < kPdvRows) {
            const double effect = 100 * t.into_others;
            ui::RangeRow r;
            r.label = t.symbol;
            r.box_low = std::min(0.0, effect);
            r.box_high = std::max(0.0, effect);
            r.value_text = fmt::pp(effect, 2);
            r.details.append({tr("When it moves into cash"), fmt::pp(100 * t.into_cash, 2)});
            lo = std::min(lo, effect);
            hi = std::max(hi, effect);
            rows.append(r);
        }
    }
    const QString reason = summary_.holdings.size() < 2
                               ? tr("Needs two holdings.")
                               : tr("The risk of each holding has not arrived. It needs their price history.");
    const auto state = points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready;
    risk_->set_points(points);
    risk_->set_state(state, reason);
    const double pad = std::max(1e-6, 0.04 * (hi - lo));
    trim_->set_axis_range(lo - pad, hi + pad);
    trim_->set_rows(rows);
    trim_->set_state(state, reason);
    risk_header_->set_badge(points.isEmpty() ? QString() : tr("%1 holdings").arg(points.size()));
    trim_header_->set_badge(points.isEmpty() ? QString() : tr("1% of the book moved"));
}

void PortfolioDecisionsView::render_sales() {
    const portfolio::SaleRecord& s = in_.sales;
    QVector<ui::ScatterPoint> points;
    QVector<double> days;
    for (const portfolio::ClosedSale& sale : s.sales) {
        if (!std::isfinite(sale.return_share()))
            continue;
        ui::ScatterPoint p;
        p.id = sale.sell_id;
        p.label = sale.symbol;
        p.x = sale.held_days;
        p.y = 100 * sale.return_share();
        p.value = p.y;
        p.details.append({tr("Sold"), pdv_day(sale.closed)});
        p.details.append({sale.gain < 0 ? tr("Loss") : tr("Gain"), pdv_money(sale.gain, currency_, true)});
        points.append(p);
        days.append(p.x);
    }
    const bool divided = points.size() >= kPdvMinPattern;
    sales_->set_center(divided ? an::median(days) : portfolio::kNoAnswer, 0);
    if (divided)
        sales_->set_quadrants(tr("Gains taken early"), tr("Gains left to run"), tr("Losses cut early"),
                              tr("Losses left to run"));
    else
        sales_->set_quadrants({}, {}, {}, {});
    sales_->set_points(points);
    sales_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      s.unknown > 0 ? tr("The cost or a rate of exchange is not known for the closed sales.")
                                    : tr("No position has been closed yet."));
    sales_header_->set_badge(points.isEmpty() ? QString() : tr("%1 sales").arg(points.size()));
}

void PortfolioDecisionsView::render_falls() {
    QVector<ui::RangeRow> rows;
    int longest = 0;
    for (const portfolio::BookFall& f : std::as_const(in_.falls.falls)) {
        if (rows.size() >= kPdvRows)
            break;
        ui::RangeRow r;
        r.label = fmt::fraction_pct(f.depth, 1);
        r.sublabel = fmt::axis_label_daily(static_cast<qint64>(pdv_ms(f.high) / 1000), kPdvMonthSpan);
        r.low = 0;
        r.high = f.days_total;
        r.box_low = 0;
        r.box_high = f.days_down;
        r.current = f.days_down;
        r.tone = f.open() ? ui::RangeRow::Tone::Caution : ui::RangeRow::Tone::Neutral;
        r.note = f.open() ? tr("%1 so far").arg(f.days_total) : QString::number(f.days_total);
        r.details.append({tr("High"), pdv_day(f.high)});
        r.details.append({tr("Lowest day"), pdv_day(f.low)});
        r.details.append({tr("Back at the high"), f.open() ? tr("not yet") : pdv_day(f.back)});
        if (std::isfinite(f.benchmark))
            r.details.append({tr("%1 meanwhile").arg(benchmark_text()), fmt::fraction_pct(f.benchmark, 1)});
        longest = std::max(longest, f.days_total);
        rows.append(r);
    }
    falls_->set_axis_range(0, 1.04 * std::max(1, longest));
    falls_->set_rows(rows);
    falls_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                      in_.falls.valid() ? tr("The book has not fallen by more than %1 from a high.").arg(pdv_pct(0.01))
                                        : tr("Needs %1 daily returns, the book has %2.").arg(5).arg(in_.observations));
    falls_header_->set_badge(rows.size() < in_.falls.falls.size()
                                 ? tr("the deepest %1 of %2").arg(rows.size()).arg(in_.falls.falls.size())
                                 : QString());
}

// ── Words ────────────────────────────────────────────────────────────────────

QString PortfolioDecisionsView::sentence(const portfolio::DecisionFact& f, QString* basis) const {
    using Kind = portfolio::DecisionFact::Kind;
    using Stop = portfolio::BenchmarkMirror::Stop;
    // A blend is spelled out in the legend of the chart; a sentence stays short.
    const QString bench = portfolio::benchmark_legs(in_.benchmark).size() == 1 ? benchmark_text() : tr("the benchmark");
    const auto money = [this](double v) { return pdv_money(v, currency_); };
    const auto length = [](double years) {
        return years < 1 ? tr("%1 months").arg(fmt::number(12 * years, 0)) : tr("%1 years").arg(fmt::number(years, 1));
    };
    const auto sides = [&]() {
        return f.n > 0 ? tr("%1 against %2, every deposit and withdrawal copied.").arg(money(f.b), money(f.c))
                       : tr("%1 against %2. No money has moved in or out.").arg(money(f.b), money(f.c));
    };
    const auto payoff = [&]() {
        const services::analytics::RateRange range = services::analytics::rate_range(f.n, f.m);
        return tr("Average gain %1, loss %2. The true share may be %3 to %4.")
            .arg(money(in_.sales.average_win()), money(in_.sales.average_loss()), pdv_pct(range.low),
                 pdv_pct(range.high));
    };
    switch (f.kind) {
        case Kind::Ahead:
            *basis = sides();
            return tr("The book is %1 ahead of the same money in %2.").arg(money(f.a), bench);
        case Kind::Behind:
            *basis = sides();
            return tr("The book is %1 behind the same money in %2.").arg(money(-f.a), bench);
        case Kind::Level:
            *basis = sides();
            return tr("The book is level with the same money in %1.").arg(bench);
        case Kind::ComparisonEnds:
            switch (static_cast<Stop>(f.n)) {
                case Stop::UnknownFlow:
                    *basis = tr("Money moved in a currency whose rate that day is not known.");
                    break;
                case Stop::Overdrawn:
                    *basis = tr("More had been taken out by then than the same money there was worth.");
                    break;
                case Stop::NoBenchmark:
                case Stop::None:
                    *basis = tr("The benchmark has no price for the days after it.");
                    break;
            }
            return tr("The comparison with %1 ends on %2.").arg(bench, pdv_day(f.from));
        case Kind::PriceIndex:
            *basis = tr("The book looks better against it by its dividend yield, every year.");
            return tr("%1 is a price index: it leaves dividends out.").arg(bench);
        case Kind::EarlyDays:
            *basis =
                tr("Every figure can still change a lot. Skill is judged from %1 on.").arg(portfolio::kEarlyRecord);
            return tr("Early days: the record has %1 returns so far.").arg(f.n);
        case Kind::Suspect:
            *basis = tr("The first on %1. They count as results until they are recorded.").arg(pdv_day(f.from));
            return tr("Days that look like money nobody recorded: %1.").arg(f.n);
        case Kind::LeadBeyondLuck:
            *basis = tr("%1 of returns. Weaker if this is the best of several books.").arg(length(f.b));
            return f.n > 0 ? tr("Luck alone gives a lead this steady %1.").arg(pdv_odds(f.a))
                           : tr("Luck alone gives a return above cash this steady %1.").arg(pdv_odds(f.a));
        case Kind::LeadMaybeLuck:
            *basis =
                f.c > kPdvForever
                    ? tr("%1 of returns. At this rate it takes over %2 years to get to 1 in 20.")
                          .arg(length(f.b))
                          .arg(kPdvForever, 0, 'f', 0)
                    : tr("%1 of returns. At this rate it takes %2 to get to 1 in 20.").arg(length(f.b), length(f.c));
            return f.n > 0 ? tr("Luck alone gives a lead this steady %1.").arg(pdv_odds(f.a))
                           : tr("Luck alone gives a return above cash this steady %1.").arg(pdv_odds(f.a));
        case Kind::NoLead:
            *basis = tr("%1 of returns; the gap is within what chance explains.").arg(length(f.b));
            return f.n > 0 ? tr("No lead over %1 so far: day by day the book did no better.").arg(bench)
                           : tr("The book has not earned more than cash so far.");
        case Kind::LagBeyondLuck:
            *basis = tr("%1 of returns, their extremes allowed for.").arg(length(f.b));
            return f.n > 0 ? tr("Bad luck alone gives a lag this steady %1.").arg(pdv_odds(f.a))
                           : tr("Bad luck alone gives a loss against cash this steady %1.").arg(pdv_odds(f.a));
        case Kind::AheadByTiming:
            *basis = tr("The better days came when more money was in the book.");
            return tr("Ahead in money, not in return: day by day %1 did better.").arg(bench);
        case Kind::BehindByTiming:
            *basis = tr("The better days came when less money was in the book.");
            return tr("Behind in money, not in return: day by day it beat %1.").arg(bench);
        case Kind::BelowHigh:
            *basis = f.n > 0 ? tr("High on %1. Earlier falls this deep: %2, over after %3 days (median).")
                                   .arg(pdv_day(f.from))
                                   .arg(f.n)
                                   .arg(fmt::number(f.c, 0))
                             : tr("High on %1. No earlier fall this deep is over.").arg(pdv_day(f.from));
            return tr("The book is %1 below its high; %2 brings it back.")
                .arg(pdv_pct(-f.a, 1), fmt::fraction_pct(f.b, 1));
        case Kind::AtHigh:
            *basis = tr("Best day so far: %1.").arg(pdv_day(f.from));
            return tr("The book is within %1 of its high.").arg(pdv_pct(0.01));
        case Kind::DeepestFall:
            *basis = tr("%1 to %2").arg(pdv_day(f.from), pdv_day(f.to));
            *basis += std::isfinite(f.b) ? tr("; %1 moved %2 meanwhile.").arg(bench, fmt::fraction_pct(f.b, 1))
                                         : QStringLiteral(".");
            return f.n < 0 ? tr("The deepest fall, %1, is not recovered yet.").arg(pdv_pct(-f.a, 1))
                           : tr("The deepest fall, %1, took %2 days to recover.").arg(pdv_pct(-f.a, 1)).arg(f.n);
        case Kind::TrimFirst: {
            const double now = analytics_.ann_vol.value_or(portfolio::kNoAnswer);
            *basis =
                tr("Moving 1% of the book out of it: volatility %1 to %2.").arg(pdv_pct(now, 1), pdv_pct(now + f.c, 1));
            return tr("%1 is %2 of the book but %3 of its risk.").arg(f.name, pdv_pct(f.a), pdv_pct(f.b));
        }
        case Kind::EvenRisk:
            *basis = tr("Share of the risk against share of the book, %1 holdings.").arg(f.n);
            return tr("The risk is spread like the money: no holding stands out.");
        case Kind::Hedge:
            *basis = tr("It has tended to move against the rest.");
            return tr("%1 steadies the book: %2 of the money, %3 of the risk.")
                .arg(f.name, pdv_pct(f.a), fmt::fraction_pct(f.b, 1));
        case Kind::WinnersSuffice:
            *basis = payoff();
            return tr("%1 of %2 sales made money, %3 would have been enough.")
                .arg(pdv_pct(f.a), QString::number(f.m), pdv_pct(f.b));
        case Kind::WinnersFallShort:
            *basis = payoff();
            return tr("%1 of %2 sales made money, %3 were needed.")
                .arg(pdv_pct(f.a), QString::number(f.m), pdv_pct(f.b));
        case Kind::AllWon:
            *basis = tr("Losers that are not sold do not show here.");
            return tr("Every closed sale made money, all %1 of them.").arg(f.n);
        case Kind::AllLost:
            *basis = tr("Winners that are not sold do not show here.");
            return tr("None of the %1 closed sales made money.").arg(f.n);
        case Kind::LosersKeptLonger:
            *basis = tr("Medians of %1 and %2 sales. Gains cut short, losses left to run.").arg(f.n).arg(f.m);
            return tr("Losers were kept longer than winners: %1 days against %2.")
                .arg(fmt::number(f.a, 0), fmt::number(f.b, 0));
        case Kind::WinnersKeptLonger:
            *basis = tr("Medians of %1 and %2 sales. Losses cut, gains left to run.").arg(f.m).arg(f.n);
            return tr("Winners were kept longer than losers: %1 days against %2.")
                .arg(fmt::number(f.b, 0), fmt::number(f.a, 0));
        case Kind::OneSale:
            *basis = tr("It made %1, all closed sales together %2.").arg(money(f.a), money(f.b));
            return tr("One sale makes the record: without %1 it is a loss.").arg(f.name);
        case Kind::FewSales:
            *basis = tr("Habits are judged from %1 sales on.").arg(portfolio::kHabitSales);
            return tr("Closed sales so far: %1, too few to speak of habits.").arg(f.n);
        case Kind::SalesLeftOut:
            *basis = tr("The cost or a rate of exchange is not known for them.");
            return tr("Sales left out of the record: %1.").arg(f.n);
        case Kind::RiskCoverage:
            *basis = tr("No price history: %1.").arg(analytics_.missing.mid(0, 4).join(QStringLiteral(", ")));
            return tr("The risk figures cover %1 of the book.").arg(pdv_pct(f.a));
    }
    return {};
}

void PortfolioDecisionsView::render_readings() {
    using Kind = portfolio::DecisionFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<portfolio::DecisionFact> facts = portfolio::decision_facts(in_);
    for (const portfolio::DecisionFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::Ahead:
                i.tone = Tone::Up;
                break;
            case Kind::Behind:
            case Kind::BelowHigh:
                i.tone = Tone::Down;
                break;
            case Kind::LeadBeyondLuck:
                i.tone = Tone::Good;
                break;
            case Kind::LagBeyondLuck:
                i.tone = Tone::Bad;
                break;
            case Kind::ComparisonEnds:
            case Kind::PriceIndex:
            case Kind::EarlyDays:
            case Kind::Suspect:
            case Kind::TrimFirst:
            case Kind::WinnersFallShort:
            case Kind::LosersKeptLonger:
            case Kind::OneSale:
            case Kind::SalesLeftOut:
            case Kind::RiskCoverage:
                i.tone = Tone::Caution;
                break;
            default:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("Nothing to judge yet: the readings need some days of history or a closed position."));
}

// ── Frame ────────────────────────────────────────────────────────────────────

void PortfolioDecisionsView::arrange() {
    const bool wide = width() >= ui::metrics::width(kPdvWide);
    top_->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    words_->setDirection(wide ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    words_->setStretch(1, wide ? 0 : 1);
    top_->setStretch(0, wide ? 5 : 4);
    bottom_->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    const int least = ui::metrics::height(wide ? 640 : 1120);
    body_->setMinimumHeight(least);
    // On a page that scrolls, the wheel belongs to the page and not to the chart under it.
    mirror_->set_zoom_enabled(page_->viewport()->height() >= least);
}

void PortfolioDecisionsView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    arrange();
}

void PortfolioDecisionsView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void PortfolioDecisionsView::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("against", tr("VS BENCHMARK"),
         tr("The book minus the same money in the benchmark: every deposit and withdrawal is copied on its day. Costs "
            "and "
            "taxes are in the book only. Cash the ledger does not track is in neither."));
    tile(
        "sharpe", tr("SHARPE RATIO"),
        tr("Return above the risk-free rate for each unit of volatility, a year. The true ratio lies within the margin "
           "below it with 95% confidence."));
    tile("skill", tr("LUCK DOES THIS IN"),
         tr("How often luck alone gives a lead over the benchmark this steady, in a record this long and this bumpy (a "
            "lead over cash while there is no benchmark). It does not know of other books that were tried and "
            "dropped."));
    tile(
        "winners", tr("WINNING SALES"),
        tr("Share of the closed sales that made money, and the share that breaks even with this average gain and loss. "
           "Dividends are not counted."));
    tile("held", tr("DAYS HELD"), tr("Median days from purchase to sale, winners and losers."));
    tile("deepest", tr("DEEPEST FALL"),
         tr("From a high to the lowest day after it. Deposits and withdrawals do not count."));
    tile("below", tr("BELOW THE HIGH"), tr("The book today against its best day so far."));
    tile("risk", tr("RISK LEVER"),
         tr("The holding whose trimming would calm the book most. The risk comes from the past year's daily returns at "
            "today's weights."));

    mirror_header_->set_title(tr("The same money in the benchmark"));
    readings_header_->set_title(tr("What stands out"));
    skill_header_->set_title(tr("Skill or luck"));
    risk_header_->set_title(tr("Risk against money"));
    trim_header_->set_title(tr("What calms the book"));
    sales_header_->set_title(tr("Closed positions"));
    falls_header_->set_title(tr("The falls"));
    mirror_->setAccessibleName(tr("The book against the same money in the benchmark"));
    mirror_->set_pane_title(gap_pane_, tr("Difference"));
    readings_->setAccessibleName(tr("What stands out"));
    skill_->setAccessibleName(tr("Sharpe ratio with its margin of error"));
    risk_->setAccessibleName(tr("Share of the risk against share of the book"));
    trim_->setAccessibleName(
        tr("Change of the yearly volatility when 1% of the book moves from a holding into the others"));
    sales_->setAccessibleName(tr("Result of each closed sale against the days it was held"));
    falls_->setAccessibleName(tr("The deepest falls of the book"));

    skill_->set_headings(tr("Better than"), tr("Ratio, with its margin of error"), tr("Ratio"), tr("By luck"));
    skill_->set_range_names(tr("95% range"), tr("68% range"));
    skill_->set_value_name(tr("Ratio"));
    risk_->set_axis_titles(tr("Share of the book"), tr("Share of the risk"));
    risk_->set_identity_line(true, tr("risk = money"));
    trim_->set_headings(tr("Moved out of"), tr("Calmer … livelier"), tr("Volatility"), {});
    trim_->set_value_name(tr("Volatility of the book"));
    sales_->set_axis_titles(tr("Days held"), tr("Result"));
    falls_->set_headings(tr("Fall from"), tr("Down, then back up"), {}, tr("Days"));
    falls_->set_range_names(tr("Until back"), tr("Down"));
    render();
}

} // namespace fincept::screens

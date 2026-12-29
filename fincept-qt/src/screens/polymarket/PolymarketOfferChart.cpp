#include "screens/polymarket/PolymarketOfferChart.h"

#include "ui/charts/ChartAxisTicks.h"
#include "ui/charts/ChartKit.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::polymarket {

namespace chart_style = fincept::ui::chart_style;
namespace chartkit = fincept::ui::chartkit;
namespace colors = fincept::ui::colors;
namespace fmt = fincept::ui::formatting;
using services::prediction::OfferStep;

namespace {

QString pmoc_chance(double v, int decimals = 1) {
    return fmt::pct(v * 100, decimals, false);
}

} // namespace

PolymarketOfferChart::PolymarketOfferChart(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PolymarketOfferChart::set_offers(const QVector<OfferStep>& steps, double contracts, double break_even,
                                      double estimate, bool with_fee) {
    steps_ = steps;
    contracts_ = contracts;
    break_even_ = break_even;
    estimate_ = estimate;
    with_fee_ = with_fee;
    hover_ = -1;
    QStringList said;
    if (!steps_.isEmpty())
        said << tr("The cheapest offer breaks even at %1.").arg(pmoc_chance(steps_.first().break_even));
    if (std::isfinite(break_even_))
        said << tr("Your order breaks even at %1. Contracts: %2.")
                    .arg(pmoc_chance(break_even_), fmt::quantity(contracts_));
    if (std::isfinite(estimate_))
        said << tr("Your estimate is %1.").arg(pmoc_chance(estimate_));
    setAccessibleDescription(said.join(QLatin1Char('\n')));
    invalidate();
}

PolymarketOfferChart::Frame PolymarketOfferChart::frame(const QRectF& r) const {
    Frame f;
    // Horizontally: the offers around the order, its break-even and the estimate. Offers far beyond are of no
    // interest for either, and would press the rest together.
    double lo = steps_.first().break_even;
    double hi = lo + 0.02;
    const double reach = std::isfinite(contracts_) ? 2.5 * contracts_ : 0;
    for (const OfferStep& s : steps_) {
        if (s.total - s.size < reach)
            hi = std::max(hi, s.break_even);
    }
    for (const double v : {break_even_, estimate_}) {
        if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    const double span = std::max(hi - lo, 0.04);
    f.x_lo = std::max(0.0, lo - 0.08 * span);
    f.x_hi = std::min(1.02, hi + 0.12 * span);
    double top = std::isfinite(contracts_) ? contracts_ : 0;
    for (const OfferStep& s : steps_) {
        if (s.break_even > f.x_hi)
            break;
        ++f.shown;
        top = std::max(top, s.total);
    }
    f.y_hi = std::max(1.0, top * 1.12);

    const QFontMetricsF fm(chart_style::axis_font());
    const qreal line = fm.height();
    const qreal above = 2 * line + 10; // the axis title, and the names of the two lines
    const qreal below = 2 * line + 10; // ticks and the axis title
    const qreal h = std::max<qreal>(20, r.height() - above - below);
    f.y_ticks = ui::chart_ticks::nice_ticks(0, f.y_hi, std::max(3, static_cast<int>(h / 40))).values;
    const qreal left = chart_style::axis_label_width(f.y_ticks, [](double v) { return fmt::compact(v); }) + 14;
    f.plot = QRectF(r.left() + left, r.top() + above, std::max<qreal>(20, r.width() - left - 14), h);
    // In per cent, so that the steps are round ones.
    const auto x = ui::chart_ticks::nice_ticks(100 * f.x_lo, 100 * std::min(1.0, f.x_hi),
                                               std::max(3, static_cast<int>(f.plot.width() / 80)));
    f.x_decimals = std::min(2, x.decimals);
    for (const double v : x.values)
        f.x_ticks.append(v / 100);
    return f;
}

void PolymarketOfferChart::paint_chart(QPainter& p, const QRectF& r) {
    const Frame f = frame(r);
    chart_style::draw_value_axis(p, f.plot, f.y_ticks, 0, f.y_hi, Qt::Vertical,
                                 [](double v) { return fmt::compact(v); });
    chart_style::draw_value_axis(p, f.plot, f.x_ticks, f.x_lo, f.x_hi, Qt::Horizontal,
                                 [&f](double v) { return pmoc_chance(v, f.x_decimals); });

    const QFont small_font = chart_style::axis_font();
    const QFontMetricsF fm(small_font);
    p.setFont(small_font);
    p.setPen(chart_style::muted_color());
    p.drawText(QRectF(r.left() + 6, r.top() + 2, r.width() - 12, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
               tr("Contracts on offer") + QStringLiteral(" ↑"));
    p.drawText(QRectF(f.plot.left(), f.plot.bottom() + fm.height() + 6, f.plot.width(), fm.height()),
               Qt::AlignRight | Qt::AlignVCenter,
               (with_fee_ ? tr("Break-even, fee included") : tr("Break-even without the fee")) + QStringLiteral(" →"));

    // The staircase, closed to an area.
    QPolygonF stairs;
    double total = 0;
    stairs << QPointF(f.x(steps_.first().break_even), f.y(0));
    for (int i = 0; i < f.shown; ++i) {
        const OfferStep& s = steps_.at(i);
        stairs << QPointF(f.x(s.break_even), f.y(total)) << QPointF(f.x(s.break_even), f.y(s.total));
        total = s.total;
    }
    stairs << QPointF(f.plot.right(), f.y(total));
    QPolygonF area = stairs;
    area << QPointF(f.plot.right(), f.y(0));

    const bool judged = std::isfinite(estimate_);
    const QColor worth(colors::AMBER());
    const QColor plain = judged ? QColor(colors::TEXT_TERTIARY()) : colors::chart_color(1);
    const qreal split = judged ? qBound(f.plot.left(), f.x(estimate_), f.plot.right()) : f.plot.left();
    const auto part = [&](const QRectF& clip, const QColor& c, double alpha) {
        if (clip.width() <= 0)
            return;
        p.save();
        p.setClipRect(clip);
        p.setPen(Qt::NoPen);
        p.setBrush(chartkit::with_alpha(c, alpha));
        p.drawPolygon(area);
        p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPolyline(stairs);
        p.restore();
    };
    part(QRectF(f.plot.left(), f.plot.top(), split - f.plot.left(), f.plot.height() + 1), worth, 0.30);
    part(QRectF(split, f.plot.top(), f.plot.right() - split, f.plot.height() + 1), plain, judged ? 0.14 : 0.26);

    // The names of the lines share one row above the plot; each stands on its outer side.
    const QFont bold = chart_style::font(-4, QFont::Bold);
    const QFontMetricsF bm(bold);
    const qreal row = f.plot.top() - bm.height() - 3;
    const bool has_order = std::isfinite(break_even_);
    const auto name = [&](double at, const QString& text, bool to_left) {
        const qreal w = bm.horizontalAdvance(text) + 2;
        qreal x = to_left ? f.x(at) - w + 1 : f.x(at) - 1;
        x = qBound(r.left() + 4, x, r.right() - w - 4);
        return QRectF(x, row, w, bm.height());
    };
    const bool order_left = !judged || break_even_ <= estimate_;
    const QString order_text = has_order ? tr("Break-even %1").arg(pmoc_chance(break_even_)) : QString();
    const QString own_text = judged ? tr("Your estimate %1").arg(pmoc_chance(estimate_)) : QString();
    QRectF order_at = name(break_even_, order_text, order_left);
    const QRectF own_at = name(estimate_, own_text, !order_left);
    if (has_order && judged && order_at.adjusted(-4, 0, 4, 0).intersects(own_at)) {
        // No room side by side: the order's name keeps clear of the user's.
        order_at.moveLeft(order_left ? own_at.left() - order_at.width() - 8 : own_at.right() + 8);
        if (order_at.left() < r.left() || order_at.right() > r.right())
            order_at = QRectF(); // the tile above shows the figure
    }

    if (judged) {
        const qreal x = std::round(f.x(estimate_)) + 0.5;
        p.setPen(QPen(worth, 1.6));
        p.drawLine(QPointF(x, f.plot.top()), QPointF(x, f.plot.bottom()));
        p.setFont(bold);
        p.drawText(own_at, Qt::AlignCenter, own_text);
    }
    if (has_order) {
        const QColor ink = chart_style::label_color();
        const QPointF at(f.x(break_even_), f.y(std::min(contracts_, f.y_hi)));
        const qreal x = std::round(at.x()) + 0.5;
        p.setPen(QPen(ink, 1.2, Qt::DashLine));
        p.drawLine(QPointF(x, f.plot.top()), QPointF(x, f.plot.bottom()));
        p.setPen(QPen(ink, 1, Qt::DotLine));
        p.drawLine(QPointF(f.plot.left(), at.y()), at);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(colors::BG_SURFACE()));
        p.drawEllipse(at, 6.5, 6.5);
        p.setBrush(ink);
        p.drawEllipse(at, 4.5, 4.5);
        if (!order_at.isEmpty()) {
            p.setFont(bold);
            p.setPen(ink);
            p.drawText(order_at, Qt::AlignCenter, order_text);
        }
    }
}

void PolymarketOfferChart::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_ < 0 || hover_ >= steps_.size())
        return;
    const Frame f = frame(r);
    const OfferStep& s = steps_.at(hover_);
    const QPointF at(f.x(s.break_even), f.y(s.total));
    p.setPen(QPen(chartkit::crosshair(), 1, Qt::DotLine));
    p.drawLine(QPointF(f.plot.left(), at.y()), at);
    p.drawLine(at, QPointF(at.x(), f.plot.bottom()));
    p.setPen(QPen(chart_style::highlight_color(), 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(at, 4, 4);
}

void PolymarketOfferChart::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const Frame f = frame(content_rect());
    const QPointF pos = e->position();
    int hit = -1;
    if (f.plot.contains(pos)) {
        for (int i = 0; i < f.shown && f.x(steps_.at(i).break_even) <= pos.x() + 3; ++i)
            hit = i;
    }
    if (hit != hover_) {
        hover_ = hit;
        update();
    }
    if (hit < 0) {
        hide_tip();
        return;
    }
    const OfferStep& s = steps_.at(hit);
    double cost = 0;
    for (int i = 0; i <= hit; ++i)
        cost += steps_.at(i).size * steps_.at(i).break_even;
    show_tip(pos.toPoint(),
             chart_style::tooltip_html(
                 tr("Breaks even at %1").arg(pmoc_chance(s.break_even)),
                 {{tr("Price"), pmoc_chance(s.price)},
                  {tr("Fee"), with_fee_ ? fmt::pp((s.break_even - s.price) * 100, 1, false) : tr("not known")},
                  {tr("On offer at this price"), fmt::quantity(s.size)},
                  {tr("On offer up to it"), fmt::quantity(s.total)},
                  {tr("All of it breaks even at"), pmoc_chance(cost / s.total)}}));
}

} // namespace fincept::screens::polymarket

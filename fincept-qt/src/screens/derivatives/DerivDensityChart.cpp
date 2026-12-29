#include "screens/derivatives/DerivDensityChart.h"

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

namespace fincept::screens::deriv {

namespace chart_style = fincept::ui::chart_style;
namespace chartkit = fincept::ui::chartkit;
namespace colors = fincept::ui::colors;
namespace fmt = fincept::ui::formatting;
namespace im = fincept::services::options::implied;

namespace {

constexpr double kDdcEdge = 0.002; // chance left out at either end of the picture

QString ddc_chance(double v) {
    return fmt::fraction_pct(v, 1, false);
}

} // namespace

DerivDensityChart::DerivDensityChart(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void DerivDensityChart::set_slice(const im::Slice& slice, double spot, double level) {
    slice_ = slice;
    spot_ = spot;
    level_ = level;
    hover_ = im::kNoChance;
    outlook_ = im::outlook(slice);
    // Listed strikes often reach far beyond any likely price: the picture ends where next to nothing is left,
    // but always holds today's price and the chosen one.
    double lo = im::price_at(slice, kDdcEdge);
    double hi = im::price_at(slice, 1 - kDdcEdge);
    lo = std::isfinite(lo) ? lo : slice.lowest();
    hi = std::isfinite(hi) ? hi : slice.highest();
    for (const double v : {spot, level}) {
        if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    curve_ = im::density(slice, lo, hi, 241);
    QStringList said;
    if (!curve_.isEmpty()) {
        if (std::isfinite(outlook_.q25) && std::isfinite(outlook_.q75))
            said << tr("Half of the chance lies between %1 and %2.")
                        .arg(format_value(outlook_.q25), format_value(outlook_.q75));
        const double below = im::chance_below(slice, level);
        if (std::isfinite(below))
            said << tr("Chance of ending below %1: %2.").arg(format_value(level), ddc_chance(below));
    }
    setAccessibleDescription(said.join(QLatin1Char('\n')));
    invalidate();
}

void DerivDensityChart::clear() {
    curve_.clear();
    setAccessibleDescription({});
    invalidate();
}

QRectF DerivDensityChart::plot(const QRectF& r) const {
    const QFontMetricsF fm(chart_style::axis_font());
    // Above: the legend, then a row for the chances on either side of the chosen price.
    const qreal top = fm.height() + 10 + QFontMetricsF(chart_style::font(-1, QFont::Bold)).height() + 6;
    const qreal bottom = fm.height() + 8;
    return {r.left() + 10, r.top() + top, std::max<qreal>(20, r.width() - 20),
            std::max<qreal>(20, r.height() - top - bottom)};
}

qreal DerivDensityChart::x_of(const QRectF& plot, double price) const {
    const double lo = curve_.first().price;
    const double hi = curve_.last().price;
    return plot.left() + (price - lo) / (hi - lo) * plot.width();
}

double DerivDensityChart::price_of(const QRectF& plot, qreal x) const {
    const double lo = curve_.first().price;
    const double hi = curve_.last().price;
    return lo + (x - plot.left()) / plot.width() * (hi - lo);
}

void DerivDensityChart::paint_chart(QPainter& p, const QRectF& r) {
    const QRectF area = plot(r);
    const double lo = curve_.first().price;
    const double hi = curve_.last().price;
    double most = 0;
    for (const im::DensityPoint& d : std::as_const(curve_))
        most = std::max({most, d.implied, d.plain});
    if (!(most > 0))
        return;
    const auto y_of = [&](double v) { return area.bottom() - v / most * area.height() * 0.96; };

    const auto ticks = ui::chart_ticks::nice_ticks(lo, hi, std::max(3, static_cast<int>(area.width() / 90))).values;
    chart_style::draw_value_axis(p, area, ticks, lo, hi, Qt::Horizontal, [this](double v) { return format_value(v); });
    p.setPen(QPen(chart_style::axis_color(), 1));
    p.drawLine(QPointF(area.left(), area.bottom() + 0.5), QPointF(area.right(), area.bottom() + 0.5));

    QPolygonF line;
    QPolygonF bell;
    line.reserve(curve_.size());
    bell.reserve(curve_.size());
    for (const im::DensityPoint& d : std::as_const(curve_)) {
        line << QPointF(x_of(area, d.price), y_of(d.implied));
        bell << QPointF(x_of(area, d.price), y_of(d.plain));
    }
    QPolygonF filled = line;
    filled << QPointF(area.right(), area.bottom()) << QPointF(area.left(), area.bottom());

    // The area in its five parts. A border the strikes do not reach leaves its part out.
    const auto part = [&](double from, double to, const QColor& c, double alpha) {
        const qreal a = std::max(area.left(), x_of(area, from));
        const qreal b = std::min(area.right(), x_of(area, to));
        if (!(b > a))
            return;
        p.save();
        p.setClipRect(QRectF(a, area.top(), b - a, area.height() + 1));
        p.setPen(Qt::NoPen);
        p.setBrush(chartkit::with_alpha(c, alpha));
        p.drawPolygon(filled);
        p.restore();
    };
    const auto border = [](double v, double otherwise) { return std::isfinite(v) ? v : otherwise; };
    const QColor body = colors::chart_color(1);
    const double q05 = border(outlook_.q05, lo);
    const double q25 = border(outlook_.q25, q05);
    const double q95 = border(outlook_.q95, hi);
    const double q75 = border(outlook_.q75, q95);
    part(lo, q05, QColor(colors::NEGATIVE()), 0.55);
    part(q05, q25, body, 0.22);
    part(q25, q75, body, 0.48);
    part(q75, q95, body, 0.22);
    part(q95, hi, QColor(colors::POSITIVE()), 0.55);

    p.setPen(QPen(chart_style::muted_color(), 1.3, Qt::DashLine));
    p.drawPolyline(bell);
    p.setPen(QPen(body, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(line);

    // Legend.
    const QFont small_font = chart_style::axis_font();
    const QFontMetricsF fm(small_font);
    const qreal row = r.top() + 4;
    qreal x = r.left() + 10;
    const auto entry = [&](const QPen& pen, const QString& text) {
        const qreal w = fm.horizontalAdvance(text) + 2;
        if (x + 24 + w > r.right())
            return;
        p.setPen(pen);
        p.drawLine(QPointF(x, row + fm.height() / 2), QPointF(x + 18, row + fm.height() / 2));
        p.setFont(small_font);
        p.setPen(chart_style::axis_text_color());
        p.drawText(QRectF(x + 24, row, w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, text);
        x += 24 + w + 16;
    };
    entry(QPen(body, 2), tr("From the option prices"));
    entry(QPen(chart_style::muted_color(), 1.3, Qt::DashLine), tr("Plain bell curve, same volatility"));

    // Today's price.
    if (std::isfinite(spot_) && spot_ >= lo && spot_ <= hi) {
        const qreal at = std::round(x_of(area, spot_)) + 0.5;
        p.setPen(QPen(chart_style::label_color(), 1, Qt::DotLine));
        p.drawLine(QPointF(at, area.top()), QPointF(at, area.bottom()));
        const QString text = tr("now %1").arg(format_value(spot_));
        const qreal w = fm.horizontalAdvance(text) + 4;
        // Beside the line, where the curve is not in the way: at the foot, on the side of the longer tail.
        const bool left = at - area.left() > area.right() - at;
        const QRectF box(left ? at - w - 3 : at + 3, area.bottom() - fm.height() - 3, w, fm.height());
        p.fillRect(box.adjusted(-1, 0, 1, 0), chartkit::with_alpha(QColor(colors::BG_SURFACE()), 0.72));
        p.setFont(small_font);
        p.setPen(chart_style::label_color());
        p.drawText(box, Qt::AlignCenter, text);
    }

    // The chosen price with the chance on either side.
    const double below = im::chance_below(slice_, level_);
    if (std::isfinite(below)) {
        const QColor accent(colors::AMBER());
        const qreal at = std::round(x_of(area, level_)) + 0.5;
        p.setPen(QPen(accent, 1.6));
        p.drawLine(QPointF(at, area.top() - 4), QPointF(at, area.bottom()));
        const QFont big = chart_style::font(-1, QFont::Bold);
        const QFontMetricsF bm(big);
        const QString left = tr("below %1: %2").arg(format_value(level_), ddc_chance(below));
        const QString right = tr("above: %1").arg(ddc_chance(1 - below));
        const qreal lw = bm.horizontalAdvance(left) + 2;
        const qreal rw = bm.horizontalAdvance(right) + 2;
        const qreal y = area.top() - bm.height() - 5;
        // Both stay in the picture: near an edge the pair moves along.
        const qreal mid = qBound(r.left() + 6 + lw + 8, at, r.right() - 6 - rw - 8);
        p.setFont(big);
        p.setPen(accent);
        p.drawText(QRectF(mid - 8 - lw, y, lw, bm.height()), Qt::AlignRight | Qt::AlignVCenter, left);
        p.drawText(QRectF(mid + 8, y, rw, bm.height()), Qt::AlignLeft | Qt::AlignVCenter, right);
    }
}

void DerivDensityChart::paint_overlay(QPainter& p, const QRectF& r) {
    if (!std::isfinite(hover_) || curve_.isEmpty())
        return;
    const QRectF area = plot(r);
    const qreal at = std::round(x_of(area, hover_)) + 0.5;
    p.setPen(QPen(chartkit::crosshair(), 1, Qt::DotLine));
    p.drawLine(QPointF(at, area.top()), QPointF(at, area.bottom()));
    const QFontMetricsF tm(chartkit::tooltip_font(true));
    const QString text = format_value(hover_);
    const qreal w = tm.horizontalAdvance(text) + 8;
    chartkit::draw_axis_tag(p, QRectF(qBound(r.left(), at - w / 2, r.right() - w), area.bottom() + 3, w, tm.height()),
                            text, QColor(colors::BORDER_BRIGHT()));
}

void DerivDensityChart::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const QRectF area = plot(content_rect());
    const QPointF pos = e->position();
    const double price = area.adjusted(-2, -4, 2, 2).contains(pos)
                             ? std::clamp(price_of(area, pos.x()), curve_.first().price, curve_.last().price)
                             : im::kNoChance;
    hover_ = price;
    setCursor(std::isfinite(price) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
    const double below = im::chance_below(slice_, price);
    if (!std::isfinite(below)) {
        hide_tip();
        return;
    }
    QVector<QPair<QString, QString>> rows{{tr("Chance below"), ddc_chance(below)},
                                          {tr("Chance above"), ddc_chance(1 - below)},
                                          {tr("Below, plain bell curve"), ddc_chance(im::plain_below(slice_, price))}};
    if (spot_ > 0)
        rows.prepend({tr("From today's price"), fmt::fraction_pct(price / spot_ - 1, 1)});
    show_tip(pos.toPoint(), chart_style::tooltip_html(format_value(price), rows));
}

void DerivDensityChart::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && chart_visible() && std::isfinite(hover_))
        emit level_picked(hover_);
    PaintedChart::mouseReleaseEvent(e);
}

void DerivDensityChart::on_hover_left() {
    hover_ = im::kNoChance;
    unsetCursor();
}

} // namespace fincept::screens::deriv

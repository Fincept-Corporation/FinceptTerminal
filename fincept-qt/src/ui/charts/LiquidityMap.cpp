#include "ui/charts/LiquidityMap.h"

#include "ui/charts/ChartAxisTicks.h"
#include "ui/charts/ChartKit.h"
#include "ui/charts/ChartRanges.h"
#include "ui/theme/Theme.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui {

namespace {

constexpr int kLiqmapRowPx = 4; // height of one price row

double liqmap_quantile(QVector<double>& v, double q) {
    if (v.isEmpty())
        return 0;
    const auto k = static_cast<qsizetype>(q * double(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v.at(k);
}

QString liqmap_clock(qint64 ms) {
    return QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms).time(), QStringLiteral("HH:mm:ss"));
}

} // namespace

LiquidityMap::LiquidityMap(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void LiquidityMap::add_snapshot(qint64 ms, const Levels& bids, const Levels& asks) {
    if (bids.isEmpty() || asks.isEmpty() || (!columns_.isEmpty() && ms <= columns_.last().ms))
        return;
    double best_bid = 0;
    double best_ask = 0;
    Column c;
    c.ms = ms;
    c.levels.reserve(bids.size() + asks.size());
    for (const auto& l : bids) {
        if (l.first > 0 && l.second > 0) {
            best_bid = std::max(best_bid, l.first);
            c.levels.append(l);
        }
    }
    for (const auto& l : asks) {
        if (l.first > 0 && l.second > 0) {
            best_ask = best_ask > 0 ? std::min(best_ask, l.first) : l.first;
            c.levels.append(l);
        }
    }
    if (!(best_bid > 0) || !(best_ask > best_bid))
        return; // caught mid-update
    c.mid = (best_bid + best_ask) / 2;
    columns_.append(c);
    if (columns_.size() > capacity_)
        columns_.remove(0, columns_.size() - capacity_);
    invalidate();
}

void LiquidityMap::clear() {
    columns_.clear();
    invalidate();
}

void LiquidityMap::set_capacity(int n) {
    capacity_ = std::max(2, n);
    if (columns_.size() > capacity_)
        columns_.remove(0, columns_.size() - capacity_);
    invalidate();
}

void LiquidityMap::set_size_formatter(Formatter formatter) {
    size_formatter_ = std::move(formatter);
}

LiquidityMap::Frame LiquidityMap::frame(const QRectF& r) const {
    Frame f;
    // The prices every snapshot of the last minute or so covers, not the widest single one: a lone
    // far level would squeeze the part that matters.
    QVector<double> lows;
    QVector<double> highs;
    chart_ranges::Extent mids;
    for (const Column& c : columns_) {
        chart_ranges::Extent e;
        for (const auto& l : c.levels)
            e.take(l.first);
        lows.append(e.lo);
        highs.append(e.hi);
        mids.take(c.mid);
    }
    f.lo = std::min(liqmap_quantile(lows, 0.5), mids.lo);
    f.hi = std::max(liqmap_quantile(highs, 0.5), mids.hi);
    if (!(f.hi > f.lo)) {
        f.lo *= 0.999;
        f.hi *= 1.001;
    }
    const QFontMetricsF fm(chart_style::axis_font());
    const qreal legend_h = chart_style::legend_height();
    const qreal top = r.top() + 8;
    const qreal bottom = r.bottom() - fm.height() - 8 - legend_h - 4;
    const qreal h = std::max<qreal>(20, bottom - top);
    f.ticks = chart_ticks::nice_ticks(f.lo, f.hi, std::max(3, static_cast<int>(h / (fm.height() * 2.6)))).values;
    const qreal left = chart_style::axis_label_width(f.ticks, [this](double v) { return format_value(v); }) + 12;
    f.plot = QRectF(r.left() + left, top, std::max<qreal>(20, r.width() - left - 10), h);
    const qreal lw = std::min<qreal>(220, f.plot.width());
    f.legend = QRectF(f.plot.right() - lw, r.bottom() - legend_h, lw, legend_h);
    f.rows = std::max(8, static_cast<int>(h / kLiqmapRowPx));
    return f;
}

QVector<double> LiquidityMap::rows_of(const Column& c, const Frame& f) const {
    QVector<double> out(f.rows, 0.0);
    for (const auto& l : c.levels) {
        const double t = (l.first - f.lo) / (f.hi - f.lo);
        if (t < 0 || t > 1)
            continue;
        out[std::min(f.rows - 1, static_cast<int>(t * f.rows))] += l.second;
    }
    return out;
}

void LiquidityMap::paint_chart(QPainter& p, const QRectF& r) {
    const Frame f = frame(r);
    const int n = static_cast<int>(columns_.size());

    // Colours follow the size up to the 99th percentile: large orders stand out against the ordinary
    // ones, and a single huge one does not turn the rest dark.
    QVector<QVector<double>> cells;
    cells.reserve(n);
    QVector<double> all;
    for (const Column& c : std::as_const(columns_)) {
        cells.append(rows_of(c, f));
        for (double v : std::as_const(cells.last())) {
            if (v > 0)
                all.append(v);
        }
    }
    const double top = std::max(1e-12, liqmap_quantile(all, 0.99));
    QImage image(n, f.rows, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    for (int x = 0; x < n; ++x) {
        for (int y = 0; y < f.rows; ++y) {
            const double v = cells.at(x).at(y);
            if (v > 0)
                image.setPixelColor(x, f.rows - 1 - y, colors::sequential_color(std::min(1.0, v / top)));
        }
    }
    // Grid lines only show where no snapshot reaches.
    chart_style::draw_value_axis(p, f.plot, f.ticks, f.lo, f.hi, Qt::Vertical,
                                 [this](double v) { return format_value(v); });
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(f.plot, image);

    // The price: a dark casing keeps the line readable over bright cells.
    QPolygonF line;
    const double step = f.plot.width() / n;
    for (int i = 0; i < n; ++i)
        line << QPointF(f.plot.left() + (i + 0.5) * step,
                        f.plot.bottom() - (columns_.at(i).mid - f.lo) / (f.hi - f.lo) * f.plot.height());
    p.save();
    p.setClipRect(f.plot);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(colors::BG_BASE()), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    chartkit::stroke_polyline(p, line);
    p.setPen(QPen(QColor(colors::AMBER()), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    chartkit::stroke_polyline(p, line);
    p.restore();

    // Clock at both ends; the columns are snapshots, evenly spaced, not a time scale.
    const QFontMetricsF fm(chart_style::axis_font());
    p.setFont(chart_style::axis_font());
    p.setPen(chart_style::axis_text_color());
    const QRectF under(f.plot.left(), f.plot.bottom() + 4, f.plot.width(), fm.height());
    p.drawText(under, Qt::AlignLeft | Qt::AlignVCenter, liqmap_clock(columns_.first().ms));
    p.drawText(under, Qt::AlignRight | Qt::AlignVCenter, liqmap_clock(columns_.last().ms));

    const auto size_text = [this](double v) {
        return size_formatter_ ? size_formatter_(v) : chart_style::compact_number(v);
    };
    chart_style::draw_scale_legend(p, f.legend, false, 0, top, size_text);
    p.setFont(chart_style::font(-4));
    p.setPen(chart_style::muted_color());
    p.drawText(QRectF(f.plot.left(), f.legend.top() - 2, f.legend.left() - f.plot.left() - 8, fm.height() + 4),
               Qt::AlignRight | Qt::AlignVCenter, tr("Size waiting"));
}

void LiquidityMap::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_.x() < 0)
        return;
    const Frame f = frame(r);
    if (!f.plot.contains(hover_))
        return;
    p.setPen(QPen(chartkit::crosshair(), 1, Qt::DotLine));
    p.drawLine(QPointF(f.plot.left(), hover_.y()), QPointF(f.plot.right(), hover_.y()));
    p.drawLine(QPointF(hover_.x(), f.plot.top()), QPointF(hover_.x(), f.plot.bottom()));
}

void LiquidityMap::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const Frame f = frame(content_rect());
    hover_ = e->position();
    update();
    if (!f.plot.contains(hover_)) {
        hide_tip();
        return;
    }
    const int col = std::clamp(static_cast<int>((hover_.x() - f.plot.left()) / f.plot.width() * columns_.size()), 0,
                               static_cast<int>(columns_.size()) - 1);
    const int row =
        std::clamp(static_cast<int>((f.plot.bottom() - hover_.y()) / f.plot.height() * f.rows), 0, f.rows - 1);
    const Column& c = columns_.at(col);
    const double height = (f.hi - f.lo) / f.rows;
    const double low = f.lo + row * height;
    const double size = rows_of(c, f).at(row);
    show_tip(
        hover_.toPoint(),
        chart_style::tooltip_html(
            liqmap_clock(c.ms), {{tr("Price"), format_value(low) + QStringLiteral(" … ") + format_value(low + height)},
                                 {low + height / 2 < c.mid ? tr("Waiting to buy") : tr("Waiting to sell"),
                                  size_formatter_ ? size_formatter_(size) : chart_style::compact_number(size)},
                                 {tr("Middle price"), format_value(c.mid)}}));
}

void LiquidityMap::on_hover_left() {
    hover_ = {-1, -1};
}

} // namespace fincept::ui

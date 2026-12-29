#include "ui/charts/PriceProfileChart.h"

#include "ui/charts/ChartAxisTicks.h"
#include "ui/charts/ChartRanges.h"
#include "ui/theme/Theme.h"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui {

namespace {
constexpr qreal kPprofGap = 10;      // between the line and the profile
constexpr double kPprofShare = 0.34; // of the width for the profile when there is a line
} // namespace

PriceProfileChart::PriceProfileChart(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PriceProfileChart::set_prices(const QVector<double>& closes, const QString& from, const QString& to) {
    closes_ = closes;
    from_ = from;
    to_ = to;
    invalidate();
}

void PriceProfileChart::set_profile(const QVector<ProfileRow>& rows, int busiest, int first, int last) {
    rows_ = rows;
    const int n = static_cast<int>(rows_.size());
    const auto known = [n](int i) { return i >= 0 && i < n; };
    busiest_ = known(busiest) ? busiest : -1;
    first_ = known(first) && known(last) && first <= last ? first : -1;
    last_ = first_ >= 0 ? last : -1;
    hover_ = -1;
    if (busiest_ >= 0) {
        QString said =
            tr("Most volume at %1").arg(format_value((rows_.at(busiest_).low + rows_.at(busiest_).high) / 2));
        if (first_ >= 0)
            said +=
                QLatin1Char('\n') +
                tr("Value area %1 to %2").arg(format_value(rows_.at(first_).low), format_value(rows_.at(last_).high));
        setAccessibleDescription(said);
    }
    invalidate();
}

void PriceProfileChart::add_level(double price, const QString& label, ChartColorRole role) {
    if (std::isfinite(price))
        levels_.append({price, label, role});
    invalidate();
}

void PriceProfileChart::clear_levels() {
    levels_.clear();
    invalidate();
}

void PriceProfileChart::clear() {
    closes_.clear();
    levels_.clear();
    set_profile({}, -1, -1, -1);
}

void PriceProfileChart::set_volume_formatter(Formatter formatter) {
    volume_formatter_ = std::move(formatter);
}

PriceProfileChart::Frame PriceProfileChart::frame(const QRectF& r) const {
    Frame f;
    chart_ranges::Extent e;
    if (!rows_.isEmpty()) {
        e.take(rows_.first().low);
        e.take(rows_.last().high);
    }
    e.take(closes_);
    f.lo = e.valid() ? e.lo : 0;
    f.hi = e.valid() ? e.hi : 1;
    const double pad = std::max((f.hi - f.lo) * 0.03, std::abs(f.hi) * 1e-9 + 1e-12);
    f.lo -= pad;
    f.hi += pad;

    const QFontMetricsF fm(chart_style::axis_font());
    const qreal bottom = fm.height() + 8;
    const qreal top = r.top() + 8;
    const qreal h = std::max<qreal>(20, r.bottom() - bottom - top);
    f.ticks = chart_ticks::nice_ticks(f.lo, f.hi, std::max(3, static_cast<int>(h / (fm.height() * 2.6)))).values;
    const qreal left = chart_style::axis_label_width(f.ticks, [this](double v) { return format_value(v); }) + 12;
    const qreal room = std::max<qreal>(40, r.width() - left - 8);
    const bool has_line = closes_.size() >= 2;
    const qreal profile_w = has_line ? room * kPprofShare : room;
    f.line = has_line ? QRectF(r.left() + left, top, room - profile_w - kPprofGap, h) : QRectF();
    f.profile = QRectF(r.right() - 8 - profile_w, top, profile_w, h);
    return f;
}

void PriceProfileChart::paint_chart(QPainter& p, const QRectF& r) {
    const Frame f = frame(r);
    const QRectF whole = f.line.isEmpty() ? f.profile : f.line.united(f.profile);
    const auto ymap = [&f](double v) { return f.profile.bottom() - (v - f.lo) / (f.hi - f.lo) * f.profile.height(); };

    // The value area lies behind everything, across both parts: it is about the price axis.
    if (first_ >= 0) {
        const qreal y0 = ymap(rows_.at(last_).high);
        const qreal y1 = ymap(rows_.at(first_).low);
        p.fillRect(QRectF(whole.left(), y0, whole.width(), y1 - y0), colors::overlay_color(0.045));
    }
    chart_style::draw_value_axis(p, whole, f.ticks, f.lo, f.hi, Qt::Vertical,
                                 [this](double v) { return format_value(v); });

    // Profile rows, split into the volume of rising and of falling bars.
    double most = 0;
    for (const ProfileRow& row : std::as_const(rows_))
        most = std::max(most, row.volume());
    if (most > 0) {
        QVector<QRectF> up_in, down_in, up_out, down_out;
        for (int i = 0; i < rows_.size(); ++i) {
            const ProfileRow& row = rows_.at(i);
            const qreal y0 = ymap(row.high);
            const qreal y1 = ymap(row.low);
            const qreal gap = y1 - y0 >= 4 ? 1 : 0;
            const qreal wu = row.up / most * f.profile.width();
            const qreal wd = row.down / most * f.profile.width();
            const bool inside = first_ >= 0 && i >= first_ && i <= last_;
            const qreal h = std::max<qreal>(1, y1 - y0 - gap);
            if (wu > 0)
                (inside ? up_in : up_out).append(QRectF(f.profile.left(), y0, wu, h));
            if (wd > 0)
                (inside ? down_in : down_out).append(QRectF(f.profile.left() + wu, y0, wd, h));
        }
        const QColor up(colors::POSITIVE());
        const QColor down(colors::NEGATIVE());
        chartkit::fill_rects(p, up_out, chartkit::with_alpha(up, 0.28));
        chartkit::fill_rects(p, down_out, chartkit::with_alpha(down, 0.28));
        chartkit::fill_rects(p, up_in, chartkit::with_alpha(up, 0.62));
        chartkit::fill_rects(p, down_in, chartkit::with_alpha(down, 0.62));
    }

    // Price line.
    if (!f.line.isEmpty()) {
        const double step = f.line.width() / double(closes_.size() - 1);
        QPolygonF run;
        const QPen pen(colors::chart_color(0), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        const auto flush = [&]() {
            if (run.size() >= 2)
                chartkit::draw_series_line(p, run, pen);
            run.clear();
        };
        QPointF tip;
        bool has_tip = false;
        for (int i = 0; i < closes_.size(); ++i) {
            if (!std::isfinite(closes_.at(i))) {
                flush();
                continue;
            }
            tip = {f.line.left() + i * step, ymap(closes_.at(i))};
            has_tip = true;
            run << tip;
        }
        flush();
        if (has_tip) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(colors::BG_SURFACE()));
            p.drawEllipse(tip, 5.5, 5.5);
            p.setBrush(colors::chart_color(0));
            p.drawEllipse(tip, 3.5, 3.5);
        }
        p.setFont(chart_style::axis_font());
        p.setPen(chart_style::axis_text_color());
        const QRectF under(f.line.left(), f.line.bottom() + 5, f.line.width(), r.bottom() - f.line.bottom() - 5);
        p.drawText(under, Qt::AlignLeft | Qt::AlignTop, from_);
        p.drawText(under, Qt::AlignRight | Qt::AlignTop, to_);
    }
    p.setFont(chart_style::axis_font());
    p.setPen(chart_style::muted_color());
    p.drawText(QRectF(f.profile.left(), f.profile.bottom() + 5, f.profile.width(), r.bottom() - f.profile.bottom() - 5),
               Qt::AlignLeft | Qt::AlignTop, tr("Volume by price"));

    // The busiest price and the caller's levels. A name that would sit on another is left out: the
    // levels' values are on the axis and in the tooltip.
    const QFontMetricsF fm(chart_style::font(-4, QFont::Bold));
    QVector<QRectF> taken;
    const auto level = [&](double price, const QString& name, const QColor& color) {
        if (price < f.lo || price > f.hi)
            return;
        const qreal y = std::round(ymap(price)) + 0.5;
        p.setPen(QPen(color, 1.25, Qt::DashLine));
        p.drawLine(QPointF(whole.left(), y), QPointF(whole.right(), y));
        const QString text = name + QLatin1Char(' ') + format_value(price);
        const qreal w = fm.horizontalAdvance(text) + 4;
        const QRectF above(whole.right() - w, y - fm.height() - 1, w, fm.height());
        const QRectF below(whole.right() - w, y + 1, w, fm.height());
        for (const QRectF& at : {above, below}) {
            const bool free =
                std::none_of(taken.cbegin(), taken.cend(), [&at](const QRectF& t) { return t.intersects(at); });
            if (!free || !whole.adjusted(0, -2, 0, 2).contains(at))
                continue;
            taken.append(at);
            // The name may lie on bars: a backing in the panel's colour keeps it readable.
            p.fillRect(at.adjusted(-3, 1, 1, -1), chartkit::with_alpha(QColor(colors::BG_SURFACE()), 0.8));
            p.setFont(chart_style::font(-4, QFont::Bold));
            p.setPen(chart_style::label_color());
            p.drawText(at, Qt::AlignRight | Qt::AlignVCenter, text);
            break;
        }
    };
    if (busiest_ >= 0)
        level((rows_.at(busiest_).low + rows_.at(busiest_).high) / 2, tr("Most volume"), QColor(colors::AMBER()));
    for (const Level& l : std::as_const(levels_))
        level(l.price, l.label, chartkit::role_color(l.role));
}

void PriceProfileChart::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_ < 0 || hover_ >= rows_.size())
        return;
    const Frame f = frame(r);
    const auto ymap = [&f](double v) { return f.profile.bottom() - (v - f.lo) / (f.hi - f.lo) * f.profile.height(); };
    const qreal y0 = ymap(rows_.at(hover_).high);
    const qreal y1 = ymap(rows_.at(hover_).low);
    const qreal left = f.line.isEmpty() ? f.profile.left() : f.line.left();
    p.fillRect(QRectF(left, y0, f.profile.right() - left, std::max<qreal>(1, y1 - y0)), colors::overlay_color(0.12));
}

void PriceProfileChart::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const Frame f = frame(content_rect());
    const QPointF pos = e->position();
    int hit = -1;
    if (pos.y() >= f.profile.top() && pos.y() <= f.profile.bottom()) {
        const double price = f.lo + (f.profile.bottom() - pos.y()) / f.profile.height() * (f.hi - f.lo);
        for (int i = 0; i < rows_.size() && hit < 0; ++i) {
            if (price >= rows_.at(i).low && price <= rows_.at(i).high)
                hit = i;
        }
    }
    if (hit != hover_) {
        hover_ = hit;
        update();
    }
    if (hit < 0) {
        hide_tip();
        return;
    }
    const ProfileRow& row = rows_.at(hit);
    double total = 0;
    for (const ProfileRow& x : std::as_const(rows_))
        total += x.volume();
    const auto vol = [this](double v) {
        return volume_formatter_ ? volume_formatter_(v) : chart_style::compact_number(v);
    };
    show_tip(pos.toPoint(),
             chart_style::tooltip_html(
                 format_value(row.low) + QStringLiteral(" … ") + format_value(row.high),
                 {{tr("Volume"), vol(row.volume())},
                  {tr("Share of all"), chart_style::percent_text(total > 0 ? 100 * row.volume() / total : 0, 1, false)},
                  {tr("In rising bars"), vol(row.up)},
                  {tr("In falling bars"), vol(row.down)}}));
}

void PriceProfileChart::on_hover_left() {
    hover_ = -1;
}

} // namespace fincept::ui

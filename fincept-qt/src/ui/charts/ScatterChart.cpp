#include "ui/charts/ScatterChart.h"

#include "ui/charts/ChartAxisTicks.h"
#include "ui/charts/ChartKit.h"
#include "ui/charts/ChartRanges.h"
#include "ui/theme/Theme.h"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace fincept::ui {

namespace {

constexpr qreal kScatMark = 4.5;       // radius of a mark without a size
constexpr qreal kScatMuted = 2.5;      // radius of a context mark
constexpr qreal kScatMinBubble = 4.0;  // radius of the smallest bubble
constexpr qreal kScatMaxBubble = 17.0; // radius of the largest bubble
constexpr double kScatPad = 0.07;      // room around the points, a share of their range
constexpr qreal kScatHitSlack = 10.0;  // how far from a mark's edge it still answers
constexpr qreal kScatLabelGap = 4.0;

bool scat_usable(const ScatterPoint& p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

/// Widens [lo, hi] by `share` of its length on both sides (a zero-length range by 10 % of its value).
void scat_pad(double* lo, double* hi, double share) {
    double span = *hi - *lo;
    if (!(span > 1e-12)) {
        const double pad = std::abs(*lo) > 1e-12 ? std::abs(*lo) * 0.1 : 1.0;
        *lo -= pad;
        *hi += pad;
        return;
    }
    *lo -= span * share;
    *hi += span * share;
}

} // namespace

ScatterChart::ScatterChart(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ScatterChart::drop_frame() {
    frame_valid_ = false;
    invalidate();
}

void ScatterChart::set_points(const QVector<ScatterPoint>& points) {
    // A data refresh keeps the hovered mark, and a click that has begun.
    const auto id_of = [this](int i) { return i >= 0 && i < points_.size() ? points_.at(i).id : QString(); };
    const QString hovered = id_of(hover_);
    const QString pressed = id_of(press_);
    points_ = points;
    shown_ = static_cast<int>(std::count_if(points_.cbegin(), points_.cend(), scat_usable));
    const auto index_of = [this](const QString& id) {
        for (int i = 0; !id.isEmpty() && i < points_.size(); ++i) {
            if (points_.at(i).id == id && scat_usable(points_.at(i)))
                return i;
        }
        return -1;
    };
    hover_ = index_of(hovered);
    press_ = index_of(pressed);
    drop_frame();
}

void ScatterChart::clear() {
    set_points({});
}

void ScatterChart::set_groups(const QStringList& names) {
    groups_ = names;
    drop_frame();
}

void ScatterChart::set_axis_titles(const QString& x_title, const QString& y_title) {
    x_title_ = x_title;
    y_title_ = y_title;
    drop_frame();
}

void ScatterChart::set_axis_formatters(Formatter x, Formatter y) {
    x_formatter_ = std::move(x);
    y_formatter_ = std::move(y);
    drop_frame();
}

void ScatterChart::set_center(double x, double y) {
    center_x_ = x;
    center_y_ = y;
    drop_frame();
}

void ScatterChart::set_quadrants(const QString& top_left, const QString& top_right, const QString& bottom_left,
                                 const QString& bottom_right) {
    quadrant_[0] = top_left;
    quadrant_[1] = top_right;
    quadrant_[2] = bottom_left;
    quadrant_[3] = bottom_right;
    drop_frame();
}

void ScatterChart::set_symmetric(bool on) {
    symmetric_ = on;
    drop_frame();
}

void ScatterChart::set_fit_line(bool on) {
    fit_line_ = on;
    drop_frame();
}

void ScatterChart::set_identity_line(bool on, const QString& label) {
    identity_ = on;
    identity_label_ = label;
    invalidate();
}

void ScatterChart::set_color_clamp(double clamp) {
    if (clamp > 0 && std::isfinite(clamp))
        clamp_ = clamp;
    invalidate();
}

void ScatterChart::set_size_info(const QString& title, Formatter formatter) {
    size_title_ = title;
    size_formatter_ = std::move(formatter);
}

void ScatterChart::set_value_info(const QString& title, Formatter formatter) {
    value_title_ = title;
    value_formatter_ = std::move(formatter);
    drop_frame();
}

void ScatterChart::set_max_labels(int n) {
    max_labels_ = std::max(0, n);
    drop_frame();
}

QString ScatterChart::x_text(double v) const {
    return x_formatter_ ? x_formatter_(v) : format_value(v);
}

QString ScatterChart::y_text(double v) const {
    return y_formatter_ ? y_formatter_(v) : format_value(v);
}

QString ScatterChart::value_text(double v) const {
    return value_formatter_ ? value_formatter_(v) : chart_style::compact_number(v);
}

QColor ScatterChart::point_color(const ScatterPoint& pt) const {
    if (pt.muted)
        return QColor(colors::BORDER_BRIGHT());
    if (std::isfinite(pt.value))
        return colors::diverging_color(pt.value / clamp_);
    return colors::chart_color(pt.group);
}

bool ScatterChart::fit(double* slope, double* intercept, double* r2) const {
    double n = 0;
    double mx = 0;
    double my = 0;
    for (const ScatterPoint& p : points_) {
        if (!scat_usable(p))
            continue;
        n += 1;
        mx += p.x;
        my += p.y;
    }
    if (n < 3)
        return false;
    mx /= n;
    my /= n;
    double sxx = 0;
    double sxy = 0;
    double syy = 0;
    for (const ScatterPoint& p : points_) {
        if (!scat_usable(p))
            continue;
        sxx += (p.x - mx) * (p.x - mx);
        sxy += (p.x - mx) * (p.y - my);
        syy += (p.y - my) * (p.y - my);
    }
    if (!(sxx > 1e-300))
        return false;
    const double b = sxy / sxx;
    if (slope)
        *slope = b;
    if (intercept)
        *intercept = my - b * mx;
    if (r2)
        *r2 = syy > 1e-300 ? (sxy * sxy) / (sxx * syy) : 0.0;
    return true;
}

QPointF ScatterChart::to_widget(const Frame& f, double x, double y) const {
    return {f.plot.left() + (x - f.x_lo) / (f.x_hi - f.x_lo) * f.plot.width(),
            f.plot.bottom() - (y - f.y_lo) / (f.y_hi - f.y_lo) * f.plot.height()};
}

const ScatterChart::Frame& ScatterChart::ensure_frame(const QRectF& r) {
    if (frame_valid_ && frame_for_ == r)
        return frame_;
    Frame f;

    chart_ranges::Extent ex;
    chart_ranges::Extent ey;
    double size_max = 0;
    for (const ScatterPoint& p : std::as_const(points_)) {
        if (!scat_usable(p))
            continue;
        ex.take(p.x);
        ey.take(p.y);
        for (const QPointF& t : p.trail) {
            ex.take(t.x());
            ey.take(t.y());
        }
        if (std::isfinite(p.size))
            size_max = std::max(size_max, p.size);
    }
    const auto axis_range = [this](const chart_ranges::Extent& e, double center, double* lo, double* hi) {
        *lo = e.valid() ? e.lo : 0.0;
        *hi = e.valid() ? e.hi : 1.0;
        if (std::isfinite(center)) {
            if (symmetric_) {
                const double half = std::max(std::abs(*lo - center), std::abs(*hi - center));
                *lo = center - half;
                *hi = center + half;
            } else {
                *lo = std::min(*lo, center);
                *hi = std::max(*hi, center);
            }
        }
        scat_pad(lo, hi, kScatPad);
    };
    axis_range(ex, center_x_, &f.x_lo, &f.x_hi);
    axis_range(ey, center_y_, &f.y_lo, &f.y_hi);

    // Legend row, y title row, plot, x tick row, x title row.
    const QFontMetricsF afm(chart_style::axis_font());
    const QFontMetricsF lfm(chart_style::font(-3));
    const qreal row = afm.height();
    int groups_used = 0;
    for (int g = 0; g < groups_.size(); ++g) {
        if (std::any_of(points_.cbegin(), points_.cend(),
                        [g](const ScatterPoint& p) { return p.group == g && scat_usable(p) && std::isnan(p.value); }))
            ++groups_used;
    }
    qreal top = r.top() + 4;
    if (groups_used >= 2) {
        f.legend = QRectF(r.left() + 6, top, r.width() - 12, lfm.height());
        top = f.legend.bottom() + 5;
    }
    // The colour scale shares the row of the y title, on the right.
    const bool scaled = !value_title_.isEmpty() &&
                        std::any_of(points_.cbegin(), points_.cend(),
                                    [](const ScatterPoint& p) { return scat_usable(p) && std::isfinite(p.value); });
    if (scaled) {
        const qreal w = std::min<qreal>(150, r.width() * 0.35);
        f.scale = QRectF(r.right() - 12 - w, top, w, chart_style::legend_height());
        top += std::max<qreal>(row, f.scale.height()) + 6;
    } else {
        top += y_title_.isEmpty() ? 4 : row + 4;
    }
    const qreal bottom = row + 6 + (x_title_.isEmpty() ? 2 : row + 4);

    // The corner names get a row of their own above and below the marks.
    const bool named =
        std::isfinite(center_x_) && std::isfinite(center_y_) &&
        std::any_of(std::begin(quadrant_), std::end(quadrant_), [](const QString& q) { return !q.isEmpty(); });
    const qreal room = r.bottom() - bottom - top;
    // A large bubble at the edge needs more than that room in a small plot.
    const auto fit_bubbles = [size_max](double* lo, double* hi, qreal length) {
        const double margin = kScatMaxBubble + 2;
        const double bare = (*hi - *lo) / (1 + 2 * kScatPad);
        const double wanted = bare * margin / std::max(1.0, length - 2 * margin);
        if (!(size_max > 0) || length < 4 * margin || wanted <= bare * kScatPad)
            return;
        *lo += bare * kScatPad - wanted;
        *hi -= bare * kScatPad - wanted;
    };
    fit_bubbles(&f.y_lo, &f.y_hi, room);
    const double rows = named ? 2 * (row + 2) / std::max<qreal>(1, room) : 0;
    if (rows > 0 && rows < 0.35) {
        const double extra = (f.y_hi - f.y_lo) * rows / (1 - rows) / 2;
        f.y_lo -= extra;
        f.y_hi += extra;
    }

    const int y_target = std::max(2, static_cast<int>((r.bottom() - bottom - top) / (row * 3.0)));
    f.y_ticks = chart_ticks::nice_ticks(f.y_lo, f.y_hi, y_target).values;
    qreal left = 0;
    for (double t : std::as_const(f.y_ticks)) {
        if (t >= f.y_lo && t <= f.y_hi)
            left = std::max(left, afm.horizontalAdvance(y_text(t)));
    }
    qreal widest = 0;
    for (double t : {f.x_lo, f.x_hi, (f.x_lo + f.x_hi) / 2})
        widest = std::max(widest, afm.horizontalAdvance(x_text(t)));
    // The last tick may stand at the very end: half of its label needs room beyond the plot.
    const qreal right = std::max<qreal>(12, widest / 2 + 4);
    f.plot = QRectF(r.left() + left + 12, top, std::max<qreal>(20, r.width() - left - 12 - right),
                    std::max<qreal>(20, r.bottom() - bottom - top));

    fit_bubbles(&f.x_lo, &f.x_hi, f.plot.width());

    // As many x ticks as their widest label allows.
    f.x_ticks =
        chart_ticks::nice_ticks(f.x_lo, f.x_hi, std::max(2, static_cast<int>(f.plot.width() / (widest + 28)))).values;

    f.at.resize(points_.size());
    f.radius.fill(0, points_.size());
    f.label_at.resize(points_.size());
    for (int i = 0; i < points_.size(); ++i) {
        const ScatterPoint& p = points_.at(i);
        if (!scat_usable(p))
            continue;
        f.at[i] = to_widget(f, p.x, p.y);
        f.radius[i] = p.muted ? kScatMuted : kScatMark;
        if (!p.muted && std::isfinite(p.size) && size_max > 0) {
            // Area follows the size, never below a mark that can still be hit.
            const double share = std::sqrt(std::max(0.0, p.size) / size_max);
            f.radius[i] = std::max(kScatMinBubble, kScatMaxBubble * share);
        }
    }
    place_labels(f);

    frame_ = f;
    frame_for_ = r;
    frame_valid_ = true;
    return frame_;
}

bool ScatterChart::identity_ends(const Frame& f, QPointF* a, QPointF* b) const {
    const double lo = std::max(f.x_lo, f.y_lo);
    const double hi = std::min(f.x_hi, f.y_hi);
    if (!identity_ || !(hi > lo))
        return false;
    *a = to_widget(f, lo, lo);
    *b = to_widget(f, hi, hi);
    return true;
}

void ScatterChart::place_labels(Frame& f) const {
    QVector<int> order;
    order.reserve(points_.size());
    for (int i = 0; i < points_.size(); ++i) {
        if (f.radius.at(i) > 0 && !points_.at(i).muted && !points_.at(i).label.isEmpty())
            order.append(i);
    }
    const QPointF mid = f.plot.center();
    const auto rank = [&](int i) {
        const QPointF d = f.at.at(i) - mid;
        const double out = std::hypot(d.x() / f.plot.width(), d.y() / f.plot.height());
        return (points_.at(i).emphasis ? 100.0 : 0.0) + f.radius.at(i) / kScatMaxBubble + out;
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return rank(a) > rank(b); });
    if (order.size() > max_labels_)
        order.resize(max_labels_);

    QVector<QRectF> marks;
    marks.reserve(points_.size());
    for (int i = 0; i < points_.size(); ++i) {
        const qreal rad = f.radius.at(i) + 1;
        marks.append(f.radius.at(i) > 0 ? QRectF(f.at.at(i).x() - rad, f.at.at(i).y() - rad, 2 * rad, 2 * rad)
                                        : QRectF());
    }

    // Lines are kept clear as well: beads along every trail and along the fitted line.
    const auto bead_line = [&marks](const QPointF& a, const QPointF& b) {
        const int steps = std::max(1, static_cast<int>(std::hypot(b.x() - a.x(), b.y() - a.y()) / 7));
        for (int s = 0; s <= steps; ++s) {
            const QPointF at = a + (b - a) * (static_cast<double>(s) / steps);
            marks.append(QRectF(at.x() - 1.5, at.y() - 1.5, 3, 3));
        }
    };
    for (int i = 0; i < points_.size(); ++i) {
        if (f.radius.at(i) <= 0)
            continue;
        QPointF from;
        bool has_from = false;
        for (const QPointF& t : points_.at(i).trail) {
            if (!std::isfinite(t.x()) || !std::isfinite(t.y()))
                continue;
            const QPointF at = to_widget(f, t.x(), t.y());
            if (has_from)
                bead_line(from, at);
            from = at;
            has_from = true;
        }
    }
    double slope = 0;
    double intercept = 0;
    if (fit_line_ && fit(&slope, &intercept, nullptr))
        bead_line(to_widget(f, f.x_lo, intercept + slope * f.x_lo), to_widget(f, f.x_hi, intercept + slope * f.x_hi));

    const QFontMetricsF fm(chart_style::font(-4));
    const QFontMetricsF fb(chart_style::font(-4, QFont::Bold));
    QVector<QRectF> taken;
    // The y = x line, its name below it where it covers no mark.
    QPointF from;
    QPointF to;
    if (identity_ends(f, &from, &to)) {
        const qreal w = QFontMetricsF(chart_style::axis_font()).horizontalAdvance(identity_label_) + 4;
        for (int step = 9; step >= 1 && !identity_label_.isEmpty() && f.guide_label.isEmpty(); --step) {
            const QPointF at = from + (to - from) * (step / 10.0);
            const QRectF spot(at.x() + 6, at.y() + 1, w, fm.height());
            const bool covers =
                std::any_of(marks.cbegin(), marks.cend(), [&spot](const QRectF& m) { return m.intersects(spot); });
            if (!covers && f.plot.adjusted(0, 0, 0, -fm.height() - 4).contains(spot))
                f.guide_label = spot;
        }
        if (!f.guide_label.isEmpty())
            taken.append(f.guide_label);
        bead_line(from, to);
    }
    // Corner names of the quadrants are part of the plot: labels stay clear of them.
    if (std::isfinite(center_x_) && std::isfinite(center_y_)) {
        const QFontMetricsF qf(chart_style::font(-4, QFont::Bold));
        for (int q = 0; q < 4; ++q) {
            if (quadrant_[q].isEmpty())
                continue;
            const qreal w = qf.horizontalAdvance(quadrant_[q].toUpper()) + 4;
            const qreal x = q % 2 == 0 ? f.plot.left() + 4 : f.plot.right() - 4 - w;
            const qreal y = q < 2 ? f.plot.top() + 3 : f.plot.bottom() - 3 - qf.height();
            taken.append(QRectF(x, y, w, qf.height()));
        }
    }
    for (int i : std::as_const(order)) {
        const ScatterPoint& pt = points_.at(i);
        const QFontMetricsF& m = pt.emphasis ? fb : fm;
        const qreal w = m.horizontalAdvance(pt.label) + 2;
        const qreal h = m.height();
        const QPointF c = f.at.at(i);
        const qreal d = f.radius.at(i) + kScatLabelGap;
        const qreal s = d * 0.75;
        const QRectF spots[] = {
            QRectF(c.x() + d, c.y() - h / 2, w, h),         QRectF(c.x() - d - w, c.y() - h / 2, w, h),
            QRectF(c.x() - w / 2, c.y() - d - h + 2, w, h), QRectF(c.x() - w / 2, c.y() + d - 2, w, h),
            QRectF(c.x() + s, c.y() - s - h + 3, w, h),     QRectF(c.x() + s, c.y() + s - 3, w, h),
            QRectF(c.x() - s - w, c.y() - s - h + 3, w, h), QRectF(c.x() - s - w, c.y() + s - 3, w, h),
        };
        for (const QRectF& spot : spots) {
            if (!f.plot.contains(spot))
                continue;
            const auto hits = [&spot](const QRectF& o) { return !o.isEmpty() && o.intersects(spot); };
            if (std::any_of(taken.cbegin(), taken.cend(), hits))
                continue;
            bool on_mark = false;
            for (int k = 0; k < marks.size() && !on_mark; ++k)
                on_mark = k != i && hits(marks.at(k));
            if (on_mark)
                continue;
            f.label_at[i] = spot;
            taken.append(spot);
            break;
        }
    }
}

void ScatterChart::draw_trail(QPainter& p, const Frame& f, int i, double strength) const {
    const ScatterPoint& pt = points_.at(i);
    QVector<QPointF> path;
    path.reserve(pt.trail.size() + 1);
    for (const QPointF& t : pt.trail) {
        if (std::isfinite(t.x()) && std::isfinite(t.y()))
            path.append(to_widget(f, t.x(), t.y()));
    }
    if (path.isEmpty())
        return;
    path.append(f.at.at(i));
    const QColor c = point_color(pt);
    const int n = static_cast<int>(path.size());
    for (int k = 1; k < n; ++k) {
        // Older steps recede.
        const double age = static_cast<double>(k) / (n - 1);
        const QColor step = chartkit::with_alpha(c, strength * (0.18 + 0.62 * age));
        p.setPen(QPen(step, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(path.at(k - 1), path.at(k));
        p.setPen(Qt::NoPen);
        p.setBrush(step);
        p.drawEllipse(path.at(k - 1), 1.8, 1.8);
    }
}

void ScatterChart::draw_mark(QPainter& p, const Frame& f, int i, bool hot) const {
    const ScatterPoint& pt = points_.at(i);
    const qreal rad = f.radius.at(i);
    const QPointF c = f.at.at(i);
    const QColor fill = point_color(pt);
    p.setPen(Qt::NoPen);
    if (pt.muted && !hot) {
        p.setBrush(chartkit::with_alpha(fill, 0.55)); // a crowd of them reads as a cloud
        p.drawEllipse(c, rad, rad);
        return;
    }
    // A ring in the panel's colour keeps overlapping marks apart.
    p.setBrush(QColor(colors::BG_SURFACE()));
    p.drawEllipse(c, rad + 1.75, rad + 1.75);
    p.setBrush(rad > kScatMark * 1.5 ? chartkit::with_alpha(fill, hot ? 1.0 : 0.88) : fill);
    p.drawEllipse(c, rad, rad);
    if (pt.emphasis || hot) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(chart_style::highlight_color(), 1.5));
        p.drawEllipse(c, rad + 2.5, rad + 2.5);
    }
}

void ScatterChart::draw_label(QPainter& p, const QRectF& at, const ScatterPoint& pt, bool strong) const {
    p.setFont(chart_style::font(-4, strong ? QFont::Bold : QFont::Normal));
    p.setPen(strong ? chart_style::label_color() : chart_style::axis_text_color());
    p.drawText(at, Qt::AlignCenter, pt.label);
}

void ScatterChart::paint_chart(QPainter& p, const QRectF& r) {
    const Frame& f = ensure_frame(r);
    const QFont af = chart_style::axis_font();
    const QFontMetricsF afm(af);

    chart_style::draw_value_axis(p, f.plot, f.y_ticks, f.y_lo, f.y_hi, Qt::Vertical,
                                 [this](double v) { return y_text(v); });
    chart_style::draw_value_axis(p, f.plot, f.x_ticks, f.x_lo, f.x_hi, Qt::Horizontal,
                                 [this](double v) { return x_text(v); });

    if (!f.scale.isEmpty()) {
        chart_style::draw_scale_legend(p, f.scale, true, -clamp_, clamp_, [this](double v) { return value_text(v); });
        p.setFont(af);
        p.setPen(chart_style::muted_color());
        p.drawText(QRectF(r.left(), f.scale.top() - 3, f.scale.left() - r.left() - 8, afm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, value_title_);
    }

    // Axis titles: the y title reads horizontally above its axis.
    p.setFont(af);
    p.setPen(chart_style::muted_color());
    if (!y_title_.isEmpty())
        p.drawText(QRectF(r.left() + 6, f.plot.top() - afm.height() - 4, r.width() - 12, afm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, y_title_ + QStringLiteral(" ↑"));
    if (!x_title_.isEmpty())
        p.drawText(QRectF(f.plot.left(), f.plot.bottom() + afm.height() + 6, f.plot.width(), afm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, x_title_ + QStringLiteral(" →"));

    // Legend.
    if (!f.legend.isEmpty()) {
        qreal x = f.legend.left();
        for (int g = 0; g < groups_.size(); ++g) {
            const bool used = std::any_of(points_.cbegin(), points_.cend(), [g](const ScatterPoint& pt) {
                return pt.group == g && scat_usable(pt) && std::isnan(pt.value);
            });
            if (!used)
                continue;
            const qreal need = QFontMetricsF(chart_style::font(-3)).horizontalAdvance(groups_.at(g)) + 18;
            if (x + need > f.legend.right())
                break;
            x += chart_style::draw_swatch_label(p, {x, f.legend.top()}, colors::chart_color(g), groups_.at(g),
                                                chart_style::axis_text_color()) +
                 14;
        }
    }

    p.save();
    p.setClipRect(f.plot.adjusted(-1, -1, 1, 1));

    // Centre lines and the names of the quadrants.
    const bool has_cx = std::isfinite(center_x_);
    const bool has_cy = std::isfinite(center_y_);
    p.setPen(QPen(QColor(colors::BORDER_BRIGHT()), 1));
    if (has_cx) {
        const qreal x = std::round(to_widget(f, center_x_, f.y_lo).x()) + 0.5;
        p.drawLine(QPointF(x, f.plot.top()), QPointF(x, f.plot.bottom()));
    }
    if (has_cy) {
        const qreal y = std::round(to_widget(f, f.x_lo, center_y_).y()) + 0.5;
        p.drawLine(QPointF(f.plot.left(), y), QPointF(f.plot.right(), y));
    }
    if (has_cx && has_cy) {
        const QFont qf = chart_style::font(-4, QFont::Bold);
        const QFontMetricsF qfm(qf);
        p.setFont(qf);
        p.setPen(chart_style::muted_color());
        const QColor backing = chartkit::with_alpha(QColor(colors::BG_SURFACE()), 0.85);
        for (int q = 0; q < 4; ++q) {
            if (quadrant_[q].isEmpty())
                continue;
            const QString name = quadrant_[q].toUpper();
            const qreal w = qfm.horizontalAdvance(name) + 6;
            const QRectF at(q % 2 == 0 ? f.plot.left() + 3 : f.plot.right() - 3 - w,
                            q < 2 ? f.plot.top() + 2 : f.plot.bottom() - 2 - qfm.height(), w, qfm.height());
            p.fillRect(at, backing); // grid lines end at the name
            p.drawText(at, Qt::AlignCenter, name);
        }
    }

    // Guides under the data.
    const QPen guide(QColor(colors::TEXT_TERTIARY()), 1.25, Qt::DashLine);
    QPointF from;
    QPointF to;
    if (identity_ends(f, &from, &to)) {
        p.setPen(guide);
        p.drawLine(from, to);
        p.setFont(af);
        p.setPen(chart_style::muted_color());
        if (!f.guide_label.isEmpty())
            p.drawText(f.guide_label, Qt::AlignLeft | Qt::AlignVCenter, identity_label_);
    }
    double slope = 0;
    double intercept = 0;
    double r2 = 0;
    if (fit_line_ && fit(&slope, &intercept, &r2)) {
        const QPointF a = to_widget(f, f.x_lo, intercept + slope * f.x_lo);
        const QPointF b = to_widget(f, f.x_hi, intercept + slope * f.x_hi);
        p.setPen(guide);
        p.drawLine(a, b);
        const QString text = QStringLiteral("R² ") + chartkit::format_number(r2, 2);
        const qreal w = afm.horizontalAdvance(text) + 2;
        const qreal y = qBound(f.plot.top() + 2, b.y() - afm.height() - 3, f.plot.bottom() - afm.height() - 2);
        p.setFont(af);
        p.setPen(chart_style::axis_text_color());
        p.drawText(QRectF(f.plot.right() - w - 4, y, w, afm.height()), Qt::AlignRight | Qt::AlignVCenter, text);
    }

    // Trails, then marks from the largest to the smallest with the emphasised ones last, then labels.
    for (int i = 0; i < points_.size(); ++i) {
        if (f.radius.at(i) > 0 && !points_.at(i).trail.isEmpty())
            draw_trail(p, f, i, 1.0);
    }
    QVector<int> order(points_.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const ScatterPoint& pa = points_.at(a);
        const ScatterPoint& pb = points_.at(b);
        if (pa.muted != pb.muted)
            return pa.muted;
        if (pa.emphasis != pb.emphasis)
            return pb.emphasis;
        return f.radius.at(a) > f.radius.at(b);
    });
    for (int i : std::as_const(order)) {
        if (f.radius.at(i) > 0)
            draw_mark(p, f, i, false);
    }
    for (int i = 0; i < points_.size(); ++i) {
        if (!f.label_at.at(i).isEmpty())
            draw_label(p, f.label_at.at(i), points_.at(i), points_.at(i).emphasis);
    }
    p.restore();
}

void ScatterChart::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_ < 0 || hover_ >= points_.size())
        return;
    const Frame& f = ensure_frame(r);
    if (f.radius.at(hover_) <= 0)
        return;
    const ScatterPoint& pt = points_.at(hover_);
    const QPointF c = f.at.at(hover_);

    // Everything else steps back, the tick labels included: the two axis tags take their place.
    p.fillRect(QRectF(QPointF(r.left(), f.plot.top()), r.bottomRight()),
               chartkit::with_alpha(QColor(colors::BG_SURFACE()), 0.62));

    p.setPen(QPen(chartkit::crosshair(), 1, Qt::DotLine));
    p.drawLine(QPointF(f.plot.left(), c.y()), QPointF(c.x(), c.y()));
    p.drawLine(QPointF(c.x(), c.y()), QPointF(c.x(), f.plot.bottom()));

    draw_trail(p, f, hover_, 1.0);
    draw_mark(p, f, hover_, true);
    QRectF at = f.label_at.at(hover_);
    if (at.isEmpty() && !pt.label.isEmpty()) {
        const QFontMetricsF fm(chart_style::font(-4, QFont::Bold));
        const qreal w = fm.horizontalAdvance(pt.label) + 2;
        const qreal x = c.x() + f.radius.at(hover_) + kScatLabelGap;
        at = QRectF(x + w <= f.plot.right() ? x : c.x() - f.radius.at(hover_) - kScatLabelGap - w,
                    c.y() - fm.height() / 2, w, fm.height());
    }
    if (!at.isEmpty())
        draw_label(p, at, pt, true);

    // The two values on their axes.
    const QFontMetricsF tfm(chartkit::tooltip_font(true));
    const QColor tag(colors::BORDER_BRIGHT());
    const QString yt = y_text(pt.y);
    const qreal yw = std::min(tfm.horizontalAdvance(yt) + 8, f.plot.left() - r.left());
    chartkit::draw_axis_tag(p, QRectF(f.plot.left() - yw - 2, c.y() - tfm.height() / 2, yw, tfm.height()), yt, tag);
    const QString xt = x_text(pt.x);
    const qreal xw = tfm.horizontalAdvance(xt) + 8;
    const qreal tx = qBound(r.left(), c.x() - xw / 2, r.right() - xw);
    chartkit::draw_axis_tag(p, QRectF(tx, f.plot.bottom() + 3, xw, tfm.height()), xt, tag);
}

int ScatterChart::point_at(const QPointF& pos) {
    const Frame& f = ensure_frame(content_rect());
    if (!f.plot.adjusted(-kScatHitSlack, -kScatHitSlack, kScatHitSlack, kScatHitSlack).contains(pos))
        return -1;
    int best = -1;
    qreal best_d = 0;
    for (int i = 0; i < points_.size(); ++i) {
        const qreal rad = f.radius.at(i);
        if (rad <= 0)
            continue;
        const QPointF v = pos - f.at.at(i);
        const qreal d = std::hypot(v.x(), v.y());
        // Nearest centre among the marks in reach, so a small mark on a bubble can be hit.
        if (d <= rad + kScatHitSlack && (best < 0 || d < best_d)) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

void ScatterChart::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const int hit = point_at(e->position());
    if (hit != hover_) {
        hover_ = hit;
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
        emit point_hovered(hit >= 0 ? points_.at(hit).id : QString());
    }
    if (hit < 0) {
        hide_tip();
        return;
    }
    const ScatterPoint& pt = points_.at(hit);
    QVector<QPair<QString, QString>> rows;
    if (pt.group >= 0 && pt.group < groups_.size() && std::isnan(pt.value))
        rows.append({tr("Group"), groups_.at(pt.group)});
    rows.append({x_title_.isEmpty() ? QStringLiteral("x") : x_title_, x_text(pt.x)});
    rows.append({y_title_.isEmpty() ? QStringLiteral("y") : y_title_, y_text(pt.y)});
    if (!size_title_.isEmpty() && std::isfinite(pt.size))
        rows.append({size_title_, size_formatter_ ? size_formatter_(pt.size) : chart_style::compact_number(pt.size)});
    if (!value_title_.isEmpty() && std::isfinite(pt.value))
        rows.append({value_title_, value_text(pt.value)});
    rows += pt.details;
    show_tip(e->position().toPoint(), chart_style::tooltip_html(pt.label.isEmpty() ? pt.id : pt.label, rows));
}

void ScatterChart::mousePressEvent(QMouseEvent* e) {
    press_ = e->button() == Qt::LeftButton && chart_visible() ? point_at(e->position()) : -1;
    PaintedChart::mousePressEvent(e);
}

void ScatterChart::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && press_ >= 0 && chart_visible() && point_at(e->position()) == press_)
        emit point_clicked(QString(points_.at(press_).id)); // a copy: a slot may refill the chart
    press_ = -1;
    PaintedChart::mouseReleaseEvent(e);
}

void ScatterChart::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && chart_visible()) {
        const int hit = point_at(e->position());
        if (hit >= 0)
            emit point_double_clicked(QString(points_.at(hit).id));
    }
    PaintedChart::mouseDoubleClickEvent(e);
}

void ScatterChart::resizeEvent(QResizeEvent* e) {
    frame_valid_ = false;
    PaintedChart::resizeEvent(e);
}

void ScatterChart::on_hover_left() {
    if (hover_ >= 0)
        emit point_hovered(QString());
    hover_ = -1;
    unsetCursor();
}

} // namespace fincept::ui

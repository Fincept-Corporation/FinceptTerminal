#include "ui/charts/RangeRows.h"

#include "ui/charts/ChartAxisTicks.h"
#include "ui/charts/ChartKit.h"
#include "ui/charts/ChartRanges.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui {

namespace {
constexpr qreal kRrowPad = 10;    // left / right of the widget
constexpr qreal kRrowGap = 14;    // between columns
constexpr qreal kRrowDot = 4.5;   // radius of the value's dot
constexpr int kRrowMaxHint = 400; // rows a size hint counts at most
} // namespace

RangeRows::RangeRows(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void RangeRows::set_rows(const QVector<RangeRow>& rows) {
    const bool resized = rows.size() != rows_.size();
    rows_ = rows;
    if (hover_ >= rows_.size())
        hover_ = -1;
    update_description();
    if (resized)
        updateGeometry();
    invalidate();
}

void RangeRows::clear() {
    set_rows({});
}

void RangeRows::set_scale(Scale scale) {
    scale_ = scale;
    updateGeometry();
    invalidate();
}

void RangeRows::set_axis_range(double lo, double hi) {
    axis_lo_ = lo;
    axis_hi_ = hi;
    invalidate();
}

void RangeRows::set_reference(double v, const QString& label) {
    reference_ = v;
    reference_label_ = label;
    invalidate();
}

void RangeRows::set_headings(const QString& label, const QString& track, const QString& value, const QString& note) {
    heading_[0] = label;
    heading_[1] = track;
    heading_[2] = value;
    heading_[3] = note;
    updateGeometry();
    invalidate();
}

void RangeRows::set_range_names(const QString& line, const QString& box) {
    line_name_ = line;
    box_name_ = box;
}

/// What the picture shows, in words, for screen readers and agents.
void RangeRows::update_description() {
    QStringList lines;
    lines.reserve(rows_.size());
    for (const RangeRow& row : std::as_const(rows_)) {
        QString line = row.label;
        if (!row.value_text.isEmpty())
            line += QStringLiteral(": ") + row.value_text;
        if (!row.note.isEmpty())
            line += QStringLiteral(" (") + row.note + QLatin1Char(')');
        lines.append(line);
    }
    setAccessibleDescription(lines.join(QLatin1Char('\n')));
}

qreal RangeRows::row_height() const {
    return std::max(22.0, std::ceil(QFontMetricsF(chart_style::font(-2)).height() + 8));
}

qreal RangeRows::heading_height() const {
    const bool any =
        std::any_of(std::begin(heading_), std::end(heading_), [](const QString& h) { return !h.isEmpty(); });
    return any ? std::ceil(QFontMetricsF(chart_style::font(-4, QFont::Bold)).height() + 8) : 4;
}

qreal RangeRows::axis_height() const {
    return scale_ == Scale::Shared ? std::ceil(QFontMetricsF(chart_style::axis_font()).height() + 8) : 4;
}

QSize RangeRows::sizeHint() const {
    const int n = std::clamp(static_cast<int>(rows_.size()), 3, kRrowMaxHint);
    return {460, static_cast<int>(std::ceil(heading_height() + axis_height() + n * row_height()))};
}

QSize RangeRows::minimumSizeHint() const {
    const int n = std::clamp(static_cast<int>(rows_.size()), 1, kRrowMaxHint);
    return {240, static_cast<int>(std::ceil(heading_height() + axis_height() + n * row_height()))};
}

RangeRows::Frame RangeRows::frame(const QRectF& r) const {
    Frame f;
    f.top = r.top() + heading_height();
    f.row_h = row_height();
    // Spare height goes to the rows, up to a point: a stretched list falls apart.
    if (!rows_.isEmpty()) {
        const qreal room = (r.height() - heading_height() - axis_height()) / rows_.size();
        f.row_h = std::clamp(room, f.row_h, f.row_h * 1.5);
    }
    const QFontMetricsF lfm(chart_style::font(-2, QFont::DemiBold));
    const QFontMetricsF sfm(chart_style::font(-4));
    const QFontMetricsF hfm(chart_style::font(-4, QFont::Bold));
    qreal label_w = hfm.horizontalAdvance(heading_[0].toUpper());
    qreal value_w = hfm.horizontalAdvance(heading_[2].toUpper());
    qreal note_w = hfm.horizontalAdvance(heading_[3].toUpper());
    for (const RangeRow& row : rows_) {
        const qreal sub = row.sublabel.isEmpty() ? 0 : sfm.horizontalAdvance(row.sublabel) + 6;
        label_w = std::max(label_w, lfm.horizontalAdvance(row.label) + sub);
        value_w = std::max(value_w, lfm.horizontalAdvance(row.value_text));
        note_w = std::max(note_w, sfm.horizontalAdvance(row.note));
    }
    const qreal inner = r.width() - 2 * kRrowPad;
    label_w = std::min(label_w + 2, inner * 0.36);
    value_w = value_w > 0 ? std::min(value_w + 2, inner * 0.22) : 0;
    note_w = note_w > 0 ? std::min(note_w + 2, inner * 0.24) : 0;
    const qreal h = f.row_h * rows_.size();
    qreal right = r.right() - kRrowPad;
    if (note_w > 0) {
        f.note = QRectF(right - note_w, f.top, note_w, h);
        right = f.note.left() - kRrowGap;
    }
    if (value_w > 0) {
        f.value = QRectF(right - value_w, f.top, value_w, h);
        right = f.value.left() - kRrowGap;
    }
    f.label = QRectF(r.left() + kRrowPad, f.top, label_w, h);
    const qreal left = f.label.right() + kRrowGap;
    f.track = QRectF(left, f.top, std::max<qreal>(10, right - left), h);
    if (scale_ == Scale::Shared) {
        f.axis = QRectF(f.track.left(), f.top + h, f.track.width(), axis_height());
        chart_ranges::Extent e;
        for (const RangeRow& row : rows_) {
            e.take(row.low);
            e.take(row.high);
            e.take(row.current);
        }
        e.take(reference_);
        f.lo = e.valid() ? e.lo : 0;
        f.hi = e.valid() ? e.hi : 1;
        const double pad = f.hi > f.lo ? (f.hi - f.lo) * 0.03 : std::max(1e-9, std::abs(f.lo) * 0.1 + 1e-9);
        f.lo -= pad;
        f.hi += pad;
        if (axis_hi_ > axis_lo_) {
            f.lo = axis_lo_;
            f.hi = axis_hi_;
        }
    }
    return f;
}

void RangeRows::row_scale(const Frame& f, const RangeRow& row, double* lo, double* hi) const {
    if (scale_ == Scale::Shared) {
        *lo = f.lo;
        *hi = f.hi;
        return;
    }
    chart_ranges::Extent e;
    e.take(row.low);
    e.take(row.high);
    e.take(row.current);
    *lo = e.valid() ? e.lo : 0;
    *hi = e.valid() ? e.hi : 1;
    if (!(*hi - *lo > 1e-300)) {
        const double pad = std::max(1e-9, std::abs(*lo) * 0.1);
        *lo -= pad;
        *hi += pad;
    }
}

QColor RangeRows::tone_color(RangeRow::Tone tone) const {
    switch (tone) {
        case RangeRow::Tone::Accent:
            return QColor(colors::AMBER());
        case RangeRow::Tone::Up:
            return QColor(colors::POSITIVE());
        case RangeRow::Tone::Down:
            return QColor(colors::NEGATIVE());
        case RangeRow::Tone::Caution:
            return QColor(colors::WARNING());
        case RangeRow::Tone::Neutral:
            break;
    }
    return QColor(colors::TEXT_PRIMARY());
}

void RangeRows::paint_chart(QPainter& p, const QRectF& r) {
    const Frame f = frame(r);
    const QFont label_font = chart_style::font(-2, QFont::DemiBold);
    const QFont small_font = chart_style::font(-4);
    const QFontMetricsF lfm(label_font);
    const QFontMetricsF sfm(small_font);

    // Headings.
    if (heading_height() > 4) {
        const QRectF row(r.left(), r.top(), r.width(), heading_height() - 3);
        p.setFont(chart_style::font(-4, QFont::Bold));
        p.setPen(chart_style::muted_color());
        const QFontMetricsF hfm(p.font());
        const auto heading = [&](const QRectF& col, Qt::Alignment side, const QString& text) {
            p.drawText(QRectF(col.left(), row.top(), col.width(), row.height()), side | Qt::AlignVCenter,
                       hfm.elidedText(text.toUpper(), Qt::ElideRight, col.width() + 1));
        };
        heading(f.label, Qt::AlignLeft, heading_[0]);
        heading(f.track, Qt::AlignLeft, heading_[1]);
        if (!f.value.isEmpty())
            heading(f.value, Qt::AlignRight, heading_[2]);
        if (!f.note.isEmpty())
            heading(f.note, Qt::AlignRight, heading_[3]);
        p.setPen(QPen(chart_style::grid_color(), 1));
        p.drawLine(QPointF(r.left() + kRrowPad, row.bottom() + 1.5), QPointF(r.right() - kRrowPad, row.bottom() + 1.5));
    }

    // The shared axis runs behind the rows.
    if (scale_ == Scale::Shared) {
        const QRectF plot(f.track.left(), f.top, f.track.width(), f.row_h * rows_.size());
        const QVector<double> ticks =
            chart_ticks::nice_ticks(f.lo, f.hi, std::max(2, static_cast<int>(f.track.width() / 80))).values;
        chart_style::draw_value_axis(p, plot, ticks, f.lo, f.hi, Qt::Horizontal,
                                     [this](double v) { return format_value(v); });
        if (std::isfinite(reference_)) {
            const qreal x = std::round(f.track.left() + (reference_ - f.lo) / (f.hi - f.lo) * f.track.width()) + 0.5;
            p.setPen(QPen(chart_style::axis_text_color(), 1.25, Qt::DashLine));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            if (!reference_label_.isEmpty()) {
                p.setFont(small_font);
                p.drawText(QRectF(x + 4, plot.top(), 200, sfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                           reference_label_);
            }
        }
    }

    const QColor thin(colors::BORDER_BRIGHT());
    const QColor thick = chartkit::with_alpha(colors::chart_color(1), 0.55);
    for (int i = 0; i < rows_.size(); ++i) {
        const RangeRow& row = rows_.at(i);
        const qreal cy = f.top + (i + 0.5) * f.row_h;
        const auto cell = [&](const QRectF& col) { return QRectF(col.left(), cy - f.row_h / 2, col.width(), f.row_h); };

        // Label, with the sublabel only when both fit whole.
        p.setFont(label_font);
        p.setPen(chart_style::label_color());
        const QRectF lc = cell(f.label);
        p.drawText(lc, Qt::AlignLeft | Qt::AlignVCenter, lfm.elidedText(row.label, Qt::ElideRight, lc.width()));
        const qreal lw = lfm.horizontalAdvance(row.label);
        if (!row.sublabel.isEmpty() && lw + 6 + sfm.horizontalAdvance(row.sublabel) <= lc.width() + 1) {
            p.setFont(small_font);
            p.setPen(chart_style::muted_color());
            p.drawText(lc.adjusted(lw + 6, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, row.sublabel);
        }

        // Track.
        double lo = 0;
        double hi = 1;
        row_scale(f, row, &lo, &hi);
        const qreal x0 = f.track.left() + (scale_ == Scale::PerRow ? kRrowDot + 1 : 0);
        const qreal w = f.track.width() - (scale_ == Scale::PerRow ? 2 * (kRrowDot + 1) : 0);
        // Beyond a fixed axis a bar runs to the edge without its end mark; a dot stays at the edge.
        const auto inside = [&](double v) { return v >= lo && v <= hi; };
        const auto xmap = [&](double v) { return x0 + (std::clamp(v, lo, hi) - lo) / (hi - lo) * w; };
        if (std::isfinite(row.low) && std::isfinite(row.high)) {
            p.setPen(Qt::NoPen);
            p.setBrush(thin);
            const qreal a = xmap(row.low);
            const qreal b = xmap(row.high);
            p.drawRect(QRectF(a, cy - 1, std::max<qreal>(1, b - a), 2));
            if (inside(row.low))
                p.drawRect(QRectF(a - 0.5, cy - 4, 1.5, 8));
            if (inside(row.high))
                p.drawRect(QRectF(b - 1, cy - 4, 1.5, 8));
        }
        if (std::isfinite(row.box_low) && std::isfinite(row.box_high)) {
            p.setPen(Qt::NoPen);
            p.setBrush(thick);
            const qreal a = xmap(row.box_low);
            const qreal b = xmap(row.box_high);
            p.drawRect(QRectF(a, cy - 4, std::max<qreal>(2, b - a), 8));
        }
        if (std::isfinite(row.mid) && inside(row.mid)) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(colors::TEXT_SECONDARY()));
            p.drawRect(QRectF(xmap(row.mid) - 1, cy - 6, 2, 12));
        }
        if (std::isfinite(row.current)) {
            const QPointF c(xmap(row.current), cy);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(colors::BG_SURFACE()));
            p.drawEllipse(c, kRrowDot + 2, kRrowDot + 2);
            p.setBrush(tone_color(row.tone));
            p.drawEllipse(c, kRrowDot, kRrowDot);
        }

        if (!f.value.isEmpty()) {
            p.setFont(label_font);
            p.setPen(row.tone == RangeRow::Tone::Neutral || row.tone == RangeRow::Tone::Accent
                         ? chart_style::label_color()
                         : tone_color(row.tone));
            const QRectF vc = cell(f.value);
            p.drawText(vc, Qt::AlignRight | Qt::AlignVCenter,
                       lfm.elidedText(row.value_text, Qt::ElideRight, vc.width()));
        }
        if (!f.note.isEmpty()) {
            p.setFont(small_font);
            p.setPen(chart_style::axis_text_color());
            const QRectF nc = cell(f.note);
            p.drawText(nc, Qt::AlignRight | Qt::AlignVCenter, sfm.elidedText(row.note, Qt::ElideRight, nc.width()));
        }
    }
}

void RangeRows::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_ < 0 || hover_ >= rows_.size())
        return;
    const Frame f = frame(r);
    p.fillRect(QRectF(r.left(), f.top + hover_ * f.row_h, r.width(), f.row_h), colors::overlay_color(0.05));
}

int RangeRows::row_at(const QPointF& pos) const {
    const Frame f = frame(content_rect());
    if (pos.y() < f.top || f.row_h <= 0)
        return -1;
    const int i = static_cast<int>((pos.y() - f.top) / f.row_h);
    return i < rows_.size() ? i : -1;
}

void RangeRows::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    const int hit = row_at(e->position());
    if (hit != hover_) {
        hover_ = hit;
        setCursor(hit >= 0 && !rows_.at(hit).id.isEmpty() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    if (hit < 0) {
        hide_tip();
        return;
    }
    const RangeRow& row = rows_.at(hit);
    const auto text = [this, &row](double v) { return row.format ? row.format(v) : format_value(v); };
    const auto span = [&text](double a, double b) { return text(a) + QStringLiteral(" … ") + text(b); };
    QVector<QPair<QString, QString>> tip;
    if (!row.value_text.isEmpty())
        tip.append({value_name_.isEmpty() ? tr("Now") : value_name_, row.value_text});
    if (std::isfinite(row.mid))
        tip.append({tr("Median"), text(row.mid)});
    // A thick part alone is a plain bar: its length is the value above.
    const bool plain_bar = !std::isfinite(row.low) && !std::isfinite(row.high) && !std::isfinite(row.mid);
    if (std::isfinite(row.box_low) && std::isfinite(row.box_high) && (!plain_bar || !box_name_.isEmpty()))
        tip.append({box_name_.isEmpty() ? tr("Middle half") : box_name_, span(row.box_low, row.box_high)});
    if (std::isfinite(row.low) && std::isfinite(row.high))
        tip.append({line_name_.isEmpty() ? tr("Range") : line_name_, span(row.low, row.high)});
    tip += row.details;
    show_tip(e->position().toPoint(),
             chart_style::tooltip_html(
                 row.sublabel.isEmpty() ? row.label : row.label + QStringLiteral("  ") + row.sublabel, tip));
}

void RangeRows::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && chart_visible()) {
        const int hit = row_at(e->position());
        if (hit >= 0 && !rows_.at(hit).id.isEmpty())
            emit row_clicked(QString(rows_.at(hit).id)); // a copy: a slot may refill the rows
    }
    PaintedChart::mouseReleaseEvent(e);
}

void RangeRows::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && chart_visible()) {
        const int hit = row_at(e->position());
        if (hit >= 0 && !rows_.at(hit).id.isEmpty())
            emit row_double_clicked(QString(rows_.at(hit).id));
    }
    PaintedChart::mouseDoubleClickEvent(e);
}

void RangeRows::changeEvent(QEvent* e) {
    PaintedChart::changeEvent(e);
    if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)
        updateGeometry();
}

void RangeRows::on_hover_left() {
    hover_ = -1;
    unsetCursor();
}

} // namespace fincept::ui

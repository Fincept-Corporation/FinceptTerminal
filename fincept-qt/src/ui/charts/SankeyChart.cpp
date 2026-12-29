#include "ui/charts/SankeyChart.h"

#include "ui/theme/Theme.h"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui {

namespace {

constexpr qreal kSankNodeW = 11;
constexpr qreal kSankTextGap = 7;
constexpr qreal kSankMinNode = 2;
constexpr int kSankRelaxRounds = 8;

QFont sank_label_font() {
    return chart_style::font(-3, QFont::DemiBold);
}
QFont sank_note_font() {
    return chart_style::font(-4);
}

/// Pushes the boxes of one column apart (their order stays) and keeps them inside [top, bottom].
void sank_settle(QVector<QRectF>& boxes, const QVector<int>& column, qreal top, qreal bottom, qreal gap) {
    qreal y = top;
    for (int n : column) {
        if (boxes.at(n).top() < y)
            boxes[n].moveTop(y);
        y = boxes.at(n).bottom() + gap;
    }
    y = bottom;
    for (auto it = column.crbegin(); it != column.crend(); ++it) {
        if (boxes.at(*it).bottom() > y)
            boxes[*it].moveBottom(y);
        y = boxes.at(*it).top() - gap;
    }
}

} // namespace

SankeyChart::SankeyChart(QWidget* parent) : PaintedChart(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void SankeyChart::set_flow(const QVector<SankeyNode>& nodes, const QVector<SankeyLink>& links) {
    nodes_ = nodes;
    links_.clear();
    for (const SankeyLink& l : links) {
        const bool known = l.from >= 0 && l.from < nodes_.size() && l.to >= 0 && l.to < nodes_.size();
        // Only forward flows: a band back to an earlier column cannot be drawn on one scale.
        if (known && std::isfinite(l.value) && l.value > 0 && nodes_.at(l.from).column < nodes_.at(l.to).column)
            links_.append(l);
    }
    hover_node_ = hover_link_ = -1;
    laid_out_ = false;
    QStringList said;
    for (int i = 0; i < nodes_.size(); ++i) {
        const double v = node_value(i);
        if (v > 0)
            said.append(nodes_.at(i).label + QStringLiteral(": ") + format_value(v) +
                        (nodes_.at(i).note.isEmpty() ? QString()
                                                     : QStringLiteral(" (") + nodes_.at(i).note + QLatin1Char(')')));
    }
    setAccessibleDescription(said.join(QLatin1Char('\n')));
    invalidate();
}

void SankeyChart::clear() {
    set_flow({}, {});
}

double SankeyChart::node_value(int node) const {
    double in = 0;
    double out = 0;
    for (const SankeyLink& l : links_) {
        if (l.to == node)
            in += l.value;
        if (l.from == node)
            out += l.value;
    }
    return std::max(in, out);
}

QColor SankeyChart::node_color(int node) const {
    const SankeyNode& n = nodes_.at(node);
    return chartkit::role_color(n.role, n.palette_index);
}

void SankeyChart::ensure_layout(const QRectF& r) {
    if (laid_out_ && laid_for_ == r)
        return;
    boxes_.fill(QRectF(), nodes_.size());
    text_.fill(QRectF(), nodes_.size());
    beside_.fill(false, nodes_.size());
    bands_.fill(Band(), links_.size());
    laid_for_ = r;
    laid_out_ = true;
    if (links_.isEmpty())
        return;

    const QFontMetricsF lfm(sank_label_font());
    const QFontMetricsF nfm(sank_note_font());
    const qreal text_h = lfm.height() + nfm.height();

    int last = 0;
    for (const SankeyLink& l : std::as_const(links_))
        last = std::max({last, nodes_.at(l.from).column, nodes_.at(l.to).column});
    QVector<QVector<int>> columns(last + 1);
    QVector<double> value(nodes_.size(), 0);
    QVector<bool> leaves(nodes_.size(), false); // something flows out of it
    for (const SankeyLink& l : std::as_const(links_))
        leaves[l.from] = true;
    for (int i = 0; i < nodes_.size(); ++i) {
        value[i] = node_value(i);
        beside_[i] = !leaves.at(i);
        if (value.at(i) > 0)
            columns[nodes_.at(i).column].append(i);
    }

    // Room for the text right of the last column.
    qreal margin = 0;
    for (int i : std::as_const(columns[last])) {
        const QString amount = format_value(value.at(i));
        const QString second = nodes_.at(i).note.isEmpty() ? amount : amount + QStringLiteral("  ") + nodes_.at(i).note;
        margin = std::max({margin, lfm.horizontalAdvance(nodes_.at(i).label), nfm.horizontalAdvance(second)});
    }
    margin = std::min(margin + kSankTextGap + 4, r.width() * 0.3);

    const qreal top = r.top() + text_h + 6; // the text of a node with outflow sits above it
    const qreal bottom = r.bottom() - 6;
    const qreal gap = text_h + 8;
    double scale = -1;
    for (const auto& column : std::as_const(columns)) {
        double total = 0;
        for (int n : column)
            total += value.at(n);
        if (total <= 0)
            continue;
        const qreal room = std::max<qreal>(20, bottom - top - gap * (column.size() - 1));
        const double s = room / total;
        scale = scale < 0 ? s : std::min(scale, s);
    }

    const qreal left = r.left() + 8;
    const qreal step = last > 0 ? (r.width() - 8 - margin - kSankNodeW) / last : 0;
    for (int c = 0; c <= last; ++c) {
        qreal y = top;
        for (int n : std::as_const(columns[c])) {
            const qreal h = std::max(kSankMinNode, value.at(n) * scale);
            boxes_[n] = QRectF(left + c * step, y, kSankNodeW, h);
            y += h + gap;
        }
    }

    // Each node drifts towards the middle of what it is connected to; the order in a column stays.
    for (int round = 0; round < kSankRelaxRounds; ++round) {
        const bool forward = round % 2 == 0;
        for (int k = 0; k <= last; ++k) {
            const int c = forward ? k : last - k;
            for (int n : std::as_const(columns[c])) {
                double pull = 0;
                double weight = 0;
                for (const SankeyLink& l : std::as_const(links_)) {
                    const int other = forward ? (l.to == n ? l.from : -1) : (l.from == n ? l.to : -1);
                    if (other < 0)
                        continue;
                    pull += boxes_.at(other).center().y() * l.value;
                    weight += l.value;
                }
                if (weight > 0)
                    boxes_[n].moveCenter(QPointF(boxes_.at(n).center().x(), pull / weight));
            }
            sank_settle(boxes_, columns.at(c), top, bottom, gap);
        }
    }

    // Bands leave and arrive in the vertical order of their other ends, so they do not cross at a node.
    QVector<qreal> from_y(links_.size(), 0);
    QVector<qreal> to_y(links_.size(), 0);
    for (int n = 0; n < nodes_.size(); ++n) {
        QVector<int> out;
        QVector<int> in;
        for (int i = 0; i < links_.size(); ++i) {
            if (links_.at(i).from == n)
                out.append(i);
            if (links_.at(i).to == n)
                in.append(i);
        }
        std::stable_sort(out.begin(), out.end(), [this](int a, int b) {
            return boxes_.at(links_.at(a).to).center().y() < boxes_.at(links_.at(b).to).center().y();
        });
        std::stable_sort(in.begin(), in.end(), [this](int a, int b) {
            return boxes_.at(links_.at(a).from).center().y() < boxes_.at(links_.at(b).from).center().y();
        });
        qreal y = boxes_.at(n).top();
        for (int i : std::as_const(out)) {
            from_y[i] = y;
            y += links_.at(i).value * scale;
        }
        y = boxes_.at(n).top();
        for (int i : std::as_const(in)) {
            to_y[i] = y;
            y += links_.at(i).value * scale;
        }
    }
    for (int i = 0; i < links_.size(); ++i) {
        const qreal h = std::max<qreal>(1, links_.at(i).value * scale);
        const qreal x0 = boxes_.at(links_.at(i).from).right();
        const qreal x1 = boxes_.at(links_.at(i).to).left();
        const qreal mid = (x0 + x1) / 2;
        QPainterPath path(QPointF(x0, from_y.at(i)));
        path.cubicTo(mid, from_y.at(i), mid, to_y.at(i), x1, to_y.at(i));
        path.lineTo(x1, to_y.at(i) + h);
        path.cubicTo(mid, to_y.at(i) + h, mid, from_y.at(i) + h, x0, from_y.at(i) + h);
        path.closeSubpath();
        bands_[i] = {path, h};
    }

    for (int n = 0; n < nodes_.size(); ++n) {
        if (boxes_.at(n).isEmpty())
            continue;
        const QRectF& b = boxes_.at(n);
        if (beside_.at(n)) {
            const qreal room = nodes_.at(n).column == last ? margin - kSankTextGap
                                                           : std::max<qreal>(20, step - kSankNodeW - 2 * kSankTextGap);
            text_[n] = QRectF(b.right() + kSankTextGap, b.center().y() - text_h / 2, room, text_h);
        } else {
            const qreal room = std::max<qreal>(40, step - 10);
            text_[n] = QRectF(b.left(), b.top() - text_h - 3, room, text_h);
        }
    }
}

void SankeyChart::draw_node(QPainter& p, int node) const {
    p.fillRect(boxes_.at(node), node_color(node));
}

/// Text with a thin edge in the colour of the card: a band may run under it.
static void sank_draw_edged(QPainter& p, const QRectF& at, const QFont& font, const QColor& ink, const QString& text) {
    const QFontMetricsF fm(font);
    QPainterPath shape;
    shape.addText(QPointF(at.left(), at.center().y() - fm.height() / 2 + fm.ascent()), font, text);
    p.strokePath(shape, QPen(QColor(colors::BG_SURFACE()), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setFont(font);
    p.setPen(ink);
    p.drawText(at, Qt::AlignLeft | Qt::AlignVCenter, text);
}

void SankeyChart::draw_text(QPainter& p, int node) const {
    const QRectF& at = text_.at(node);
    if (at.isEmpty())
        return;
    const SankeyNode& n = nodes_.at(node);
    const QFont lf = sank_label_font();
    const QFont nf = sank_note_font();
    const QFontMetricsF lfm(lf);
    const QFontMetricsF nfm(nf);
    sank_draw_edged(p, QRectF(at.left(), at.top(), at.width(), lfm.height()), lf, chart_style::label_color(),
                    lfm.elidedText(n.label, Qt::ElideRight, at.width()));
    const QString amount = format_value(node_value(node));
    const QRectF second(at.left(), at.top() + lfm.height(), at.width(), nfm.height());
    sank_draw_edged(p, second, nf, chart_style::axis_text_color(), nfm.elidedText(amount, Qt::ElideRight, at.width()));
    const qreal used = nfm.horizontalAdvance(amount + QStringLiteral("  "));
    if (!n.note.isEmpty() && used + nfm.horizontalAdvance(n.note) <= at.width() + 1) {
        sank_draw_edged(p, second.adjusted(used, 0, 0, 0), nf, chart_style::muted_color(), n.note);
    }
}

void SankeyChart::paint_chart(QPainter& p, const QRectF& r) {
    ensure_layout(r);
    p.setPen(Qt::NoPen);
    for (int i = 0; i < links_.size(); ++i)
        p.fillPath(bands_.at(i).path, chartkit::with_alpha(node_color(links_.at(i).to), 0.30));
    for (int n = 0; n < nodes_.size(); ++n) {
        if (!boxes_.at(n).isEmpty())
            draw_node(p, n);
    }
    for (int n = 0; n < nodes_.size(); ++n)
        draw_text(p, n);
}

void SankeyChart::paint_overlay(QPainter& p, const QRectF& r) {
    if (hover_node_ < 0 && hover_link_ < 0)
        return;
    ensure_layout(r);
    p.fillRect(r, chartkit::with_alpha(QColor(colors::BG_SURFACE()), 0.62));
    QVector<bool> linked(nodes_.size(), false);
    p.setPen(Qt::NoPen);
    for (int i = 0; i < links_.size(); ++i) {
        const SankeyLink& l = links_.at(i);
        if (i != hover_link_ && l.from != hover_node_ && l.to != hover_node_)
            continue;
        linked[l.from] = linked[l.to] = true;
        p.fillPath(bands_.at(i).path, chartkit::with_alpha(node_color(l.to), 0.55));
    }
    if (hover_node_ >= 0)
        linked[hover_node_] = true;
    for (int n = 0; n < nodes_.size(); ++n) {
        if (linked.at(n) && !boxes_.at(n).isEmpty()) {
            draw_node(p, n);
            draw_text(p, n);
        }
    }
}

bool SankeyChart::hit(const QPointF& pos, int* node, int* link) const {
    *node = *link = -1;
    for (int n = 0; n < boxes_.size(); ++n) {
        if (boxes_.at(n).isEmpty())
            continue;
        // A thin node is hard to hit: its text counts as well.
        if (boxes_.at(n).adjusted(-4, -3, 4, 3).contains(pos) || text_.at(n).contains(pos)) {
            *node = n;
            return true;
        }
    }
    for (int i = 0; i < bands_.size(); ++i) {
        if (bands_.at(i).path.contains(pos)) {
            *link = i;
            return true;
        }
    }
    return false;
}

void SankeyChart::mouseMoveEvent(QMouseEvent* e) {
    if (!chart_visible())
        return;
    ensure_layout(content_rect());
    int node = -1;
    int link = -1;
    hit(e->position(), &node, &link);
    if (node != hover_node_ || link != hover_link_) {
        hover_node_ = node;
        hover_link_ = link;
        setCursor(node >= 0 && !nodes_.at(node).id.isEmpty() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    const auto share = [](double part, double whole) {
        return whole > 0 ? chart_style::percent_text(100.0 * part / whole, 1, false) : QStringLiteral("-");
    };
    if (link >= 0) {
        const SankeyLink& l = links_.at(link);
        const SankeyNode& a = nodes_.at(l.from);
        const SankeyNode& b = nodes_.at(l.to);
        show_tip(e->position().toPoint(),
                 chart_style::tooltip_html(a.label + QStringLiteral(" → ") + b.label,
                                           {{tr("Amount"), format_value(l.value)},
                                            {tr("Share of %1").arg(a.label), share(l.value, node_value(l.from))}}));
    } else if (node >= 0) {
        const double whole = node_value(node);
        QVector<QPair<QString, QString>> rows{{tr("Amount"), format_value(whole)}};
        for (const SankeyLink& l : std::as_const(links_)) {
            if (l.from == node)
                rows.append({QStringLiteral("→ ") + nodes_.at(l.to).label,
                             format_value(l.value) + QStringLiteral("  ") + share(l.value, whole)});
        }
        for (const SankeyLink& l : std::as_const(links_)) {
            if (l.to == node)
                rows.append({QStringLiteral("← ") + nodes_.at(l.from).label,
                             format_value(l.value) + QStringLiteral("  ") + share(l.value, whole)});
        }
        show_tip(e->position().toPoint(), chart_style::tooltip_html(nodes_.at(node).label, rows));
    } else {
        hide_tip();
    }
}

void SankeyChart::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && chart_visible()) {
        ensure_layout(content_rect());
        int node = -1;
        int link = -1;
        if (hit(e->position(), &node, &link) && node >= 0 && !nodes_.at(node).id.isEmpty())
            emit node_clicked(QString(nodes_.at(node).id)); // a copy: a slot may refill the chart
    }
    PaintedChart::mouseReleaseEvent(e);
}

void SankeyChart::resizeEvent(QResizeEvent* e) {
    laid_out_ = false;
    PaintedChart::resizeEvent(e);
}

void SankeyChart::on_hover_left() {
    hover_node_ = hover_link_ = -1;
    unsetCursor();
}

} // namespace fincept::ui

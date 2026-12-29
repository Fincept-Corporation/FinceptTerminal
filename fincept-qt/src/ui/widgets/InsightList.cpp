#include "ui/widgets/InsightList.h"

#include "ui/theme/Theme.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::ui {

namespace {

constexpr qreal kInslistPadX = 12;
constexpr qreal kInslistPadY = 7;

QFont inslist_head_font() {
    return fonts::font(-1, QFont::DemiBold);
}
QFont inslist_detail_font() {
    return fonts::font(-3);
}

QColor inslist_color(Insight::Tone tone) {
    switch (tone) {
        case Insight::Tone::Good:
            return QColor(colors::SUCCESS());
        case Insight::Tone::Bad:
            return QColor(colors::DANGER());
        case Insight::Tone::Caution:
            return QColor(colors::WARNING());
        case Insight::Tone::Up:
            return QColor(colors::POSITIVE());
        case Insight::Tone::Down:
            return QColor(colors::NEGATIVE());
        case Insight::Tone::Neutral:
            break;
    }
    return QColor(colors::TEXT_TERTIARY());
}

/// The shape says it too, so the line reads without its colour: triangle up / down for direction,
/// tick / cross for good / bad, a triangle with a bar for caution, a square for a plain fact.
void inslist_glyph(QPainter& p, const QRectF& r, Insight::Tone tone) {
    const QColor c = inslist_color(tone);
    const QPointF m = r.center();
    const qreal h = r.height() / 2;
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    switch (tone) {
        case Insight::Tone::Up:
            p.drawPolygon(QPolygonF({{m.x(), m.y() - h}, {m.x() + h, m.y() + h * 0.8}, {m.x() - h, m.y() + h * 0.8}}));
            return;
        case Insight::Tone::Down:
            p.drawPolygon(QPolygonF({{m.x(), m.y() + h}, {m.x() + h, m.y() - h * 0.8}, {m.x() - h, m.y() - h * 0.8}}));
            return;
        case Insight::Tone::Good:
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(c, 2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            p.drawPolyline(
                QPolygonF({{m.x() - h, m.y()}, {m.x() - h * 0.2, m.y() + h * 0.8}, {m.x() + h, m.y() - h * 0.8}}));
            return;
        case Insight::Tone::Bad:
            p.setPen(QPen(c, 2, Qt::SolidLine, Qt::SquareCap));
            p.drawLine(QPointF(m.x() - h * 0.8, m.y() - h * 0.8), QPointF(m.x() + h * 0.8, m.y() + h * 0.8));
            p.drawLine(QPointF(m.x() - h * 0.8, m.y() + h * 0.8), QPointF(m.x() + h * 0.8, m.y() - h * 0.8));
            return;
        case Insight::Tone::Caution:
            p.drawPolygon(QPolygonF({{m.x(), m.y() - h}, {m.x() + h, m.y() + h}, {m.x() - h, m.y() + h}}));
            p.setBrush(QColor(colors::BG_SURFACE()));
            p.drawRect(QRectF(m.x() - 0.75, m.y() - h * 0.25, 1.5, h * 0.65));
            p.drawRect(QRectF(m.x() - 0.75, m.y() + h * 0.6, 1.5, 1.5));
            return;
        case Insight::Tone::Neutral:
            break;
    }
    p.drawRect(QRectF(m.x() - h * 0.55, m.y() - h * 0.55, h * 1.1, h * 1.1));
}

} // namespace

InsightList::InsightList(QWidget* parent) : QWidget(parent) {
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setMouseTracking(true);
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this, [this]() { refresh(); });
}

void InsightList::set_insights(const QVector<Insight>& insights) {
    insights_ = insights;
    std::stable_sort(insights_.begin(), insights_.end(),
                     [](const Insight& a, const Insight& b) { return a.weight > b.weight; });
    hover_ = -1;
    QStringList said;
    for (int i = 0; i < insights_.size() && i < max_items_; ++i) {
        const Insight& it = insights_.at(i);
        said.append(it.detail.isEmpty() ? it.headline : it.headline + QStringLiteral(" — ") + it.detail);
    }
    setAccessibleDescription(said.isEmpty() ? empty_text_ : said.join(QLatin1Char('\n')));
    refresh();
}

void InsightList::set_max_items(int n) {
    max_items_ = std::max(1, n);
    refresh();
}

void InsightList::set_empty_text(const QString& text) {
    empty_text_ = text;
    if (insights_.isEmpty())
        setAccessibleDescription(empty_text_);
    refresh();
}

void InsightList::refresh() {
    updateGeometry();
    update();
}

qreal InsightList::lay_out(qreal width, QVector<Line>* lines) const {
    const QFontMetricsF hf(inslist_head_font());
    const QFontMetricsF df(inslist_detail_font());
    const qreal glyph = std::round(hf.capHeight()) + 10;
    const qreal text_w = std::max<qreal>(40, width - 2 * kInslistPadX - glyph);
    qreal y = 0;
    const int n = std::min(static_cast<int>(insights_.size()), max_items_);
    if (n == 0) {
        if (empty_text_.isEmpty())
            return 0;
        const QRectF b = df.boundingRect(QRectF(0, 0, width - 2 * kInslistPadX, 10000), Qt::TextWordWrap, empty_text_);
        return b.height() + 2 * kInslistPadY;
    }
    for (int i = 0; i < n; ++i) {
        const Insight& it = insights_.at(i);
        Line l;
        l.item = i;
        const qreal x = kInslistPadX + glyph;
        const QRectF hb = hf.boundingRect(QRectF(0, 0, text_w, 10000), Qt::TextWordWrap, it.headline);
        l.head = QRectF(x, y + kInslistPadY, text_w, std::ceil(hb.height()));
        qreal bottom = l.head.bottom();
        if (!it.detail.isEmpty()) {
            const QRectF db = df.boundingRect(QRectF(0, 0, text_w, 10000), Qt::TextWordWrap, it.detail);
            l.detail = QRectF(x, bottom + 2, text_w, std::ceil(db.height()));
            bottom = l.detail.bottom();
        }
        l.box = QRectF(0, y, width, bottom + kInslistPadY - y);
        y = l.box.bottom();
        if (lines)
            lines->append(l);
    }
    return y;
}

int InsightList::heightForWidth(int width) const {
    return static_cast<int>(std::ceil(lay_out(width, nullptr)));
}

QSize InsightList::sizeHint() const {
    return {360, heightForWidth(360)};
}

QSize InsightList::minimumSizeHint() const {
    const qreal line = QFontMetricsF(inslist_head_font()).height() + 2 * kInslistPadY;
    return {200, static_cast<int>(std::ceil(line))};
}

void InsightList::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QVector<Line> lines;
    lay_out(width(), &lines);
    if (lines.isEmpty()) {
        p.setFont(inslist_detail_font());
        p.setPen(QColor(colors::TEXT_TERTIARY()));
        p.drawText(QRectF(kInslistPadX, kInslistPadY, width() - 2 * kInslistPadX, height() - 2 * kInslistPadY),
                   Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, empty_text_);
        return;
    }
    const QFont hfont = inslist_head_font();
    const QFont dfont = inslist_detail_font();
    const qreal cap = std::round(QFontMetricsF(hfont).capHeight());
    const qreal asc = QFontMetricsF(hfont).ascent();
    for (const Line& l : std::as_const(lines)) {
        const Insight& it = insights_.at(l.item);
        if (l.item == hover_ && !it.link.isEmpty())
            p.fillRect(l.box, QColor(colors::BG_HOVER()));
        if (l.item > 0) {
            p.setPen(QPen(QColor(colors::BORDER_DIM()), 1));
            p.drawLine(QPointF(kInslistPadX, l.box.top() + 0.5), QPointF(width() - kInslistPadX, l.box.top() + 0.5));
        }
        inslist_glyph(p, QRectF(kInslistPadX, l.head.top() + asc - cap, cap, cap), it.tone);
        p.setFont(hfont);
        p.setPen(QColor(colors::TEXT_PRIMARY()));
        p.drawText(l.head, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, it.headline);
        if (!l.detail.isEmpty()) {
            p.setFont(dfont);
            p.setPen(QColor(colors::TEXT_TERTIARY()));
            p.drawText(l.detail, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, it.detail);
        }
    }
}

int InsightList::item_at(const QPointF& pos) const {
    QVector<Line> lines;
    lay_out(width(), &lines);
    for (const Line& l : std::as_const(lines)) {
        if (l.box.contains(pos))
            return l.item;
    }
    return -1;
}

void InsightList::mouseMoveEvent(QMouseEvent* e) {
    const int hit = item_at(e->position());
    if (hit != hover_) {
        hover_ = hit;
        setCursor(hit >= 0 && !insights_.at(hit).link.isEmpty() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(e);
}

void InsightList::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        const int hit = item_at(e->position());
        if (hit >= 0 && !insights_.at(hit).link.isEmpty())
            emit link_clicked(QString(insights_.at(hit).link)); // a copy: a slot may refill the list
    }
    QWidget::mouseReleaseEvent(e);
}

void InsightList::leaveEvent(QEvent* e) {
    hover_ = -1;
    unsetCursor();
    update();
    QWidget::leaveEvent(e);
}

void InsightList::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)
        refresh();
}

} // namespace fincept::ui

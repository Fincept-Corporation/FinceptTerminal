// EquityChart.cpp — Qt Charts candlestick chart with overlays.
//
// Ported from QPainter-based rendering to Qt Charts, matching the CryptoChart
// implementation pattern. This gives EquityChart the same overlay
// infrastructure (indicators, crosshair, hover tooltips).
//
// What this widget does on top of stock Qt Charts:
//  * Crosshair on hover (vertical + horizontal lines through the cursor)
//  * OHLC tooltip in the top-left, updated to the candle under the cursor
//  * Right-edge price tag at the cursor's price (snaps to grid)
//  * Bottom-edge time tag at the cursor's time
//  * Always-visible "last price" tag pinned to the right axis at the
//    most recent close -- colour-coded green/red by the latest direction
//  * Time-axis label format auto-scales with the timeframe
//    (HH:mm / MMM dd HH:mm / MMM dd / MMM yy)
//  * Generous bottom margin so the time-axis labels stop being clipped
//  * Mouse wheel = zoom price axis; drag = pan

#include "screens/equity_trading/EquityChart.h"

#include "ui/charts/CandleData.h"
#include "ui/charts/ChartOverlayManager.h"
#include "ui/charts/HorizontalLineLayer.h"
#include "ui/charts/IndicatorPicker.h"
#include "ui/charts/layers/BollingerLayer.h"
#include "ui/charts/layers/EmaLayer.h"
#include "ui/charts/layers/PivotLayer.h"
#include "ui/charts/layers/SupportResistanceLayer.h"
#include "ui/charts/layers/VwapLayer.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCandlestickSeries>
#include <QCandlestickSet>
#include <QChart>
#include <QChartView>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDateTimeAxis>
#include <QEnterEvent>
#include <QFont>
#include <QGraphicsEllipseItem>
#include <QGraphicsLayout>
#include <QGraphicsLineItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineSeries>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QStyle>
#include <QToolTip>
#include <QVBoxLayout>
#include <QValueAxis>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

using namespace fincept::ui;

namespace fincept::screens::equity {

constexpr const char* EquityChart::TF_LABELS[];

namespace {

// A bare chart price (no unit, as quoted — the chart is in the instrument's
// currency): locale digits / grouping, decimals from the magnitude, so a
// sub-unit price (0.0345) is not cut to "0.03".
QString chart_px(double v) {
    return fincept::ui::formatting::price(v);
}

// Maps a timeframe label to its slot duration in milliseconds. Used to
// extend the time axis by one slot when there is only one candle (otherwise
// QCandlestickSeries renders bars as hairlines) and to pick the time-axis
// label format.
qint64 tf_slot_ms(const QString& tf) {
    if (tf == QLatin1String("1m"))
        return 60'000;
    if (tf == QLatin1String("5m"))
        return 5LL * 60'000;
    if (tf == QLatin1String("15m"))
        return 15LL * 60'000;
    if (tf == QLatin1String("1h"))
        return 60LL * 60'000;
    if (tf == QLatin1String("1d"))
        return 24LL * 60 * 60'000;
    if (tf == QLatin1String("1w"))
        return 7LL * 24 * 60 * 60'000;
    return 60'000;
}

// Choose a time-axis label format that fits the chart's time span without
// overlapping ticks. Driven by total span, not just the timeframe, so a
// 120-bar 1d chart shows months/years rather than redundant day labels.
QString time_format_for(qint64 span_ms) {
    constexpr qint64 kHour = 60LL * 60 * 1000;
    constexpr qint64 kDay = 24 * kHour;
    if (span_ms <= 6 * kHour)
        return QStringLiteral("HH:mm");
    if (span_ms <= 3 * kDay)
        return QStringLiteral("MMM dd HH:mm");
    if (span_ms <= 90 * kDay)
        return QStringLiteral("MMM dd");
    return QStringLiteral("MMM yy");
}

// Pixel clamps for the candle body. Qt derives the body width from the candle
// time period in DOMAIN units (qtcharts candlestick.cpp: `columnWidth =
// m_timePeriod`), so a chart holding only a handful of candles stretches every
// body across the plot (#338). The minimum keeps a full 120-bar chart from
// collapsing into hairlines.
constexpr qreal kMaxCandlePx = 18.0;
constexpr qreal kMinCandlePx = 2.0;

// One wheel notch.
constexpr double kZoomInFactor = 0.85;
constexpr double kZoomOutFactor = 1.0 / kZoomInFactor;

QFont scene_font() {
    return fonts::font(-2, QFont::DemiBold);
}

// EMA overlays take a chart-series colour by period: 9 → accent, 21 → gain
// green, 50 → info blue, anything else → loss red.
QColor ema_color(int period) {
    const int slot = (period == 9) ? 0 : (period == 21) ? 2 : (period == 50) ? 4 : 3;
    return colors::series(slot);
}

} // namespace

// -- HoverEquityChartView ----------------------------------------------------
// Custom QChartView that forwards mouse-move events to the parent EquityChart
// so the crosshair / OHLC tooltip can update without subclassing the chart
// itself. Also enables wheel-zoom on the price axis and drag-pan.
class HoverEquityChartView : public QChartView {
  public:
    HoverEquityChartView(QChart* chart, EquityChart* host) : QChartView(chart), host_(host) {
        setMouseTracking(true);
        setRenderHint(QPainter::Antialiasing, true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setRubberBand(QChartView::NoRubberBand);
        setDragMode(QGraphicsView::NoDrag);
    }

  protected:
    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragging_ && host_) {
            const int dx = e->pos().x() - drag_pos_.x();
            drag_pos_ = e->pos();
            host_->pan_time_pixels(dx);
        } else if (host_ && chart()) {
            const QPointF chart_pos = chart()->mapToValue(e->pos());
            host_->on_hover_position(chart_pos, e->pos());
        }
        QChartView::mouseMoveEvent(e);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            dragging_ = true;
            drag_pos_ = e->pos();
            setCursor(Qt::ClosedHandCursor);
            if (host_)
                host_->on_hover_leave(); // crosshair off while dragging
        }
        QChartView::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && dragging_) {
            dragging_ = false;
            unsetCursor();
        }
        QChartView::mouseReleaseEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (host_)
            host_->reset_view();
        e->accept();
    }
    void leaveEvent(QEvent* e) override {
        if (host_)
            host_->on_hover_leave();
        QChartView::leaveEvent(e);
    }
    void wheelEvent(QWheelEvent* e) override {
        if (!chart() || !host_) {
            QChartView::wheelEvent(e);
            return;
        }
        const double factor = (e->angleDelta().y() > 0) ? kZoomInFactor : kZoomOutFactor;

        // Ctrl+wheel keeps the old behaviour (scale the price axis); a plain
        // wheel zooms time so the chart can be scrolled at all (#338).
        if (e->modifiers().testFlag(Qt::ControlModifier)) {
            if (auto* y = host_->price_axis_) {
                const double mid = (y->min() + y->max()) / 2.0;
                const double span = (y->max() - y->min()) * factor;
                y->setRange(mid - span / 2.0, mid + span / 2.0);
            }
        } else {
            const QPointF anchor = chart()->mapToValue(e->position());
            host_->zoom_time(factor, static_cast<qint64>(anchor.x()));
        }
        e->accept();
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (host_ && chart()) {
            const QPointF v = chart()->mapToValue(e->pos());
            host_->show_trade_menu(v.y(), e->globalPos());
            e->accept();
            return;
        }
        QChartView::contextMenuEvent(e);
    }

  private:
    EquityChart* host_ = nullptr;
    bool dragging_ = false;
    QPoint drag_pos_;
};

// -- EquityChart -------------------------------------------------------------

EquityChart::EquityChart(QWidget* parent) : QWidget(parent) {
    setObjectName("eqChart");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // -- Header with TF toggles ----------------------------------------------
    auto* header = new QWidget(this);
    header->setObjectName("eqChartHeader");
    auto* h_layout = new QHBoxLayout(header);
    h_layout->setContentsMargins(10, 4, 10, 4);
    h_layout->setSpacing(2);

    title_label_ = new QLabel(tr("CHART"));
    title_label_->setObjectName("eqChartTitle");
    h_layout->addWidget(title_label_);
    h_layout->addSpacing(8);

    for (int i = 0; i < 6; ++i) {
        tf_buttons_[i] = new QPushButton(TF_LABELS[i]);
        tf_buttons_[i]->setObjectName("eqTfBtn");
        tf_buttons_[i]->setCursor(Qt::PointingHandCursor);
        tf_buttons_[i]->setFocusPolicy(Qt::NoFocus);
        if (i == active_tf_)
            tf_buttons_[i]->setProperty("active", true);
        connect(tf_buttons_[i], &QPushButton::clicked, this, [this, i]() { set_active_tf(i); });
        h_layout->addWidget(tf_buttons_[i]);
    }
    h_layout->addStretch();
    layout->addWidget(header);

    // -- Chart proper --------------------------------------------------------
    chart_ = new QChart;
    chart_->setBackgroundBrush(QBrush(QColor(colors::BG_SURFACE())));
    chart_->setBackgroundPen(QPen(Qt::NoPen));
    chart_->setPlotAreaBackgroundBrush(QBrush(QColor(colors::BG_BASE())));
    chart_->setPlotAreaBackgroundVisible(true);
    chart_->legend()->hide();
    // Generous bottom + right margins so axis labels are NEVER clipped.
    // Right margin = 72 px gives the price-axis labels and the right-edge
    // hover/last-price tags room for "99999.99" without bleeding into the
    // plot. Bottom = 36 px fits "MMM dd HH:mm" comfortably.
    chart_->setMargins(QMargins(6, 6, 72, 36));
    if (auto* l = chart_->layout())
        l->setContentsMargins(0, 0, 0, 0);

    series_ = new QCandlestickSeries;
    series_->setIncreasingColor(QColor(colors::POSITIVE()));
    series_->setDecreasingColor(QColor(colors::NEGATIVE()));
    series_->setBodyWidth(0.78);
    series_->setMaximumColumnWidth(kMaxCandlePx);
    series_->setMinimumColumnWidth(kMinCandlePx);
    series_->setPen(QPen(Qt::NoPen)); // no outline on body
    series_->setCapsVisible(false);
    chart_->addSeries(series_);

    time_axis_ = new QDateTimeAxis;
    time_axis_->setFormat(QStringLiteral("HH:mm"));
    time_axis_->setLabelsColor(QColor(colors::TEXT_SECONDARY()));
    time_axis_->setLabelsFont(scene_font());
    time_axis_->setGridLineColor(QColor(colors::BORDER_DIM()));
    time_axis_->setMinorGridLineColor(QColor(colors::BG_RAISED()));
    time_axis_->setLinePenColor(QColor(colors::BORDER_DIM()));
    time_axis_->setTickCount(6);
    chart_->addAxis(time_axis_, Qt::AlignBottom);
    series_->attachAxis(time_axis_);

    price_axis_ = new QValueAxis;
    price_axis_->setLabelsColor(QColor(colors::TEXT_SECONDARY()));
    price_axis_->setLabelsFont(scene_font());
    price_axis_->setGridLineColor(QColor(colors::BORDER_DIM()));
    price_axis_->setMinorGridLineColor(QColor(colors::BG_RAISED()));
    price_axis_->setLinePenColor(QColor(colors::BORDER_DIM()));
    price_axis_->setLabelFormat(QStringLiteral("%.2f"));
    price_axis_->setTickCount(6);
    chart_->addAxis(price_axis_, Qt::AlignRight);
    series_->attachAxis(price_axis_);

    // -- Last-price line (horizontal) ----------------------------------------
    last_price_line_ = new QLineSeries;
    last_price_line_->setUseOpenGL(false);
    QPen last_pen;
    last_pen.setColor(QColor(colors::AMBER()));
    last_pen.setStyle(Qt::DashLine);
    last_pen.setWidthF(1.0);
    last_price_line_->setPen(last_pen);
    chart_->addSeries(last_price_line_);
    last_price_line_->attachAxis(time_axis_);
    last_price_line_->attachAxis(price_axis_);

    // -- Chart view ----------------------------------------------------------
    chart_view_ = new HoverEquityChartView(chart_, this);
    layout->addWidget(chart_view_, 1);

    // -- Scene overlays (crosshair, price/time tags, last-price tag) ---------
    auto* scene = chart_view_->scene();
    QPen pen_grid;
    pen_grid.setColor(QColor(colors::BORDER_BRIGHT()));
    pen_grid.setStyle(Qt::DashLine);
    pen_grid.setWidthF(0.8);

    xhair_v_ = scene->addLine(QLineF(), pen_grid);
    xhair_h_ = scene->addLine(QLineF(), pen_grid);
    xhair_v_->setZValue(20);
    xhair_h_->setZValue(20);
    xhair_v_->setVisible(false);
    xhair_h_->setVisible(false);

    // Small dot at the crosshair intersection -- gives the user a clear
    // anchor point and disambiguates which exact price/time the tags refer
    // to when the cursor is moving fast.
    QPen dot_pen;
    dot_pen.setColor(QColor(colors::AMBER()));
    dot_pen.setWidthF(1.0);
    xhair_dot_ = scene->addEllipse(QRectF(-3, -3, 6, 6), dot_pen, QBrush(QColor(colors::BG_BASE())));
    xhair_dot_->setZValue(23);
    xhair_dot_->setVisible(false);

    auto build_tag = [&](QGraphicsRectItem*& bg, QGraphicsSimpleTextItem*& txt, const QColor& fill,
                         const QColor& text_color) {
        bg = scene->addRect(QRectF(), QPen(Qt::NoPen), QBrush(fill));
        bg->setZValue(21);
        bg->setVisible(false);
        txt = scene->addSimpleText(QStringLiteral(""));
        txt->setBrush(QBrush(text_color));
        txt->setFont(scene_font());
        txt->setZValue(22);
        txt->setVisible(false);
    };
    build_tag(price_tag_bg_, price_tag_txt_, QColor(colors::BG_RAISED()), QColor(colors::TEXT_PRIMARY()));
    build_tag(time_tag_bg_, time_tag_txt_, QColor(colors::BG_RAISED()), QColor(colors::TEXT_PRIMARY()));
    build_tag(last_tag_bg_, last_tag_txt_, QColor(colors::AMBER()), QColor(colors::TEXT_ON_ACCENT()));

    // -- OHLC tooltip pinned to top-left of the chart widget -----------------
    ohlc_tooltip_ = new QLabel(chart_view_);
    ohlc_tooltip_->setObjectName("eqChartOhlc");
    ohlc_tooltip_->setVisible(false);
    ohlc_tooltip_->setAttribute(Qt::WA_TransparentForMouseEvents);
    ohlc_tooltip_->move(12, 12);

    setMinimumHeight(280);

    // --- Overlay engine ---
    overlay_mgr_ = new fincept::ui::ChartOverlayManager(this);
    overlay_mgr_->set_chart(chart_view_->scene(), chart_);

    connect(chart_, &QChart::plotAreaChanged, this, [this](const QRectF&) { overlay_mgr_->reposition_all(); });

    indicator_picker_ = new fincept::ui::IndicatorPicker(overlay_mgr_, this);
    layout->insertWidget(layout->indexOf(chart_view_), indicator_picker_);

    connect(indicator_picker_, &fincept::ui::IndicatorPicker::indicator_requested, this, [this](const QString& id) {
        using namespace fincept::ui;
        OverlayLayer* layer = nullptr;
        if (id.startsWith("ema_")) {
            int period = id.mid(4).toInt();
            if (period <= 0)
                period = 21;
            layer = new EmaLayer(period, ema_color(period));
        } else if (id == "vwap") {
            layer = new VwapLayer(true);
        } else if (id.startsWith("bb_")) {
            layer = new BollingerLayer();
        } else if (id == "sr_auto") {
            layer = new SupportResistanceLayer();
        } else if (id == "pivot_std") {
            layer = new PivotLayer();
        }
        if (layer)
            overlay_mgr_->add_layer(layer);
    });

    connect(indicator_picker_, &fincept::ui::IndicatorPicker::indicator_removed, this,
            [this](const QString& id) { overlay_mgr_->remove_layer(id); });

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    // Number-format change (digits, grouping): re-label the last-price tag from the
    // candles held; hover tags / tooltip re-format on the next mouse move.
    fincept::ui::formatting::on_format_changed(this, [this]() { update_last_price_marker(); });
}

void EquityChart::refresh_theme() {
    // The chart, its series and axes, the scene overlays and the EMA layers keep
    // the colours and fonts they were given; re-apply them in the active
    // appearance. (The position line is re-drawn by its owner.)
    chart_->setBackgroundBrush(QBrush(QColor(colors::BG_SURFACE())));
    chart_->setPlotAreaBackgroundBrush(QBrush(QColor(colors::BG_BASE())));
    series_->setIncreasingColor(QColor(colors::POSITIVE()));
    series_->setDecreasingColor(QColor(colors::NEGATIVE()));
    for (QAbstractAxis* axis : {static_cast<QAbstractAxis*>(time_axis_), static_cast<QAbstractAxis*>(price_axis_)}) {
        axis->setLabelsColor(QColor(colors::TEXT_SECONDARY()));
        axis->setLabelsFont(scene_font());
        axis->setGridLineColor(QColor(colors::BORDER_DIM()));
        axis->setMinorGridLineColor(QColor(colors::BG_RAISED()));
        axis->setLinePenColor(QColor(colors::BORDER_DIM()));
    }

    QPen grid_pen = xhair_v_->pen();
    grid_pen.setColor(QColor(colors::BORDER_BRIGHT()));
    xhair_v_->setPen(grid_pen);
    xhair_h_->setPen(grid_pen);
    QPen dot_pen = xhair_dot_->pen();
    dot_pen.setColor(QColor(colors::AMBER()));
    xhair_dot_->setPen(dot_pen);
    xhair_dot_->setBrush(QBrush(QColor(colors::BG_BASE())));

    price_tag_bg_->setBrush(QBrush(QColor(colors::BG_RAISED())));
    time_tag_bg_->setBrush(QBrush(QColor(colors::BG_RAISED())));
    for (QGraphicsSimpleTextItem* txt : {price_tag_txt_, time_tag_txt_, last_tag_txt_}) {
        txt->setBrush(QBrush(QColor(txt == last_tag_txt_ ? colors::TEXT_ON_ACCENT() : colors::TEXT_PRIMARY())));
        txt->setFont(scene_font());
    }

    for (fincept::ui::OverlayLayer* layer : overlay_mgr_->layers()) {
        if (auto* ema = qobject_cast<fincept::ui::EmaLayer*>(layer))
            ema->set_color(ema_color(ema->period()));
    }

    update_last_price_marker(); // last-price line + tag colours
}

void EquityChart::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void EquityChart::retranslateUi() {
    if (title_label_)
        title_label_->setText(tr("CHART"));
    // Timeframe button labels (1m/5m/…) are fixed codes, not translatable.
}

void EquityChart::set_active_tf(int idx) {
    for (int i = 0; i < 6; ++i) {
        tf_buttons_[i]->setProperty("active", i == idx);
        if (auto* st = tf_buttons_[i]->style()) {
            st->unpolish(tf_buttons_[i]);
            st->polish(tf_buttons_[i]);
        }
    }
    active_tf_ = idx;
    emit timeframe_changed(TF_LABELS[idx]);
}

QString EquityChart::current_timeframe() const {
    return TF_LABELS[active_tf_];
}

QWidget* EquityChart::plot_widget() const {
    return chart_view_;
}

void EquityChart::set_candles(const QVector<trading::BrokerCandle>& candles) {
    candles_ = candles;
    // A wholesale replacement means a new symbol/timeframe — a window the user
    // panned over the previous series no longer maps to anything.
    nav_.reset();
    rebuild_chart();

    // Overlay layers must use synthetic timestamps so their QLineSeries
    // align with the chart's gap-free X axis.
    QVector<fincept::ui::CandleData> synth_candles;
    synth_candles.reserve(display_count_);
    for (int i = display_start_; i < display_start_ + display_count_ && i < candles_.size(); ++i) {
        const auto& c = candles_[i];
        synth_candles.append({synth_ts_for(i), c.open, c.high, c.low, c.close, c.volume, c.timestamp});
    }
    overlay_mgr_->set_candles(std::move(synth_candles));

    apply_tf_axis_format();
    update_last_price_marker();
}

void EquityChart::update_last_candle(const trading::BrokerCandle& candle) {
    if (candle.timestamp <= 0 || candle.open <= 0.0 || candle.high <= 0.0 || candle.low <= 0.0 || candle.close <= 0.0)
        return;

    if (candles_.isEmpty() || candle.timestamp > candles_.last().timestamp) {
        // Roll-forward: a new forming bar. Reuse the bulk path (rebuild +
        // overlays + axes) -- it runs at most once per bar interval.
        QVector<trading::BrokerCandle> next = candles_;
        next.append(candle);
        set_candles(next);
        return;
    }
    if (candle.timestamp != candles_.last().timestamp)
        return; // tick for an older bar -- the next history reload reconciles

    // Per-tick hot path: replace the forming bar in place.
    candles_.last() = candle;

    const auto sets = series_->sets();
    QCandlestickSet* last_set = sets.isEmpty() ? nullptr : sets.last();
    if (last_set && static_cast<int64_t>(last_set->timestamp()) == synth_ts_for(candles_.size() - 1)) {
        last_set->setOpen(candle.open);
        last_set->setHigh(candle.high);
        last_set->setLow(candle.low);
        last_set->setClose(candle.close);
    } else {
        // The last candle has no candlestick set (it was invalid when the
        // history loaded) -- rebuild once so the forming bar is rendered.
        rebuild_chart();
    }

    // Grow the price axis when the tick pierces the current bounds. Passing
    // the sets' own raw synthetic range leaves the time axis untouched.
    if (bounds_dirty_)
        recompute_bounds();
    if (cached_min_price_ > 0.0 && (candle.low < cached_min_price_ || candle.high > cached_max_price_)) {
        cached_min_price_ = std::min(cached_min_price_, candle.low);
        cached_max_price_ = std::max(cached_max_price_, candle.high);
        const auto cur = series_->sets();
        if (!cur.isEmpty())
            update_axes(cached_min_price_, cached_max_price_, static_cast<qint64>(cur.first()->timestamp()),
                        static_cast<qint64>(cur.last()->timestamp()));
    }

    update_last_price_marker();
}

void EquityChart::recompute_bounds() {
    const auto& sets = series_->sets();
    if (sets.isEmpty()) {
        cached_min_price_ = -1;
        cached_max_price_ = -1;
        bounds_dirty_ = false;
        return;
    }
    double mn = 1e18, mx = 0;
    for (const auto* s : sets) {
        mn = std::min(mn, s->low());
        mx = std::max(mx, s->high());
    }
    cached_min_price_ = mn;
    cached_max_price_ = mx;
    bounds_dirty_ = false;
}

void EquityChart::clear() {
    candles_.clear();
    nav_.reset();
    series_->clear();
    if (last_price_line_)
        last_price_line_->clear();
    cached_min_price_ = cached_max_price_ = -1;
    bounds_dirty_ = true;
    if (last_tag_bg_)
        last_tag_bg_->setVisible(false);
    if (last_tag_txt_)
        last_tag_txt_->setVisible(false);
    on_hover_leave();
}

void EquityChart::set_position_line(double price, const QColor& color, const QString& label) {
    if (!overlay_mgr_ || price <= 0.0)
        return;
    if (!pos_line_) {
        pos_line_ = new fincept::ui::HorizontalLineLayer(QStringLiteral("__position"), QStringLiteral("Position"));
        overlay_mgr_->add_layer(pos_line_);
    }
    fincept::ui::HorizontalLevel lvl;
    lvl.price = price;
    lvl.label = label;
    lvl.color = color;
    lvl.style = Qt::DashLine;
    pos_line_->set_levels({lvl});
    overlay_mgr_->reposition_all();
}

void EquityChart::set_order_lines(const QVector<fincept::ui::ChartOrderLine>& lines) {
    if (!overlay_mgr_ || (!order_lines_ && lines.isEmpty()))
        return;
    if (!order_lines_) {
        order_lines_ = new fincept::ui::HorizontalLineLayer(QStringLiteral("__orders"), QStringLiteral("Orders"));
        overlay_mgr_->add_layer(order_lines_);
    }
    QVector<fincept::ui::HorizontalLevel> levels;
    for (const auto& line : lines) {
        fincept::ui::HorizontalLevel level;
        level.price = line.price;
        level.label = line.text;
        level.color = fincept::ui::order_line_color(line.kind);
        level.style = Qt::DashLine;
        levels.append(level);
    }
    order_lines_->set_levels(levels);
    overlay_mgr_->reposition_all();
}

void EquityChart::clear_position_line() {
    if (pos_line_)
        pos_line_->set_levels({});
    if (overlay_mgr_)
        overlay_mgr_->reposition_all();
}

void EquityChart::update_axes(double min_price, double max_price, qint64 min_time, qint64 max_time) {
    if (min_price >= max_price)
        return;

    // Expand price range to include overlay levels (pivots, S/R)
    double overlay_min = 0, overlay_max = 0;
    if (overlay_mgr_->overlay_price_range(overlay_min, overlay_max)) {
        min_price = std::min(min_price, overlay_min);
        max_price = std::max(max_price, overlay_max);
    }

    const double padding = (max_price - min_price) * 0.06;
    const double p_min = min_price - padding;
    const double p_max = max_price + padding;

    if (p_min != last_min_price_ || p_max != last_max_price_) {
        price_axis_->setRange(p_min, p_max);
        last_min_price_ = p_min;
        last_max_price_ = p_max;
    }

    // Synthetic timestamps advance one `synth_slot_ms_` per candle; fall back
    // to the timeframe's real slot before the first rebuild has run.
    const qint64 slot = synth_slot_ms_ > 0 ? synth_slot_ms_ : tf_slot_ms(TF_LABELS[active_tf_]);
    qint64 effective_min = min_time;
    qint64 effective_max = max_time;
    if (min_time >= max_time) {
        effective_max = min_time + slot;
    } else {
        // Add half-a-slot of right padding so the latest candle isn't pinned
        // to the right edge of the plot -- looks more like a real terminal.
        effective_max = max_time + slot / 2;
    }

    // Floor the window at MIN_VISIBLE_SLOTS so a short series (a freshly
    // opened symbol, a broker that returned two bars) renders as candles at
    // the right edge instead of blocks spanning the plot (#338).
    const qint64 min_span = MIN_VISIBLE_SLOTS * slot;
    if (effective_max - effective_min < min_span)
        effective_min = effective_max - min_span;

    // The user's own pan/zoom wins over the auto-fit until they double-click.
    nav_.set_extent(effective_min, effective_max, slot);
    if (nav_.active()) {
        effective_min = nav_.min();
        effective_max = nav_.max();
    } else {
        nav_.seed(effective_min, effective_max);
    }

    if (effective_min != last_min_time_ || effective_max != last_max_time_) {
        time_axis_->setRange(QDateTime::fromMSecsSinceEpoch(effective_min),
                             QDateTime::fromMSecsSinceEpoch(effective_max));
        last_min_time_ = effective_min;
        last_max_time_ = effective_max;
    }

    overlay_mgr_->reposition_all();
}

void EquityChart::apply_view_range() {
    if (!time_axis_ || !nav_.active())
        return;
    const qint64 lo = nav_.min();
    const qint64 hi = nav_.max();
    if (hi <= lo)
        return;
    time_axis_->setRange(QDateTime::fromMSecsSinceEpoch(lo), QDateTime::fromMSecsSinceEpoch(hi));
    last_min_time_ = lo;
    last_max_time_ = hi;
    apply_tf_axis_format();
    update_last_price_marker();
    overlay_mgr_->reposition_all();
}

void EquityChart::zoom_time(double factor, qint64 anchor_ts) {
    if (nav_.zoom(factor, anchor_ts))
        apply_view_range();
}

void EquityChart::pan_time_pixels(int dx) {
    if (!chart_ || dx == 0)
        return;
    const qreal plot_w = chart_->plotArea().width();
    const qint64 span = last_max_time_ - last_min_time_;
    if (plot_w <= 1.0 || span <= 0)
        return;
    // Drag right -> walk back in time.
    const auto delta = static_cast<qint64>(-dx * (static_cast<double>(span) / plot_w));
    if (nav_.pan(delta))
        apply_view_range();
}

void EquityChart::reset_view() {
    if (!nav_.active())
        return;
    nav_.reset();
    rebuild_chart(); // re-fits both axes to the candle set
    apply_tf_axis_format();
    update_last_price_marker();
}

void EquityChart::apply_tf_axis_format() {
    if (!time_axis_ || candles_.isEmpty())
        return;
    // Use real time span (not synthetic) to pick the right label format.
    const int64_t real_first = candles_[display_start_].timestamp;
    const int64_t real_last = candles_.last().timestamp;
    const qint64 real_span = std::max<qint64>(0, real_last - real_first);
    time_axis_->setFormat(time_format_for(real_span));
}

int64_t EquityChart::synth_ts_for(int candle_index) const {
    return synth_base_ts_ + static_cast<int64_t>(candle_index - display_start_) * synth_slot_ms_;
}

int EquityChart::candle_index_from_synth(int64_t synth_ts) const {
    // display_count_ is 0 when every loaded candle failed validation; clamp(lo > hi) is UB.
    if (synth_slot_ms_ <= 0 || display_count_ <= 0)
        return display_start_;
    int idx = display_start_ + static_cast<int>((synth_ts - synth_base_ts_) / synth_slot_ms_);
    return std::clamp(idx, display_start_, display_start_ + display_count_ - 1);
}

const trading::BrokerCandle* EquityChart::candle_near_synth(int64_t synth_ts) const {
    const int idx = candle_index_from_synth(synth_ts);
    if (idx >= 0 && idx < candles_.size())
        return &candles_[idx];
    return nullptr;
}

void EquityChart::rebuild_chart() {
    series_->clear();
    last_min_price_ = last_max_price_ = -1;
    last_min_time_ = last_max_time_ = -1;
    cached_min_price_ = cached_max_price_ = -1;
    bounds_dirty_ = true;

    if (candles_.isEmpty())
        return;

    const int start = std::max(0, static_cast<int>(candles_.size()) - MAX_VISIBLE);
    display_start_ = start;
    display_count_ = 0;

    synth_slot_ms_ = tf_slot_ms(TF_LABELS[active_tf_]);
    synth_base_ts_ = candles_[start].timestamp;

    double min_price = 1e18, max_price = 0;
    qint64 min_synth = INT64_MAX, max_synth = 0;

    // Collect the sets and add them in ONE append() — one chart relayout
    // instead of one per candle (this runs on every new bar).
    QList<QCandlestickSet*> sets;
    sets.reserve(candles_.size() - start);
    for (int i = start; i < candles_.size(); ++i) {
        const auto& c = candles_[i];
        if (c.open <= 0.0 || c.high <= 0.0 || c.low <= 0.0 || c.close <= 0.0 || c.timestamp <= 0)
            continue;
        if (c.low > c.high || c.open > c.high || c.close > c.high)
            continue;

        const int64_t synth = synth_ts_for(i);
        sets.append(new QCandlestickSet(c.open, c.high, c.low, c.close, synth));
        ++display_count_;

        min_price = std::min(min_price, c.low);
        max_price = std::max(max_price, c.high);
        if (synth < min_synth)
            min_synth = synth;
        if (synth > max_synth)
            max_synth = synth;
    }
    if (!sets.isEmpty())
        series_->append(sets);

    if (min_price < max_price) {
        cached_min_price_ = min_price;
        cached_max_price_ = max_price;
        bounds_dirty_ = false;
    }

    update_axes(min_price, max_price, min_synth, max_synth);
}

void EquityChart::update_last_price_marker() {
    if (!last_price_line_ || candles_.isEmpty()) {
        if (last_tag_bg_)
            last_tag_bg_->setVisible(false);
        if (last_tag_txt_)
            last_tag_txt_->setVisible(false);
        return;
    }
    const auto& last = candles_.last();
    const double price = last.close;
    const bool up = last.close >= last.open;
    // One replace() instead of clear() + 2x append(): each of those re-laid-out
    // the line — three times per live tick (update_last_candle()).
    last_price_line_->replace(QList<QPointF>{QPointF(static_cast<qreal>(last_min_time_), price),
                                             QPointF(static_cast<qreal>(last_max_time_), price)});

    QPen pen = last_price_line_->pen();
    pen.setColor(QColor(up ? colors::POSITIVE() : colors::NEGATIVE()));
    last_price_line_->setPen(pen);

    // Update the always-visible "last price" tag on the right axis.
    if (last_tag_bg_ && last_tag_txt_ && chart_) {
        const QPointF anchor = chart_->mapToPosition(QPointF(last_max_time_, price), series_);
        const QString text = chart_px(price);
        last_tag_txt_->setText(text);
        const QRectF tb = last_tag_txt_->boundingRect();
        const qreal pad_x = 6, pad_y = 2;
        const qreal x = chart_->plotArea().right() + 2;
        const qreal y = anchor.y() - tb.height() / 2 - pad_y;
        last_tag_bg_->setRect(QRectF(x, y, tb.width() + 2 * pad_x, tb.height() + 2 * pad_y));
        last_tag_bg_->setBrush(QBrush(QColor(up ? colors::POSITIVE() : colors::NEGATIVE())));
        last_tag_txt_->setPos(x + pad_x, y + pad_y);
        last_tag_bg_->setVisible(true);
        last_tag_txt_->setVisible(true);
    }
}

void EquityChart::on_hover_position(const QPointF& chart_value_pos, const QPoint& view_pos) {
    if (!chart_ || candles_.isEmpty())
        return;

    const QRectF plot = chart_->plotArea();
    if (!plot.contains(view_pos)) {
        on_hover_leave();
        return;
    }

    // Crosshair lines: stop a half-pixel before the plot edge so they don't
    // bleed into the axis labels at the bottom-right corner.
    const qreal cx = view_pos.x();
    const qreal cy = view_pos.y();
    xhair_v_->setLine(cx, plot.top(), cx, plot.bottom());
    xhair_h_->setLine(plot.left(), cy, plot.right(), cy);
    xhair_v_->setVisible(true);
    xhair_h_->setVisible(true);

    // Intersection dot, centred on the cursor.
    if (xhair_dot_) {
        xhair_dot_->setRect(cx - 3, cy - 3, 6, 6);
        xhair_dot_->setVisible(true);
    }

    // While the cursor is over the chart, hide the always-visible "last
    // price" tag -- otherwise it overlaps the live cursor price tag whenever
    // the cursor sits at the same y-level as the last close.
    if (last_tag_bg_)
        last_tag_bg_->setVisible(false);
    if (last_tag_txt_)
        last_tag_txt_->setVisible(false);

    constexpr qreal kPadX = 6;
    constexpr qreal kPadY = 3;

    // -- Price tag (right of plot) -------------------------------------------
    // Clamp Y so the tag never extends past the plot edges into the time tag.
    {
        const double price = chart_value_pos.y();
        price_tag_txt_->setText(chart_px(price));
        const QRectF tb = price_tag_txt_->boundingRect();
        const qreal w = tb.width() + 2 * kPadX;
        const qreal h = tb.height() + 2 * kPadY;
        const qreal x = plot.right() + 4;
        qreal y = cy - h / 2.0;
        y = std::max(plot.top(), std::min(y, plot.bottom() - h));
        price_tag_bg_->setRect(QRectF(x, y, w, h));
        price_tag_txt_->setPos(x + kPadX, y + kPadY);
        price_tag_bg_->setVisible(true);
        price_tag_txt_->setVisible(true);
    }

    // -- Time tag (below plot) -----------------------------------------------
    // Map synthetic timestamp back to real timestamp for display.
    {
        const qint64 synth_ms = static_cast<qint64>(chart_value_pos.x());
        const auto* nearest = candle_near_synth(synth_ms);
        const qint64 real_ms = nearest ? nearest->timestamp : synth_ms;
        const int64_t real_first = (display_start_ < candles_.size()) ? candles_[display_start_].timestamp : 0;
        const int64_t real_last = candles_.isEmpty() ? 0 : candles_.last().timestamp;
        const QString fmt = time_format_for(std::max<qint64>(0, real_last - real_first));
        time_tag_txt_->setText(QDateTime::fromMSecsSinceEpoch(real_ms).toString(fmt));
        const QRectF tb = time_tag_txt_->boundingRect();
        const qreal w = tb.width() + 2 * kPadX;
        const qreal h = tb.height() + 2 * kPadY;
        qreal x = cx - w / 2.0;
        x = std::max(plot.left(), std::min(x, plot.right() - w));
        const qreal y = plot.bottom() + 4;
        time_tag_bg_->setRect(QRectF(x, y, w, h));
        time_tag_txt_->setPos(x + kPadX, y + kPadY);
        time_tag_bg_->setVisible(true);
        time_tag_txt_->setVisible(true);
    }

    // -- OHLC tooltip --------------------------------------------------------
    // Map synthetic timestamp to candle index for direct lookup.
    const qint64 synth_cursor = static_cast<qint64>(chart_value_pos.x());
    const trading::BrokerCandle* hit = candle_near_synth(synth_cursor);
    if (hit) {
        const bool up = hit->close >= hit->open;
        const double pct = (hit->close - hit->open) / std::max(1e-12, hit->open) * 100.0;
        const QString chg = fincept::ui::formatting::pct(pct);
        const QString time_str =
            QDateTime::fromMSecsSinceEpoch(hit->timestamp).toString(QStringLiteral("MMM dd  HH:mm"));
        const QString dir_color =
            up ? QString::fromLatin1(colors::POSITIVE()) : QString::fromLatin1(colors::NEGATIVE());
        const QString dim = QString::fromLatin1(colors::TEXT_TERTIARY());
        const QString fg = QString::fromLatin1(colors::TEXT_PRIMARY());
        const QString green = QString::fromLatin1(colors::POSITIVE());
        const QString red = QString::fromLatin1(colors::NEGATIVE());

        // Vertical layout: header row + four label/value rows + change row.
        // Numeric values use a fixed-width <td> so different price magnitudes
        // (e.g. 79655.40 vs 9.50) don't push the values into different
        // columns from row to row. The text uses the terminal font.
        const QString tpl =
            QString("<div>"
                           "<div style='color:%1;font-size:" + fincept::ui::fonts::px(-4) + "px;font-weight:700;letter-spacing:0.8px;"
                           "  margin-bottom:6px;'>%2</div>"
                           "<table cellspacing='0' cellpadding='0' style='border-spacing:0;font-size:" + fincept::ui::fonts::px(-2) + "px;'>"
                           "<tr>"
                           "  <td style='color:%1;font-weight:700;padding-right:10px;'>O</td>"
                           "  <td style='color:%3;text-align:right;'>%4</td>"
                           "</tr><tr>"
                           "  <td style='color:%1;font-weight:700;padding-right:10px;padding-top:1px;'>H</td>"
                           "  <td style='color:%5;text-align:right;padding-top:1px;'>%6</td>"
                           "</tr><tr>"
                           "  <td style='color:%1;font-weight:700;padding-right:10px;padding-top:1px;'>L</td>"
                           "  <td style='color:%7;text-align:right;padding-top:1px;'>%8</td>"
                           "</tr><tr>"
                           "  <td style='color:%1;font-weight:700;padding-right:10px;padding-top:1px;'>C</td>"
                           "  <td style='color:%9;text-align:right;font-weight:700;padding-top:1px;'>%10</td>"
                           "</tr><tr>"
                           "  <td colspan='2' style='padding-top:6px;color:%9;font-weight:700;text-align:right;"
                           "    border-top:1px solid " + QString::fromLatin1(colors::BORDER_MED()) + ";'>%11</td>"
                           "</tr>"
                           "</table>"
                           "</div>");
        ohlc_tooltip_->setText(tpl.arg(dim)                                  // %1 dim/label colour
                                   .arg(time_str)                            // %2 timestamp
                                   .arg(fg)                                  // %3 open colour
                                   .arg(chart_px(hit->open))                 // %4
                                   .arg(green)                               // %5 high colour
                                   .arg(chart_px(hit->high))                 // %6
                                   .arg(red)                                 // %7 low colour
                                   .arg(chart_px(hit->low))                  // %8
                                   .arg(dir_color)                           // %9 close + delta%
                                   .arg(chart_px(hit->close))                // %10
                                   .arg(chg));                               // %11
        ohlc_tooltip_->adjustSize();
        ohlc_tooltip_->setVisible(true);
    }
}

void EquityChart::on_hover_leave() {
    if (xhair_v_)
        xhair_v_->setVisible(false);
    if (xhair_h_)
        xhair_h_->setVisible(false);
    if (xhair_dot_)
        xhair_dot_->setVisible(false);
    if (price_tag_bg_)
        price_tag_bg_->setVisible(false);
    if (price_tag_txt_)
        price_tag_txt_->setVisible(false);
    if (time_tag_bg_)
        time_tag_bg_->setVisible(false);
    if (time_tag_txt_)
        time_tag_txt_->setVisible(false);
    if (ohlc_tooltip_)
        ohlc_tooltip_->setVisible(false);
    // Bring the always-visible last-price tag back now that the cursor's
    // gone -- recompute in case anything moved while we were hovering.
    update_last_price_marker();
}

void EquityChart::show_trade_menu(double price, const QPoint& global_pos) {
    const QString pstr = price > 0 ? chart_px(price) : QString();
    QMenu menu(this);
    QAction* buy_act = menu.addAction(price > 0 ? tr("Buy @ %1").arg(pstr) : tr("Buy"));
    QAction* sell_act = menu.addAction(price > 0 ? tr("Sell @ %1").arg(pstr) : tr("Sell"));
    buy_act->setProperty("fincept_agent_risk", "order");
    sell_act->setProperty("fincept_agent_risk", "order");
    menu.addSeparator();
    QAction* wl_act = menu.addAction(tr("Add to watchlist"));

    QAction* chosen = menu.exec(global_pos);
    if (chosen == buy_act)
        emit buy_requested(price);
    else if (chosen == sell_act)
        emit sell_requested(price);
    else if (chosen == wl_act)
        emit add_to_watchlist_requested();
}

} // namespace fincept::screens::equity

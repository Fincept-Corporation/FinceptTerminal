// CryptoChart.cpp — production candlestick chart on top of Qt Charts.
//
// Why Qt Charts and not TradingView Lightweight Charts?
// ------------------------------------------------------
// TradingView's library is JavaScript-only. Embedding it would require
// QtWebEngineWidgets (Chromium runtime), which is currently not in this
// project's Qt module set and would add ~100 MB to the macOS .app and the
// Windows installer. We can revisit if richer charting (drawing tools,
// indicators panel, replay) becomes worth that footprint.
//
// What this widget does on top of stock Qt Charts:
//  • Crosshair on hover (vertical + horizontal lines through the cursor)
//  • OHLC tooltip in the top-left, updated to the candle under the cursor
//  • Right-edge price tag at the cursor's price (snaps to grid)
//  • Bottom-edge time tag at the cursor's time
//  • Always-visible "last price" tag pinned to the right axis at the
//    most recent close — colour-coded green/red by the latest direction
//  • Time-axis label format auto-scales with the timeframe
//    (HH:mm · MMM dd HH:mm · MMM dd · MMM yy)
//  • Generous bottom margin so the time-axis labels stop being clipped
//  • Mouse wheel = zoom time (Ctrl+wheel = price), left-drag = pan,
//    double-click = back to auto-follow (see TimeAxisNavigator)
//
// Sizing principles:
//  • No pixel-pinned heights on the header buttons — uses QSS padding so
//    the toolbar scales with the user's font size.
//  • setMinimumHeight(280) to keep the chart usable on narrow splitters.

#include "screens/crypto_trading/CryptoChart.h"

#include "screens/crypto_trading/CryptoTypes.h"
#include "ui/charts/CandleData.h"
#include "ui/charts/ChartOverlayManager.h"
#include "ui/charts/IndicatorPicker.h"
#include "ui/charts/layers/BollingerLayer.h"
#include "ui/charts/layers/EmaLayer.h"
#include "ui/charts/layers/PivotLayer.h"
#include "ui/charts/layers/SupportResistanceLayer.h"
#include "ui/charts/layers/VwapLayer.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/AutoLoadPane.h"
#include "ui/widgets/LoadingSkeleton.h"
#include "ui/widgets/Requirements.h"

#include <QCandlestickSeries>
#include <QCandlestickSet>
#include <QChart>
#include <QChartView>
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
#include <QJsonValue>
#include <QLabel>
#include <QLineSeries>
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
#include <utility>

using namespace fincept::ui;

namespace fincept::screens::crypto {

constexpr const char* CryptoChart::TF_LABELS[];

namespace {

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
    if (tf == QLatin1String("4h"))
        return 4LL * 60 * 60'000;
    if (tf == QLatin1String("1d"))
        return 24LL * 60 * 60'000;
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

QFont scene_font() {
    return fonts::font(-2, QFont::DemiBold);
}

// EMA overlays take a chart-series colour by period: 9 → accent, 21 → gain
// green, 50 → info blue, anything else → loss red.
QColor ema_color(int period) {
    const int slot = (period == 9) ? 0 : (period == 21) ? 2 : (period == 50) ? 4 : 3;
    return colors::series(slot);
}

// Pixel clamps for the candle body. Qt derives the body width from the candle
// time period in DOMAIN units (qtcharts candlestick.cpp: `columnWidth =
// m_timePeriod`), so a chart holding only a handful of candles stretches every
// body across the plot — the giant blocks in issue #338. The maximum keeps a
// 3-candle chart looking like candles; the minimum stops a 120-candle chart
// from collapsing into hairlines.
constexpr qreal kMaxCandlePx = 18.0;
constexpr qreal kMinCandlePx = 2.0;

// One wheel notch.
constexpr double kZoomInFactor = 0.85;
constexpr double kZoomOutFactor = 1.0 / kZoomInFactor;

} // namespace

// ── HoverChartView ──────────────────────────────────────────────────────────
// Custom QChartView that forwards mouse-move events to the parent CryptoChart
// so the crosshair / OHLC tooltip can update without subclassing the chart
// itself. Also enables wheel-zoom on the price axis and drag-pan.
class HoverChartView : public QChartView {
  public:
    HoverChartView(QChart* chart, CryptoChart* host, QWidget* parent = nullptr)
        : QChartView(chart, parent), host_(host) {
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
        // Back to auto-follow — the live candle stream drives the axis again.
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
        const bool zoom_in = e->angleDelta().y() > 0;
        const double factor = zoom_in ? kZoomInFactor : kZoomOutFactor;

        // Ctrl+wheel keeps the old behaviour (scale the price axis); a plain
        // wheel now zooms time, which is what the candle chart needs to be
        // scrollable at all (#338).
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

  private:
    CryptoChart* host_ = nullptr;
    bool dragging_ = false;
    QPoint drag_pos_;
};

// ── CryptoChart ─────────────────────────────────────────────────────────────

CryptoChart::CryptoChart(QWidget* parent) : QWidget(parent) {
    setObjectName("cryptoChart");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ── Header with TF toggles ─────────────────────────────────────────────
    auto* header = new QWidget(this);
    header->setObjectName("cryptoChartHeader");
    auto* h_layout = new QHBoxLayout(header);
    h_layout->setContentsMargins(10, 4, 10, 4);
    h_layout->setSpacing(2);

    title_label_ = new QLabel(tr("CHART"));
    title_label_->setObjectName("cryptoChartTitle");
    h_layout->addWidget(title_label_);
    h_layout->addSpacing(8);

    for (int i = 0; i < 6; ++i) {
        tf_buttons_[i] = new QPushButton(TF_LABELS[i]);
        tf_buttons_[i]->setObjectName("cryptoTfBtn");
        tf_buttons_[i]->setCursor(Qt::PointingHandCursor);
        tf_buttons_[i]->setFocusPolicy(Qt::NoFocus);
        if (i == active_tf_)
            tf_buttons_[i]->setProperty("active", true);
        connect(tf_buttons_[i], &QPushButton::clicked, this, [this, i]() { set_active_tf(i); });
        h_layout->addWidget(tf_buttons_[i]);
    }
    h_layout->addStretch();
    layout->addWidget(header);

    // ── Chart proper ───────────────────────────────────────────────────────
    chart_ = new QChart;
    chart_->setBackgroundBrush(QBrush(QColor(colors::BG_SURFACE())));
    chart_->setBackgroundPen(QPen(Qt::NoPen));
    chart_->setPlotAreaBackgroundBrush(QBrush(QColor(colors::BG_BASE())));
    chart_->setPlotAreaBackgroundVisible(true);
    chart_->legend()->hide();
    // Generous bottom + right margins so axis labels are NEVER clipped.
    // The previous (4,4,4,4) was the cause of the "bottom time axis isn't
    // visible" symptom — Qt Charts renders the axis labels INSIDE the chart
    // margin, so 4 px wasn't enough to fit a 12 px label.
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

    // ── Last-price line (horizontal) ───────────────────────────────────────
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

    // ── Chart view ─────────────────────────────────────────────────────────
    // Hosted by a feed-mode AutoLoadPane: a chart skeleton until the first
    // candles land, an error page (RETRY) when the history and the stream both
    // fail, the Python setup page when the environment is not ready. The
    // timeframe header above stays usable in every state.
    plot_pane_ = new fincept::ui::AutoLoadPane(this);
    plot_pane_->set_feed_mode(true);
    plot_pane_->skeleton()->set_shape(fincept::ui::LoadingSkeleton::Shape::Chart);
    plot_pane_->set_loading_text(tr("Loading price history…"));
    plot_pane_->set_requirements({fincept::ui::Requirement::python()});
    chart_view_ = new HoverChartView(chart_, this, plot_pane_->content_parent()); // built in place
    plot_pane_->set_content(chart_view_);
    layout->addWidget(plot_pane_, 1);
    // Shown (or RETRY / requirement met again) → the screen makes sure data is
    // coming; the release while still visible marks the next ask as a retry.
    plot_pane_->set_feed_subscription([this]() { emit feed_wanted(std::exchange(feed_retry_, false)); },
                                      [this]() { feed_retry_ = plot_pane_->isVisible(); });

    // ── Scene overlays (crosshair, price/time tags, last-price tag) ────────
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

    // Small dot at the crosshair intersection — gives the user a clear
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

    // ── OHLC tooltip pinned to top-left of the chart widget ────────────────
    ohlc_tooltip_ = new QLabel(chart_view_);
    ohlc_tooltip_->setObjectName("cryptoChartOhlc");
    ohlc_tooltip_->setVisible(false);
    ohlc_tooltip_->setAttribute(Qt::WA_TransparentForMouseEvents);
    ohlc_tooltip_->move(12, 12);

    setMinimumHeight(280);

    // --- Overlay engine ---
    overlay_mgr_ = new fincept::ui::ChartOverlayManager(this);
    overlay_mgr_->set_chart(chart_view_->scene(), chart_);

    connect(chart_, &QChart::plotAreaChanged, this, [this](const QRectF&) { overlay_mgr_->reposition_all(); });

    indicator_picker_ = new fincept::ui::IndicatorPicker(overlay_mgr_, this);
    layout->insertWidget(layout->indexOf(plot_pane_), indicator_picker_);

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
            if (current_timeframe() == QLatin1String("1d"))
                QToolTip::showText(QCursor::pos(),
                                   tr("VWAP runs over one trading day: choose 4h or shorter to see it."), this);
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

    // A currency / number-format change re-labels the last-price tag from the
    // candles already held (the axis uses printf labels, which have no locale).
    fincept::ui::formatting::on_format_changed(this, [this]() { update_last_price_marker(); });
}

void CryptoChart::set_price_market(const QString& market) {
    if (market == price_market_)
        return;
    price_market_ = market;
    // Re-derive the axis decimals and the price tag for the new quote asset.
    if (price_axis_ && last_max_price_ > 0)
        price_axis_->setLabelFormat(QStringLiteral("%.%1f").arg(
            fincept::ui::formatting::price_decimals(last_max_price_, pair_price_fmt(price_market_))));
    update_last_price_marker();
}

void CryptoChart::refresh_theme() {
    // The chart, its series and axes, the scene overlays and the EMA layers keep
    // the colours and fonts they were given; re-apply them in the active
    // appearance.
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

void CryptoChart::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void CryptoChart::retranslateUi() {
    if (title_label_)
        title_label_->setText(tr("CHART"));
    // Timeframe button labels (1m/5m/…) are fixed codes, not translatable.
}

void CryptoChart::set_active_tf(int idx) {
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

QString CryptoChart::current_timeframe() const {
    return TF_LABELS[active_tf_];
}

void CryptoChart::set_candles(const QVector<trading::Candle>& candles) {
    candles_ = candles;
    // A wholesale replacement means a new symbol/timeframe — a window the user
    // panned over the previous series no longer maps to anything.
    nav_.reset();
    rebuild_chart();
    overlay_mgr_->set_candles(fincept::ui::CandleData::from_candles(candles_));
    apply_tf_axis_format();
    update_last_price_marker();
    // (A "pending timeframe" re-emit used to live here: every timeframe click
    // fired timeframe_changed twice — once on click and again when the candles
    // landed — doubling the REST fetch and WS re-point and resetting the view.
    // The screen now re-issues a dropped fetch itself, see async_fetch_candles.)
    if (!candles_.isEmpty()) {
        feed_reported_ = false; // a new history: show it (and keep a live-error notice)
        report_feed_data();
    }
}

void CryptoChart::report_feed_data() {
    if (feed_reported_ || !plot_pane_)
        return;
    feed_reported_ = true;
    plot_pane_->feed_data(QJsonValue(static_cast<qint64>(candles_.size())));
    // History from REST is on screen but the stream is down: say so over it.
    if (!live_error_.isEmpty())
        plot_pane_->feed_error(live_error_, QString(), tr("Live prices unavailable"));
}

void CryptoChart::set_loading_text(const QString& text) {
    if (plot_pane_)
        plot_pane_->set_loading_text(text);
}

void CryptoChart::show_feed_error(const QString& message, const QString& details) {
    if (!plot_pane_)
        return;
    feed_reported_ = false;
    plot_pane_->feed_error(message, details, tr("No price history"));
}

void CryptoChart::set_live_error(const QString& message) {
    if (message == live_error_ || !plot_pane_)
        return;
    live_error_ = message;
    feed_reported_ = false;
    if (message.isEmpty()) {
        if (!candles_.isEmpty())
            report_feed_data(); // clears the "live updates stopped" notice
        return;
    }
    plot_pane_->feed_error(message, QString(), tr("Live prices unavailable"));
}

void CryptoChart::recheck_requirements() {
    if (plot_pane_)
        plot_pane_->recheck_requirements();
}

void CryptoChart::append_candles(const QVector<trading::Candle>& candles) {
    // Candles that pass validation, in order — fed to the indicator overlays in
    // one batch at the end (it used to be one full recompute per WS candle).
    QVector<fincept::ui::CandleData> accepted;
    accepted.reserve(candles.size());

    for (const auto& candle : candles) {
        if (candle.open <= 0.0 || candle.high <= 0.0 || candle.low <= 0.0 || candle.close <= 0.0 ||
            candle.timestamp <= 0)
            continue;
        if (candle.low > candle.high)
            continue;
        accepted.append(fincept::ui::CandleData::from(candle));

        const auto sets = series_->sets();
        const bool is_update = !candles_.isEmpty() && candles_.last().timestamp == candle.timestamp;

        if (is_update) {
            const trading::Candle prev = candles_.last();
            candles_.last() = candle;
            if (!sets.isEmpty()) {
                auto* last_set = sets.last();
                last_set->setOpen(candle.open);
                last_set->setHigh(candle.high);
                last_set->setLow(candle.low);
                last_set->setClose(candle.close);
            }
            if (!bounds_dirty_) {
                if (prev.high >= cached_max_price_ || prev.low <= cached_min_price_) {
                    bounds_dirty_ = true;
                } else {
                    cached_max_price_ = std::max(cached_max_price_, candle.high);
                    cached_min_price_ = std::min(cached_min_price_, candle.low);
                }
            }
        } else {
            candles_.append(candle);
            if (candles_.size() > 2LL * MAX_VISIBLE) {
                // Trim and re-seed the series (re-fits both axes).
                candles_.remove(0, candles_.size() - MAX_VISIBLE);
                rebuild_chart();
                continue;
            }
            if (sets.size() >= MAX_VISIBLE) {
                const auto* oldest = sets.first();
                if (!bounds_dirty_ && (oldest->low() <= cached_min_price_ || oldest->high() >= cached_max_price_)) {
                    bounds_dirty_ = true;
                }
                series_->remove(sets.first());
            }
            series_->append(
                new QCandlestickSet(candle.open, candle.high, candle.low, candle.close, candle.timestamp));

            if (!bounds_dirty_) {
                cached_max_price_ = std::max(cached_max_price_, candle.high);
                cached_min_price_ = std::min(cached_min_price_, candle.low);
            }
        }
    }

    if (accepted.isEmpty())
        return;

    const auto& visible_sets = series_->sets();
    if (!visible_sets.isEmpty()) {
        if (bounds_dirty_)
            recompute_bounds();
        const qint64 min_time = static_cast<qint64>(visible_sets.first()->timestamp());
        const qint64 max_time = static_cast<qint64>(visible_sets.last()->timestamp());
        update_axes(cached_min_price_, cached_max_price_, min_time, max_time);
    }
    apply_tf_axis_format();
    update_last_price_marker();

    overlay_mgr_->append_candles(accepted);

    // A streamed candle: live prices flow, so any "live updates stopped" no longer applies.
    if (!live_error_.isEmpty()) {
        live_error_.clear();
        feed_reported_ = false;
    }
    report_feed_data();
}

void CryptoChart::recompute_bounds() {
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

void CryptoChart::clear() {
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
    // Back to the skeleton until the new symbol / timeframe / venue has candles.
    feed_reported_ = false;
    if (plot_pane_)
        plot_pane_->clear_result();
}

void CryptoChart::update_axes(double min_price, double max_price, qint64 min_time, qint64 max_time) {
    if (min_price >= max_price)
        return;

    double overlay_min = 0, overlay_max = 0;
    if (overlay_mgr_->overlay_price_range(overlay_min, overlay_max)) {
        min_price = std::min(min_price, overlay_min);
        max_price = std::max(max_price, overlay_max);
    }

    const double padding = (max_price - min_price) * 0.06;
    const double p_min = min_price - padding;
    const double p_max = max_price + padding;

    if (p_min != last_min_price_ || p_max != last_max_price_) {
        // Axis tick labels follow the price magnitude too ("%.2f" rendered every
        // tick of a sub-cent pair as 0.00).
        price_axis_->setLabelFormat(QStringLiteral("%.%1f").arg(
            fincept::ui::formatting::price_decimals(p_max, pair_price_fmt(price_market_))));
        price_axis_->setRange(p_min, p_max);
        last_min_price_ = p_min;
        last_max_price_ = p_max;
    }

    const qint64 slot = tf_slot_ms(TF_LABELS[active_tf_]);
    qint64 effective_min = min_time;
    qint64 effective_max = max_time;
    if (min_time >= max_time) {
        effective_max = min_time + slot;
    } else {
        // Add half-a-slot of right padding so the latest candle isn't pinned
        // to the right edge of the plot — looks more like a real terminal.
        effective_max = max_time + slot / 2;
    }

    // Floor the window at MIN_VISIBLE_SLOTS. Without it a chart holding a
    // handful of candles (history fetch empty, bars arriving live) fits the
    // axis to ~3 minutes, and Qt then draws each body a third of the plot
    // wide — the "broken candles" in #338. Anchoring left instead keeps the
    // candles at the right edge at their normal width.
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

void CryptoChart::apply_view_range() {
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

void CryptoChart::zoom_time(double factor, qint64 anchor_ms) {
    if (nav_.zoom(factor, anchor_ms))
        apply_view_range();
}

void CryptoChart::pan_time_pixels(int dx) {
    if (!chart_ || dx == 0)
        return;
    const qreal plot_w = chart_->plotArea().width();
    const qint64 span = last_max_time_ - last_min_time_;
    if (plot_w <= 1.0 || span <= 0)
        return;
    // Drag right → walk back in time.
    const auto delta = static_cast<qint64>(-dx * (static_cast<double>(span) / plot_w));
    if (nav_.pan(delta))
        apply_view_range();
}

void CryptoChart::reset_view() {
    if (!nav_.active())
        return;
    nav_.reset();
    rebuild_chart(); // re-fits both axes to the candle set
    apply_tf_axis_format();
    update_last_price_marker();
}

void CryptoChart::apply_tf_axis_format() {
    if (!time_axis_)
        return;
    const qint64 span = std::max<qint64>(0, last_max_time_ - last_min_time_);
    time_axis_->setFormat(time_format_for(span));
}

void CryptoChart::rebuild_chart() {
    series_->clear();
    last_min_price_ = last_max_price_ = -1;
    last_min_time_ = last_max_time_ = -1;
    cached_min_price_ = cached_max_price_ = -1;
    bounds_dirty_ = true;

    if (candles_.isEmpty())
        return;

    const int start = std::max(0, static_cast<int>(candles_.size()) - MAX_VISIBLE);
    double min_price = 1e18, max_price = 0;
    qint64 min_time = INT64_MAX, max_time = 0;

    // Collect the sets and add them in ONE append() — one chart relayout
    // instead of one per candle.
    QList<QCandlestickSet*> sets;
    sets.reserve(candles_.size() - start);
    for (int i = start; i < candles_.size(); ++i) {
        const auto& c = candles_[i];
        if (c.open <= 0.0 || c.high <= 0.0 || c.low <= 0.0 || c.close <= 0.0 || c.timestamp <= 0)
            continue;
        if (c.low > c.high || c.open > c.high || c.close > c.high)
            continue;
        sets.append(new QCandlestickSet(c.open, c.high, c.low, c.close, c.timestamp));
        min_price = std::min(min_price, c.low);
        max_price = std::max(max_price, c.high);
        if (c.timestamp < min_time)
            min_time = c.timestamp;
        if (c.timestamp > max_time)
            max_time = c.timestamp;
    }
    if (!sets.isEmpty())
        series_->append(sets);

    if (min_price < max_price) {
        cached_min_price_ = min_price;
        cached_max_price_ = max_price;
        bounds_dirty_ = false;
    }

    update_axes(min_price, max_price, min_time, max_time);
}

void CryptoChart::update_last_price_marker() {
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
    // the line, three times per live candle.
    last_price_line_->replace(QList<QPointF>{QPointF(static_cast<qreal>(last_min_time_), price),
                                             QPointF(static_cast<qreal>(last_max_time_), price)});

    QPen pen = last_price_line_->pen();
    pen.setColor(QColor(up ? colors::POSITIVE() : colors::NEGATIVE()));
    last_price_line_->setPen(pen);

    // Update the always-visible "last price" tag on the right axis.
    if (last_tag_bg_ && last_tag_txt_ && chart_) {
        const QPointF anchor = chart_->mapToPosition(QPointF(last_max_time_, price), series_);
        // Magnitude-scaled precision — a fixed 2 dp printed every sub-cent pair as 0.00.
        const QString text = pair_price(price, price_market_);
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

void CryptoChart::on_hover_position(const QPointF& chart_value_pos, const QPoint& view_pos) {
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
    // price" tag — otherwise it overlaps the live cursor price tag whenever
    // the cursor sits at the same y-level as the last close.
    if (last_tag_bg_)
        last_tag_bg_->setVisible(false);
    if (last_tag_txt_)
        last_tag_txt_->setVisible(false);

    constexpr qreal kPadX = 6;
    constexpr qreal kPadY = 3;

    // ── Price tag (right of plot) ──────────────────────────────────────────
    // Clamp Y so the tag never extends past the plot edges into the time tag.
    {
        const double price = chart_value_pos.y();
        price_tag_txt_->setText(pair_price(price, price_market_));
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

    // ── Time tag (below plot) ──────────────────────────────────────────────
    // Clamp X so it never extends into the price-axis gutter on the right or
    // off the left edge of the chart.
    {
        const qint64 ms = static_cast<qint64>(chart_value_pos.x());
        const QString fmt = time_format_for(std::max<qint64>(0, last_max_time_ - last_min_time_));
        time_tag_txt_->setText(QDateTime::fromMSecsSinceEpoch(ms).toString(fmt));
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

    // ── OHLC tooltip ───────────────────────────────────────────────────────
    // Find the candle whose timestamp is closest to the cursor.
    const qint64 cursor_ms = static_cast<qint64>(chart_value_pos.x());
    const trading::Candle* hit = nullptr;
    qint64 best = std::numeric_limits<qint64>::max();
    for (const auto& c : candles_) {
        const qint64 d = std::llabs(static_cast<qint64>(c.timestamp) - cursor_ms);
        if (d < best) {
            best = d;
            hit = &c;
        }
    }
    if (hit) {
        const bool up = hit->close >= hit->open;
        const double pct = (hit->close - hit->open) / std::max(1e-12, hit->open) * 100.0;
        const QString chg = fincept::ui::formatting::pct(pct, 2); // signed: never colour alone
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
                                   .arg(pair_price(hit->open, price_market_))  // %4
                                   .arg(green)                                 // %5 high colour
                                   .arg(pair_price(hit->high, price_market_))  // %6
                                   .arg(red)                                   // %7 low colour
                                   .arg(pair_price(hit->low, price_market_))   // %8
                                   .arg(dir_color)                             // %9 close + Δ%
                                   .arg(pair_price(hit->close, price_market_)) // %10
                                   .arg(chg));                               // %11
        ohlc_tooltip_->adjustSize();
        ohlc_tooltip_->setVisible(true);
    }
}

void CryptoChart::on_hover_leave() {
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
    // gone — recompute in case anything moved while we were hovering.
    update_last_price_marker();
}

} // namespace fincept::screens::crypto

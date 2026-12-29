#pragma once
// EquityChartPanel — the trading-tab price chart.
//
// Prefers the WebEngine-backed KLineChart (same engine as the Equity Research
// tab) when Qt WebEngine is available, and falls back to the Qt-Charts
// EquityChart otherwise. Exposes one uniform API to EquityTradingScreen so the
// screen never needs to know which backend is active. Candle data flows in via
// the existing broker path (BrokerCandle), so every broker that implements
// get_history works with no per-broker wiring.

#include "trading/TradingTypes.h"
#include "ui/charts/ChartDrawings.h"
#include "ui/charts/ChartOrderLine.h"

#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

class QMenu;
class QPushButton;
class QFrame;
class QLabel;
class QResizeEvent;

namespace fincept::ui {
class KLineChartWidget;
class PanelHeader;
}

namespace fincept::screens::equity {

class EquityChart;

class EquityChartPanel : public QWidget {
    Q_OBJECT
  public:
    explicit EquityChartPanel(QWidget* parent = nullptr);

    // Bulk-load historical candles (full reload on symbol/timeframe change).
    void set_candles(const QVector<trading::BrokerCandle>& candles);

    // Drop every candle from whichever backend is active. Used when the symbol
    // or timeframe changes and the new history could not be fetched, so the
    // previous symbol's series is never left on screen (#338).
    void clear_candles();

    // Roll a live quote into the forming candle (no-op in the fallback backend).
    void on_quote(const trading::BrokerQuote& quote);

    // Active timeframe label, one of TF_LABELS ("1m".."1w").
    QString current_timeframe() const;

    // Panel header title ("RELIANCE · NSE"): what the chart shows. The instrument itself — whose
    // drawings, exchange time and decimals the chart uses — is the hosting screen's
    // (IGroupLinked::current_symbol), read here and with every set of candles.
    void set_title(const QString& title);

    // What the user set on this chart: timeframe, chart type, scale, indicators, time zone and
    // decimals. Part of the hosting screen's own state; a change is reported to
    // ScreenStateManager for it. Drawings are not in it: they belong to the instrument
    // (ui::ChartDrawingStore).
    QVariantMap save_state() const;
    // True when the timeframe changed: the owner then has to request its history.
    bool restore_state(const QVariantMap& state);

    // ── Chart status overlay ─────────────────────────────────────────────────
    // An empty chart never sits as a bare grid (0–1 price axis, 00:00 labels):
    // whenever the panel holds no candles an opaque overlay covers the plot and
    // says why — loading, no data for this symbol/timeframe, or the failure
    // reason. Loading candles hides it; clearing them shows a default note until
    // the owner says more. The timeframe buttons stay outside the overlay.
    enum class StatusKind { Loading, NoData, Error };
    void show_status(StatusKind kind, const QString& title, const QString& detail = QString());
    void hide_status();
    bool has_candles() const { return has_candles_; }

    // ── On-chart position overlay (TradingView-style) ────────────────────────
    // Show/refresh the open position for the displayed symbol: a floating P&L
    // card with an EXIT button plus a dashed entry-price line in the chart.
    // `side` is "long"/"short"; `qty` is the absolute size.
    // `currency_code` = the position's price currency as quoted ("INR", "USD",
    // "GBp"): entry price in it, P&L in its major unit. Empty = unknown: no unit
    // is printed (never the display currency).
    void set_position(const QString& symbol, const QString& side, double qty, double entry_price,
                      const QString& exchange, const QString& product_type, const QString& currency_code = QString(),
                      double worth = 1.0); // money per 1.00 of price for one unit
    void clear_position();
    // Recompute the card's live P&L from the latest traded price (any backend).
    void update_pnl(double ltp);
    // The working orders, stops and targets of the instrument shown, instead of the ones before.
    // `redraw` puts a line that was dragged back to where it is.
    void set_order_lines(const QVector<fincept::ui::ChartOrderLine>& lines, bool redraw = false);

  signals:
    void timeframe_changed(const QString& tf);
    void order_line_moved(const QString& id, double price); // dragged there; see set_order_lines()
    // Right-click chart trading: forwarded from the active backend (KLineChart or
    // the Qt-Charts fallback). `price` is the y-axis value under the cursor.
    void buy_requested(double price);
    void sell_requested(double price);
    void add_to_watchlist_requested();
    // STOP / TARGET on the position card.
    void protect_position_requested(const QString& symbol, const QString& product_type);
    // Emitted when the user clicks EXIT on the position card. The screen confirms
    // and routes the square-off (it owns the active account).
    void exit_position_requested(const QString& symbol, const QString& exchange, const QString& product_type,
                                 const QString& side, double qty);

  protected:
    void resizeEvent(QResizeEvent* e) override;
    // First show: the KLineChart (WebEngine) view is revealed one event-loop turn
    // later — see the comment in the .cpp (single screen per panel).
    void showEvent(QShowEvent* e) override;
    // Drag-to-move the position card (it's mouse-draggable so it never has to
    // sit over the price axis).
    bool eventFilter(QObject* obj, QEvent* ev) override;

  private:
    void build_kline_ui();
    void build_fallback_ui();
    // KLineChart's WebEngine renderer died (#411) — tear it down and switch to
    // the Qt-Charts fallback for the rest of this panel's life.
    void swap_kline_for_fallback();
    void build_position_card();
    void refresh_position_card();
    void layout_position_card();
    void draw_position_line();
    void set_active_tf(int idx);
    void mark_active_tf(); // highlights active_tf_'s button
    static qint64 interval_ms_for(const QString& tf);
    int bar_seconds() const { return int(interval_ms_for(current_timeframe()) / 1000); }

    // ── Instrument, axes and drawings (KLine backend) ────────────────────────
    // The bars on screen and the drawings the page has on them.
    struct ShownBars {
        fincept::ui::chart_drawings::Series series;
        QString instrument; // ChartDrawingStore key; empty = nothing is stored for it
        QVector<fincept::ui::chart_drawings::PageDrawing> drawings;
    };
    void sync_instrument();
    ShownBars& begin_bars();
    void set_kline_candles(const QVector<trading::BrokerCandle>& candles);
    QJsonObject page_candle(qint64 page_ms, double open, double high, double low, double close, double volume);
    int instrument_decimals() const; // what the prices on screen are quoted with
    void apply_axes();
    void fill_axes_menu();
    void show_drawings();
    void on_drawings_changed(int series, const QJsonArray& reported);
    // Has the hosting screen's state stored soon (see save_state).
    void report_state_change();

    void build_status_overlay();
    // (Re)attach the overlay to the active backend's plot widget (KLine view or
    // the Qt-Charts plot) — called after each backend is built.
    void bind_status_body();
    void layout_status_overlay();

    // ── KLine backend (WebEngine available) ──────────────────────────────────
    fincept::ui::KLineChartWidget* kline_ = nullptr;
    bool kline_reveal_pending_ = false; // kline_ built hidden, shown after the first show
    fincept::ui::PanelHeader* header_ = nullptr; // "CHART · SYMBOL" + timeframes (KLine backend)
    QWidget* tf_bar_ = nullptr; // timeframe button row (KLine backend only), in the header
    QPushButton* tf_buttons_[6] = {};
    int active_tf_ = 2; // "15m" — matches EquityChart's default
    QPushButton* axes_btn_ = nullptr; // time zone and decimals, beside the timeframes
    QMenu* axes_menu_ = nullptr;

    QString symbol_;
    QString exchange_;
    QString instrument_; // ChartDrawingStore key of symbol_
    const fincept::core::market::Venue* venue_ = nullptr;
    // Newest last. The page may report a change to bars that have just been replaced: the ones
    // before are kept to read it with.
    QVector<ShownBars> shown_;
    int last_series_ = 0;
    QString page_instrument_; // whose drawings the page has
    QString page_note_;       // what it says about them
    fincept::ui::chart_drawings::SessionNumbers sessions_{0, nullptr};
    QVector<double> recent_closes_;
    QVector<double> recent_volumes_;
    fincept::ui::chart_drawings::AxisZone zone_choice_ = fincept::ui::chart_drawings::AxisZone::Automatic;
    int decimals_choice_ = -1; // -1 = the instrument's
    // The page's settings while there is no page to hold them (fallback backend).
    QJsonObject kept_settings_;

    // Forming-bar state for live updates (milliseconds — BrokerCandle units).
    bool have_bar_ = false;
    qint64 bar_ts_ms_ = 0;
    qint64 bar_page_ms_ = 0; // the same bar on the KLine page (chart_drawings::page_time)
    double bar_open_ = 0;
    double bar_high_ = 0;
    double bar_low_ = 0;
    double bar_close_ = 0;
    double bar_vol_ = 0;

    // ── Fallback backend (no WebEngine) ──────────────────────────────────────
    EquityChart* fallback_ = nullptr;

    // ── Status overlay (see show_status) ─────────────────────────────────────
    QFrame* status_frame_ = nullptr;
    QLabel* status_title_ = nullptr;
    QLabel* status_detail_ = nullptr;
    QPointer<QWidget> status_body_; // plot widget the overlay covers (geometry source)
    int status_kind_ = -1;          // last applied StatusKind (restyle only on change)
    bool has_candles_ = false;

    // ── Position overlay (floating card; works over either backend) ───────────
    QFrame* pos_card_ = nullptr;
    QLabel* pos_title_lbl_ = nullptr;
    QLabel* pos_pnl_lbl_ = nullptr;
    QPushButton* pos_exit_btn_ = nullptr;
    QVector<fincept::ui::ChartOrderLine> order_lines_;
    bool has_position_ = false;
    QString pos_symbol_;
    QString pos_side_; // "long" | "short"
    QString pos_exchange_;
    QString pos_product_;
    double pos_worth_ = 1.0;
    QString pos_currency_; // price currency as quoted (e.g. "INR", "GBp"); empty = unknown, no unit
    double pos_qty_ = 0.0;
    double pos_entry_ = 0.0;
    double pos_ltp_ = 0.0;
    // Last applied P&L sign (+1 / -1 / 0=unset). setStyleSheet() forces a full
    // style re-parse + re-polish, so on the per-tick refresh we only touch the
    // P&L label's stylesheet when the sign (hence color) actually flips.
    int pos_pnl_sign_ = 0;
    // Drag state — once the user moves the card it stays where they put it.
    QPoint pos_drag_offset_;
    bool pos_dragging_ = false;
    bool pos_card_moved_ = false;
};

} // namespace fincept::screens::equity

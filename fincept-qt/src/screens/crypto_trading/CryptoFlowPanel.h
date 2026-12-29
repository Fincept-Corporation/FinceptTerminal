#pragma once
// CryptoFlowPanel — what trading this pair costs and who moves its price, worked out from the order
// book, the trade tape and the candles the screen already receives: the cost of an order by size,
// buyers minus sellers under the price, the largest orders and what followed them, volume by price,
// the funding of a contract, and how often the order book's own signal was right in this session.
//
// A plain view: the host hands it data, it never asks for any. Prices are in the quote asset,
// amounts in BASE units (a host whose venue counts contracts converts them first), rates are
// fractions, times epoch ms.

#include "services/analytics/FlowEvidence.h"

#include <QElapsedTimer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <limits>

class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTableWidget;

namespace fincept::ui {
class BarCellDelegate;
class InsightList;
class KpiStrip;
class PanelHeader;
class PriceProfileChart;
class RangeRows;
class TimeSeriesChart;
} // namespace fincept::ui

namespace fincept::screens::crypto {

struct FlowCandle {
    qint64 ms = 0;
    double open = 0;
    double high = 0;
    double low = 0;
    double close = 0;
    double volume = 0;
};

/// What only a contract has. NaN / 0 = not known.
struct FlowContract {
    double funding = std::numeric_limits<double>::quiet_NaN(); ///< one payment; positive = longs pay shorts
    double mark = std::numeric_limits<double>::quiet_NaN();
    double index = std::numeric_limits<double>::quiet_NaN();
    qint64 next_funding_ms = 0;
    double funding_hours = std::numeric_limits<double>::quiet_NaN(); ///< between two payments, as the exchange says
};

class CryptoFlowPanel : public QWidget {
    Q_OBJECT
  public:
    explicit CryptoFlowPanel(QWidget* parent = nullptr);

    /// The market the book and the tape come from ("BTC/USDT", a contract "BTC/USDT:USDT"). Another
    /// one drops both; candles, fee and funding stay, they may have arrived before it was known.
    void set_market(const QString& symbol, bool contract);
    /// Another pair or venue: drops everything.
    void reset();
    /// Shown while there is no data yet ("" = waiting for the feed).
    void set_notice(const QString& text);

    /// Price / amount levels, in any order. Every call may also count as one look of the session.
    void set_book(const services::analytics::micro::Levels& bids, const services::analytics::micro::Levels& asks,
                  qint64 now_ms);
    void add_print(const services::analytics::micro::Print& print, const QString& id);
    /// The loaded bars, oldest first; `add_candles` updates the last bar or appends.
    void set_candles(const QVector<FlowCandle>& candles);
    void add_candles(const QVector<FlowCandle>& candles);
    /// Fraction of the order value (0.001 = 0.10 %).
    void set_taker_fee(double fee);
    void set_contract(const FlowContract& contract);

  protected:
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void build();
    void drop_feed();
    void place_cards();
    void retranslate();
    /// Draws what is due, once the current batch of data is in. Data that arrives while the panel is
    /// hidden is kept and drawn when it is shown.
    void data_changed();
    void render(bool everything);
    void render_tiles();
    void render_cost();
    void render_push();
    void render_orders();
    void render_profile();
    void render_signal();
    void render_readings();
    void order_size_entered();

    double fee_bps() const { return fee_ * 10'000.0; }
    QString money(double value) const;
    QString size_text(double value) const; ///< an order size: "USDT 100K"
    QString amount(double base_units) const;
    QString price(double value) const;
    QString sentence(const services::analytics::flow::FlowFact& fact, QString* basis) const;

    // ── Data of the pair on screen ──
    QString symbol_;
    QString base_;
    QString quote_;
    bool contract_market_ = false;
    QString notice_;
    services::analytics::micro::Book book_;
    services::analytics::flow::PrintTape tape_;
    QVector<services::analytics::flow::Look> looks_;
    QVector<FlowCandle> candles_;
    double fee_ = std::numeric_limits<double>::quiet_NaN();
    FlowContract contract_;
    double order_value_ = std::numeric_limits<double>::quiet_NaN(); ///< size the user looks at, in the quote asset
    bool order_value_typed_ = false;

    // ── What was worked out for the last drawing ──
    services::analytics::flow::FlowReading reading_;
    QVector<services::analytics::micro::FlowBar> bars_;
    services::analytics::micro::VolumeProfile profile_data_;
    QVector<services::analytics::flow::Sweep> sweeps_;
    qint64 bucket_ms_ = 0;

    bool queued_ = false;
    QElapsedTimer book_drawn_;
    QElapsedTimer rest_drawn_;

    QGridLayout* grid_ = nullptr;
    QVector<QFrame*> cards_;
    int columns_ = 0;
    ui::KpiStrip* tiles_ = nullptr;
    ui::PanelHeader* cost_header_ = nullptr;
    QLabel* size_label_ = nullptr;
    QLineEdit* size_edit_ = nullptr;
    ui::TimeSeriesChart* cost_ = nullptr;
    int cost_buy_ = -1;
    int cost_sell_ = -1;
    int cost_beyond_ = -1;
    ui::PanelHeader* push_header_ = nullptr;
    ui::TimeSeriesChart* push_ = nullptr;
    int push_price_ = -1;
    int push_total_ = -1;
    int push_total_pane_ = -1;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::PanelHeader* orders_header_ = nullptr;
    QStackedWidget* orders_stack_ = nullptr; ///< the table, or why it is empty
    QTableWidget* orders_ = nullptr;
    ui::BarCellDelegate* order_bar_ = nullptr;
    QLabel* orders_wait_ = nullptr;
    ui::PanelHeader* profile_header_ = nullptr;
    ui::PriceProfileChart* profile_ = nullptr;
    ui::PanelHeader* signal_header_ = nullptr;
    ui::RangeRows* signal_ = nullptr;
};

} // namespace fincept::screens::crypto

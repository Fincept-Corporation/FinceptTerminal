#pragma once
// PolymarketEdgePanel — the ANALYSIS page of a prediction market: is this price worth the money?
//
//   order     the side and size to look at, and the user's own chance for it
//   tiles     what the market says, where the order breaks even, what it wins, loses and earns until the
//             end, the edge at the user's own estimate and the stake the Kelly rule derives from it
//   event     the Yes prices of all answers and what they add up to
//   offers    how many contracts are on offer up to which break-even chance
//   trades    the last trades, all in terms of the first outcome
//   holders   how much the largest accounts hold and what they paid
//   readings  what stands out, in sentences
//
// A plain widget: it is handed what the detail panel already has and fetches nothing. The figures come
// from services/prediction/PredictionEdge. While hidden it only keeps what it is given.

#include "services/prediction/PredictionEdge.h"

#include <QDateTime>
#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QDoubleSpinBox;
class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;

namespace fincept::ui {
class BarChart;
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens::polymarket {

class PolymarketOfferChart;

/// The selected market, in the words and units the page needs.
struct EdgeMarket {
    QString id{};
    QString question{};
    QString first = QStringLiteral("Yes"); ///< names of the two outcomes
    QString second = QStringLiteral("No");
    QString currency = QStringLiteral("USD");     ///< what a contract pays out in
    double price = services::prediction::kNoOdds; ///< of the first outcome, 0..1
    QDateTime ends{};
    bool closed = false;
    bool names_holders = true; ///< the exchange publishes who holds what
};

class PolymarketEdgePanel : public QWidget {
    Q_OBJECT
  public:
    explicit PolymarketEdgePanel(QWidget* parent = nullptr);

    /// Another `id` empties the page, the user's estimate included: it was about another question.
    void set_market(const EdgeMarket& market);
    /// All questions of the market's event, the selected one included.
    void set_event(const QString& title, const QVector<services::prediction::EventQuestion>& questions,
                   services::prediction::Exclusivity exclusivity);
    /// The book of the FIRST outcome; it holds the offers of both.
    void set_book(const services::prediction::PredictionOrderBook& book);
    void set_fee(const services::prediction::TradingFee& fee);
    void set_trades(const QVector<services::prediction::PredictionTrade>& trades);
    void set_holders(const QVector<services::prediction::HolderPosition>& holders);
    /// Contracts of each side there are; NaN = not known.
    void set_open_interest(double contracts);

    /// The order to look at.
    void set_order(bool first, double contracts);
    /// The user's own chance for the first outcome, 0..1; NaN = none.
    void set_estimate(double chance);

  signals:
    /// Another answer of the event was clicked.
    void question_selected(const QString& id);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    /// What has changed since the page was last drawn.
    enum Part { Event = 1, Trade = 2, Flow = 4, Holders = 8, All = 15 };

    void build_order_row(QBoxLayout* into);
    void retranslate();
    /// Draws the parts now, or when the page is next shown.
    void refresh(int parts);
    void work_out(int parts);
    void render_order();
    void fit_question();
    void render_tiles();
    void render_event();
    void render_offers();
    void render_flow();
    void render_holders();
    void render_readings();
    void place_cards();
    /// The event has other questions, or that is not known yet. One question says nothing beyond its price.
    bool shows_event() const { return !has_event_ || questions_.size() > 1; }
    QString side_name(bool first) const { return first ? market_.first : market_.second; }
    QString sentence(const services::prediction::EdgeFact& f, QString* basis) const;
    QString span_text(qint64 ms) const;

    // What the page was given.
    EdgeMarket market_;
    QString event_title_;
    QVector<services::prediction::EventQuestion> questions_;
    services::prediction::Exclusivity exclusivity_ = services::prediction::Exclusivity::Unknown;
    services::prediction::PredictionOrderBook book_;
    services::prediction::TradingFee fee_;
    QVector<services::prediction::PredictionTrade> trades_;
    QVector<services::prediction::HolderPosition> holders_;
    double open_interest_ = services::prediction::kNoOdds;
    bool has_book_ = false;
    bool has_trades_ = false;
    bool has_holders_ = false;
    bool has_event_ = false;
    // What the user entered. The estimate is kept for the first outcome.
    bool buy_first_ = true;
    double contracts_ = 100;
    double estimate_ = services::prediction::kNoOdds;

    // Worked out from both.
    services::prediction::EdgeView view_;
    QVector<services::prediction::OfferStep> steps_;
    int pending_ = All;

    QLabel* question_ = nullptr;
    QPushButton* first_button_ = nullptr;
    QPushButton* second_button_ = nullptr;
    QLabel* contracts_label_ = nullptr;
    QDoubleSpinBox* contracts_edit_ = nullptr;
    QLabel* estimate_label_ = nullptr;
    QDoubleSpinBox* estimate_edit_ = nullptr;
    QLabel* order_note_ = nullptr;
    ui::KpiStrip* tiles_ = nullptr;

    QGridLayout* grid_ = nullptr;
    int arrangement_ = -1; ///< of the cards, see place_cards()
    QFrame* event_card_ = nullptr;
    ui::PanelHeader* event_header_ = nullptr;
    QLabel* event_note_ = nullptr;
    ui::RangeRows* event_rows_ = nullptr;
    QFrame* offers_card_ = nullptr;
    ui::PanelHeader* offers_header_ = nullptr;
    PolymarketOfferChart* offers_ = nullptr;
    QFrame* flow_card_ = nullptr;
    ui::PanelHeader* flow_header_ = nullptr;
    QLabel* flow_legend_ = nullptr;
    ui::ScatterChart* flow_ = nullptr;
    QFrame* holders_card_ = nullptr;
    ui::PanelHeader* holders_header_ = nullptr;
    QBoxLayout* holders_box_ = nullptr;
    ui::BarChart* holder_shares_ = nullptr;
    ui::RangeRows* holder_entries_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens::polymarket

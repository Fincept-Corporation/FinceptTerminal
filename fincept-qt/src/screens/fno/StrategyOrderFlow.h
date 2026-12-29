#pragma once
// StrategyOrderFlow — trades all legs of a strategy in one go, on paper or LIVE: asks once
// (OrderConfirmDialog), sends (UnifiedTrading::place_basket_orders: bought legs first, nothing more after a
// refusal), reads in the broker's order book what became of each leg, since a broker can take an order and
// refuse it a moment later, and offers to take back what went out without the rest.
//
// One strategy at a time. The screen that owns it may close meanwhile: the orders are the broker's by then, and
// OrderWatch reports them.

#include "screens/fno/StrategyTicket.h"
#include "services/options/StrategyOrders.h"
#include "trading/TradingTypes.h"

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <optional>

namespace fincept::screens::fno {

class StrategyOrderFlow : public QObject {
    Q_OBJECT
  public:
    /// `screen` owns it and is the parent of its dialogs.
    explicit StrategyOrderFlow(QWidget* screen);

    /// Nothing happens while an earlier strategy is on its way.
    void trade(const StrategyTicket& ticket);
    bool busy() const { return busy_; }

  signals:
    void busy_changed(bool busy);
    /// What the broker asks for the strategy that was just confirmed.
    void margin_known(const fincept::services::options::StrategyMargin& margin);

  private:
    void send(const StrategyTicket& ticket, const QString& account_id,
              const fincept::services::options::StrategyTerms& terms);
    void on_answers(const fincept::trading::BasketOrderResult& answers);
    void on_book(const QVector<fincept::trading::BrokerOrderInfo>& book);
    /// Says what became of the legs, and asks what to do when some are missing.
    void report();
    void take_back();
    void set_busy(bool busy);
    void warn(const QString& title, const QString& text);

    QPointer<QWidget> screen_;
    bool busy_ = false;

    // The strategy on its way
    QString name_;
    QString currency_;
    QString account_id_;
    bool simulated_ = true;
    QVector<fincept::trading::UnifiedOrder> orders_;
    QStringList contracts_; ///< per order: its contract's name for the user
    fincept::trading::BasketOrderResult answers_;
    QVector<fincept::services::options::LegOutcome> outcomes_;
    bool looking_ = false; ///< waiting for the broker's order book
    QTimer patience_;
};

} // namespace fincept::screens::fno

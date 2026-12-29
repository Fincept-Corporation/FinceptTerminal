#pragma once
// StrategyOrders — the legs of an option strategy as orders: what each contract is called, how a leg that is
// too large for the exchange is cut up, what margin the broker asks for all of it, and what became of each
// order. No widgets: screens/fno/StrategyOrderFlow asks, sends and reports.

#include "trading/BrokerInterface.h"
#include "trading/TradingTypes.h"

#include <QString>
#include <QVector>

#include <optional>

namespace fincept::services::options {

/// One contract as orders name it: the app's own name, which every broker adapter translates.
struct OrderContract {
    QString symbol;
    QString exchange;
    int lot_size = 0; ///< 0 = the instrument list does not have the contract
    double tick = 0.05;
};

/// `symbol` (any spelling) on `exchange` ("NFO"). One that the broker's list does not have keeps its name.
OrderContract order_contract(const QString& broker_id, const QString& symbol, const QString& exchange);

struct StrategyOrderLeg {
    OrderContract contract;
    bool buy = true;
    int lots = 0;
    int lot_size = 0;
    double last = 0; ///< premium per unit now
    double bid = 0;  ///< 0 = not quoted
    double ask = 0;
    qint64 token = 0;
    double most = 0; ///< the exchange's limit for one order; 0 = none known

    double quantity() const { return double(lots) * lot_size; }
};

/// How all legs are sent.
struct StrategyTerms {
    bool paper = true;
    fincept::trading::ProductType product = fincept::trading::ProductType::Margin;
    /// Limit orders that trade at once if the quotes still stand: buying at the ask, selling at the bid. Else
    /// market orders (paper: filled at the last premium).
    bool at_quotes = false;
    QString source; ///< UnifiedOrder::source
};

/// The limit price of a leg sent at the quotes, on the contract's tick; 0 = its side is not quoted.
double quoted_limit(const StrategyOrderLeg& leg);

/// The orders of `legs`: all of the bought ones first, each in pieces the exchange takes. Paper orders are
/// never cut.
QVector<fincept::trading::UnifiedOrder> strategy_orders(const QVector<StrategyOrderLeg>& legs,
                                                        const StrategyTerms& terms);

struct StrategyMargin {
    enum class Basis {
        None,      ///< the broker gives no figure: `reason`
        Basket,    ///< for all legs together, what they save each other taken off
        SumOfLegs, ///< the broker computes single orders only: more than it will really block
    };
    Basis basis = Basis::None;
    double required = 0;
    double without_savings = 0; ///< Basket: the same without what the legs save each other; 0 = not said
    QString reason;
    std::optional<double> available; ///< funds free for new orders
};

/// Asks the broker what `legs` need. BLOCKING, up to one request per leg and two more.
StrategyMargin strategy_margin(fincept::trading::IBroker& broker, const fincept::trading::BrokerCredentials& creds,
                               const QVector<StrategyOrderLeg>& legs, const StrategyTerms& terms);

struct LegOutcome {
    enum class State {
        Filled,
        Open,      ///< at the exchange, not (all) filled yet
        Cancelled, ///< taken, and ended without filling (all)
        Refused,
        NotSent, ///< held back because an earlier leg was refused
        Unknown, ///< nobody has said what became of it
    };
    State state = State::Unknown;
    double filled = 0;
    double avg_price = 0;
    QString message; ///< the broker's words
};

/// What became of `orders` (strategy_orders()), whose answers are `sent`, one each and in the same order.
/// `book`: the broker's orders, read afterwards; nothing = not read, and then an accepted live order is
/// Unknown. A paper market order has filled when it was accepted.
QVector<LegOutcome> strategy_outcomes(const QVector<fincept::trading::UnifiedOrder>& orders,
                                      const fincept::trading::BasketOrderResult& sent, bool paper,
                                      const std::optional<QVector<fincept::trading::BrokerOrderInfo>>& book);

struct StrategyTally {
    int filled = 0;
    int waiting = 0; ///< open, or not known
    int missing = 0; ///< refused, cancelled or never sent

    /// Every leg is there.
    bool whole() const { return waiting == 0 && missing == 0; }
    /// Some legs are, or may be, without the others.
    bool torn() const { return missing > 0 && filled + waiting > 0; }
};
StrategyTally tally(const QVector<LegOutcome>& outcomes);

/// Of the orders the broker took, those of one side: what unwind_basket_legs() is given.
QVector<fincept::trading::BasketOrderResult::OrderResult>
accepted_orders(const QVector<fincept::trading::UnifiedOrder>& orders, const fincept::trading::BasketOrderResult& sent,
                fincept::trading::OrderSide side);

} // namespace fincept::services::options

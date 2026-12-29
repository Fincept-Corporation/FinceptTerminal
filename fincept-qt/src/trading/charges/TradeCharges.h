#pragma once
// TradeCharges — what one executed order costs besides its price, and the price at which a
// position has paid that back.
//
// On India's exchanges: the rates in force on the day of the trade (transaction tax, exchange,
// regulator, stamp duty, GST), from the one dated table in TradeCharges.cpp, and the brokerage of a
// plan. That is an ESTIMATE and must be called one: the contract note rounds the tax and the stamp
// duty of a day to whole rupees, so it can differ by up to a rupee for each.
// Elsewhere: the plan alone. What else was charged only the broker can say.
//
//   charges::Order order;
//   order.exchange = "NFO"; order.symbol = "NIFTY29DEC2625000CE"; order.buy = true;
//   order.quantity = 75; order.price = 120.5; order.day = today;
//   const auto cost = charges::order_charges(order, plan);      // cost->total(), cost->stt, …
//   const auto price = charges::break_even_price(order, plan);  // sell above this
//   "estimated, rates as of " + charges::rates_checked()
//
// The user's plan of a broker is in BrokeragePlans.h. Qt Core only; covered by
// tests/tst_trade_charges.cpp.

#include <QDate>
#include <QString>

#include <optional>

namespace fincept::trading::charges {

/// Each item on its own, in the currency of the order.
struct Charges {
    double brokerage = 0;
    double stt = 0;        ///< securities / commodities transaction tax
    double exchange = 0;   ///< the exchange's fee, its investor-protection contribution included
    double regulator = 0;  ///< SEBI's turnover fee
    double stamp = 0;      ///< stamp duty
    double gst = 0;        ///< on brokerage, exchange and regulator
    double depository = 0; ///< for shares sold out of the depository account

    double total() const { return brokerage + stt + exchange + regulator + stamp + gst + depository; }
    Charges& operator+=(const Charges& other);
    /// This part of them (0..1).
    Charges scaled(double share) const;
};

/// What the broker takes. Percentages are of the order's value (options: of the premium).
struct BrokeragePlan {
    double percent = 0;
    double max_per_order = 0; ///< of `percent` and `delivery_percent`; 0 = no limit
    // India only
    double delivery_percent = 0;  ///< of shares taken or given in delivery, instead of `percent`
    double per_option_order = 0;  ///< of an option order, instead of `percent`
    double per_delivery_sale = 0; ///< the depository's charge when shares leave the account, tax included
    // Any market
    double per_order = 0;     ///< on top, for every order
    double per_unit = 0;      ///< on top, for every share or contract
    double min_per_order = 0; ///< at least this much in all

    bool operator==(const BrokeragePlan& other) const = default;
    /// Takes nothing. As brokerage_plan() of a broker outside India: nobody has said what it takes, and
    /// the costs are not known.
    bool is_empty() const { return *this == BrokeragePlan{}; }
};

/// What most Indian discount brokers take: 0.03 % and at most 20 an order, 20 for an option order,
/// nothing for delivery.
BrokeragePlan indian_plan();

QString plan_to_json(const BrokeragePlan& plan);
/// Nothing when the text is no plan.
std::optional<BrokeragePlan> plan_from_json(const QString& json);

struct Order {
    QString exchange; ///< as in the app: "NSE", "BSE", "NFO", "BFO", "CDS", "BCD", "MCX", "NCO", …
    QString symbol;   ///< "RELIANCE", "NIFTY29DEC2625000CE"
    bool buy = true;
    double quantity = 0;
    double price = 0;
    double multiplier = 1; ///< what one point of price is worth for one unit
    /// Shares: how much of `quantity` is bought and sold on the same day; the rest is delivered.
    double intraday_quantity = 0;
    /// Not traded: the exchange settled the contract on its last day, at `price`.
    bool settled_at_expiry = false;
    QDate day; ///< of the trade, on the exchange's calendar
};

/// One of India's exchanges, whose rates are in the table.
bool is_indian_exchange(const QString& exchange);

/// What one point of price is worth for one unit of quantity, where the broker counts `lot_size` units
/// as one lot (Instrument::lot_size): 1 for shares and for contracts on shares and indices, 100 for a
/// US option, 0.1 for a GOLDM future of a broker whose lot is 100 (grams, priced per 10). Nothing for
/// a contract whose size is not known here: ask, never take 1.
std::optional<double> point_value(const QString& exchange, const QString& symbol, double lot_size = 1);

/// Nothing when no rate is known for that exchange, contract or day (the table starts on 1 July 2020,
/// when stamp duty became the same in all of India), or the order has no size.
std::optional<Charges> order_charges(const Order& order, const BrokeragePlan& plan);

/// The price at which closing the position `entry` opened, in one order on the same terms, pays for
/// both orders. Nothing when there is none above zero, or no rate is known.
std::optional<double> break_even_price(const Order& entry, const BrokeragePlan& plan);

/// The day the table was last compared with the exchanges' and brokers' price lists.
QDate rates_checked();

} // namespace fincept::trading::charges

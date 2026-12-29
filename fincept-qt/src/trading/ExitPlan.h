#pragma once
// ExitPlan — the stop-loss and target of an entry order, or of a position already held, and the
// rules that protect it. ExitPlans keeps the plans and carries the steps out.
//
// Nothing is sent before the entry fills: an exit for shares that were never bought would open a
// short. Then exactly what has filled is covered, in the strongest way the venue offers:
//
//   Trigger    a trigger order at the broker (GTT; with a stop and a target the one cancels the
//              other). It lives there, whether the terminal is open or not.
//   Resting    a stop order in the exchange's book. The terminal watches the target: when the
//              price gets there, that same order becomes a limit order at the target. There is
//              never a second exit order that could fill as well. Where orders end with the day,
//              the terminal places it again when the market opens.
//   Simulated  a paper position: the terminal watches both prices.
//
// An order that has been taken is not an order that has filled: the plan of a position that another
// order is to close lives on (Closing) until that order has filled.
//
// Pure rules, Qt Core only; covered by tests/tst_exit_plan.cpp.

#include "trading/TradingTypes.h"
#include "trading/brokers/MarketProtection.h"

#include <QHash>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::trading {

enum class ExitMethod { Trigger, Resting, Simulated };
enum class ExitState {
    Waiting, ///< for the entry to fill
    Active,  ///< what is held is covered
    Taking,  ///< Resting: the order has been moved to the target
    Done,
    Failed,    ///< the position is NOT protected; `note` says why
    Overnight, ///< Resting: the day took the order; it goes in again when the market opens
    Closing,   ///< other orders are to close the position. Its exits have been taken back for them, and
               ///< go in again if those do not fill
    Sending,   ///< the entry is on its way: nobody knows yet whether the broker took it
};

struct ExitPlan {
    qint64 id = 0;
    QString account_id;     // a broker account; empty for a paper portfolio
    QString portfolio_id;   // the paper portfolio; empty for a broker account
    QString entry_order_id; // empty: made for a position that was held already
    QString symbol;
    QString exchange;
    QString product; // as product_to_broker_str(); empty where the venue has none
    QString instrument_token;
    OrderSide entry_side = OrderSide::Buy;
    double stop = 0; // 0 = none
    double target = 0;
    double trail = 0;   // > 0: the stop follows the price at this distance, while the terminal is open
    bool live = true;   // false: made at the broker's paper venue. The one is no business of the other
    double ordered = 0; // the size of the entry order
    ExitMethod method = ExitMethod::Simulated;
    ExitState state = ExitState::Waiting;
    double opened = 0;  // of the entry, what has filled as far as the terminal knows
    double netted = 0;  // of that, what needs no exit: it closed an older position on the other side
                        // first, or has been sold since
    double covered = 0; // the quantity the exits are for (Closing: were for)
    double asked = 0;   // an exit order for this much has gone out, and nobody has confirmed it
    QStringList orders; // the trigger orders (Trigger), the one resting order (Resting), or the orders
                        // that are to close the position (Closing)
    QString note;
    qint64 created_ms = 0;
    qint64 placed_ms = 0; // when its last order went out
    int version = 0;      // in memory: counts its changes, so that nobody writes an older one back
};

inline bool exit_is_open(const ExitPlan& plan) {
    return plan.state != ExitState::Done && plan.state != ExitState::Failed;
}

/// What has been bought and has no exit yet: it is on its way.
inline double exit_due(const ExitPlan& plan) {
    return plan.state == ExitState::Closing ? 0 : std::max(0.0, plan.opened - plan.netted - plan.covered);
}

/// How much of the position it looks after: what its exits cover, and what is on its way to them.
inline double exit_covers(const ExitPlan& plan) {
    return plan.covered + exit_due(plan);
}

/// UnifiedOrder::source of its exit orders.
inline QString exit_source(const ExitPlan& plan) {
    return QStringLiteral("exit_plan:%1").arg(plan.id);
}

inline OrderSide exit_side(const ExitPlan& plan) {
    return plan.entry_side == OrderSide::Buy ? OrderSide::Sell : OrderSide::Buy;
}

/// Are `stop` and `target` on the right sides of `price` for a position opened with `entry`?
/// 0 = not set; an unknown price (0) only lets them be compared with each other.
inline bool exit_levels_fit(OrderSide entry, double price, double stop, double target) {
    const double sign = entry == OrderSide::Buy ? 1.0 : -1.0;
    const auto above = [sign](double a, double b) { return (a - b) * sign > 0; };
    if (stop > 0 && target > 0 && !above(target, stop))
        return false;
    if (price <= 0)
        return true;
    return (stop <= 0 || above(price, stop)) && (target <= 0 || above(target, price));
}

inline bool stop_reached(const ExitPlan& plan, double price) {
    if (plan.stop <= 0 || price <= 0)
        return false;
    return plan.entry_side == OrderSide::Buy ? price <= plan.stop : price >= plan.stop;
}

inline bool target_reached(const ExitPlan& plan, double price) {
    if (plan.target <= 0 || price <= 0)
        return false;
    return plan.entry_side == OrderSide::Buy ? price >= plan.target : price <= plan.target;
}

/// Where a trailing stop belongs now that the price is `price`; 0 while it stays where it is. It only
/// ever moves towards the profit, and by a tenth of its distance at least: brokers limit how often an
/// order may be changed (Zerodha: 25 times). `tick` 0 = any price will do.
inline double trailed_stop(const ExitPlan& plan, double price, double tick) {
    if (plan.trail <= 0 || plan.stop <= 0 || price <= 0 || plan.state != ExitState::Active)
        return 0;
    const double sign = plan.entry_side == OrderSide::Buy ? 1.0 : -1.0;
    double wanted = price - sign * plan.trail;
    if (tick > 0) { // the tick that is further away from the price
        const double steps = wanted / tick;
        wanted = std::round((sign > 0 ? std::floor(steps + 1e-6) : std::ceil(steps - 1e-6)) * tick * 1e6) / 1e6;
    }
    return wanted > 0 && (wanted - plan.stop) * sign >= std::max(plan.trail / 10, tick) - 1e-9 ? wanted : 0;
}

/// What a venue can do for this product.
struct ExitMeans {
    bool simulated = false;
    bool trigger_orders = false;
    bool one_cancels_other = false;
    bool day_orders = false;  // an order in the book ends with the day
    bool squares_off = false; // the broker closes intraday positions itself when the day ends
};

/// How the instrument's market takes prices and orders.
struct ExitRules {
    double tick = 0.05;
    bool option = false;    // its price jumps: a stop needs more room
    bool stop_limit = true; // a stop order needs a limit there
    bool day_orders = true; // as in ExitMeans
};

inline ExitMethod exit_method(const ExitMeans& means, double stop, double target) {
    if (means.simulated)
        return ExitMethod::Simulated;
    const bool both = stop > 0 && target > 0;
    return means.trigger_orders && (!both || means.one_cancels_other) ? ExitMethod::Trigger : ExitMethod::Resting;
}

struct ExitStep {
    enum class Kind {
        Nothing,
        PlaceTrigger, ///< a trigger order for `quantity` more
        PlaceResting, ///< the resting order, for `quantity`
        Resize,       ///< the resting order now covers `quantity` in all
        Cover,        ///< Simulated: only remember that `quantity` is held
        ExitNow,      ///< `quantity` more, but the price is beyond the stop already: out at the market
    };
    Kind kind = Kind::Nothing;
    double quantity = 0;
};

/// The step to take now that `held` of the entry has filled (it only ever grows).
inline ExitStep cover_step(const ExitPlan& plan, double held, double last_price) {
    using Kind = ExitStep::Kind;
    if (!exit_is_open(plan) || held <= plan.covered + 1e-9)
        return {};
    if (plan.method == ExitMethod::Simulated)
        return {Kind::Cover, held};
    if (stop_reached(plan, last_price))
        return {Kind::ExitNow, held - plan.covered};
    if (plan.method == ExitMethod::Trigger)
        return {Kind::PlaceTrigger, held - plan.covered};
    return {plan.orders.isEmpty() ? Kind::PlaceResting : Kind::Resize, held};
}

/// Should the resting order be moved to the target now?
inline bool take_target_now(const ExitPlan& plan, double price) {
    return plan.method == ExitMethod::Resting && plan.state == ExitState::Active && plan.stop > 0 &&
           !plan.orders.isEmpty() && target_reached(plan, price);
}

/// The target was touched, but the price fell away before the order there filled. Back a third of the
/// way to the stop, the order is to be the stop again.
inline bool back_to_stop_now(const ExitPlan& plan, double price) {
    if (plan.state != ExitState::Taking || plan.stop <= 0 || price <= 0)
        return false;
    const double sign = plan.entry_side == OrderSide::Buy ? 1.0 : -1.0;
    return (plan.target - price) * sign >= (plan.target - plan.stop) * sign / 3;
}

/// The limit of a stop order: a little beyond its trigger, so that it finds a buyer. Indian
/// exchanges take no stop orders without a limit for options, and brokers fewer and fewer at all.
inline double stop_limit_price(const ExitPlan& plan, const ExitRules& rules) {
    return protected_limit(
               {.side = exit_side(plan), .reference = plan.stop, .option = rules.option, .tick = rules.tick})
        .value_or(plan.stop);
}

/// The trigger order that covers `quantity`; `last_price` tells the broker which way each side is.
inline GttOrder exit_trigger_order(const ExitPlan& plan, double quantity, double last_price, const ExitRules& rules) {
    GttOrder order;
    order.symbol = plan.symbol;
    order.exchange = plan.exchange;
    order.last_price = last_price;
    GttTrigger leg;
    leg.quantity = quantity;
    leg.side = exit_side(plan);
    leg.order_type = OrderType::Limit;
    leg.product = product_from_broker_str(plan.product);
    if (plan.stop > 0) {
        leg.trigger_price = plan.stop;
        leg.limit_price = stop_limit_price(plan, rules);
        order.triggers.append(leg);
    }
    if (plan.target > 0) {
        leg.trigger_price = plan.target;
        leg.limit_price = plan.target;
        order.triggers.append(leg);
    }
    order.type = order.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
    return order;
}

/// The one resting exit order for `quantity`: the stop, or the target when that is due (or all
/// there is).
inline UnifiedOrder exit_resting_order(const ExitPlan& plan, double quantity, const ExitRules& rules) {
    UnifiedOrder order;
    order.symbol = plan.symbol;
    order.exchange = plan.exchange;
    order.instrument_token = plan.instrument_token;
    order.side = exit_side(plan);
    order.quantity = quantity;
    order.product_type = product_from_broker_str(plan.product);
    order.validity = rules.day_orders ? QStringLiteral("DAY") : QStringLiteral("GTC");
    order.source = exit_source(plan);
    if (plan.stop <= 0 || plan.state == ExitState::Taking) {
        order.order_type = OrderType::Limit;
        order.price = plan.target;
    } else {
        order.order_type = rules.stop_limit ? OrderType::StopLossLimit : OrderType::StopLoss;
        order.stop_price = plan.stop;
        order.price = rules.stop_limit ? stop_limit_price(plan, rules) : 0.0;
    }
    return order;
}

/// `sold` of a position was closed by other orders and `held` is left of it, but `plans` cover more:
/// what each has to come down to, the newest first. A plan that is not named stays as it is.
///
/// Both figures are needed. Brokers count shares sold today in different ways, so `held` alone can
/// be too low, and taking a stop away from shares that are still there is the worse mistake.
inline QHash<qint64, double> shrink_plans(QVector<ExitPlan> plans, double held, double sold) {
    double covered = 0;
    for (const ExitPlan& plan : plans)
        covered += plan.covered;
    double excess = std::min(covered - std::max(0.0, held), sold);
    std::sort(plans.begin(), plans.end(), [](const ExitPlan& a, const ExitPlan& b) { return a.id > b.id; });
    QHash<qint64, double> to;
    for (const ExitPlan& plan : plans) {
        if (excess <= 1e-9)
            break;
        const double cut = std::min(excess, plan.covered);
        to.insert(plan.id, plan.covered - cut);
        excess -= cut;
    }
    return to;
}

/// What an order book says about a plan: how much of the entry has filled, and what became of the
/// resting exit order.
struct ExitNews {
    double opened = 0;          // of the entry, so far
    bool entry_over = false;    // it will not fill any further
    bool entry_missing = false; // the book does not list it (any more)
    bool exit_filled = false;   // the resting order has done its work
    bool exit_missing = false;  // the book does not list it (any more)
    QString exit_lost;          // it is gone without having filled: the state it ended in
    QString exit_lost_reason;   // the broker's words for it
};

inline ExitNews exit_news(const ExitPlan& plan, const QVector<BrokerOrderInfo>& book) {
    ExitNews news;
    news.opened = plan.opened;
    news.entry_missing = !plan.entry_order_id.isEmpty();
    news.exit_missing = plan.method == ExitMethod::Resting && !plan.orders.isEmpty();
    for (const BrokerOrderInfo& order : book) {
        const QString state = order_state(order.status);
        if (order.order_id == plan.entry_order_id && !plan.entry_order_id.isEmpty()) {
            news.entry_missing = false;
            news.entry_over = order_is_done(order.status);
            // Some brokers do not count fills; of an order they call filled, all is.
            const bool all = state == QLatin1String("filled") && order.filled_qty <= 0;
            news.opened = std::max(plan.opened, all ? order.quantity : order.filled_qty);
        }
        if (plan.method == ExitMethod::Resting && plan.orders.contains(order.order_id)) {
            news.exit_missing = false;
            news.exit_filled = state == QLatin1String("filled");
            if (order_is_done(order.status) && !news.exit_filled) {
                news.exit_lost = state;
                news.exit_lost_reason = order.message;
            }
        }
    }
    return news;
}

/// Stand among the orders that are to close a position: one more may be there, nobody has confirmed
/// it; and: they are not for all of it.
inline const QString kNoCloseAnswer = QStringLiteral("?");
inline const QString kClosesPart = QStringLiteral("part");

/// What became of the orders that are to close the position.
struct CloseNews {
    bool open = false;       // one of them can still fill
    bool missing = false;    // the book does not list them all (yet)
    bool unanswered = false; // there may be one more
    bool part = false;       // something is left when all of them have filled
    QString refused;         // why one was not carried out, in the broker's words
};

inline CloseNews close_news(const ExitPlan& plan, const QVector<BrokerOrderInfo>& book) {
    CloseNews news;
    int listed = 0;
    for (const BrokerOrderInfo& order : book) {
        if (!plan.orders.contains(order.order_id))
            continue;
        ++listed;
        const QString state = order_state(order.status);
        news.open = news.open || !order_is_done(order.status);
        if (order_is_done(order.status) && state != QLatin1String("filled"))
            news.refused = order.message.trimmed().isEmpty() ? state : order.message.trimmed();
    }
    news.unanswered = plan.orders.isEmpty() || plan.orders.contains(kNoCloseAnswer);
    news.part = plan.orders.contains(kClosesPart);
    news.missing = listed < plan.orders.size() - plan.orders.count(kNoCloseAnswer) - plan.orders.count(kClosesPart);
    return news;
}

} // namespace fincept::trading

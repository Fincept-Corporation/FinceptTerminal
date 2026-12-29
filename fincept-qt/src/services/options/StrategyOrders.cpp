#include "services/options/StrategyOrders.h"

#include "trading/TradeSizing.h"
#include "trading/brokers/LostAnswer.h"
#include "trading/instruments/InstrumentService.h"

#include <algorithm>
#include <cmath>

namespace fincept::services::options {

OrderContract order_contract(const QString& broker_id, const QString& symbol, const QString& exchange) {
    OrderContract c;
    c.symbol = symbol.section(QLatin1Char(':'), -1);
    c.exchange = exchange;
    if (const auto listing = trading::InstrumentService::instance().resolve(symbol, broker_id, exchange)) {
        c.symbol = listing->symbol;
        c.exchange = listing->exchange;
        c.lot_size = listing->lot_size;
        if (listing->tick_size > 0)
            c.tick = listing->tick_size;
    }
    return c;
}

double quoted_limit(const StrategyOrderLeg& leg) {
    const double quote = leg.buy ? leg.ask : leg.bid;
    const double tick = leg.contract.tick;
    if (!(quote > 0) || !(tick > 0))
        return 0;
    // Quotes are on the tick; should one not be, the next price that still trades against it.
    const double steps = quote / tick;
    const double whole = leg.buy ? std::ceil(steps - 1e-6) : std::floor(steps + 1e-6);
    return std::round(whole * tick * 1e6) / 1e6;
}

QVector<trading::UnifiedOrder> strategy_orders(const QVector<StrategyOrderLeg>& legs, const StrategyTerms& terms) {
    QVector<trading::UnifiedOrder> orders;
    for (const bool buys : {true, false}) {
        for (const StrategyOrderLeg& leg : legs) {
            if (leg.buy != buys)
                continue;
            trading::UnifiedOrder order;
            order.symbol = leg.contract.symbol;
            order.exchange = leg.contract.exchange;
            order.side = buys ? trading::OrderSide::Buy : trading::OrderSide::Sell;
            order.product_type = terms.product;
            order.instrument_token = QString::number(leg.token);
            order.source = terms.source;
            if (terms.paper) {
                order.price = leg.last; // what a paper market order fills at
            } else if (terms.at_quotes) {
                order.order_type = trading::OrderType::Limit;
                order.price = quoted_limit(leg);
            }
            for (const double quantity : trading::order_pieces(leg.quantity(), terms.paper ? 0.0 : leg.most)) {
                order.quantity = quantity;
                orders.append(order);
            }
        }
    }
    return orders;
}

StrategyMargin strategy_margin(trading::IBroker& broker, const trading::BrokerCredentials& creds,
                               const QVector<StrategyOrderLeg>& legs, const StrategyTerms& terms) {
    StrategyMargin out;
    // Whole legs, as limit orders: brokers count the premium of a bought option from the price in the request.
    QVector<trading::UnifiedOrder> orders;
    for (const StrategyOrderLeg& leg : legs) {
        StrategyTerms whole = terms;
        whole.paper = true; // not cut
        trading::UnifiedOrder order = strategy_orders({leg}, whole).first();
        order.order_type = trading::OrderType::Limit;
        if (const double limit = terms.at_quotes ? quoted_limit(leg) : 0.0; limit > 0)
            order.price = limit;
        orders.append(order);
    }

    const auto basket = broker.get_basket_margins(creds, orders);
    if (basket.success && basket.data && (basket.data->final_margin > 0 || basket.data->initial_margin > 0)) {
        out.basis = StrategyMargin::Basis::Basket;
        out.required = basket.data->final_margin > 0 ? basket.data->final_margin : basket.data->initial_margin;
        out.without_savings = basket.data->initial_margin;
    } else {
        double sum = 0;
        for (const trading::UnifiedOrder& order : std::as_const(orders)) {
            const auto one = broker.get_order_margins(creds, order);
            if (!one.success || !one.data || !one.data->error.isEmpty() || !std::isfinite(one.data->total)) {
                out.reason = one.data && !one.data->error.isEmpty() ? one.data->error : one.error;
                break;
            }
            sum += one.data->total;
        }
        if (out.reason.isEmpty() && sum > 0) {
            out.basis = StrategyMargin::Basis::SumOfLegs;
            out.required = sum;
        } else if (out.reason.isEmpty()) {
            out.reason = basket.error;
        }
    }
    if (const auto funds = broker.get_funds(creds);
        funds.success && funds.data && std::isfinite(funds.data->available_balance))
        out.available = funds.data->available_balance;
    return out;
}

QVector<LegOutcome> strategy_outcomes(const QVector<trading::UnifiedOrder>& orders,
                                      const trading::BasketOrderResult& sent, bool paper,
                                      const std::optional<QVector<trading::BrokerOrderInfo>>& book) {
    using State = LegOutcome::State;
    QVector<LegOutcome> out(orders.size());
    bool stopped = false; // a leg was refused: the ones after it were not sent
    for (qsizetype i = 0; i < orders.size(); ++i) {
        LegOutcome& leg = out[i];
        if (i >= sent.results.size())
            continue;
        const auto& answer = sent.results.at(i);
        if (!answer.success) {
            leg.message = answer.error;
            leg.state = stopped ? State::NotSent : trading::answer_lost(answer.error) ? State::Unknown : State::Refused;
            stopped = true;
            continue;
        }
        if (paper) {
            leg.state = State::Filled;
            leg.filled = orders.at(i).quantity;
            leg.avg_price = orders.at(i).price;
            continue;
        }
        if (!book)
            continue;
        const auto row = std::find_if(book->cbegin(), book->cend(), [&answer](const trading::BrokerOrderInfo& o) {
            return o.order_id == answer.order_id ||
                   (!o.exchange_order_id.isEmpty() && o.exchange_order_id == answer.order_id);
        });
        if (row == book->cend())
            continue;
        leg.filled = row->filled_qty;
        leg.avg_price = row->avg_price;
        leg.message = row->message;
        const QString state = trading::order_state(row->status);
        if (state == QLatin1String("filled")) {
            leg.state = State::Filled;
            if (!(leg.filled > 0)) // some brokers say only that it is done
                leg.filled = row->quantity;
        } else if (state == QLatin1String("rejected")) {
            leg.state = State::Refused;
        } else {
            leg.state = trading::order_is_done(row->status) ? State::Cancelled : State::Open;
        }
    }
    return out;
}

StrategyTally tally(const QVector<LegOutcome>& outcomes) {
    using State = LegOutcome::State;
    StrategyTally t;
    for (const LegOutcome& leg : outcomes) {
        if (leg.state == State::Filled)
            ++t.filled;
        else if (leg.state == State::Open || leg.state == State::Unknown)
            ++t.waiting;
        else
            ++t.missing;
        // A cancelled order may have filled in part: that part is there, without the rest.
        if (leg.state == State::Cancelled && leg.filled > 0)
            ++t.filled;
    }
    return t;
}

QVector<trading::BasketOrderResult::OrderResult> accepted_orders(const QVector<trading::UnifiedOrder>& orders,
                                                                 const trading::BasketOrderResult& sent,
                                                                 trading::OrderSide side) {
    QVector<trading::BasketOrderResult::OrderResult> out;
    for (qsizetype i = 0; i < orders.size() && i < sent.results.size(); ++i)
        if (sent.results.at(i).success && orders.at(i).side == side)
            out.append(sent.results.at(i));
    return out;
}

} // namespace fincept::services::options

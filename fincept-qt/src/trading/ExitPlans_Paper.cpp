// ExitPlans_Paper.cpp — stops and targets of paper portfolios (ExitPlans.h). The paper engine calls in
// on whichever thread it runs, after its own transaction; nothing here waits for a broker.

#include "core/logging/Logger.h"
#include "storage/repositories/PaperTradingRepository.h"
#include "trading/ExitPlansCommon.h"
#include "trading/PaperTrading.h"
#include "trading/PaperVenueRules.h"

namespace fincept::trading {

void ExitPlans::add_paper(const QString& portfolio_id, const QString& order_id, double stop, double target,
                          double trail) {
    auto& orders = PaperTradingRepository::instance();
    const auto entry = orders.get_order(order_id);
    if (entry.is_err()) {
        LOG_ERROR(kExitPlansTag, logf("Stop and target could not be attached",
                                      {{"order_id", order_id}, {"error", QString::fromStdString(entry.error())}}));
        return;
    }
    ExitPlan plan;
    plan.portfolio_id = portfolio_id;
    plan.entry_order_id = order_id;
    plan.symbol = entry.value().symbol;
    plan.exchange = entry.value().exchange;
    plan.product = entry.value().product;
    plan.entry_side = entry.value().side == QLatin1String("sell") ? OrderSide::Sell : OrderSide::Buy;
    plan.ordered = entry.value().quantity;
    plan.stop = stop;
    plan.target = target;
    plan.trail = stop > 0 ? trail : 0;
    add(plan);
    // It may have filled before the plan was there to be told: then it protects what the order left.
    const auto now = orders.get_order(order_id);
    if (now.is_err() || now.value().filled_qty <= 0)
        return;
    const auto position = orders.find_position(
        portfolio_id, plan.symbol, plan.entry_side == OrderSide::Buy ? QStringLiteral("long") : QStringLiteral("short"),
        plan.product);
    const double held = position ? std::min(position->quantity, now.value().filled_qty) : 0;
    if (held > 0)
        paper_opened(portfolio_id, order_id, held);
    else
        paper_order_gone(portfolio_id, order_id); // it only closed a position
}

void ExitPlans::paper_opened(const QString& portfolio_id, const QString& order_id, double quantity) {
    for (ExitPlan plan : plans_of(portfolio_id)) {
        if (plan.entry_order_id != order_id || plan.state != ExitState::Waiting)
            continue;
        plan.opened = plan.covered = quantity;
        plan.state = ExitState::Active;
        store(plan);
    }
}

void ExitPlans::paper_order_replaced(const QString& portfolio_id, const QString& order_id,
                                     const QString& new_order_id) {
    for (const ExitPlan& plan : plans_of(portfolio_id)) {
        if (plan.entry_order_id == order_id)
            update(plan.id, [&](ExitPlan& now) { now.entry_order_id = new_order_id; });
    }
}

void ExitPlans::paper_converted(const QString& portfolio_id, const QString& symbol, const QString& product,
                                const QString& new_product) {
    for (const ExitPlan& plan : plans_of(portfolio_id)) {
        if (plan.symbol == symbol && plan.covered > 0 && plan.product.compare(product, Qt::CaseInsensitive) == 0)
            update(plan.id, [&](ExitPlan& now) { now.product = new_product; });
    }
}

void ExitPlans::paper_portfolio_gone(const QString& portfolio_id) {
    for (const ExitPlan& plan : plans_of(portfolio_id))
        drop(plan.id, {});
}

void ExitPlans::paper_order_gone(const QString& portfolio_id, const QString& order_id) {
    for (const ExitPlan& plan : plans_of(portfolio_id)) {
        if (plan.entry_order_id == order_id && plan.state == ExitState::Waiting)
            drop(plan.id, {});
    }
}

void ExitPlans::paper_flat(const QString& portfolio_id, const QString& symbol, const QString& product) {
    for (const ExitPlan& plan : plans_of(portfolio_id)) {
        if (plan.symbol == symbol && plan.covered > 0 &&
            (plan.product.isEmpty() || product.isEmpty() || plan.product.compare(product, Qt::CaseInsensitive) == 0))
            drop(plan.id, {});
    }
}

void ExitPlans::paper_price(const QString& portfolio_id, const QString& symbol, double price) {
    for (ExitPlan plan : plans_of(portfolio_id)) {
        if (plan.symbol != symbol || plan.state != ExitState::Active)
            continue;
        const bool stopped = stop_reached(plan, price);
        if (!stopped && !target_reached(plan, price)) {
            if (const double stop = trailed_stop(plan, price, 0); stop > 0) {
                plan.stop = stop;
                store(plan);
            }
            continue;
        }
        // Shares bought too recently (mainland China, Vietnam) cannot be sold yet: the plan waits.
        if (plan.entry_side == OrderSide::Buy) {
            const PtPortfolio book = pt_get_portfolio(portfolio_id);
            if (pt_portfolio_settles_by_venue(book) &&
                paper_venue::sellable_now(symbol, plan.exchange, plan.covered, pt_get_trades(portfolio_id, 500),
                                          QDateTime::currentDateTimeUtc()) < plan.covered - 1e-9)
                continue;
        }
        if (!drop(plan.id, {})) // first: the fill below comes back here through paper_flat()
            continue;
        try {
            double held = 0;
            for (const PtPosition& p : pt_get_positions(portfolio_id)) {
                const bool same_side = (p.side == QLatin1String("long")) == (plan.entry_side == OrderSide::Buy);
                if (p.symbol == symbol && same_side &&
                    (plan.product.isEmpty() || p.product.compare(plan.product, Qt::CaseInsensitive) == 0))
                    held += p.quantity;
            }
            const double quantity = std::min(held, plan.covered);
            if (quantity <= 0)
                continue;
            const PtOrder order =
                pt_place_order(portfolio_id, symbol, QString::fromLatin1(order_side_str(exit_side(plan))),
                               QStringLiteral("market"), quantity, price, std::nullopt,
                               /*reduce_only=*/true, plan.exchange, plan.product, exit_source(plan));
            pt_fill_order(order.id, price);
            exit_notify(stopped ? tr("Paper stop reached: %1").arg(symbol) : tr("Paper target reached: %1").arg(symbol),
                        tr("%1 closed at %2")
                            .arg(fincept::ui::formatting::quantity(quantity), fincept::ui::formatting::price(price)),
                        notifications::NotifLevel::Info);
        } catch (const std::exception& e) {
            LOG_ERROR(kExitPlansTag, logf("Paper exit failed", {{"symbol", symbol}, {"error", e.what()}}));
            exit_notify(tr("Paper exit failed: %1").arg(symbol), QString::fromUtf8(e.what()),
                        notifications::NotifLevel::Alert);
        }
    }
}

} // namespace fincept::trading

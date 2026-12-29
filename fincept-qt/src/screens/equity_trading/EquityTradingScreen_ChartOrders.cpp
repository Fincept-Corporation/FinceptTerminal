// src/screens/equity_trading/EquityTradingScreen_ChartOrders.cpp
//
// The working orders, stops and targets of the symbol on the chart, as lines across it. A line that
// is dragged changes the order it stands for: a live account is asked first, as everywhere else.
//
// Part of the partial-class split of EquityTradingScreen.cpp.

#include "screens/equity_trading/EquityBottomPanel.h"
#include "screens/equity_trading/EquityChartPanel.h"
#include "screens/equity_trading/EquityOrderEntry.h"
#include "screens/equity_trading/EquityTradingScreen.h"
#include "trading/AccountManager.h"
#include "trading/ActionCenter.h"
#include "trading/ExitPlans.h"
#include "trading/OrderSourceCapture.h"
#include "trading/TradeSizing.h"
#include "ui/formatting/NumberFormat.h"

#include <QMessageBox>

#include <cmath>

namespace fincept::screens {

using namespace fincept::trading;
using fincept::ui::ChartOrderLine;
namespace fmt = fincept::ui::formatting;

namespace {

bool etco_same_place(const QString& a, const QString& b) {
    return a.isEmpty() || b.isEmpty() || a == b;
}

bool etco_has_trigger(OrderType type) {
    return type == OrderType::StopLoss || type == OrderType::StopLossLimit;
}

/// Where the order stands on a price axis; 0 = nowhere (a market order).
double etco_price(const BrokerOrderInfo& order, OrderType type) {
    if (etco_has_trigger(type))
        return order.trigger_price;
    return type == OrderType::Limit ? order.price : 0;
}

} // namespace

void EquityTradingScreen::set_working_orders(const QVector<BrokerOrderInfo>& orders) {
    working_orders_.clear();
    for (const BrokerOrderInfo& order : orders) {
        if (!order_is_done(order.status))
            working_orders_.append(order);
    }
    update_chart_orders();
}

void EquityTradingScreen::set_working_orders(const QVector<PtOrder>& orders) {
    QVector<BrokerOrderInfo> as_listed;
    for (const PtOrder& order : orders) {
        BrokerOrderInfo row;
        row.order_id = order.id;
        row.symbol = order.symbol;
        row.exchange = order.exchange;
        row.side = order.side;
        row.order_type = order.order_type;
        row.quantity = order.quantity;
        row.filled_qty = order.filled_qty;
        row.price = order.price.value_or(0);
        row.trigger_price = order.stop_price.value_or(0);
        row.status = order.status;
        as_listed.append(row);
    }
    set_working_orders(as_listed);
}

void EquityTradingScreen::update_chart_orders(bool redraw) {
    if (!chart_ || selected_symbol_.isEmpty())
        return;
    const bool simulated = !focused_paper_portfolio_id_.isEmpty();
    const auto held = bottom_panel_->held_position(selected_symbol_);
    const QString unit = held ? fmt::major_currency(held->currency) : QString();

    QVector<ChartOrderLine> lines;
    QSet<QString> shown; // orders that are the stop or the target of a plan
    for (const ExitPlan& plan :
         ExitPlans::instance().plans_of(simulated ? focused_paper_portfolio_id_ : focused_account_id_)) {
        if (plan.symbol != selected_symbol_ || !etco_same_place(plan.exchange, selected_exchange_))
            continue;
        for (const QString& id : plan.orders)
            shown.insert(id);
        const double covers = exit_covers(plan);
        const bool waiting = !(covers > 0);
        const QString size = waiting                              ? tr("after the fill")
                             : plan.state == ExitState::Overnight ? tr("%1, next session").arg(fmt::quantity(covers))
                             : plan.state == ExitState::Closing   ? tr("%1, taken back").arg(fmt::quantity(covers))
                                                                  : fmt::quantity(covers);
        const auto line = [&](ChartOrderLine::Kind kind, const QString& id, const QString& name, double price) {
            ChartOrderLine out;
            out.id = id + QString::number(plan.id);
            out.kind = kind;
            out.price = price;
            out.text = name + QLatin1Char(' ') + size;
            // At the target it is being sold already, and while it is closed there is nothing to move.
            out.movable = plan.state != ExitState::Taking && plan.state != ExitState::Closing;
            if (held && !waiting && held->side == plan.entry_side) {
                const double sign = plan.entry_side == OrderSide::Buy ? 1.0 : -1.0;
                out.entry = held->average;
                out.worth = fmt::to_major_units(sign * covers * held->worth, held->currency);
                out.unit = unit;
            }
            lines.append(out);
        };
        if (plan.stop > 0)
            line(ChartOrderLine::Kind::Stop, QStringLiteral("stop:"), plan.trail > 0 ? tr("STOP \u2195") : tr("STOP"),
                 plan.stop);
        if (plan.target > 0)
            line(ChartOrderLine::Kind::Target, QStringLiteral("target:"), tr("TARGET"), plan.target);
    }
    for (const BrokerOrderInfo& order : std::as_const(working_orders_)) {
        if (order.symbol != selected_symbol_ || !etco_same_place(order.exchange, selected_exchange_) ||
            shown.contains(order.order_id))
            continue;
        const auto type = order_type_from_str(order.order_type);
        const double price = type ? etco_price(order, *type) : 0;
        if (price <= 0)
            continue;
        const bool buy = order_side_from_str(order.side) == OrderSide::Buy;
        ChartOrderLine line;
        line.id = QStringLiteral("order:") + order.order_id;
        line.kind = buy ? ChartOrderLine::Kind::Buy : ChartOrderLine::Kind::Sell;
        line.price = price;
        const QString size = fmt::quantity(order.quantity - order.filled_qty);
        const QString name = *type == OrderType::Limit      ? tr("LIMIT")
                             : *type == OrderType::StopLoss ? tr("STOP")
                                                            : tr("STOP LIMIT");
        line.text = (buy ? tr("BUY %1") : tr("SELL %1")).arg(size) + QLatin1Char(' ') + name;
        line.movable = true;
        lines.append(line);
    }
    chart_->set_order_lines(lines, redraw);
}

void EquityTradingScreen::on_order_line_moved(const QString& id, double price) {
    const auto put_back = [this](const QString& why) {
        if (!why.isEmpty())
            order_entry_->show_status_message(why, false);
        update_chart_orders(/*redraw=*/true);
    };
    const QString what = id.section(QLatin1Char(':'), 0, 0);
    const QString key = id.section(QLatin1Char(':'), 1);
    const double tick = order_entry_->tick_size();
    const auto on_tick = [tick](double value) {
        return tick > 0 ? std::round(std::round(value / tick) * tick * 1e8) / 1e8 : value;
    };
    price = on_tick(price);
    if (!(price > 0))
        return put_back({});

    const auto account = AccountManager::instance().get_account(focused_account_id_);
    const bool ask = account.trading_mode == QLatin1String("live") &&
                     !ActionCenter::instance().one_click_enabled(account.account_id);
    const auto agreed = [&](const QString& name, double from) {
        if (!ask)
            return true;
        const auto inst = fmt::instrument_for_symbol(selected_symbol_);
        return QMessageBox::question(this, tr("Move %1").arg(name),
                                     tr("%1 of %2: from %3 to %4?\n\nThis changes a LIVE order.")
                                         .arg(name, selected_symbol_, fmt::price(from, inst), fmt::price(price, inst)),
                                     QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    };

    if (what == QLatin1String("order")) {
        const auto order = std::find_if(working_orders_.cbegin(), working_orders_.cend(),
                                        [&key](const BrokerOrderInfo& o) { return o.order_id == key; });
        const auto type = order == working_orders_.cend() ? std::nullopt : order_type_from_str(order->order_type);
        if (!type)
            return put_back(tr("This order is not waiting any more"));
        const double from = etco_price(*order, *type);
        OrderEdit edit;
        edit.source = capture_order_source(QStringLiteral("chart"));
        if (etco_has_trigger(*type)) {
            edit.stop_price = price;
            if (*type == OrderType::StopLossLimit) // the limit keeps its distance from the trigger
                edit.price = on_tick(order->price + (price - from));
        } else {
            edit.price = price;
        }
        if (!agreed(tr("The order"), from))
            return put_back({});
        send_order_edit(key, edit);
        return;
    }

    const bool simulated = !focused_paper_portfolio_id_.isEmpty();
    const auto plans = ExitPlans::instance().plans_of(simulated ? focused_paper_portfolio_id_ : focused_account_id_);
    const auto plan =
        std::find_if(plans.cbegin(), plans.cend(), [&key](const ExitPlan& p) { return QString::number(p.id) == key; });
    if (plan == plans.cend())
        return put_back(tr("This stop is not there any more"));
    const bool is_stop = what == QLatin1String("stop");
    const double stop = is_stop ? price : plan->stop;
    const double target = is_stop ? plan->target : price;
    // Before the fill the levels belong around the entry, whose price the broker knows best.
    const double now = exit_covers(*plan) > 0 ? current_price_ : 0;
    if (!exit_levels_fit(plan->entry_side, now, stop, target))
        return put_back(plan->entry_side == OrderSide::Buy
                            ? tr("The stop-loss belongs below the price now, and the target above it.")
                            : tr("The stop-loss belongs above the price now, and the target below it."));
    if (!agreed(is_stop ? tr("The stop") : tr("The target"), is_stop ? plan->stop : plan->target))
        return put_back({});
    const double trail = is_stop && plan->trail > 0 && now > 0 ? std::abs(now - price) : plan->trail;
    if (!ExitPlans::instance().change(plan->id, stop, target, trail))
        put_back(tr("An earlier step of this stop is still on its way to the broker. Try again in a moment."));
}

} // namespace fincept::screens

#pragma once
// MetaTraderBroker — what MetaTrader 4 and 5 accounts have in common, whichever bridge leads to
// them (MetaApiBroker, TickerAllBroker).
//
// Quantities are lots. Every trade is a position of its own, known by its ticket, and most accounts
// hold bought and sold ones of a symbol side by side: an order on the other side opens another
// position instead of closing one. So whatever is meant to close closes tickets, and a stop or a
// target is set on the position, where it works without this terminal. The trigger orders
// (gtt_place() and its kin) are those levels.

#include "trading/BrokerInterface.h"
#include "trading/brokers/BarSize.h"
#include "trading/brokers/ClosingSources.h"
#include "trading/brokers/tickerall/TickerAllSymbols.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace fincept::trading {

namespace metatrader {

inline QString tr(const char* text) {
    return QCoreApplication::translate("MetaTraderBroker", text);
}

/// An open position.
struct Position {
    QString ticket{};
    QString symbol{};
    OrderSide side = OrderSide::Buy;
    double lots = 0;
    double open = 0;  // price
    double price = 0; // now; 0 while there is none
    double stop = 0;
    double target = 0;
    double profit = 0; // of what is open, in the account's currency
    double swap = 0;   // what holding it over night has cost (or earned)
    QDateTime opened{};
};

/// An execution.
struct Deal {
    BrokerFill fill{};
    QString ticket{}; // of the position
    bool closes = false;
    double result = 0; // of one that closes, in the account's currency
};

/// What may be ordered of a symbol; 0 = not known.
struct Rules {
    double least = 0;
    double most = 0;
    double step = 0; // all three in lots
    double tick = 0; // of the price
    bool day_orders = true;
    double contract = 0;   // what a lot is, in units
    QString base{};        // the currency of these units,
    QString earns{};       // and the one of the profit
    double tick_worth = 0; // of a lot, in the account's currency
};

/// What a lot makes when the price rises by 1.00, in the account's `currency`; 0 = not known.
inline double lot_worth(const Position& p, const Rules& rules, const QString& currency) {
    if (rules.contract > 0 && !currency.isEmpty() && rules.earns == currency)
        return rules.contract;
    if (rules.tick_worth > 0 && rules.tick > 0)
        return rules.tick_worth / rules.tick;
    if (rules.contract > 0 && p.price > 0 && rules.base == currency && p.symbol.startsWith(rules.base + rules.earns))
        return rules.contract / p.price; // "USDJPY" in dollars
    // Its own result tells, when that is more than a matter of rounding.
    const double moved = p.lots * (p.price - p.open);
    return p.price > 0 && moved != 0 && std::abs(p.profit) >= 0.5 ? std::abs(p.profit / moved) : 0;
}

/// The last two daily bars of a symbol.
struct Days {
    BrokerCandle today{};
    BrokerCandle before{};
};

/// A trading day of a symbol.
struct Session {
    QDateTime start{};
    BrokerCandle bar{}; // empty before the first price
    double close_before = 0;
};

inline double on_step(double value, double step) {
    const double rounded = step > 0 ? std::round(value / step) * step : value;
    return QString::number(rounded, 'f', 8).toDouble(); // three steps of 0.1 are not quite 0.3
}

inline bool same_size(double a, double b) {
    return std::abs(a - b) < 1e-7;
}

/// Some accounts are kept in US cents, "USC". What one of their units is worth, and in what.
inline double money_unit(const QString& currency) {
    return currency == QLatin1String("USC") ? 0.01 : 1.0;
}

inline QString money_code(const QString& currency) {
    return currency == QLatin1String("USC") ? QStringLiteral("USD") : currency;
}

inline const QTimeZone& new_york() {
    static const QTimeZone zone("America/New_York");
    return zone;
}

/// The currency market's day runs from five in the afternoon in New York to the next, Sunday to
/// Friday. This is when the one of `now` began; at the weekend, Friday's.
inline QDateTime day_start(const QDateTime& now) {
    const QDateTime there = now.toTimeZone(new_york());
    QDate day = there.date().addDays(there.time() < QTime(17, 0) ? -1 : 0);
    while (day.dayOfWeek() == Qt::Friday || day.dayOfWeek() == Qt::Saturday)
        day = day.addDays(-1);
    return QDateTime(day, QTime(17, 0), new_york());
}

/// When the current one ends; at the weekend, Monday's.
inline QDateTime day_end(const QDateTime& now) {
    const QDateTime there = now.toTimeZone(new_york());
    QDate day = there.date().addDays(there.time() < QTime(17, 0) ? 0 : 1);
    while (day.dayOfWeek() > Qt::Friday)
        day = day.addDays(1);
    return QDateTime(day, QTime(17, 0), new_york());
}

/// The day of a symbol that `at` belongs to, the weekend being Friday's. Where a day begins, at
/// midnight in New York, Sao Paulo or nowhere in particular, is told by the daily bars.
inline Session session_at(const Days& days, const QDateTime& at) {
    if (days.today.timestamp <= 0)
        return {day_start(at), {}, 0};
    const QDateTime bar = QDateTime::fromMSecsSinceEpoch(days.today.timestamp, QTimeZone::utc());
    QDateTime start = bar;
    for (QDateTime next = bar.addDays(1); next <= at; next = next.addDays(1)) {
        if (next.addSecs(12 * 3600).date().dayOfWeek() < Qt::Saturday)
            start = next;
    }
    if (start != bar) // that day is over, and the new one has no price yet
        return {start, {}, days.today.close};
    return {start, days.today, days.before.close};
}

/// A quote out of the live price at `at` (0 = the market is closed) and the daily bars.
inline BrokerQuote quote(double bid, double ask, const QDateTime& at, const Days& days) {
    const QDateTime last_day = QDateTime::fromMSecsSinceEpoch(days.today.timestamp, QTimeZone::utc());
    const Session session = session_at(days, bid > 0 ? at : last_day);
    BrokerQuote q;
    q.bid = bid;
    q.ask = ask;
    q.ltp = bid > 0 ? bid : days.today.close; // MetaTrader's charts and closes are the bid
    if (session.bar.timestamp > 0) {
        q.open = session.bar.open;
        q.high = std::max(session.bar.high, q.ltp);
        q.low = std::min(session.bar.low, q.ltp);
        q.volume = session.bar.volume;
    }
    q.close = session.close_before;
    if (q.close > 0 && q.ltp > 0) {
        q.change = q.ltp - q.close;
        q.change_pct = q.change / q.close * 100.0;
    }
    q.timestamp = (bid > 0 ? at : std::min(at, last_day.addDays(1))).toMSecsSinceEpoch();
    return q;
}

/// The time a chart from `from_date` to `to_date` ("2026-11-01") covers; without them, a stretch
/// that suits bars of `minutes`.
inline std::pair<QDateTime, QDateTime> range(const QString& from_date, const QString& to_date, int minutes) {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDate first = QDate::fromString(from_date.left(10), Qt::ISODate);
    const QDate last = QDate::fromString(to_date.left(10), Qt::ISODate);
    const QDateTime from = first.isValid() ? QDateTime(first, QTime(0, 0), QTimeZone::utc())
                                           : now.addDays(minutes < 60     ? -10
                                                         : minutes < 1440 ? -60
                                                                          : -400);
    const QDateTime to = last.isValid() ? QDateTime(last, QTime(23, 59, 59), QTimeZone::utc()) : now;
    return {from, std::min(to, now)};
}

/// Why the stop-loss and target of `order` are on the wrong side; empty when they are not.
inline QString levels_refusal(const UnifiedOrder& order) {
    const bool buy = order.side == OrderSide::Buy;
    const double sign = buy ? 1.0 : -1.0;
    const double entry = order.order_type == OrderType::Limit      ? order.price
                         : order.order_type == OrderType::StopLoss ? order.stop_price
                                                                   : 0.0;
    if (order.stop_loss > 0 && order.take_profit > 0 && (order.take_profit - order.stop_loss) * sign <= 0)
        return buy ? tr("The target of a buy order must be above its stop-loss.")
                   : tr("The target of a sell order must be below its stop-loss.");
    if (entry > 0 && order.stop_loss > 0 && (entry - order.stop_loss) * sign <= 0)
        return buy ? tr("The stop-loss of a buy order must be below its price.")
                   : tr("The stop-loss of a sell order must be above its price.");
    if (entry > 0 && order.take_profit > 0 && (order.take_profit - entry) * sign <= 0)
        return buy ? tr("The target of a buy order must be above its price.")
                   : tr("The target of a sell order must be below its price.");
    return {};
}

/// Why `order` cannot be placed as a new order; empty when it can.
inline QString order_refusal(const UnifiedOrder& order, const Rules& rules) {
    const QString validity = order.validity.trimmed().toUpper();
    const bool today_only = validity.isEmpty() || validity == QLatin1String("DAY");
    if (order.order_type == OrderType::StopLossLimit)
        return tr("There are no stop-limit orders for this account: use a stop or a limit order.");
    if (order.amo)
        return tr("There are no orders for after the session here: a limit or stop order with the validity GTC waits "
                  "for the next one.");
    if (!today_only && validity != QLatin1String("GTC"))
        return tr("MetaTrader takes orders only with the validity GTC or DAY.");
    if (order.order_type != OrderType::Market && today_only && !rules.day_orders)
        return tr("Your broker takes no orders for %1 that end with the day: choose GTC.").arg(order.symbol);
    if ((order.order_type == OrderType::Limit && order.price <= 0) ||
        (order.order_type == OrderType::StopLoss && order.stop_price <= 0))
        return tr("The order needs a price.");
    if (order.quantity <= 0)
        return tr("The order needs a quantity.");
    if (rules.step > 0 && !same_size(order.quantity, on_step(order.quantity, rules.step)))
        return tr("%1 is traded in steps of %2 lots.").arg(order.symbol).arg(rules.step);
    if (order.quantity < rules.least - 1e-9)
        return tr("The quantity is in lots, and your broker takes no less than %1 of %2.")
            .arg(rules.least)
            .arg(order.symbol);
    if (rules.most > 0 && order.quantity > rules.most + 1e-9)
        return tr("The quantity is in lots, and your broker takes no more than %1 of %2 in one order.")
            .arg(rules.most)
            .arg(order.symbol);
    if ((order.product_type == ProductType::BracketOrder || order.product_type == ProductType::CoverOrder) &&
        order.stop_loss <= 0 && order.take_profit <= 0)
        return tr("A bracket order needs a stop-loss or a target.");
    return levels_refusal(order);
}

} // namespace metatrader

class MetaTraderBroker : public IBroker {
  public:
    // A demo account by the word of its server, not of the user.
    bool is_paper_environment(const BrokerCredentials& creds) const override {
        return settings(creds).value(QLatin1String("demo")).toBool();
    }
    // Positions show their ticket where other brokers have a product.
    ProductType product_from_wire(const QString&) const override { return ProductType::Margin; }

    OrderPlaceResponse place_order(const BrokerCredentials& creds, const UnifiedOrder& order) override {
        // As an order of its own, one that is to close would open a second position against the first;
        // so would one that names the position it is meant for.
        const bool closer = order_only_closes(order);
        if (closer && order.order_type != OrderType::Market)
            return {false,
                    {},
                    metatrader::tr("An order that waits would open a position of its own here instead of "
                                   "closing one: set the stop or the target on the position.")};
        const QString symbol = native_symbol(creds, order.symbol);
        if (order.order_type == OrderType::Market && (closer || !order.instrument_token.isEmpty())) {
            const auto held = read_positions(creds);
            if (!held.data)
                return {false, {}, held.error};
            const auto named =
                std::find_if(held.data->cbegin(), held.data->cend(),
                             [&order](const metatrader::Position& p) { return p.ticket == order.instrument_token; });
            if (!closer && named == held.data->cend())
                return {false, {}, gone(order.instrument_token)};
            if (closer || named->side != order.side)
                return reduce(creds, order, symbol, *held.data);
        }

        const auto rules = read_rules(creds, symbol);
        if (!rules.data)
            return {false, {}, rules.error};
        UnifiedOrder sent = order;
        sent.symbol = symbol;
        if (const QString refusal = metatrader::order_refusal(sent, *rules.data); !refusal.isEmpty())
            return {false, {}, refusal};
        for (double UnifiedOrder::*price :
             {&UnifiedOrder::price, &UnifiedOrder::stop_price, &UnifiedOrder::stop_loss, &UnifiedOrder::take_profit})
            sent.*price = metatrader::on_step(sent.*price, rules.data->tick);
        OrderPlaceResponse placed = send_order(creds, sent);
        if (placed.success && order.order_type == OrderType::Market) {
            double with = 0;
            double against = 0;
            for (const metatrader::Position& p : read_positions(creds).data.value_or(QVector<metatrader::Position>())) {
                if (p.symbol == symbol)
                    (p.side == order.side ? with : against) += p.lots;
            }
            if (against > 0 && (with > 0 || !may_net()))
                placed.note =
                    (placed.note + ' ' +
                     metatrader::tr("%1 lots of %2 are open on the other side as well, and both stay open. To "
                                    "get out of a position, close it.")
                         .arg(against)
                         .arg(symbol))
                        .trimmed();
        }
        return placed;
    }

    OrderPlaceResponse change_order(const BrokerCredentials& creds, const OrderChange& change) override {
        if (order_type_from_str(change.now.order_type) != change.type)
            return {false,
                    {},
                    metatrader::tr("MetaTrader cannot change the type of an order: cancel it and place a "
                                   "new one.")};
        if (!metatrader::same_size(change.quantity, change.now.quantity))
            return {false,
                    {},
                    metatrader::tr("MetaTrader cannot change the size of an order: cancel it and place a "
                                   "new one.")};
        const double price = change.type == OrderType::StopLoss ? change.stop_price : change.price;
        if (price <= 0)
            return {false, {}, metatrader::tr("The order needs a price.")};
        const auto rules = read_rules(creds, change.now.symbol);
        return move_order(creds, change.now, metatrader::on_step(price, rules.data.value_or(metatrader::Rules()).tick));
    }

    OrderPlaceResponse close(const BrokerCredentials& creds, const BrokerPosition& position) override {
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, {}, held.error};
        for (const metatrader::Position& p : *held.data) {
            if (p.ticket == position.instrument_token)
                return close_ticket(creds, p, std::min(std::abs(position.quantity), p.lots));
        }
        return {false, {}, gone(position.instrument_token)};
    }

    ApiResponse<QVector<BrokerPosition>> get_positions(const BrokerCredentials& creds) override {
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, std::nullopt, held.error};
        QHash<QString, double> booked; // today, by ticket
        QHash<QString, QString> closed;
        for (const metatrader::Deal& deal : todays_deals(creds, true).data.value_or(QVector<metatrader::Deal>())) {
            if (!deal.closes)
                continue;
            booked[deal.ticket] += deal.result;
            closed.insert(deal.ticket, deal.fill.symbol);
        }
        QVector<BrokerPosition> rows;
        for (const metatrader::Position& p : *held.data) {
            closed.remove(p.ticket);
            const bool bought = p.side == OrderSide::Buy;
            BrokerPosition row = row_of(creds, p.ticket, p.symbol);
            row.side = bought ? "long" : "short";
            row.quantity = bought ? p.lots : -p.lots;
            row.avg_price = p.open;
            row.ltp = p.price;
            row.pnl = p.profit + p.swap;
            if (p.open > 0 && p.price > 0)
                row.pnl_pct = (p.price / p.open - 1.0) * (bought ? 100.0 : -100.0);
            row.multiplier = metatrader::lot_worth(p, known_rules(creds, p.symbol), account_currency(creds));
            // Of one that is older than today, the part since the last close.
            std::optional<double> part = row.pnl;
            const metatrader::Session today = session(creds, p.symbol);
            if (p.opened.isValid() && p.opened < today.start) {
                part = today.close_before > 0 && p.price > 0 && row.multiplier > 0
                           ? std::optional<double>(gain_per_point(row) * (p.price - today.close_before))
                           : std::nullopt;
            }
            if (part)
                row.day_pnl = *part + booked.value(p.ticket);
            rows.append(row);
        }
        for (auto it = closed.cbegin(); it != closed.cend(); ++it) {
            BrokerPosition row = row_of(creds, it.key(), it.value());
            row.pnl = booked.value(it.key());
            row.day_pnl = row.pnl;
            rows.append(row);
        }
        return {true, rows};
    }

    // Everything held is a position, and counted there.
    ApiResponse<QVector<BrokerHolding>> get_holdings(const BrokerCredentials&) override {
        return {true, QVector<BrokerHolding>()};
    }

    ApiResponse<QVector<BrokerFill>> get_fills(const BrokerCredentials& creds) override {
        const auto deals = todays_deals(creds);
        if (!deals.data)
            return {false, std::nullopt, deals.error};
        QVector<BrokerFill> fills;
        for (const metatrader::Deal& deal : *deals.data)
            fills.append(deal.fill);
        return {true, fills};
    }

    // ── The stop and target of a position ───────────────────────────────────

    GttPlaceResponse gtt_place(const BrokerCredentials& creds, const GttOrder& order) override {
        if (order.triggers.isEmpty() || order.triggers.size() > 2)
            return {false, {}, metatrader::tr("A trigger order needs one or two prices.")};
        const GttTrigger& first = order.triggers.first();
        const GttTrigger& last = order.triggers.last();
        if (order.triggers.size() == 2 && (first.side != last.side || first.trigger_price == last.trigger_price ||
                                           !metatrader::same_size(first.quantity, last.quantity)))
            return {false, {}, metatrader::tr("The stop and the target must be two exits for the same quantity.")};
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, {}, held.error};
        const QString symbol = native_symbol(creds, order.symbol);
        const metatrader::Position* found = nullptr;
        QStringList sizes;
        for (const metatrader::Position& p : *held.data) {
            if (p.symbol != symbol || p.side == first.side)
                continue;
            sizes.append(QString::number(p.lots));
            const auto rank = [](const metatrader::Position& of) {
                return std::make_pair(of.stop <= 0 && of.target <= 0, of.opened); // one without levels, the newest
            };
            if (metatrader::same_size(p.lots, first.quantity) && (!found || rank(p) > rank(*found)))
                found = &p;
        }
        if (!found)
            return {false,
                    {},
                    sizes.isEmpty() ? metatrader::tr("There is no open position in %1 for this to close.").arg(symbol)
                                    : metatrader::tr("MetaTrader's stop and target cover a whole position. You hold "
                                                     "positions of %1 lots in %2, none of %3.")
                                          .arg(sizes.join(QStringLiteral(", ")), symbol)
                                          .arg(first.quantity)};
        const QString id = '#' + found->ticket;
        const QString refusal = put_levels(creds, *found, order, id);
        return {refusal.isEmpty(), refusal.isEmpty() ? id : QString(), refusal};
    }

    ApiResponse<QVector<GttOrder>> gtt_list(const BrokerCredentials& creds) override {
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, std::nullopt, held.error};
        QVector<GttOrder> orders;
        for (const metatrader::Position& p : *held.data) {
            GttOrder order;
            for (const double level : {p.stop, p.target}) {
                if (level > 0)
                    order.triggers.append({level, 0, p.lots,
                                           p.side == OrderSide::Buy ? OrderSide::Sell : OrderSide::Buy,
                                           OrderType::Market, ProductType::Margin});
            }
            if (order.triggers.isEmpty())
                continue;
            order.gtt_id = '#' + p.ticket;
            order.symbol = p.symbol;
            order.exchange = exchange_of(creds, p.symbol);
            order.type = order.triggers.size() == 2 ? GttOrderType::OCO : GttOrderType::Single;
            order.last_price = p.price;
            order.status = "active";
            order.created_at = p.opened.toUTC().toString(Qt::ISODateWithMs);
            orders.append(order);
        }
        return {true, orders};
    }

    ApiResponse<GttOrder> gtt_get(const BrokerCredentials& creds, const QString& gtt_id) override {
        const auto all = gtt_list(creds);
        if (!all.data)
            return {false, std::nullopt, all.error};
        for (const GttOrder& order : *all.data) {
            if (order.gtt_id == gtt_id)
                return {true, order};
        }
        return {false, std::nullopt, gone(gtt_id.mid(1))};
    }

    ApiResponse<GttOrder> gtt_modify(const BrokerCredentials& creds, const QString& gtt_id,
                                     const GttOrder& updated) override {
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, std::nullopt, held.error};
        for (const metatrader::Position& p : *held.data) {
            if ('#' + p.ticket != gtt_id)
                continue;
            if (const QString refusal = put_levels(creds, p, updated, gtt_id); !refusal.isEmpty())
                return {false, std::nullopt, refusal};
            GttOrder order = updated;
            order.gtt_id = gtt_id;
            order.status = "active";
            return {true, order};
        }
        return {false, std::nullopt, gone(gtt_id.mid(1))};
    }

    ApiResponse<QJsonObject> gtt_cancel(const BrokerCredentials& creds, const QString& gtt_id) override {
        const auto held = read_positions(creds);
        if (!held.data)
            return {false, std::nullopt, held.error};
        for (const metatrader::Position& p : *held.data) {
            if ('#' + p.ticket != gtt_id)
                continue;
            const Levels ours = set_by(creds, gtt_id).value_or(Levels{true, true});
            const QString refusal = set_levels(creds, p, ours.stop ? 0 : p.stop, ours.target ? 0 : p.target);
            if (!refusal.isEmpty())
                return {false, std::nullopt, refusal};
            set_by(creds, gtt_id, Levels{});
        }
        return {true, QJsonObject{{"gtt_id", gtt_id}}}; // closed: then nothing waits any more
    }

    std::optional<AccountMarketScope> fetch_account_market_scope(const BrokerCredentials& creds) override {
        AccountMarketScope scope;
        scope.currency = account_currency(creds);
        const QStringList symbols = read_symbols(creds);
        if (scope.currency.isEmpty() && symbols.isEmpty())
            return std::nullopt;
        scope.exchanges = tickerall::derive_account_exchanges(scope.currency, symbols, profile().exchanges);
        scope.has_catalog = !symbols.isEmpty();
        for (const QString& symbol : symbols)
            scope.symbols_upper.insert(symbol.trimmed().toUpper());
        return scope;
    }

  protected:
    // ── What the bridge does ────────────────────────────────────────────────

    virtual ApiResponse<QVector<metatrader::Position>> read_positions(const BrokerCredentials& creds) = 0;
    /// The executions since history_start().
    virtual ApiResponse<QVector<metatrader::Deal>> read_deals(const BrokerCredentials& creds) = 0;
    /// Fails, with what the user can do about it, for a symbol the broker does not have.
    virtual ApiResponse<metatrader::Rules> read_rules(const BrokerCredentials& creds, const QString& symbol) = 0;
    /// nullopt = not known at the moment.
    virtual std::optional<metatrader::Days> read_days(const BrokerCredentials& creds, const QString& symbol) = 0;
    /// Every symbol of the broker, as it writes them; from memory where possible.
    virtual QStringList read_symbols(const BrokerCredentials& creds) = 0;
    /// What the account is kept in, as the broker writes it; from memory where possible.
    virtual QString own_currency(const BrokerCredentials& creds) = 0;
    /// Are there accounts that hold one position of a symbol, which an order on the other side reduces?
    virtual bool may_net() const = 0;

    /// `order` has been checked and its prices are on the symbol's steps.
    virtual OrderPlaceResponse send_order(const BrokerCredentials& creds, const UnifiedOrder& order) = 0;
    virtual OrderPlaceResponse move_order(const BrokerCredentials& creds, const BrokerOrderInfo& order,
                                          double price) = 0;
    /// Closes `lots` of a position: all of it, or less.
    virtual OrderPlaceResponse close_ticket(const BrokerCredentials& creds, const metatrader::Position& position,
                                            double lots) = 0;
    /// 0 = none. Returns why it could not be done, or nothing.
    virtual QString set_levels(const BrokerCredentials& creds, const metatrader::Position& position, double stop,
                               double target) = 0;

    // ── For the bridges ─────────────────────────────────────────────────────

    static QJsonObject settings(const BrokerCredentials& creds) {
        return QJsonDocument::fromJson(creds.additional_data.toUtf8()).object();
    }

    QString account_currency(const BrokerCredentials& creds) { return metatrader::money_code(own_currency(creds)); }
    double money_unit(const BrokerCredentials& creds) { return metatrader::money_unit(own_currency(creds)); }

    /// The broker's name of a symbol: without an exchange or a data vendor's ending.
    QString native_symbol(const BrokerCredentials& creds, const QString& symbol) {
        return tickerall::normalize_symbol(symbol, read_symbols(creds));
    }

    QString exchange_of(const BrokerCredentials& creds, const QString& symbol) {
        return tickerall::infer_exchange(symbol, account_currency(creds));
    }

    /// Early enough for today's part of any market.
    static QDateTime history_start() { return metatrader::day_start(QDateTime::currentDateTimeUtc().addDays(-1)); }

    metatrader::Session session(const BrokerCredentials& creds, const QString& symbol) {
        return metatrader::session_at(days(creds, symbol), QDateTime::currentDateTimeUtc());
    }

    /// What read_rules() says, or nothing. Asked again after ten minutes when it could not be read.
    metatrader::Rules known_rules(const BrokerCredentials& creds, const QString& symbol) {
        static QMutex mutex;
        static QHash<QString, std::pair<metatrader::Rules, qint64>> known;
        const QString key = creds.access_token + ' ' + symbol;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            QMutexLocker lock(&mutex);
            if (const auto it = known.constFind(key); it != known.cend() && now < it->second)
                return it->first;
        }
        const auto read = read_rules(creds, symbol);
        const metatrader::Rules rules = read.data.value_or(metatrader::Rules());
        QMutexLocker lock(&mutex);
        known.insert(key, {rules, now + (read.data ? 3'600'000 : 600'000)});
        return rules;
    }

    /// The daily bars of a symbol, read again every five minutes and when their day has ended;
    /// empty ones when there are none.
    metatrader::Days days(const BrokerCredentials& creds, const QString& symbol) {
        struct Known {
            metatrader::Days bars;
            qint64 until_ms = 0;
        };
        static QMutex mutex;
        static QHash<QString, Known> known;
        const QString key = creds.access_token + ' ' + symbol;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            QMutexLocker lock(&mutex);
            if (const auto it = known.constFind(key); it != known.cend() && now < it->until_ms)
                return it->bars;
        }
        const auto read = read_days(creds, symbol);
        QMutexLocker lock(&mutex);
        Known& kept = known[key];
        if (read)
            kept.bars = *read;
        kept.until_ms = now + (read ? 300'000 : 30'000);
        if (const qint64 end = kept.bars.today.timestamp + 86'400'000; end > now)
            kept.until_ms = std::min(kept.until_ms, end);
        return kept.bars;
    }

    /// `error`, unless the broker just does not have `symbol`: then what it has instead. Many add
    /// letters of their own, "EURUSD.r".
    QString unknown_symbol(const BrokerCredentials& creds, const QString& symbol, const QString& error) {
        const QStringList all = read_symbols(creds);
        if (all.isEmpty() || all.contains(symbol))
            return error;
        const QStringList similar = all.filter(symbol.left(6), Qt::CaseInsensitive).mid(0, 6);
        if (similar.isEmpty())
            return metatrader::tr("Your broker does not have %1.").arg(symbol);
        return metatrader::tr("Your broker does not have %1. Similar names there: %2.")
            .arg(symbol, similar.join(QStringLiteral(", ")));
    }

    static QString gone(const QString& ticket) {
        return metatrader::tr("Position %1 is not open any more.").arg(ticket);
    }

  private:
    struct Levels {
        bool stop = false;
        bool target = false;
    };

    // `or_known`: when they cannot be read now, those of the last time.
    ApiResponse<QVector<metatrader::Deal>> todays_deals(const BrokerCredentials& creds, bool or_known = false) {
        static QMutex mutex;
        static QHash<QString, QVector<metatrader::Deal>> known;
        auto deals = read_deals(creds);
        {
            QMutexLocker lock(&mutex);
            if (deals.data)
                known.insert(creds.access_token, *deals.data);
            else if (or_known)
                deals.data = known.value(creds.access_token);
        }
        if (deals.data) {
            deals.data->removeIf([&](const metatrader::Deal& deal) {
                return QDateTime::fromString(deal.fill.timestamp, Qt::ISODateWithMs) <
                       session(creds, deal.fill.symbol).start;
            });
        }
        return deals;
    }

    // Which levels of a position were set as a trigger order. The other one, set with the entry or
    // on another device, stays when that order is changed or cancelled. Not known for those of an
    // earlier run of the terminal.
    static std::optional<Levels> set_by(const BrokerCredentials& creds, const QString& id,
                                        const std::optional<Levels>& now = std::nullopt) {
        static QMutex mutex;
        static QHash<QString, Levels> known;
        const QString key = creds.access_token + id;
        QMutexLocker lock(&mutex);
        if (now) {
            if (now->stop || now->target)
                known.insert(key, *now);
            else
                known.remove(key);
        }
        const auto it = known.constFind(key);
        return it == known.cend() ? std::nullopt : std::optional<Levels>(*it);
    }

    QString put_levels(const BrokerCredentials& creds, const metatrader::Position& position, const GttOrder& order,
                       const QString& id) {
        const auto rules = read_rules(creds, position.symbol);
        const double tick = rules.data.value_or(metatrader::Rules()).tick;
        const GttTrigger& last = order.triggers.last();
        double price = position.price > 0 ? position.price : order.last_price > 0 ? order.last_price : position.open;
        if (order.triggers.size() == 2)
            price = (order.triggers.first().trigger_price + last.trigger_price) / 2.0;
        const Levels before = set_by(creds, id).value_or(Levels{});
        Levels now;
        double stop = before.stop ? 0 : position.stop;
        double target = before.target ? 0 : position.target;
        for (const GttTrigger& leg : order.triggers) {
            // The stop is the one the price reaches by going against the position.
            const bool is_stop =
                position.side == OrderSide::Buy ? leg.trigger_price < price : leg.trigger_price > price;
            (is_stop ? stop : target) = metatrader::on_step(leg.trigger_price, tick);
            (is_stop ? now.stop : now.target) = true;
        }
        const QString refusal = set_levels(creds, position, stop, target);
        if (refusal.isEmpty())
            set_by(creds, id, now);
        return refusal;
    }

    BrokerPosition row_of(const BrokerCredentials& creds, const QString& ticket, const QString& symbol) {
        BrokerPosition row;
        row.symbol = symbol;
        row.exchange = exchange_of(creds, symbol);
        row.product_type = '#' + ticket;
        row.instrument_token = ticket;
        return row;
    }

    // Closes as much of `held` as `order` asks for: the position it names, then one of just that
    // size, then the oldest.
    OrderPlaceResponse reduce(const BrokerCredentials& creds, const UnifiedOrder& order, const QString& symbol,
                              QVector<metatrader::Position> held) {
        held.removeIf([&](const metatrader::Position& p) { return p.symbol != symbol || p.side == order.side; });
        const auto rank = [&order](const metatrader::Position& p) {
            return std::make_tuple(p.ticket != order.instrument_token, !metatrader::same_size(p.lots, order.quantity),
                                   p.opened);
        };
        std::sort(held.begin(), held.end(),
                  [&rank](const metatrader::Position& a, const metatrader::Position& b) { return rank(a) < rank(b); });
        double total = 0;
        for (const metatrader::Position& p : std::as_const(held))
            total += p.lots;
        double left = metatrader::on_step(order.quantity, 0);
        if (left <= 0 || left > total + 1e-7)
            return {
                false,
                {},
                metatrader::tr("This would close %1 lots of %2, but %3 are open.").arg(left).arg(symbol).arg(total)};
        QStringList closed;
        OrderPlaceResponse answer;
        for (const metatrader::Position& p : std::as_const(held)) {
            if (left <= 1e-7)
                break;
            const double part = std::min(left, p.lots);
            answer = close_ticket(creds, p, part);
            if (!answer.success) {
                if (!closed.isEmpty())
                    answer.error = metatrader::tr("Position %1 was closed, the next one was not: %2")
                                       .arg(closed.join(QStringLiteral(", ")), answer.error);
                return answer;
            }
            closed.append(p.ticket);
            left = metatrader::on_step(left - part, 0);
        }
        return answer;
    }
};

} // namespace fincept::trading

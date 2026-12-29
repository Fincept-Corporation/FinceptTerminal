#include "services/trade_journal/JournalExecution.h"

#include "services/trade_journal/JournalTrades.h"

#include <QMap>

#include <algorithm>

namespace fincept::services::journal {

namespace {

constexpr qint64 kJxClockErrorMs = 5LL * 60'000; // between this computer's clock and the exchange's
constexpr qint64 kJxAtOnceMs = 60'000;           // what can be filled is filled within this

QString jx_order(const Fill& fill) {
    return fill.account_id + QLatin1Char('|') + fill.order_id;
}

/// How much of each fill belongs to these trades (0..1). A fill can belong to two.
QMap<int, double> jx_shares(const QVector<Trade>& trades, const QVector<Fill>& fills) {
    QMap<int, double> shares;
    for (const Trade& trade : trades) {
        for (const Leg& leg : trade.legs)
            shares[leg.fill] += leg.quantity / fills[leg.fill].quantity;
    }
    return shares;
}

/// Adds fills up, order by order.
struct JxSum {
    ExecutionStats stats;
    QHash<QString, double> by_order;

    void add(const Fill& fill, const Slippage& slip, double share) {
        ++stats.executions;
        if (slip.kind == OrderKind::Waited)
            ++stats.waited;
        if (!slip.is_measured())
            return;
        ++stats.measured;
        stats.money += slip.money * share;
        stats.value += slip.value * share;
        by_order[jx_order(fill)] += slip.money * share;
    }
    ExecutionStats result() const {
        ExecutionStats out = stats;
        out.orders = static_cast<int>(by_order.size());
        for (const double money : by_order)
            out.worst = std::min(out.worst, money);
        return out;
    }
};

} // namespace

QVector<Slippage> slippages(const QVector<Fill>& fills, const SentOrders& sent) {
    QVector<Slippage> out(fills.size());
    if (sent.isEmpty())
        return out;
    const auto order_of = [&sent](const Fill& fill) -> const SentAt* {
        if (fill.order_id.isEmpty() || !(fill.multiplier > 0))
            return nullptr;
        const auto it = sent.constFind({fill.account_id, fill.order_id});
        if (it == sent.cend() || !(it->arrival > 0))
            return nullptr;
        // Some brokers use their order numbers again: what was filled before it was sent is another one.
        const bool before = fill.time_known ? fill.time_ms < it->time_ms - kJxClockErrorMs
                                            : day_of(fill) < journal_day(it->time_ms, fill.utc_offset_s);
        return before ? nullptr : &*it;
    };
    QHash<QString, qint64> first_fill; // of an order; nothing when a time is not known
    for (const Fill& fill : fills) {
        if (!fill.time_known || !order_of(fill))
            continue;
        const auto it = first_fill.constFind(jx_order(fill));
        if (it == first_fill.cend() || fill.time_ms < *it)
            first_fill.insert(jx_order(fill), fill.time_ms);
    }
    for (int i = 0; i < fills.size(); ++i) {
        const Fill& fill = fills[i];
        const SentAt* order = order_of(fill);
        if (!order)
            continue;
        Slippage& slip = out[i];
        const auto first = first_fill.constFind(jx_order(fill));
        const bool at_once = first != first_fill.cend() && *first - order->time_ms <= kJxAtOnceMs;
        const double limit = order->limit_price;
        const bool rests = limit > 0 && (fill.buy ? limit <= order->arrival : limit >= order->arrival);
        slip.kind = order->stop_price > 0 || (!rests && !at_once) ? OrderKind::Waited
                    : limit > 0                                   ? OrderKind::Limit
                                                                  : OrderKind::Market;
        slip.arrival = order->arrival;
        const double units = fill.quantity * fill.multiplier;
        slip.value = order->arrival * units;
        slip.money = (fill.buy ? order->arrival - fill.price : fill.price - order->arrival) * units;
    }
    return out;
}

void attach_slippage(QVector<Trade>& trades, const QVector<Fill>& fills, const QVector<Slippage>& slips) {
    for (Trade& trade : trades) {
        double sum = 0;
        trade.slippage_fills = 0;
        for (const Leg& leg : std::as_const(trade.legs)) {
            const Slippage& slip = slips[leg.fill];
            if (!slip.is_measured())
                continue;
            sum += slip.money * leg.quantity / fills[leg.fill].quantity;
            ++trade.slippage_fills;
        }
        trade.slippage = trade.slippage_fills > 0 ? sum : kNoValue;
    }
}

ExecutionStats execution_statistics(const QVector<Trade>& trades, const QVector<Fill>& fills,
                                    const QVector<Slippage>& slips) {
    JxSum sum;
    const auto shares = jx_shares(trades, fills);
    for (auto it = shares.cbegin(); it != shares.cend(); ++it)
        sum.add(fills[it.key()], slips[it.key()], it.value());
    return sum.result();
}

QVector<ExecutionGroup> execution_by(const QVector<Trade>& trades, const QVector<Fill>& fills,
                                     const QVector<Slippage>& slips, ExecutionBy by) {
    const auto key_of = [by](const Fill& fill, const Slippage& slip) -> QString {
        switch (by) {
            case ExecutionBy::Kind:
                return slip.kind == OrderKind::Limit ? QStringLiteral("limit") : QStringLiteral("market");
            case ExecutionBy::Symbol:
                return underlying_of(fill.symbol);
            case ExecutionBy::Hour:
                return fill.time_known ? journal_clock(fill.time_ms, fill.utc_offset_s).toString(QStringLiteral("HH"))
                                       : QString();
        }
        return {};
    };
    QMap<QString, JxSum> groups;
    const auto shares = jx_shares(trades, fills);
    for (auto it = shares.cbegin(); it != shares.cend(); ++it) {
        const Fill& fill = fills[it.key()];
        const Slippage& slip = slips[it.key()];
        if (slip.is_measured())
            groups[key_of(fill, slip)].add(fill, slip, it.value());
    }
    QVector<ExecutionGroup> out;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        out.append({it.key(), it.value().result()});
    if (by == ExecutionBy::Symbol)
        std::stable_sort(out.begin(), out.end(), [](const ExecutionGroup& a, const ExecutionGroup& b) {
            return a.stats.money < b.stats.money;
        });
    return out;
}

} // namespace fincept::services::journal

#include "services/trade_journal/JournalTrades.h"

#include "trading/charges/ContractName.h"

#include <QSet>

#include <algorithm>
#include <map>
#include <utility>

namespace fincept::services::journal {

namespace jt_detail {

using trading::ProductType;
namespace charges = trading::charges;

bool is_share(const Fill& fill) {
    const QString exchange = fill.exchange.toUpper();
    return exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE");
}

/// One instrument of one account. In India a share is the same share on both exchanges; elsewhere the
/// exchange is only where an order happened to be filled.
QString instrument_key(const Fill& fill) {
    const bool india = charges::is_indian_exchange(fill.exchange);
    const QString market = is_share(fill) ? QStringLiteral("shares") : india ? fill.exchange.toUpper() : fill.currency;
    return fill.account_id + QLatin1Char('|') + market + QLatin1Char('|') +
           (is_share(fill) ? underlying_of(fill.symbol) : fill.symbol.toUpper());
}

/// Are positions in this instrument kept apart by product? In India they are, and in the paper engine
/// where its orders have one.
bool product_matters(const Fill& fill) {
    return fill.source == kFromPaper ? !fill.product.isEmpty() : charges::is_indian_exchange(fill.exchange);
}

/// The book a fill goes to; for contracts everything that is not intraday is one.
ProductType book_of(const Fill& fill) {
    const bool contract = trading::contract_parts(fill.symbol).has_value();
    if (fill.product.isEmpty())
        return contract ? ProductType::Margin : ProductType::Intraday;
    const ProductType product = trading::product_from_broker_str(fill.product);
    if (product == ProductType::Intraday || product == ProductType::CoverOrder || product == ProductType::BracketOrder)
        return ProductType::Intraday;
    return contract ? ProductType::Margin : product;
}

/// Quantities are fractions in some markets: what is left of 0.1 + 0.2 - 0.3 is nothing.
bool is_nothing(double quantity, double beside) {
    return std::abs(quantity) <= std::abs(beside) * 1e-9;
}

struct Piece {
    int fill = -1;
    double quantity = 0;
    ProductType book = ProductType::Margin;
};

/// A position in the making.
struct Position {
    bool can_be_short = true;
    std::optional<ProductType> product;
    QVector<Leg> legs;
    double size = 0; ///< negative = short
    double largest = 0;
    bool entry_missing = false; ///< the legs are sales of shares that were never seen bought
};

class Builder {
  public:
    Builder(const QVector<Fill>& fills, const QVector<FillCost>& costs, qint64 now_ms)
        : fills_(fills), costs_(costs), now_ms_(now_ms) {}

    QVector<Trade> run() {
        QHash<QString, int> index;
        QVector<QVector<int>> instruments;
        for (int i = 0; i < fills_.size(); ++i) {
            if (!(fills_[i].quantity > 0) || !std::isfinite(fills_[i].quantity))
                continue;
            const QString key = instrument_key(fills_[i]);
            auto it = index.constFind(key);
            if (it == index.cend()) {
                it = index.insert(key, static_cast<int>(instruments.size()));
                instruments.append(QVector<int>{});
            }
            instruments[*it].append(i);
        }
        for (QVector<int>& of_one : instruments) {
            std::stable_sort(of_one.begin(), of_one.end(),
                             [this](int a, int b) { return fills_[a].time_ms < fills_[b].time_ms; });
            if (std::any_of(of_one.cbegin(), of_one.cend(), [this](int i) { return product_matters(fills_[i]); }))
                run_by_product(of_one);
            else
                run_netted(of_one);
        }
        std::stable_sort(trades_.begin(), trades_.end(),
                         [](const Trade& a, const Trade& b) { return a.opened_ms < b.opened_ms; });
        return std::move(trades_);
    }

  private:
    void run_netted(const QVector<int>& of_one) {
        Position position;
        for (const int i : of_one)
            take(position, {i, fills_[i].quantity});
        finish(position);
    }

    /// Gives a day's fill to the carried position it belongs to. `held`: they are shares in a
    /// depository account, of which only what is there can be sold.
    void take_carried(std::map<ProductType, Position>& carried, Piece piece, bool held) {
        Position& own = carried[piece.book];
        own.product = piece.book;
        own.can_be_short = !held;
        if (held && !fills_[piece.fill].buy) {
            // Shares bought on margin and paid for later are sold as ordinary ones.
            double beyond = piece.quantity - std::max(0.0, own.size);
            for (auto& [book, other] : carried) {
                if (book == piece.book || other.size <= 0 || beyond <= 0)
                    continue;
                const double part = std::min(beyond, other.size);
                take(other, {piece.fill, part, book});
                beyond -= part;
                piece.quantity -= part;
            }
            if (piece.quantity <= 0)
                return;
        }
        take(own, piece);
    }

    void run_by_product(const QVector<int>& of_one) {
        const Fill& any = fills_[of_one.first()];
        const bool held = is_share(any) && any.source != kFromPaper;
        const auto carried_as = trading::contract_parts(any.symbol) ? ProductType::Margin : ProductType::Delivery;
        Position today;
        today.product = ProductType::Intraday;
        std::map<ProductType, Position> carried;
        int i = 0;
        while (i < of_one.size()) {
            const Fill& first = fills_[of_one[i]];
            const QDate day = day_of(first);
            QVector<Piece> later; // of this day, for the carried positions
            for (; i < of_one.size() && day_of(fills_[of_one[i]]) == day; ++i) {
                const Fill& fill = fills_[of_one[i]];
                const Piece piece{of_one[i], fill.quantity, book_of(fill)};
                if (piece.book == ProductType::Intraday)
                    take(today, piece);
                else
                    later.append(piece);
            }
            if (day < journal_day(now_ms_, first.utc_offset_s)) {
                for (Piece piece : converted(today)) {
                    piece.book = carried_as;
                    later.append(piece);
                }
                std::stable_sort(later.begin(), later.end(), [this](const Piece& a, const Piece& b) {
                    return fills_[a.fill].time_ms < fills_[b.fill].time_ms;
                });
            }
            for (const Piece& piece : std::as_const(later))
                take_carried(carried, piece, held);
        }
        finish(today);
        for (auto& [product, position] : carried)
            finish(position);
    }

    void take(Position& position, const Piece& piece) {
        const Fill& fill = fills_[piece.fill];
        const double direction = fill.buy ? 1.0 : -1.0;
        double left = piece.quantity;
        if (position.entry_missing && (fill.buy || day_of(fill) != day_of(fills_[position.legs.first().fill])))
            finish(position);
        if (position.size * direction < 0) {
            const double open = std::abs(position.size);
            const bool all = left >= open || is_nothing(open - left, open);
            const double part = all ? open : left;
            position.legs.append({piece.fill, part, false});
            position.size = all ? 0.0 : position.size + direction * part;
            left = is_nothing(left - part, left) ? 0.0 : left - part;
            if (all)
                finish(position);
        }
        if (left <= 0)
            return;
        if (!fill.buy && !position.can_be_short) {
            position.entry_missing = true;
            position.legs.append({piece.fill, left, false});
            return;
        }
        position.legs.append({piece.fill, left, true});
        position.size += direction * left;
        position.largest = std::max(position.largest, std::abs(position.size));
    }

    /// Ends the day of an intraday position: what was closed is a trade, what is left is given back.
    QVector<Piece> converted(Position& position) {
        QVector<Piece> rest;
        if (position.legs.isEmpty())
            return rest;
        double entered = 0;
        double exited = 0;
        for (const Leg& leg : std::as_const(position.legs))
            (leg.entry ? entered : exited) += leg.quantity;
        const double kept = std::abs(position.size) / entered;
        for (Leg& leg : position.legs) {
            if (!leg.entry)
                continue;
            rest.append({leg.fill, leg.quantity * kept});
            leg.quantity *= 1.0 - kept;
        }
        if (exited > 0) {
            position.largest = exited;
            position.size = 0;
            finish(position);
        }
        position = Position{position.can_be_short, position.product, {}, 0, 0, false};
        return rest;
    }

    void finish(Position& position) {
        if (!position.legs.isEmpty())
            trades_.append(make_trade(position));
        position = Position{position.can_be_short, position.product, {}, 0, 0, false};
    }

    Trade make_trade(const Position& position) {
        const Fill& first = fills_[position.legs.first().fill];
        Trade trade;
        trade.account_id = first.account_id;
        trade.account_name = first.account_name;
        trade.broker_id = first.broker_id;
        trade.paper = first.paper;
        trade.symbol = first.symbol;
        trade.exchange = first.exchange;
        // A file that does not name the product leaves it open for contracts; for shares the day decides.
        if (position.product && (is_share(first) || !first.product.isEmpty()))
            trade.product = position.product;
        trade.currency = first.currency;
        trade.multiplier = first.multiplier;
        trade.state = position.entry_missing ? TradeState::EntryMissing
                      : position.size == 0   ? TradeState::Closed
                                             : TradeState::Open;
        trade.is_long = position.entry_missing || first.buy;
        trade.legs = position.legs;
        trade.max_quantity = position.largest;
        trade.open_quantity = std::abs(position.size);
        trade.opened_ms = first.time_ms;
        trade.utc_offset_s = first.utc_offset_s;
        if (const auto contract = trading::contract_parts(first.symbol))
            trade.expiry = contract->expiry;
        // A fill that was divided between an intraday trade and what was carried on opens both.
        trade.key = first.key;
        for (int n = 2; used_keys_.contains(trade.account_id + QLatin1Char('|') + trade.key); ++n)
            trade.key = first.key + QLatin1Char('~') + QString::number(n);
        used_keys_.insert(trade.account_id + QLatin1Char('|') + trade.key);
        add_up(trade);
        return trade;
    }

    void add_up(Trade& trade) const {
        double entry_value = 0;
        double exit_value = 0;
        double entry_costs = 0;
        double exit_costs = 0;
        charges::Charges entry_items;
        charges::Charges exit_items;
        for (const Leg& leg : std::as_const(trade.legs)) {
            const Fill& fill = fills_[leg.fill];
            const FillCost& cost = costs_[leg.fill];
            const double share = leg.quantity / fill.quantity;
            (leg.entry ? trade.entry_quantity : trade.exit_quantity) += leg.quantity;
            (leg.entry ? entry_value : exit_value) += leg.quantity * fill.price;
            (leg.entry ? entry_costs : exit_costs) += cost.total * share;
            (leg.entry ? entry_items : exit_items) += cost.items.scaled(share);
            trade.charges_estimated = trade.charges_estimated || cost.kind == FillCost::Kind::Estimated;
            trade.charges_missing = trade.charges_missing || cost.kind == FillCost::Kind::Unknown;
            trade.times_known = trade.times_known && fill.time_known;
            if (!leg.entry)
                trade.closed_ms = std::max(trade.closed_ms, fill.time_ms);
        }
        if (trade.entry_quantity > 0)
            trade.avg_entry = entry_value / trade.entry_quantity;
        if (trade.exit_quantity > 0)
            trade.avg_exit = exit_value / trade.exit_quantity;
        // The part of the entry that has been closed.
        const double closed = trade.state == TradeState::Open ? trade.exit_quantity / trade.entry_quantity : 1.0;
        trade.charges = entry_costs * closed + exit_costs;
        trade.charge_items = entry_items.scaled(closed);
        trade.charge_items += exit_items;
        if (trade.state == TradeState::EntryMissing)
            trade.max_quantity = trade.exit_quantity;
        if (trade.state == TradeState::EntryMissing || !(trade.multiplier > 0))
            return;
        const double moved = exit_value - entry_value * closed;
        trade.gross = (trade.is_long ? moved : -moved) * trade.multiplier;
        trade.net = trade.gross - trade.charges;
    }

    const QVector<Fill>& fills_;
    const QVector<FillCost>& costs_;
    const qint64 now_ms_;
    QVector<Trade> trades_;
    QSet<QString> used_keys_;
};

/// One share on one day: what was both bought and sold is intraday, the rest is delivered. Orders
/// placed as intraday are the first to count as such.
struct ShareDay {
    double bought = 0;
    double sold = 0;
    double bought_intraday = 0; ///< of these, in orders placed as intraday
    double sold_intraday = 0;

    /// While the day runs, an intraday position is going to be closed.
    void expect_square_off() {
        const double open = bought_intraday - sold_intraday;
        (open > 0 ? sold : bought) += std::abs(open);
        (open > 0 ? sold_intraday : bought_intraday) += std::abs(open);
    }
    /// The part (0..1) of an order that is intraday.
    double share_of(bool buy, bool placed_as_intraday) const {
        const double both = std::min(bought, sold);
        const double first = buy ? bought_intraday : sold_intraday;
        if (placed_as_intraday)
            return std::min(1.0, both / first);
        return std::clamp((both - first) / ((buy ? bought : sold) - first), 0.0, 1.0);
    }
};

bool placed_as_intraday(const Fill& fill) {
    return !fill.product.isEmpty() && book_of(fill) == ProductType::Intraday;
}

} // namespace jt_detail

QString underlying_of(const QString& symbol) {
    if (const auto contract = trading::contract_parts(symbol))
        return contract->underlying;
    QString name = symbol.trimmed().toUpper();
    if (name.endsWith(QLatin1String("-EQ")))
        name.chop(3);
    return name;
}

QVector<FillCost> fill_costs(const QVector<Fill>& fills, const PlanFor& plan_for, qint64 now_ms) {
    using namespace jt_detail;
    QVector<FillCost> out(fills.size());
    QHash<QString, ShareDay> share_days;
    QHash<QString, int> order_index;
    QVector<QVector<int>> orders;
    const auto share_day_key = [&fills](int i) {
        return instrument_key(fills[i]) + QLatin1Char('|') + day_of(fills[i]).toString(Qt::ISODate);
    };
    for (int i = 0; i < fills.size(); ++i) {
        const Fill& fill = fills[i];
        if (fill.charges)
            out[i] = {FillCost::Kind::Reported, *fill.charges, {}};
        if (!(fill.quantity > 0) || fill.source == kFromPaper)
            continue; // the paper engine charges its own fee
        if (is_share(fill)) {
            ShareDay& day = share_days[share_day_key(i)];
            (fill.buy ? day.bought : day.sold) += fill.quantity;
            if (placed_as_intraday(fill))
                (fill.buy ? day.bought_intraday : day.sold_intraday) += fill.quantity;
        }
        if (fill.charges || !(fill.multiplier > 0))
            continue;
        const bool alone = fill.order_id.isEmpty() || fill.source == kAtExpiry;
        const QString key = share_day_key(i) + QLatin1Char(fill.buy ? 'B' : 'S') + fill.exchange + QLatin1Char('|') +
                            (alone ? QStringLiteral("#%1").arg(i) : fill.order_id);
        auto it = order_index.constFind(key);
        if (it == order_index.cend()) {
            it = order_index.insert(key, static_cast<int>(orders.size()));
            orders.append(QVector<int>{});
        }
        orders[*it].append(i);
    }

    QSet<QString> depository_paid; // once a day for each share, however many orders sold it
    for (const QVector<int>& of_one : std::as_const(orders)) {
        const Fill& first = fills[of_one.first()];
        charges::Order order;
        double value = 0;
        for (const int i : of_one) {
            order.quantity += fills[i].quantity;
            value += fills[i].quantity * fills[i].price;
        }
        order.exchange = first.exchange;
        order.symbol = first.symbol;
        order.buy = first.buy;
        order.price = value / order.quantity;
        order.multiplier = first.multiplier;
        order.day = day_of(first);
        order.settled_at_expiry = first.source == kAtExpiry;
        const QString day_key = share_day_key(of_one.first());
        if (is_share(first)) {
            ShareDay day = share_days.value(day_key);
            if (order.day >= journal_day(now_ms, first.utc_offset_s))
                day.expect_square_off();
            order.intraday_quantity = order.quantity * day.share_of(first.buy, placed_as_intraday(first));
        }
        const std::optional<charges::BrokeragePlan> plan = plan_for ? plan_for(first) : std::nullopt;
        if (!plan && !charges::is_indian_exchange(first.exchange))
            continue; // nothing to go by
        auto cost = charges::order_charges(order, plan.value_or(charges::BrokeragePlan{}));
        if (!cost)
            continue;
        if (cost->depository > 0) {
            if (depository_paid.contains(day_key))
                cost->depository = 0;
            depository_paid.insert(day_key);
        }
        for (const int i : of_one) {
            const double share =
                value > 0 ? fills[i].quantity * fills[i].price / value : fills[i].quantity / order.quantity;
            out[i] = {FillCost::Kind::Estimated, cost->total() * share, cost->scaled(share)};
        }
    }
    return out;
}

QVector<Trade> build_trades(const QVector<Fill>& fills, const QVector<FillCost>& costs, qint64 now_ms) {
    Q_ASSERT(fills.size() == costs.size());
    return jt_detail::Builder(fills, costs, now_ms).run();
}

std::optional<double> r_multiple(const Trade& trade, const std::optional<double>& stop) {
    if (!stop || !trade.has_result())
        return std::nullopt;
    const double distance = trade.is_long ? trade.avg_entry - *stop : *stop - trade.avg_entry;
    const double risk = distance * trade.max_quantity * trade.multiplier;
    if (!(risk > 0))
        return std::nullopt;
    return trade.net / risk;
}

void attach_notes(QVector<Trade>& trades, const QVector<Fill>& fills, const Notes& notes) {
    if (notes.isEmpty())
        return;
    QSet<QPair<QString, QString>> openers;
    for (const Trade& trade : std::as_const(trades))
        openers.insert({trade.account_id, trade.key});
    for (Trade& trade : trades) {
        auto it = notes.constFind({trade.account_id, trade.key});
        for (int i = 1; it == notes.cend() && i < trade.legs.size(); ++i) {
            const QPair<QString, QString> other{trade.account_id, fills[trade.legs[i].fill].key};
            if (openers.contains(other))
                continue;
            it = notes.constFind(other);
            if (it != notes.cend())
                trade.note_key = other.second;
        }
        if (it == notes.cend())
            continue;
        trade.note = *it;
        trade.r_multiple = r_multiple(trade, trade.note.stop);
    }
}

} // namespace fincept::services::journal

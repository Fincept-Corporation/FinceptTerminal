#pragma once
// TradingBridgeLogic.h — pure order-sizing / pricing rules used by the workflow
// trading bridges (ServiceBridges.cpp). Kept free of broker/session types so the
// rules can be exercised in isolation.

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPair>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace fincept::workflow::bridge_logic {

/// Direction of an open position: +1 long, -1 short, 0 flat. Brokers disagree on
/// the convention — some sign the quantity, others report an absolute quantity and
/// put the direction in `side` ("LONG"/"SHORT", "buy"/"sell", "long"/"short").
inline int position_direction(double quantity, const QString& side) {
    if (quantity == 0.0 || !std::isfinite(quantity))
        return 0;
    if (quantity < 0)
        return -1;
    const QString s = side.trimmed().toLower();
    if (s == QLatin1String("short") || s == QLatin1String("sell") || s == QLatin1String("s"))
        return -1;
    return 1;
}

/// Comparable form of a tradingsymbol: upper case, without an "EXCHANGE:" prefix or
/// an NSE series suffix ("-EQ", "-BE"). "NSE:RELIANCE-EQ" and "reliance" match;
/// "RELIANCE" and "RELIANCEPP" do not (no substring matching).
inline QString normalize_symbol(const QString& raw) {
    QString s = raw.trimmed().toUpper();
    const int colon = s.indexOf(QLatin1Char(':'));
    if (colon >= 0)
        s = s.mid(colon + 1);
    if (s.endsWith(QLatin1String("-EQ")) || s.endsWith(QLatin1String("-BE")))
        s.chop(3);
    return s;
}

inline bool symbols_match(const QString& a, const QString& b) {
    const QString na = normalize_symbol(a);
    return !na.isEmpty() && na == normalize_symbol(b);
}

/// Comparable form of a symbol across data providers: "NSE:RELIANCE-EQ", "RELIANCE.NS" and
/// "reliance" are one, and "BRK.B" is "BRK-B".
inline QString comparable_symbol(const QString& raw) {
    QString s = normalize_symbol(raw);
    if (s.endsWith(QLatin1String(".NS")) || s.endsWith(QLatin1String(".BO")))
        s.chop(3);
    QString out;
    for (const QChar c : std::as_const(s)) {
        if (c.isLetterOrNumber())
            out += c;
    }
    return out;
}

/// One line of a positions book, as a node that acts on a position sees it.
struct PositionLine {
    bool open = false;       // an open position in the node's symbol
    bool in_product = false; // held in the product the node names
    bool on_venue = false;   // on the exchange the node names
};

inline constexpr int kNoPosition = -1;
inline constexpr int kSeveralPositions = -2;

/// The position a node acts on: the only open one, else the one its Product Type and then its
/// Exchange single out. Products are positions of their own, at a broker and in a paper book, and a
/// close in the wrong one opens a second position. With a single position both settings are left out
/// of account: they always hold a value, also one the user never looked at.
inline int pick_position(const QVector<PositionLine>& book) {
    QVector<int> hits;
    for (int i = 0; i < book.size(); ++i) {
        if (book[i].open)
            hits.append(i);
    }
    const auto keep = [&hits](const auto& wanted) {
        QVector<int> left;
        std::copy_if(hits.cbegin(), hits.cend(), std::back_inserter(left), wanted);
        hits = left;
    };
    if (hits.isEmpty())
        return kNoPosition;
    if (hits.size() > 1)
        keep([&book](int i) { return book[i].in_product; });
    if (hits.size() > 1)
        keep([&book](int i) { return book[i].on_venue; });
    return hits.size() == 1 ? hits.first() : kSeveralPositions;
}

/// Quantity to close / protect: the requested quantity capped at the position size
/// (a close must never flip the position), or the whole position when none was
/// requested (<= 0). Returns -1 when there is no position.
inline double close_quantity(double requested, double position_abs) {
    if (!(position_abs > 0))
        return -1;
    if (!(requested > 0))
        return position_abs;
    return std::min(requested, position_abs);
}

/// Round a price to the exchange tick: the instrument's own (`tick`) where it is known, else 0.05
/// on Indian cash/derivative venues and 0.01 elsewhere. Rounded AWAY from the market (down for a
/// sell stop, up for a buy stop) so the stop is never tighter than requested.
inline double round_to_tick(double price, const QString& exchange, int direction, double tick = 0) {
    if (!(tick > 0)) {
        const QString ex = exchange.toUpper();
        tick = (ex == QLatin1String("NSE") || ex == QLatin1String("BSE") || ex == QLatin1String("NFO") ||
                ex == QLatin1String("BFO"))
                   ? 0.05
                   : 0.01;
    }
    const double steps = price / tick;
    const double r = direction > 0 ? std::floor(steps + 1e-6) : std::ceil(steps - 1e-6);
    return std::round(r * tick * 1e6) / 1e6;
}

/// Protective stop price for a position, `trail_value` away from the last price —
/// in percent (trail_type "percent") or price points (anything else). Below the
/// price for a long (direction +1), above it for a short. Returns -1 when the
/// inputs cannot produce a valid stop (no price, no position, zero/negative trail,
/// a percent trail of 100% or more).
inline double trailing_stop_price(double ltp, int direction, const QString& trail_type, double trail_value) {
    if (!(ltp > 0) || direction == 0 || !(trail_value > 0))
        return -1;
    const bool percent = (trail_type == QLatin1String("percent"));
    if (percent && trail_value >= 100.0)
        return -1;
    const double distance = percent ? ltp * trail_value / 100.0 : trail_value;
    const double stop = direction > 0 ? ltp - distance : ltp + distance;
    return stop > 0 ? stop : -1;
}

/// A stop that already protects a position, or a part of it.
struct KeptStop {
    double stop = 0;    // 0 = none, it has a target only
    double trail = 0;   // 0 = it stays where it is
    double covered = 0; // the quantity it is for
};

/// Does `kept` do what a stop at `stop` following the price at `trail` would do? A tenth of the
/// distance does not count: a stop that follows the price moves in such steps, and brokers limit
/// how often an order may be changed.
inline bool trail_in_place(const KeptStop& kept, int direction, double stop, double trail) {
    const double slack = trail / 10 + 1e-9;
    return kept.stop > 0 && kept.trail > 0 && std::abs(kept.trail - trail) <= slack &&
           (stop - kept.stop) * direction <= slack;
}

/// What to do so that `quantity` of a position has a stop at `stop` that follows the price at
/// `trail`: move the stops it has already, and add one for the rest. A second stop for the same
/// shares would sell them twice.
struct TrailSteps {
    QVector<QPair<int, double>> move; // index in the stops it has, and where that stop belongs
    double uncovered = 0;             // quantity that has none yet
};
inline TrailSteps trail_steps(const QVector<KeptStop>& kept, int direction, double quantity, double stop,
                              double trail) {
    TrailSteps steps;
    for (int i = 0; i < kept.size() && quantity > 1e-9; ++i) {
        quantity -= kept[i].covered;
        if (trail_in_place(kept[i], direction, stop, trail))
            continue;
        // Never away from the price: what the position is sure of already stays.
        const bool tighter = kept[i].stop > 0 && (kept[i].stop - stop) * direction > 0;
        steps.move.append({i, tighter ? kept[i].stop : stop});
    }
    steps.uncovered = std::max(0.0, quantity);
    return steps;
}

/// Reference price for `symbol` carried by the node's upstream data (a quote, a
/// risk-check payload...): the first positive price / ltp / last / close of an object
/// input that is about this symbol (or names none). An input about another symbol does
/// not count: an order for AAPL used to be booked at the price of the NIFTY quote that
/// triggered it. Returns 0 when there is none.
inline double reference_price(const QVector<QJsonValue>& inputs, const QString& symbol) {
    const QString wanted = comparable_symbol(symbol);
    for (const QJsonValue& in : inputs) {
        if (!in.isObject())
            continue;
        const QJsonObject o = in.toObject();
        const QString about = comparable_symbol(o.value(QLatin1String("symbol")).toString());
        if (!about.isEmpty() && about != wanted)
            continue;
        for (const char* key : {"price", "ltp", "last", "close"}) {
            const double v = o.value(QLatin1String(key)).toDouble(0);
            if (v > 0 && std::isfinite(v))
                return v;
        }
    }
    return 0;
}

/// Quantities of the orders a scale-in sends: `tranches` parts that add up to exactly
/// `total`, as equal as whole units allow (10 in 4 = 3, 3, 2, 2). A total with a fraction
/// is split into equal fractions. Empty when it cannot be split: no quantity, no
/// tranches, or more tranches than whole units (which used to send orders for 0).
inline QVector<double> split_tranches(double total, int tranches) {
    if (!std::isfinite(total) || !(total > 0) || tranches < 1)
        return {};
    QVector<double> parts;
    if (total == std::floor(total)) {
        if (tranches > total)
            return {};
        const double base = std::floor(total / tranches);
        const double larger = total - base * tranches; // this many parts get one unit more
        parts.reserve(tranches);
        for (int i = 0; i < tranches; ++i)
            parts.append(i < larger ? base + 1 : base);
        return parts;
    }
    const double part = std::floor(total / tranches * 1e8) / 1e8;
    if (!(part > 0))
        return {};
    parts.fill(part, tranches);
    parts.last() = total - part * (tranches - 1);
    return parts;
}

/// An order as the order book lists it.
struct OrderLine {
    QString status; // in the broker's words
    QString state;  // in one vocabulary (trading::order_state)
    double filled = 0;
    QString message;   // why it was refused, if it was
    bool over = false; // it will not fill any further
};

/// The orders one node sent (the exchange may take less in one than the node asks for) as one: the
/// first that ended without filling, or filled when all are, or partial once something has filled.
inline OrderLine combined_line(const QVector<OrderLine>& lines) {
    if (lines.isEmpty())
        return {};
    const auto filled = [](const OrderLine& line) { return line.state == QLatin1String("filled"); };
    double sum = 0;
    for (const OrderLine& line : lines)
        sum += line.filled;
    auto it =
        std::find_if(lines.cbegin(), lines.cend(), [&](const OrderLine& line) { return line.over && !filled(line); });
    if (it == lines.cend())
        it = std::find_if_not(lines.cbegin(), lines.cend(), filled);
    OrderLine all = it == lines.cend() ? lines.first() : *it;
    if (!all.over && lines.size() > 1 && sum > 0)
        all.state = QStringLiteral("partial");
    all.filled = sum;
    return all;
}

/// The orders a scale-in has sent so far, and what to say when it did not get to its end. (A
/// refused tranche used to end the loop, and the node still reported success.)
class ScaleInJournal {
  public:
    ScaleInJournal(double total, const QVector<double>& sizes) : total_(total), sizes_(sizes) {}

    bool finished() const { return !refusal_.isEmpty() || orders_.size() == sizes_.size(); }
    double next_size() const { return sizes_.value(orders_.size()); }

    /// The answer to the next tranche: `order` as the node reports it, `refusal` when it was not
    /// accepted, `part` what of it went out all the same.
    void add(QJsonObject order, bool accepted, const QString& refusal, double part = 0) {
        const double q = next_size();
        order[QLatin1String("tranche")] = static_cast<int>(orders_.size()) + 1;
        order[QLatin1String("quantity")] = q;
        orders_.append(order);
        ordered_ += accepted ? q : part;
        if (!accepted)
            refusal_ =
                refusal.isEmpty() ? QCoreApplication::translate("ServiceBridges", "no reason was given") : refusal;
    }
    void stop() { stopped_ = true; }

    /// Why the position was not built as asked; empty when every tranche was accepted.
    QString problem() const {
        if (!refusal_.isEmpty())
            return QCoreApplication::translate("ServiceBridges",
                                               "Tranche %1 of %2 was not accepted (%3). %4 of %5 were ordered.")
                .arg(QString::number(orders_.size()), QString::number(sizes_.size()), refusal_, number(ordered_),
                     number(total_));
        if (stopped_ && orders_.size() < sizes_.size())
            return QCoreApplication::translate(
                       "ServiceBridges", "The workflow was stopped after %1 of %2 tranches. %3 of %4 were ordered.")
                .arg(QString::number(orders_.size()), QString::number(sizes_.size()), number(ordered_), number(total_));
        return {};
    }

    QJsonObject output(const QString& symbol, const QString& side, const QString& broker, const QString& mode) const {
        QJsonObject out;
        out[QLatin1String("symbol")] = symbol;
        out[QLatin1String("side")] = side;
        out[QLatin1String("total_quantity")] = total_;
        out[QLatin1String("quantity_ordered")] = ordered_;
        out[QLatin1String("tranches")] = static_cast<int>(sizes_.size());
        out[QLatin1String("tranches_executed")] = static_cast<int>(orders_.size()) - (refusal_.isEmpty() ? 0 : 1);
        out[QLatin1String("orders")] = orders_;
        out[QLatin1String("broker")] = broker;
        out[QLatin1String("mode")] = mode;
        if (stopped_)
            out[QLatin1String("stopped_early")] = true;
        return out;
    }

  private:
    static QString number(double v) { return QString::number(v, 'g', 12); }

    double total_ = 0;
    QVector<double> sizes_;
    QJsonArray orders_;
    double ordered_ = 0;
    QString refusal_; // why the last order was refused; empty = none was
    bool stopped_ = false;
};

/// Why a stop loss and a take profit cannot belong to an order entered at `entry`: on the wrong side
/// of it, they would close the position the moment it opens. 0 = not set; while the entry price is
/// not known (0) only the two are compared. `trail`: the distance at which the stop loss is to follow
/// the price. Empty when they fit.
inline QString exit_levels_problem(bool buy, double entry, double stop_loss, double take_profit, double trail = 0) {
    const auto say = [](const QString& text, double level, double other) {
        return text.arg(QString::number(level, 'g', 12), QString::number(other, 'g', 12));
    };
    const auto worse = [buy](double a, double b) { return buy ? a < b : a > b; }; // for the position
    if (!(stop_loss >= 0) || !(take_profit >= 0))
        return QCoreApplication::translate("ServiceBridges",
                                           "Stop Loss and Take Profit are prices and cannot be negative");
    if (!(trail >= 0))
        return QCoreApplication::translate("ServiceBridges", "Trail Distance cannot be negative");
    if (trail > 0 && !(stop_loss > 0))
        return QCoreApplication::translate("ServiceBridges", "Trail Distance needs a Stop Loss to start from");
    if (entry > 0 && stop_loss > 0 && !worse(stop_loss, entry))
        return say(buy ? QCoreApplication::translate("ServiceBridges",
                                                     "The stop loss (%1) must be below the entry price (%2) of a buy")
                       : QCoreApplication::translate("ServiceBridges",
                                                     "The stop loss (%1) must be above the entry price (%2) of a sell"),
                   stop_loss, entry);
    if (entry > 0 && take_profit > 0 && !worse(entry, take_profit))
        return say(buy ? QCoreApplication::translate("ServiceBridges",
                                                     "The take profit (%1) must be above the entry price (%2) of a buy")
                       : QCoreApplication::translate(
                             "ServiceBridges", "The take profit (%1) must be below the entry price (%2) of a sell"),
                   take_profit, entry);
    if (stop_loss > 0 && take_profit > 0 && !worse(stop_loss, take_profit))
        return say(buy ? QCoreApplication::translate("ServiceBridges",
                                                     "The stop loss (%1) must be below the take profit (%2) of a buy")
                       : QCoreApplication::translate("ServiceBridges",
                                                     "The stop loss (%1) must be above the take profit (%2) of a sell"),
                   stop_loss, take_profit);
    return {};
}

} // namespace fincept::workflow::bridge_logic

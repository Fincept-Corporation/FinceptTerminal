#include "services/analytics/TradeSetStats.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::services::analytics::trades {

namespace {

double tss_money(double v) {
    return std::isfinite(v) ? v : 0.0;
}

/// Trades a stop can be tried on: the worst open result and the entry value are known.
bool tss_has_course(const TradeOutcome& t) {
    return std::isfinite(t.net) && std::isfinite(t.worst) && std::isfinite(t.value) && t.value > 0;
}

/// Result of one trade with a stop `distance` percent from its entry.
double tss_stopped(const TradeOutcome& t, double distance) {
    return t.worst <= -distance ? -distance / 100 * t.value - tss_money(t.costs) : t.net;
}

double tss_total_with(const QVector<TradeOutcome>& usable, qsizetype from, qsizetype to, double distance) {
    double sum = 0;
    for (qsizetype i = from; i < to; ++i)
        sum += distance > 0 ? tss_stopped(usable.at(i), distance) : usable.at(i).net;
    return sum;
}

/// The distance with the highest total of trades from..to that closes at most half of them; 0 when
/// none beats leaving them alone.
double tss_best_distance(const QVector<TradeOutcome>& usable, qsizetype from, qsizetype to,
                         const QVector<StopPoint>& grid) {
    double best = 0;
    double most = tss_total_with(usable, from, to, 0);
    for (const StopPoint& p : grid) {
        const auto closed = std::count_if(usable.cbegin() + from, usable.cbegin() + to,
                                          [&p](const TradeOutcome& t) { return t.worst <= -p.distance; });
        if (2 * closed > to - from)
            continue;
        const double total = tss_total_with(usable, from, to, p.distance);
        if (total > most) {
            most = total;
            best = p.distance;
        }
    }
    return best;
}

QVector<double> tss_nets_best_first(const QVector<TradeOutcome>& trades) {
    QVector<double> nets;
    nets.reserve(trades.size());
    for (const TradeOutcome& t : trades) {
        if (std::isfinite(t.net))
            nets.append(t.net);
    }
    std::sort(nets.begin(), nets.end(), std::greater<>());
    return nets;
}

QVector<TradeGroup> tss_groups(const QVector<TradeOutcome>& trades,
                               const std::function<QString(const TradeOutcome&)>& key_of) {
    QVector<TradeGroup> out;
    QVector<QVector<double>> percents;
    for (const TradeOutcome& t : trades) {
        if (!std::isfinite(t.net))
            continue;
        const QString key = key_of(t);
        qsizetype at = 0;
        while (at < out.size() && out.at(at).key != key)
            ++at;
        if (at == out.size()) {
            TradeGroup fresh;
            fresh.key = key;
            out.append(fresh);
            percents.append(QVector<double>());
        }
        TradeGroup& g = out[at];
        ++g.n;
        g.wins += t.net > 0 ? 1 : 0;
        g.total += t.net;
        percents[at].append(t.percent);
    }
    for (qsizetype i = 0; i < out.size(); ++i) {
        const Effect e = effect_of(percents.at(i));
        out[i].average = e.mean;
        out[i].t = e.t;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const TradeGroup& a, const TradeGroup& b) { return a.total > b.total; });
    return out;
}

} // namespace

bool is_stop_exit(const QString& exit) {
    const QString e = exit.trimmed().toLower();
    return e.contains(QLatin1String("stop")) || e == QLatin1String("sl") || e == QLatin1String("tsl");
}

// ── Edge or luck ─────────────────────────────────────────────────────────────

double TradeEdge::win_rate_needed() const {
    return average_win > 0 && average_loss < 0 ? -average_loss / (average_win - average_loss) : kNoStat;
}

TradeEdge trade_edge(const QVector<TradeOutcome>& trades, double years) {
    TradeEdge e;
    QVector<double> fractions;
    double won = 0;
    double lost = 0;
    int losses = 0;
    double total = 0;
    for (const TradeOutcome& t : trades) {
        if (!std::isfinite(t.net) || !std::isfinite(t.percent))
            continue;
        fractions.append(t.percent / 100);
        total += t.net;
        if (t.net > 0) {
            ++e.wins;
            won += t.percent;
        } else if (t.net < 0) {
            ++losses;
            lost += t.percent;
        }
    }
    e.n = static_cast<int>(fractions.size());
    if (e.n == 0)
        return e;
    e.total = total;
    e.average = mean(fractions) * 100;
    e.average_error = stdev(fractions) * 100 / std::sqrt(double(e.n));
    if (e.wins > 0)
        e.average_win = won / e.wins;
    if (losses > 0)
        e.average_loss = lost / losses;
    const double per_year = years > 0 ? e.n / years : 1.0;
    e.sharpe = sharpe_evidence(fractions, per_year);
    e.trades_needed = e.sharpe.years_needed * per_year;
    return e;
}

// ── A few trades or many ─────────────────────────────────────────────────────

double total_without_best(const QVector<TradeOutcome>& trades, int count) {
    const QVector<double> nets = tss_nets_best_first(trades);
    if (count < 0 || nets.size() <= count)
        return kNoStat;
    double sum = 0;
    for (qsizetype i = count; i < nets.size(); ++i)
        sum += nets.at(i);
    return sum;
}

int trades_that_carry(const QVector<TradeOutcome>& trades) {
    const QVector<double> nets = tss_nets_best_first(trades);
    double left = 0;
    for (double v : nets)
        left += v;
    if (!(left > 0))
        return 0;
    int n = 0;
    for (double v : nets) {
        left -= v;
        ++n;
        if (left <= 0)
            break;
    }
    return n;
}

// ── A stop at every distance ─────────────────────────────────────────────────

double total_with_stop(const QVector<TradeOutcome>& trades, double distance) {
    double sum = 0;
    int n = 0;
    for (const TradeOutcome& t : trades) {
        if (!tss_has_course(t))
            continue;
        sum += distance > 0 ? tss_stopped(t, distance) : t.net;
        ++n;
    }
    return n > 0 ? sum : kNoStat;
}

StopCurve stop_curve(const QVector<TradeOutcome>& trades, int points) {
    StopCurve c;
    QVector<TradeOutcome> usable;
    QVector<double> depth;
    QVector<double> own;
    for (const TradeOutcome& t : trades) {
        if (!tss_has_course(t))
            continue;
        usable.append(t);
        depth.append(std::max(0.0, -t.worst));
        if (is_stop_exit(t.exit)) {
            ++c.own_stops;
            // A trailing stop hangs on the best price, its distance from the entry says nothing.
            if (!t.exit.contains(QLatin1String("trail"), Qt::CaseInsensitive))
                own.append(-t.worst);
        }
    }
    c.trades = static_cast<int>(usable.size());
    if (own.size() >= 3)
        c.own_distance = median(own);
    if (c.trades == 0)
        return c;
    c.actual = tss_total_with(usable, 0, usable.size(), 0);
    // One disaster must not squeeze all other trades into the first points of the axis.
    const double deepest = *std::max_element(depth.cbegin(), depth.cend());
    const double reach = std::min(deepest * 1.02, 1.5 * quantile(depth, 0.95));
    if (c.trades < 10 || !(reach > 0) || points < 2)
        return c;
    c.points.reserve(points);
    double most = -std::numeric_limits<double>::infinity();
    for (int i = 1; i <= points; ++i) {
        StopPoint p;
        p.distance = reach * i / points;
        for (const TradeOutcome& t : std::as_const(usable)) {
            p.total += tss_stopped(t, p.distance);
            if (t.worst <= -p.distance) {
                ++p.stopped;
                p.winners += t.net > 0 ? 1 : 0;
            }
        }
        c.points.append(p);
        if (2 * p.stopped <= c.trades && p.total >= most) { // of equal ones the widest: it interferes least
            most = p.total;
            c.best = i - 1;
        }
    }
    const qsizetype half = usable.size() / 2;
    if (half >= 20) {
        const double chosen = tss_best_distance(usable, 0, half, c.points);
        if (chosen > 0) {
            c.checked_distance = chosen;
            c.checked_gain =
                tss_total_with(usable, half, usable.size(), chosen) - tss_total_with(usable, half, usable.size(), 0);
        }
    }
    return c;
}

// ── Exits and sides ──────────────────────────────────────────────────────────

QVector<TradeGroup> by_exit(const QVector<TradeOutcome>& trades) {
    return tss_groups(trades, [](const TradeOutcome& t) { return t.exit; });
}

QVector<TradeGroup> by_side(const QVector<TradeOutcome>& trades) {
    return tss_groups(
        trades, [](const TradeOutcome& t) { return t.is_short ? QStringLiteral("short") : QStringLiteral("long"); });
}

// ── Costs ────────────────────────────────────────────────────────────────────

CostRoom cost_room(const QVector<TradeOutcome>& trades) {
    CostRoom r;
    double value = 0;
    double net = 0;
    double costs = 0;
    bool known = false;
    for (const TradeOutcome& t : trades) {
        if (!std::isfinite(t.net) || !std::isfinite(t.value) || t.value <= 0)
            continue;
        value += t.value;
        net += t.net;
        costs += tss_money(t.costs);
        known = known || std::isfinite(t.costs);
    }
    if (value <= 0)
        return r;
    r.now = known ? costs / value * 100 : kNoStat;
    r.break_even = (net + costs) / value * 100;
    return r;
}

// ── The course of a trade ────────────────────────────────────────────────────

TradeCourse trade_course(const QVector<TradeOutcome>& trades) {
    TradeCourse c;
    QVector<double> kept;
    QVector<double> won;
    QVector<double> held_winners;
    QVector<double> held_losers;
    for (const TradeOutcome& t : trades) {
        if (!std::isfinite(t.net) || t.net == 0)
            continue;
        if (t.net > 0) {
            won.append(t.percent);
            if (t.best > 0 && std::isfinite(t.percent))
                kept.append(std::clamp(t.percent / t.best, 0.0, 1.0));
        }
        if (t.bars >= 0)
            (t.net > 0 ? held_winners : held_losers).append(t.bars);
    }
    QVector<double> winner_depths;
    QVector<double> loser_depths;
    for (const TradeOutcome& t : trades) {
        if (std::isfinite(t.net) && t.net != 0 && std::isfinite(t.worst))
            (t.net > 0 ? winner_depths : loser_depths).append(std::max(0.0, -t.worst));
    }
    if (winner_depths.size() >= 20 && !loser_depths.isEmpty()) {
        c.winner_depth = quantile(winner_depths, 0.95);
        const auto beyond =
            std::count_if(loser_depths.cbegin(), loser_depths.cend(), [&c](double d) { return d > c.winner_depth; });
        c.losers_deeper = double(beyond) / double(loser_depths.size());
    }
    c.kept = median(kept);
    c.bars_winners = median(held_winners);
    c.bars_losers = median(held_losers);
    c.ahead_by = mean(won) / 2;
    for (const TradeOutcome& t : trades) {
        if (!(t.net < 0) || !std::isfinite(t.best))
            continue;
        ++c.losers;
        c.were_ahead += t.best >= c.ahead_by ? 1 : 0;
    }
    return c;
}

// ── What is worth saying ─────────────────────────────────────────────────────

TradeEvidence trade_evidence(const QVector<TradeOutcome>& trades, double years) {
    TradeEvidence e;
    e.edge = trade_edge(trades, years);
    e.carry = trades_that_carry(trades);
    e.without_five = total_without_best(trades, 5);
    e.stops = stop_curve(trades);
    e.exits = by_exit(trades);
    e.sides = by_side(trades);
    e.costs = cost_room(trades);
    e.course = trade_course(trades);
    return e;
}

QVector<TradeFact> trade_facts(const TradeEvidence& e) {
    using Kind = TradeFact::Kind;
    QVector<TradeFact> out;
    const auto say = [&out](Kind kind, double weight, double a = kNoStat, double b = kNoStat, int n = 0, int m = 0,
                            const QString& key = {}) { out.append(TradeFact{kind, weight, a, b, n, m, key}); };
    const TradeEdge& g = e.edge;
    if (g.n == 0)
        return out;
    if (g.n < 20) {
        say(Kind::TooFew, 10, kNoStat, kNoStat, g.n);
        return out;
    }

    // One verdict on the edge.
    const double luck = g.luck();
    if (luck <= 0.05)
        say(Kind::EdgeLikely, 10, luck, kNoStat, g.n);
    else if (luck >= 0.95)
        say(Kind::LossLikely, 10, 1 - luck, kNoStat, g.n);
    else if (std::isfinite(luck))
        say(Kind::EdgeUnproven, 10, luck, g.trades_needed, g.n);

    if (e.carry > 0 && e.carry <= 5)
        say(Kind::HangsOnFew, 9, double(e.carry) / g.n, kNoStat, e.carry, g.n);
    else if (g.total > 0 && e.without_five >= g.total / 2)
        say(Kind::BroadBase, 5, e.without_five / g.total, kNoStat);

    if (e.costs.break_even <= 0)
        say(Kind::LosesBeforeCosts, 8);
    else if (e.costs.times() < 2)
        say(Kind::CostsTight, 8, e.costs.break_even, e.costs.now);

    bool no_stop_helps = false;
    if (e.stops.best >= 0) {
        const StopPoint& p = e.stops.points.at(e.stops.best);
        const double adds = p.total - e.stops.actual;
        const double matters = std::max(0.05 * std::abs(e.stops.actual), 1e-9);
        if (e.stops.checked_gain > matters / 2 && adds > matters) // the same share of half the trades
            say(Kind::StopHoldsUp, 7, e.stops.checked_distance, e.stops.checked_gain);
        else if (adds > matters)
            say(Kind::StopHindsight, 6, p.distance, adds, std::isfinite(e.stops.checked_gain) ? 1 : 0);
        else if (adds <= 0) {
            say(Kind::StopHurts, 4);
            no_stop_helps = true;
        }
    }

    if (std::isfinite(e.stops.own_distance))
        say(Kind::OwnStop, 3.5, e.stops.own_distance, kNoStat, e.stops.own_stops, e.stops.trades);

    if (e.sides.size() == 2) {
        const TradeGroup& good = e.sides.first();
        const TradeGroup& bad = e.sides.last();
        if (good.n >= 10 && bad.n >= 10 && good.total > 0 && bad.total < 0)
            say(Kind::SideLoses, 6.5, bad.total, kNoStat, bad.key == QLatin1String("long") ? 1 : -1);
    }
    for (const TradeGroup& x : e.exits) {
        if (x.n >= 10 && x.t <= -2 && !is_stop_exit(x.key) && e.exits.size() > 1)
            say(Kind::ExitLoses, 6, x.average, kNoStat, x.n, 0, x.key);
    }

    const TradeCourse& c = e.course;
    if (!no_stop_helps && c.winner_depth > 0 && c.losers_deeper >= 0.4)
        say(Kind::WinnersShallow, 6.8, c.winner_depth, c.losers_deeper);
    if (g.wins >= 10 && c.kept < 0.5)
        say(Kind::GivesBack, 5.5, c.kept);
    if (c.losers >= 10 && c.were_ahead >= 0.4 * c.losers)
        say(Kind::LosersAhead, 5.2, c.ahead_by, kNoStat, c.were_ahead, c.losers);
    if (g.wins >= 10 && c.losers >= 10 && c.bars_winners > 0 && c.bars_losers >= 1.5 * c.bars_winners)
        say(Kind::LosersHeld, 4.5, c.bars_losers / c.bars_winners, kNoStat);

    std::stable_sort(out.begin(), out.end(),
                     [](const TradeFact& x, const TradeFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics::trades

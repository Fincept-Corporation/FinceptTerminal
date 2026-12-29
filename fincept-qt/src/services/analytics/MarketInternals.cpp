#include "services/analytics/MarketInternals.h"

#include <QHash>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace fincept::services::analytics {

namespace {

constexpr int kIntrMinShare = 10;     // names behind a share before it is put into words
constexpr double kIntrNearEdge = 5;   // percent from the yearly high / low that counts as "near"
constexpr double kIntrStretched = 25; // percent above the 50-day average

double intr_quantile(const QVector<double>& sorted, double q) {
    if (sorted.isEmpty())
        return kNoReading;
    const double pos = q * double(sorted.size() - 1);
    const auto lo = static_cast<qsizetype>(std::floor(pos));
    const auto hi = static_cast<qsizetype>(std::ceil(pos));
    return sorted.at(lo) + (sorted.at(hi) - sorted.at(lo)) * (pos - double(lo));
}

bool intr_price(double v) {
    return std::isfinite(v) && v > 0;
}

/// Percent distance of `price` from `level`; NaN without both.
double intr_distance(double price, double level) {
    return intr_price(price) && intr_price(level) ? (price / level - 1) * 100 : kNoReading;
}

} // namespace

Internals market_internals(const QVector<InternalsMember>& members) {
    using Standing = InternalsMember::Standing;
    Internals out;
    QVector<double> changes;
    QStringList group_order;
    for (const InternalsMember& m : members) {
        if (m.standing == Standing::LeftOut)
            continue;
        const bool counts = m.standing == Standing::Asset;
        out.assets += counts ? 1 : 0;
        const QuoteData& q = m.quote;
        if (!m.usable || !intr_price(q.price) || !std::isfinite(q.change_pct))
            continue;
        TrendPosition t;
        t.counts = counts;
        t.symbol = m.symbol;
        t.name = m.name;
        t.group = m.group;
        t.change = q.change_pct;
        t.vs_50 = intr_distance(q.price, q.fifty_day_average);
        t.vs_200 = intr_distance(q.price, q.two_hundred_day_average);
        if (intr_price(q.fifty_two_week_high) && intr_price(q.fifty_two_week_low) &&
            q.fifty_two_week_high > q.fifty_two_week_low) {
            // A price beyond the stored range has just set a new high or low.
            const double at = (q.price - q.fifty_two_week_low) / (q.fifty_two_week_high - q.fifty_two_week_low);
            t.range_at = std::clamp(at, 0.0, 1.0) * 100;
            t.from_high = std::min(0.0, intr_distance(q.price, q.fifty_two_week_high));
        }
        if (!group_order.contains(t.group))
            group_order.append(t.group);
        out.names.append(t);
        if (!counts)
            continue;

        ++out.quoted;
        ++(t.change > 0 ? out.up : t.change < 0 ? out.down : out.flat);
        changes.append(t.change);
        if (std::isfinite(t.vs_50)) {
            ++out.with_50;
            out.above_50 += t.vs_50 > 0 ? 1 : 0;
        }
        if (std::isfinite(t.vs_200)) {
            ++out.with_200;
            out.above_200 += t.vs_200 > 0 ? 1 : 0;
        }
        if (std::isfinite(t.range_at)) {
            ++out.with_range;
            // A range so narrow that both ends are near: the high wins.
            if (t.from_high >= -kIntrNearEdge)
                ++out.near_high;
            else if (intr_distance(q.price, q.fifty_two_week_low) <= kIntrNearEdge)
                ++out.near_low;
        }
    }
    std::sort(changes.begin(), changes.end());
    out.median_change = intr_quantile(changes, 0.5);
    if (changes.size() >= 4)
        out.spread = intr_quantile(changes, 0.75) - intr_quantile(changes, 0.25);

    for (const QString& name : std::as_const(group_order)) {
        GroupInternals g;
        g.group = name;
        QVector<double> moves;
        QVector<double> distance;
        QVector<double> range;
        for (const TrendPosition& t : std::as_const(out.names)) {
            if (t.group != name)
                continue;
            ++g.members;
            if (std::isfinite(t.range_at))
                range.append(t.range_at);
            if (!t.counts)
                continue;
            ++g.assets;
            g.up += t.change > 0 ? 1 : 0;
            moves.append(t.change);
            if (std::isfinite(t.vs_50))
                distance.append(t.vs_50);
        }
        std::sort(moves.begin(), moves.end());
        std::sort(distance.begin(), distance.end());
        std::sort(range.begin(), range.end());
        g.median_change = intr_quantile(moves, 0.5);
        if (distance.size() >= 3)
            g.median_vs_50 = intr_quantile(distance, 0.5);
        if (range.size() >= 3) {
            g.range_low = range.first();
            g.range_q1 = intr_quantile(range, 0.25);
            g.range_mid = intr_quantile(range, 0.5);
            g.range_q3 = intr_quantile(range, 0.75);
            g.range_high = range.last();
        }
        out.groups.append(g);
    }
    return out;
}

QVector<InternalsFact> internals_facts(const Internals& in) {
    using Kind = InternalsFact::Kind;
    QVector<InternalsFact> out;
    const auto add = [&out](Kind kind, double weight) -> InternalsFact& {
        InternalsFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };

    const double long_share = in.share_above_200();
    const double short_share = in.share_above_50();
    const bool apart =
        in.with_200 >= kIntrMinShare && in.with_50 >= kIntrMinShare && std::abs(short_share - long_share) >= 20;
    if (in.with_200 >= kIntrMinShare) {
        const bool uptrend = long_share >= 60;
        const bool downtrend = long_share <= 40;
        Kind kind = uptrend ? Kind::LongUptrend : downtrend ? Kind::LongDowntrend : Kind::Split;
        if (apart && short_share < long_share)
            kind = uptrend ? Kind::Pullback : Kind::Weakening;
        else if (apart)
            kind = downtrend ? Kind::Recovery : Kind::Strengthening;
        InternalsFact& f = add(kind, 55 + std::abs(long_share - 50) / 10 + (apart ? 5 : 0));
        f.a = long_share;
        f.b = short_share;
        f.n = in.above_200;
        f.m = in.with_200;
    }
    // Clearly more on one side, and enough of them to matter.
    if (in.with_range >= kIntrMinShare && std::max(in.near_high, in.near_low) >= in.with_range / 10.0) {
        if (in.near_high >= 2 * std::max(1, in.near_low)) {
            InternalsFact& f = add(Kind::NearHighs, 45 + 10.0 * in.near_high / in.with_range);
            f.n = in.near_high;
            f.m = in.near_low;
        } else if (in.near_low >= 2 * std::max(1, in.near_high)) {
            InternalsFact& f = add(Kind::NearLows, 48 + 10.0 * in.near_low / in.with_range);
            f.n = in.near_low;
            f.m = in.near_high;
        }
    }
    // Leader and laggard only when they are really apart.
    const GroupInternals* best = nullptr;
    const GroupInternals* worst = nullptr;
    for (const GroupInternals& g : in.groups) {
        if (!std::isfinite(g.median_vs_50))
            continue;
        if (!best || g.median_vs_50 > best->median_vs_50)
            best = &g;
        if (!worst || g.median_vs_50 < worst->median_vs_50)
            worst = &g;
    }
    if (best && worst && best != worst && best->median_vs_50 - worst->median_vs_50 >= 3) {
        InternalsFact& lead = add(Kind::Leader, 40);
        lead.name = best->group;
        lead.a = best->median_vs_50;
        lead.n = best->assets;
        InternalsFact& lag = add(Kind::Laggard, 39);
        lag.name = worst->group;
        lag.a = worst->median_vs_50;
        lag.n = worst->assets;
    }
    QVector<TrendPosition> stretched;
    for (const TrendPosition& t : in.names) {
        if (t.counts && std::isfinite(t.vs_50) && t.vs_50 > kIntrStretched)
            stretched.append(t);
    }
    if (!stretched.isEmpty()) {
        std::stable_sort(stretched.begin(), stretched.end(),
                         [](const TrendPosition& x, const TrendPosition& y) { return x.vs_50 > y.vs_50; });
        QStringList names;
        for (int i = 0; i < stretched.size() && i < 3; ++i)
            names.append(stretched.at(i).name.isEmpty() ? stretched.at(i).symbol : stretched.at(i).name);
        InternalsFact& f = add(Kind::Stretched, 35);
        f.n = static_cast<int>(stretched.size());
        f.name = names.join(QStringLiteral(", "));
        f.a = stretched.first().vs_50;
    }
    if (in.quoted >= kIntrMinShare) {
        const double share = in.share_up();
        if (share >= 70 || share <= 30) {
            InternalsFact& f = add(Kind::OneSidedDay, 42 + std::abs(share - 50) / 5);
            f.a = share;
            f.b = in.median_change;
            f.n = in.up;
            f.m = in.quoted;
        } else if (std::isfinite(in.spread) && in.spread < 0.8 && std::abs(in.median_change) < 0.25) {
            InternalsFact& f = add(Kind::QuietDay, 20);
            f.a = in.spread;
            f.b = in.median_change;
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const InternalsFact& x, const InternalsFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics

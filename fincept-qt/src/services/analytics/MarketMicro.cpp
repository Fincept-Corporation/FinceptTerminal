#include "services/analytics/MarketMicro.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::analytics::micro {

namespace {

constexpr double kMicroBps = 10'000.0;

Levels micro_side(const Levels& in, bool bids) {
    Levels out;
    out.reserve(in.size());
    for (const Level& l : in) {
        if (std::isfinite(l.first) && std::isfinite(l.second) && l.first > 0 && l.second > 0)
            out.append(l);
    }
    std::stable_sort(out.begin(), out.end(),
                     [bids](const Level& a, const Level& b) { return bids ? a.first > b.first : a.first < b.first; });
    return out;
}

double micro_quantile(QVector<double> v, double q) {
    if (v.isEmpty())
        return kNoMicro;
    std::sort(v.begin(), v.end());
    const double pos = q * double(v.size() - 1);
    const auto lo = static_cast<qsizetype>(std::floor(pos));
    const auto hi = static_cast<qsizetype>(std::ceil(pos));
    return v.at(lo) + (v.at(hi) - v.at(lo)) * (pos - double(lo));
}

/// Takes `size` from the levels; `by_value`: the size is in the quote currency.
Fill micro_walk(const Book& book, bool buy, double size, bool by_value) {
    Fill f;
    if (!book.two_sided() || !std::isfinite(size) || size <= 0)
        return f;
    const Levels& side = buy ? book.asks : book.bids;
    double left = size;
    for (const Level& l : side) {
        const double here = by_value ? l.first * l.second : l.second;
        const double take = std::min(left, here);
        const double amount = by_value ? take / l.first : take;
        f.filled += amount;
        f.value += amount * l.first;
        f.worst = l.first;
        left -= take;
        // The rest of a rounding error is not a further order.
        if (left <= size * 1e-12) {
            f.complete = true;
            break;
        }
    }
    if (f.filled > 0) {
        f.average = f.value / f.filled;
        const double mid = mid_price(book);
        f.cost_bps = std::max(0.0, (buy ? f.average / mid - 1 : 1 - f.average / mid) * kMicroBps);
    }
    return f;
}

} // namespace

// ── Order book ───────────────────────────────────────────────────────────────

Book clean_book(const Levels& bids, const Levels& asks) {
    Book b;
    b.bids = micro_side(bids, true);
    b.asks = micro_side(asks, false);
    if (b.two_sided() && b.bids.first().first >= b.asks.first().first)
        return {};
    return b;
}

double mid_price(const Book& book) {
    return book.two_sided() ? (book.bids.first().first + book.asks.first().first) / 2 : kNoMicro;
}

double spread_bps(const Book& book) {
    return book.two_sided() ? (book.asks.first().first - book.bids.first().first) / mid_price(book) * kMicroBps
                            : kNoMicro;
}

double micro_price(const Book& book) {
    if (!book.two_sided())
        return kNoMicro;
    const Level& b = book.bids.first();
    const Level& a = book.asks.first();
    return (b.first * a.second + a.first * b.second) / (a.second + b.second);
}

Fill walk_amount(const Book& book, bool buy, double amount) {
    return micro_walk(book, buy, amount, false);
}

Fill walk_value(const Book& book, bool buy, double value) {
    return micro_walk(book, buy, value, true);
}

QVector<CostPoint> cost_curve(const Book& book, const QVector<double>& values) {
    QVector<CostPoint> out;
    out.reserve(values.size());
    for (double v : values) {
        CostPoint c;
        c.value = v;
        const Fill buy = walk_value(book, true, v);
        const Fill sell = walk_value(book, false, v);
        if (buy.complete)
            c.buy = buy.cost_bps;
        if (sell.complete)
            c.sell = sell.cost_bps;
        out.append(c);
    }
    return out;
}

QVector<double> order_sizes(const Book& book, int count) {
    QVector<double> out;
    if (!book.two_sided() || count < 1)
        return out;
    const auto total = [](const Levels& side) {
        double sum = 0;
        for (const Level& l : side)
            sum += l.first * l.second;
        return sum;
    };
    const double most = std::max(total(book.bids), total(book.asks));
    // Walk the 1-2-5 ladder down from the largest size that still fits.
    double decade = std::pow(10.0, std::floor(std::log10(most)));
    static constexpr double kSteps[] = {5, 2, 1};
    for (int guard = 0; guard < 20 && out.size() < count; ++guard, decade /= 10) {
        for (double step : kSteps) {
            const double size = step * decade;
            if (size <= most && out.size() < count)
                out.prepend(size);
        }
    }
    return out;
}

QVector<DepthBand> depth_bands(const Book& book, const QVector<double>& distances_bps) {
    QVector<DepthBand> out;
    const double mid = mid_price(book);
    if (!std::isfinite(mid))
        return out;
    const auto within = [mid](const Levels& side, double bps) {
        // The band is known only when a level at or beyond its edge is on screen.
        const double reach = std::abs(side.last().first / mid - 1) * kMicroBps;
        if (reach < bps)
            return kNoMicro;
        double sum = 0;
        for (const Level& l : side) {
            if (std::abs(l.first / mid - 1) * kMicroBps <= bps + 1e-9)
                sum += l.first * l.second;
        }
        return sum;
    };
    for (double bps : distances_bps) {
        DepthBand d;
        d.bps = bps;
        d.bid = within(book.bids, bps);
        d.ask = within(book.asks, bps);
        out.append(d);
    }
    return out;
}

QVector<Wall> find_walls(const Book& book, double times, int most) {
    QVector<Wall> out;
    const double mid = mid_price(book);
    if (!std::isfinite(mid))
        return out;
    for (const bool bid : {true, false}) {
        const Levels& side = bid ? book.bids : book.asks;
        if (side.size() < 10)
            continue;
        QVector<double> amounts;
        amounts.reserve(side.size());
        for (const Level& l : side)
            amounts.append(l.second);
        const double typical = micro_quantile(amounts, 0.5);
        QVector<Wall> found;
        for (const Level& l : side) {
            if (l.second >= times * typical)
                found.append(Wall{bid, l.first, l.second, l.second / typical, std::abs(l.first / mid - 1) * kMicroBps});
        }
        std::stable_sort(found.begin(), found.end(), [](const Wall& a, const Wall& b) { return a.amount > b.amount; });
        if (found.size() > most)
            found.resize(most);
        out += found;
    }
    return out;
}

// ── Trade tape ───────────────────────────────────────────────────────────────

namespace {
QVector<Print> micro_tape(const QVector<Print>& prints) {
    QVector<Print> out;
    out.reserve(prints.size());
    for (const Print& p : prints) {
        if (p.ms > 0 && std::isfinite(p.price) && p.price > 0 && std::isfinite(p.amount) && p.amount > 0)
            out.append(p);
    }
    std::stable_sort(out.begin(), out.end(), [](const Print& a, const Print& b) { return a.ms < b.ms; });
    return out;
}
} // namespace

QVector<FlowBar> flow_bars(const QVector<Print>& prints, qint64 bucket_ms) {
    QVector<FlowBar> out;
    const QVector<Print> tape = micro_tape(prints);
    if (tape.isEmpty() || bucket_ms <= 0)
        return out;
    const qint64 start = tape.first().ms - tape.first().ms % bucket_ms;
    // A print with a broken clock must not ask for millions of empty bars.
    constexpr qint64 kMostBars = 20'000;
    const qint64 count = std::min(kMostBars, (tape.last().ms - start) / bucket_ms + 1);
    out.resize(count);
    for (const Print& p : tape) {
        const qint64 i = (p.ms - start) / bucket_ms;
        if (i >= count)
            break;
        FlowBar& b = out[i];
        (p.buy ? b.buy : b.sell) += p.amount;
        b.last = p.price;
        ++b.prints;
    }
    double last = tape.first().price;
    for (qint64 i = 0; i < count; ++i) {
        out[i].from_ms = start + i * bucket_ms;
        if (out.at(i).prints == 0)
            out[i].last = last;
        last = out.at(i).last;
    }
    return out;
}

bool FlowSummary::absorbed() const {
    const double share = buy_share();
    if (prints < 40 || !std::isfinite(share))
        return false;
    return (share >= 0.55 && last < first) || (share <= 0.45 && last > first);
}

FlowSummary flow_summary(const QVector<Print>& prints) {
    FlowSummary s;
    const QVector<Print> tape = micro_tape(prints);
    s.prints = static_cast<int>(tape.size());
    if (tape.isEmpty())
        return s;
    double value = 0;
    QVector<double> sizes;
    sizes.reserve(tape.size());
    for (const Print& p : tape) {
        (p.buy ? s.buy : s.sell) += p.amount;
        value += p.price * p.amount;
        sizes.append(p.amount);
    }
    s.vwap = value / (s.buy + s.sell);
    s.first = tape.first().price;
    s.last = tape.last().price;
    s.span_ms = tape.last().ms - tape.first().ms;
    if (s.prints >= 40) {
        s.large_from = micro_quantile(sizes, 0.95);
        for (const Print& p : tape) {
            if (p.amount >= s.large_from)
                (p.buy ? s.large_buy : s.large_sell) += p.amount;
        }
    }
    return s;
}

// ── Volume by price ──────────────────────────────────────────────────────────

VolumeProfile volume_profile(const QVector<ProfileBar>& bars, int bins, double value_share) {
    VolumeProfile out;
    QVector<ProfileBar> used;
    used.reserve(bars.size());
    double low = std::numeric_limits<double>::infinity();
    double high = 0;
    for (const ProfileBar& b : bars) {
        const bool ok = std::isfinite(b.low) && std::isfinite(b.high) && std::isfinite(b.volume) && b.low > 0 &&
                        b.high >= b.low && b.volume > 0;
        if (!ok)
            continue;
        used.append(b);
        low = std::min(low, b.low);
        high = std::max(high, b.high);
    }
    if (used.size() < 10 || !(high > low) || bins < 4)
        return out;
    const double width = (high - low) / bins;
    out.bins.resize(bins);
    for (int i = 0; i < bins; ++i) {
        out.bins[i].low = low + i * width;
        out.bins[i].high = i == bins - 1 ? high : low + (i + 1) * width;
    }
    for (const ProfileBar& b : std::as_const(used)) {
        const int first = std::clamp(static_cast<int>((b.low - low) / width), 0, bins - 1);
        const int last = std::clamp(static_cast<int>((b.high - low) / width), first, bins - 1);
        const double span = b.high - b.low;
        const bool up = b.close >= b.open;
        for (int i = first; i <= last; ++i) {
            double share = 1.0; // the whole bar sits in one bin, or traded at one price
            if (span > 0 && first != last)
                share =
                    std::max(0.0, std::min(b.high, out.bins.at(i).high) - std::max(b.low, out.bins.at(i).low)) / span;
            (up ? out.bins[i].up : out.bins[i].down) += b.volume * share;
        }
        out.total += b.volume;
    }
    out.busiest = 0;
    for (int i = 1; i < bins; ++i) {
        if (out.bins.at(i).volume() > out.bins.at(out.busiest).volume())
            out.busiest = i;
    }
    // The value area grows from the busiest price towards whichever neighbour traded more.
    int a = out.busiest;
    int b = a;
    double inside = out.bins.at(out.busiest).volume();
    const double goal = std::clamp(value_share, 0.0, 1.0) * out.total * (1 - 1e-12);
    while (inside < goal && (a > 0 || b < bins - 1)) {
        const double below = a > 0 ? out.bins.at(a - 1).volume() : -1;
        const double above = b < bins - 1 ? out.bins.at(b + 1).volume() : -1;
        if (above >= below)
            inside += out.bins.at(++b).volume();
        else
            inside += out.bins.at(--a).volume();
    }
    out.value_first = a;
    out.value_last = b;
    return out;
}

} // namespace fincept::services::analytics::micro

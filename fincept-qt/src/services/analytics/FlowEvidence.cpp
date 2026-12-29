#include "services/analytics/FlowEvidence.h"

#include "services/analytics/SeriesStats.h"

#include <QHashFunctions>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace fincept::services::analytics::flow {

namespace {

constexpr double kFleBps = 10'000.0;

bool fle_usable(const micro::Print& p) {
    return p.ms > 0 && std::isfinite(p.price) && p.price > 0 && std::isfinite(p.amount) && p.amount > 0;
}

/// First index in `looks` (ascending times) at or after `ms`.
qsizetype fle_at_or_after(const QVector<Look>& looks, qsizetype from, qint64 ms) {
    while (from < looks.size() && looks.at(from).ms < ms)
        ++from;
    return from;
}

} // namespace

// ── The tape of a session ────────────────────────────────────────────────────

PrintTape::PrintTape(int most) : most_(std::max(1, most)) {}

bool PrintTape::add(const micro::Print& print, const QString& id) {
    if (!fle_usable(print))
        return false;
    const size_t look = qHashMulti(0, print.ms, print.price, print.amount, print.buy);
    const bool seen = id.isEmpty() ? looks_.contains(look) : ids_.contains(id) || without_id_.contains(look);
    if (seen)
        return false;
    if (prints_.size() >= most_) {
        // A tenth at a time: taking one off the front of a long vector for every print would not be cheap.
        const qsizetype drop = std::max<qsizetype>(1, most_ / 10);
        for (qsizetype i = 0; i < drop; ++i) {
            const Key& k = keys_.at(i);
            ids_.remove(k.id);
            looks_.remove(k.look);
            without_id_.remove(k.look);
        }
        prints_.remove(0, drop);
        keys_.remove(0, drop);
    }
    prints_.append(print);
    keys_.append(Key{id, look});
    looks_.insert(look);
    if (id.isEmpty())
        without_id_.insert(look);
    else
        ids_.insert(id);
    return true;
}

void PrintTape::clear() {
    prints_.clear();
    keys_.clear();
    ids_.clear();
    looks_.clear();
    without_id_.clear();
}

// ── Orders at the market ─────────────────────────────────────────────────────

QVector<Sweep> largest_sweeps(const QVector<micro::Print>& prints, int most, qint64 after_ms) {
    QVector<micro::Print> tape;
    tape.reserve(prints.size());
    for (const micro::Print& p : prints) {
        if (fle_usable(p))
            tape.append(p);
    }
    std::stable_sort(tape.begin(), tape.end(),
                     [](const micro::Print& a, const micro::Print& b) { return a.ms < b.ms; });
    QVector<Sweep> all;
    for (qsizetype i = 0; i < tape.size();) {
        // Both sides can print in one millisecond: each gets its own order.
        Sweep side[2];
        const qint64 ms = tape.at(i).ms;
        for (; i < tape.size() && tape.at(i).ms == ms; ++i) {
            const micro::Print& p = tape.at(i);
            Sweep& s = side[p.buy ? 1 : 0];
            s.ms = ms;
            s.buy = p.buy;
            s.amount += p.amount;
            s.value += p.price * p.amount;
            ++s.prints;
        }
        for (Sweep& s : side) {
            if (s.prints > 0) {
                s.average = s.value / s.amount;
                all.append(s);
            }
        }
    }
    const qsizetype keep = std::min<qsizetype>(std::max(0, most), all.size());
    std::partial_sort(all.begin(), all.begin() + keep, all.end(), [](const Sweep& a, const Sweep& b) {
        return a.value != b.value ? a.value > b.value : a.ms > b.ms;
    });
    all.resize(keep);
    for (Sweep& s : all) {
        const qint64 then = s.ms + after_ms;
        if (tape.last().ms < then)
            continue;
        // The last price known at that time.
        const auto next = std::upper_bound(tape.cbegin(), tape.cend(), then,
                                           [](qint64 t, const micro::Print& p) { return t < p.ms; });
        const double move = std::prev(next)->price / s.average - 1;
        s.after_bps = (s.buy ? move : -move) * kFleBps;
    }
    return all;
}

qint64 bucket_for(qint64 span_ms) {
    static constexpr qint64 kFleBuckets[] = {1'000,   2'000,     5'000,     10'000,    15'000,
                                             30'000,  60'000,    120'000,   300'000,   600'000,
                                             900'000, 1'800'000, 3'600'000, 7'200'000, 14'400'000};
    for (const qint64 b : kFleBuckets) {
        if (span_ms <= 120 * b)
            return b;
    }
    return kFleBuckets[std::size(kFleBuckets) - 1];
}

// ── Is the push working ──────────────────────────────────────────────────────

Response price_response(const QVector<micro::FlowBar>& bars) {
    Response r;
    QVector<double> delta;
    QVector<double> move;
    for (qsizetype i = 1; i < bars.size(); ++i) {
        const micro::FlowBar& b = bars.at(i);
        const double before = bars.at(i - 1).last;
        if (b.prints == 0 || !(before > 0) || !(b.last > 0))
            continue; // nothing traded: neither a push nor an answer
        delta.append(b.delta());
        move.append((b.last / before - 1) * kFleBps);
    }
    r.n = static_cast<int>(move.size());
    const double sd = stdev(move);
    if (std::isfinite(sd))
        r.typical_bps = sd * std::sqrt(double(r.n));
    const LineFit fit = line_fit(delta, move);
    r.bps_per_unit = fit.slope;
    r.r2 = fit.r2;
    r.t = fit.t;
    return r;
}

Push read_push(const micro::FlowSummary& flow, double typical_bps) {
    const double share = flow.buy_share();
    if (flow.prints < 40 || !std::isfinite(share) || !(flow.first > 0))
        return Push::TooFew;
    if (share < 0.55 && share > 0.45)
        return Push::Balanced;
    const double move = (flow.last / flow.first - 1) * kFleBps;
    const double enough = std::isfinite(typical_bps) ? typical_bps / 2 : 0;
    if (share >= 0.55)
        return move > 0 && move >= enough ? Push::BuyersMove : Push::BuyersAbsorbed;
    return move < 0 && -move >= enough ? Push::SellersMove : Push::SellersAbsorbed;
}

// ── The order book's own signal ──────────────────────────────────────────────

double top_imbalance(const micro::Book& book, int levels) {
    double bid = 0;
    double ask = 0;
    for (int i = 0; i < levels; ++i) {
        bid += i < book.bids.size() ? book.bids.at(i).second : 0.0;
        ask += i < book.asks.size() ? book.asks.at(i).second : 0.0;
    }
    return book.two_sided() && bid + ask > 0 ? (bid - ask) / (bid + ask) : kNoFlow;
}

QVector<int> book_signals(const QVector<Look>& looks, const SignalRule& rule) {
    QVector<int> out(looks.size(), 0);
    for (qsizetype i = 0; i < looks.size(); ++i) {
        const Look& l = looks.at(i);
        const int side = l.imbalance > rule.threshold ? 1 : l.imbalance < -rule.threshold ? -1 : 0;
        if (side == 0)
            continue;
        out[i] = side;
        if (i >= rule.strong_looks) {
            const double before = looks.at(i - rule.strong_looks).mid;
            if (before > 0 && (l.mid / before - 1) * side > rule.strong_move)
                out[i] = 2 * side;
        }
    }
    return out;
}

QVector<SignalScore> score_signals(const QVector<Look>& looks, const SignalRule& rule, bool strong_only,
                                   const QVector<int>& horizons_s) {
    const QVector<int> signal = book_signals(looks, rule);
    QVector<SignalScore> out;
    out.reserve(horizons_s.size());
    for (const int horizon : horizons_s) {
        SignalScore s;
        s.horizon_s = horizon;
        const qint64 ahead = qint64(horizon) * 1'000;
        const qint64 late = 2'000 + ahead / 10; // a book that paused longer than this gives no outcome
        int known = 0;
        int rose = 0;
        int fell = 0;
        int buys = 0;
        double moved = 0;
        qint64 last_separate = std::numeric_limits<qint64>::min() / 2;
        qsizetype j = 0;
        for (qsizetype i = 0; i < looks.size(); ++i) {
            const Look& now = looks.at(i);
            j = fle_at_or_after(looks, std::max(j, i), now.ms + ahead);
            if (j >= looks.size())
                break;
            const Look& then = looks.at(j);
            if (then.ms > now.ms + ahead + late || !(now.mid > 0) || !(then.mid > 0))
                continue;
            const double move = then.mid / now.mid - 1;
            ++known;
            rose += move > 0 ? 1 : 0;
            fell += move < 0 ? 1 : 0;
            const int sig = signal.at(i);
            if (sig == 0 || (strong_only && std::abs(sig) < 2))
                continue;
            const int side = sig > 0 ? 1 : -1;
            ++s.given;
            buys += side > 0 ? 1 : 0;
            s.right += move * side > 0 ? 1 : 0;
            moved += move * side * kFleBps;
            if (now.ms - last_separate >= ahead) {
                ++s.separate;
                last_separate = now.ms;
            }
        }
        if (s.given > 0) {
            s.move_bps = moved / s.given;
            s.base = (double(buys) * rose + double(s.given - buys) * fell) / (double(s.given) * known);
            const double error = std::sqrt(s.base * (1 - s.base) / s.separate);
            s.low = std::max(0.0, s.base - 1.96 * error);
            s.high = std::min(1.0, s.base + 1.96 * error);
        }
        out.append(s);
    }
    return out;
}

// ── Cost of an order ─────────────────────────────────────────────────────────

double value_at_cost(const micro::Book& book, bool buy, double cost_bps) {
    if (!book.two_sided() || !std::isfinite(cost_bps) || cost_bps < 0)
        return kNoFlow;
    double all = 0;
    for (const micro::Level& l : buy ? book.asks : book.bids)
        all += l.first * l.second;
    const auto cost = [&book, buy](double value) { return micro::walk_value(book, buy, value).cost_bps; };
    const double goal = cost_bps * (1 - 1e-9); // a level that costs exactly this counts as reached
    if (cost(all) < goal)
        return kNoFlow; // even everything on screen is cheaper
    // The cost never falls with the size, so halving the interval finds the point.
    double lo = 0;
    double hi = all;
    for (int i = 0; i < 60; ++i) {
        const double mid = (lo + hi) / 2;
        (cost(mid) < goal ? lo : hi) = mid;
    }
    return hi;
}

double ladder_position(double value) {
    if (!std::isfinite(value) || value <= 0)
        return kNoFlow;
    static constexpr double kFleSteps[] = {1, 2, 5, 10};
    double decade = std::floor(std::log10(value));
    double lead = value / std::pow(10.0, decade);
    if (lead >= 10) { // rounding of the logarithm
        lead /= 10;
        ++decade;
    }
    lead = std::max(1.0, lead);
    int step = 0;
    while (step < 2 && lead >= kFleSteps[step + 1])
        ++step;
    return 3 * decade + step + std::log(lead / kFleSteps[step]) / std::log(kFleSteps[step + 1] / kFleSteps[step]);
}

double ladder_value(double position) {
    if (!std::isfinite(position))
        return kNoFlow;
    static constexpr double kFleSteps[] = {1, 2, 5, 10};
    const double whole = std::floor(position);
    const double decade = std::floor(whole / 3);
    const int step = static_cast<int>(whole - 3 * decade);
    return std::pow(10.0, decade) * kFleSteps[step] * std::pow(kFleSteps[step + 1] / kFleSteps[step], position - whole);
}

// ── What is worth saying ─────────────────────────────────────────────────────

QVector<FlowFact> flow_facts(const FlowReading& r) {
    using Kind = FlowFact::Kind;
    QVector<FlowFact> out;
    const auto say = [&out](Kind kind, double weight, double a, double b, int n = 0) {
        out.append(FlowFact{kind, weight, a, b, n});
    };

    // Who pushes, and does the price follow.
    const Push push = read_push(r.flow, r.response.typical_bps);
    const double change = r.flow.first > 0 ? (r.flow.last / r.flow.first - 1) * 100 : kNoFlow;
    switch (push) {
        case Push::TooFew:
            break;
        case Push::Balanced:
            say(Kind::NoPush, 3, change, kNoFlow);
            break;
        case Push::BuyersMove:
        case Push::SellersMove:
            say(Kind::PushWorks, 9, change, kNoFlow, push == Push::BuyersMove ? 1 : -1);
            break;
        case Push::BuyersAbsorbed:
        case Push::SellersAbsorbed:
            say(Kind::PushAbsorbed, 10, change, kNoFlow, push == Push::BuyersAbsorbed ? 1 : -1);
            break;
    }
    // The largest prints against all of them: worth a line only when the two sides disagree.
    const double large = r.flow.large_buy + r.flow.large_sell;
    if (push != Push::TooFew && large > 0) {
        const double of_large = r.flow.large_buy / large;
        const double of_all = r.flow.buy_share();
        if ((of_large >= 0.60 && of_all < 0.50) || (of_large <= 0.40 && of_all > 0.50))
            say(Kind::LargeAgainst, 7, std::max(of_large, 1 - of_large), r.flow.large_from, of_large > 0.5 ? 1 : -1);
    }
    if (r.response.clear())
        say(Kind::FlowDrives, 5, r.response.bps_per_unit, r.response.r2, r.response.n);
    else if (r.response.n >= 60 && r.response.r2 < 0.05)
        say(Kind::FlowIrrelevant, 4, kNoFlow, r.response.r2, r.response.n);

    // The book.
    const double dear = std::max(r.cost.buy_bps, r.cost.sell_bps);
    const double cheap = std::min(r.cost.buy_bps, r.cost.sell_bps);
    if (std::isfinite(dear) && std::isfinite(cheap) && cheap > 0 && dear >= 2 * cheap && dear - cheap >= 0.5)
        say(Kind::ThinSide, 6, dear / cheap, kNoFlow, r.cost.buy_bps > r.cost.sell_bps ? 1 : -1);
    if (std::isfinite(r.beats_fee))
        say(Kind::BookBeatsFee, r.cost.value >= r.beats_fee ? 8 : 2, r.beats_fee, kNoFlow);

    if (r.last > 0 && r.value_high > r.value_low && (r.last > r.value_high || r.last < r.value_low))
        say(Kind::OutsideValue, 5.5, r.value_low, r.value_high, r.last > r.value_high ? 1 : -1);

    if (std::abs(r.funding_day) >= 0.05)
        say(Kind::FundingHeavy, 6.5, std::abs(r.funding_day), kNoFlow, r.funding_day > 0 ? 1 : -1);

    // One verdict on the signal. Three horizons are three chances to look good by luck, so two of
    // them have to agree; the line quotes the clearest of those.
    int enough = 0;
    int better = 0;
    int worse = 0;
    int best = -1;
    double clearest = -1;
    for (int i = 0; i < static_cast<int>(r.scores.size()); ++i) {
        const SignalScore& s = r.scores.at(i);
        if (!s.enough())
            continue;
        ++enough;
        better += s.better() ? 1 : 0;
        worse += s.worse() ? 1 : 0;
        const double width = s.high - s.low;
        const double distance = width > 0 ? std::abs(s.hit() - s.base) / width : 0;
        if (distance > clearest) {
            clearest = distance;
            best = i;
        }
    }
    if (enough > 0) {
        const SignalScore& s = r.scores.at(best);
        const Kind kind = better >= 2 ? Kind::SignalBetter : worse >= 2 ? Kind::SignalWorse : Kind::SignalNoBetter;
        say(kind, kind == Kind::SignalNoBetter ? 4.5 : 7.5, s.hit(), s.base, best);
    }

    std::stable_sort(out.begin(), out.end(), [](const FlowFact& x, const FlowFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics::flow

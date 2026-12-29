#include "services/equity/PriceBehaviour.h"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr qint64 kPrbehDay = 86400;
constexpr int kPrbehFalls = 5;
constexpr int kPrbehVolDays = 20; ///< the horizon the readings speak of

bool prbeh_ok(double v) {
    return std::isfinite(v) && v > 0;
}

int prbeh_days(qint64 from, qint64 to) {
    return static_cast<int>((to - from) / kPrbehDay);
}

} // namespace

int PriceBehaviour::against_value_area() const {
    if (profile.value_first < 0 || !std::isfinite(last))
        return 0;
    return last > profile.value_high() ? 1 : last < profile.value_low() ? -1 : 0;
}

PriceBehaviour price_behaviour(const tmath::Bars& b, int years) {
    PriceBehaviour out;
    const int n = b.size();
    if (n < 2 || b.time.size() != n)
        return out;
    qint64 from = b.time.first();
    if (years > 0) {
        const QDateTime end = QDateTime::fromSecsSinceEpoch(b.time.last(), QTimeZone::UTC);
        from = std::max(from, end.addYears(-years).toSecsSinceEpoch());
    }
    const int first = static_cast<int>(std::lower_bound(b.time.cbegin(), b.time.cend(), from) - b.time.cbegin());
    const QVector<double> close = b.close.mid(first);
    out.time = b.time.mid(first);
    out.from = out.time.first();
    out.to = out.time.last();
    out.days = static_cast<int>(std::count_if(close.cbegin(), close.cend(), prbeh_ok));
    const double span = double(out.to - out.from) / (365.25 * kPrbehDay);
    if (span > 0.1 && (out.days - 1) / span > 300)
        out.days_per_year = 365;

    // Falls: found on the whole history, so that a high before the window is not forgotten.
    out.under = analytics::underwater(b.close).mid(first);
    for (int i = 0; i < n; ++i) {
        if (prbeh_ok(b.close.at(i)) && !(b.close.at(i) < out.high)) { // the latest day at the high
            out.high = b.close.at(i);
            out.high_time = b.time.at(i);
        }
    }
    int less_deep = 0;
    int measured = 0;
    for (auto it = out.under.crbegin(); it != out.under.crend(); ++it) {
        if (!std::isfinite(*it))
            continue;
        if (measured == 0)
            out.now_under = *it;
        ++measured;
        less_deep += *it > out.now_under ? 1 : 0;
    }
    if (measured > 0)
        out.under_rank = 100.0 * less_deep / measured;

    QVector<PriceFall> falls;
    const QVector<analytics::DrawdownEpisode> episodes = analytics::drawdown_episodes(b.close);
    for (const analytics::DrawdownEpisode& e : episodes) {
        if (!e.open() && e.trough < first)
            continue;
        PriceFall f;
        f.high = b.time.at(e.peak);
        f.low = b.time.at(e.trough);
        f.regained = e.open() ? 0 : b.time.at(e.recovery);
        f.depth = e.depth;
        f.days_down = prbeh_days(f.high, f.low);
        f.days_back = prbeh_days(f.low, e.open() ? b.time.last() : f.regained);
        falls.append(f);
    }
    std::stable_sort(falls.begin(), falls.end(),
                     [](const PriceFall& x, const PriceFall& y) { return x.depth < y.depth; });
    out.falls = falls.mid(0, kPrbehFalls);

    // The depth that is a habit of this share: deep enough to matter, often enough to count.
    const auto at_least = [&falls](double depth) {
        return static_cast<int>(
            std::count_if(falls.cbegin(), falls.cend(), [depth](const PriceFall& f) { return f.depth <= -depth; }));
    };
    for (const int wanted : {5, 3}) {
        for (const double depth : {0.20, 0.10, 0.05}) {
            if (out.counted == 0 && at_least(depth) >= wanted) {
                out.least = depth;
                out.counted = at_least(depth);
            }
        }
    }
    QVector<double> lasted;
    for (int i = 0; i < out.counted; ++i) {
        const PriceFall& f = falls.at(i);
        out.still_open += f.open() ? 1 : 0;
        out.longest = std::max(out.longest, f.days());
        lasted.append(f.open() ? std::numeric_limits<double>::infinity() : f.days());
    }
    if (!lasted.isEmpty()) {
        std::sort(lasted.begin(), lasted.end());
        const double half = lasted.at((lasted.size() + 1) / 2 - 1);
        if (std::isfinite(half))
            out.half_within = half;
    }

    out.cone = analytics::volatility_cone(analytics::log_returns(close), {10, 20, 60, 120, 250}, out.days_per_year);

    const QVector<double> moves = analytics::simple_returns(close);
    double worst = 0;
    for (int i = 0; i < moves.size(); ++i) {
        if (!std::isfinite(moves.at(i)))
            continue;
        out.moves.append(moves.at(i));
        if (moves.at(i) < worst) {
            worst = moves.at(i);
            out.worst_day = out.time.at(i);
        }
    }
    out.tail = analytics::tail_risk(out.moves);

    const qint64 year = b.time.last() - 365 * kPrbehDay;
    QVector<analytics::micro::ProfileBar> bars;
    for (int i = 0; i < n; ++i) {
        if (b.time.at(i) <= year || !prbeh_ok(b.close.at(i)))
            continue;
        if (out.year_from == 0)
            out.year_from = b.time.at(i);
        out.year_close.append(b.close.at(i));
        if (b.open.size() == n && b.high.size() == n && b.low.size() == n && b.volume.size() == n)
            bars.append({b.open.at(i), b.high.at(i), b.low.at(i), b.close.at(i), b.volume.at(i)});
    }
    if (!out.year_close.isEmpty())
        out.last = out.year_close.last();
    out.profile = analytics::micro::volume_profile(bars, 44, 0.70);
    return out;
}

QVector<PriceFact> price_facts(const PriceBehaviour& p) {
    using Kind = PriceFact::Kind;
    QVector<PriceFact> out;
    const auto add = [&out](Kind kind, double weight) -> PriceFact& {
        PriceFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    if (p.tail.n == 0 || !(p.tail.worst < p.tail.best))
        return out; // too few days, or a price that does not move

    if (p.now_under >= 0) {
        add(Kind::AtHigh, 80);
    } else if (std::isfinite(p.now_under)) {
        PriceFact& f = add(Kind::BelowHigh, p.under_rank >= 80 ? 95 : 80);
        f.a = p.now_under;
        f.b = p.under_rank;
    }
    if (p.counted > 0) {
        PriceFact& f = add(Kind::Recovery, 70);
        f.a = p.least;
        f.b = p.half_within;
        f.n = p.counted;
        f.m = p.still_open;
    }
    for (const analytics::ConePoint& c : p.cone) {
        if (c.horizon != kPrbehVolDays || !(c.current > 0) || !std::isfinite(c.rank))
            continue;
        const Kind kind = c.rank >= 80 ? Kind::Wild : c.rank <= 20 ? Kind::Calm : Kind::Usual;
        PriceFact& f = add(kind, kind == Kind::Wild ? 90 : kind == Kind::Calm ? 75 : 60);
        f.a = c.current;
        f.b = c.rank;
    }
    if (p.tail.q05 < 0) {
        PriceFact& f = add(Kind::Tail, 55);
        f.a = p.tail.q05;
        f.b = p.tail.q01;
    }
    if (p.profile.value_first >= 0) {
        const int side = p.against_value_area();
        PriceFact& f = add(side > 0 ? Kind::AboveValue : side < 0 ? Kind::BelowValue : Kind::InsideValue, 50);
        f.a = p.profile.value_low();
        f.b = p.profile.value_high();
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const PriceFact& x, const PriceFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::equity

#include "services/options/ImpliedDistribution.h"

#include <algorithm>
#include <cmath>

namespace fincept::services::options::implied {

namespace {

constexpr double kImpdRootTwo = 1.4142135623730951;
constexpr double kImpdNorm = 0.3989422804014327; // 1 / sqrt(2 pi)

double impd_cdf(double x) {
    return 0.5 * std::erfc(-x / kImpdRootTwo);
}
double impd_pdf(double x) {
    return kImpdNorm * std::exp(-0.5 * x * x);
}

/// Inverse of the normal distribution by bisection: called a few times per expiry, accuracy matters more
/// than speed.
double impd_quantile(double chance) {
    double lo = -40;
    double hi = 40;
    for (int i = 0; i < 100; ++i) {
        const double mid = (lo + hi) / 2;
        (impd_cdf(mid) < chance ? lo : hi) = mid;
    }
    return (lo + hi) / 2;
}

double impd_below(const Slice& s, double k) {
    const double sd = std::sqrt(vol::svi_w(s.svi, k));
    const double d2 = -k / sd - sd / 2;
    return std::clamp(impd_cdf(-d2) + impd_pdf(d2) * vol::svi_w1(s.svi, k) / (2 * sd), 0.0, 1.0);
}

/// What the plain curve leaves beyond a price, at the smallest chance whose price is still quoted.
Tail impd_tail(const Slice& s, bool lower) {
    Tail t;
    for (const double chance : {0.05, 0.10}) {
        const double price = plain_price_at(s, lower ? chance : 1 - chance);
        const double below = chance_below(s, price);
        if (!std::isfinite(below))
            continue;
        t.price = price;
        t.plain = chance;
        t.implied = lower ? below : 1 - below;
        break;
    }
    return t;
}

} // namespace

bool Slice::usable() const {
    return std::isfinite(forward) && forward > 0 && std::isfinite(years) && years > 0 && std::isfinite(k_lo) &&
           std::isfinite(k_hi) && k_lo < 0 && k_hi > 0 && vol::svi_w(svi, k_lo) > 0 && vol::svi_w(svi, 0) > 0 &&
           vol::svi_w(svi, k_hi) > 0;
}

double Slice::lowest() const {
    return forward * std::exp(k_lo);
}

double Slice::highest() const {
    return forward * std::exp(k_hi);
}

double Slice::sd() const {
    return std::sqrt(vol::svi_w(svi, 0));
}

double chance_below(const Slice& s, double price) {
    if (!s.usable() || !std::isfinite(price) || price <= 0)
        return kNoChance;
    const double k = std::log(price / s.forward);
    // The end strikes themselves are quoted: no rounding error may push them out.
    if (k < s.k_lo - 1e-9 || k > s.k_hi + 1e-9)
        return kNoChance;
    return impd_below(s, std::clamp(k, s.k_lo, s.k_hi));
}

double price_at(const Slice& s, double chance) {
    if (!s.usable() || !(chance > 0) || !(chance < 1))
        return kNoChance;
    double lo = s.k_lo;
    double hi = s.k_hi;
    if (impd_below(s, lo) > chance || impd_below(s, hi) < chance)
        return kNoChance;
    for (int i = 0; i < 80; ++i) {
        const double mid = (lo + hi) / 2;
        (impd_below(s, mid) < chance ? lo : hi) = mid;
    }
    return s.forward * std::exp((lo + hi) / 2);
}

double plain_below(const Slice& s, double price) {
    if (!s.usable() || !std::isfinite(price) || price <= 0)
        return kNoChance;
    return impd_cdf(std::log(price / s.forward) / s.sd() + s.sd() / 2);
}

double plain_price_at(const Slice& s, double chance) {
    if (!s.usable() || !(chance > 0) || !(chance < 1))
        return kNoChance;
    return s.forward * std::exp(s.sd() * impd_quantile(chance) - s.sd() * s.sd() / 2);
}

QVector<DensityPoint> density(const Slice& s, double lo, double hi, int points) {
    QVector<DensityPoint> out;
    if (!s.usable() || points < 2)
        return out;
    lo = std::max(lo, s.lowest());
    hi = std::min(hi, s.highest());
    if (!(hi > lo)) // or one of them is no number
        return out;
    out.reserve(points);
    const double sd0 = s.sd();
    for (int i = 0; i < points; ++i) {
        DensityPoint p;
        p.price = lo + (hi - lo) * i / (points - 1);
        const double k = std::log(p.price / s.forward);
        const double sd = std::sqrt(vol::svi_w(s.svi, k));
        // Per unit of k; one per cent of the forward at this price is 0.01 F / S of it.
        const double unit = 0.01 * s.forward / p.price;
        p.implied = std::max(0.0, vol::svi_density_g(s.svi, k) * impd_pdf(k / sd + sd / 2) / sd * unit);
        p.plain = impd_pdf(k / sd0 + sd0 / 2) / sd0 * unit;
        out.append(p);
    }
    return out;
}

Outlook outlook(const Slice& s) {
    Outlook o;
    if (!s.usable())
        return o;
    o.q05 = price_at(s, 0.05);
    o.q25 = price_at(s, 0.25);
    o.median = price_at(s, 0.50);
    o.q75 = price_at(s, 0.75);
    o.q95 = price_at(s, 0.95);
    o.below_strikes = impd_below(s, s.k_lo);
    o.above_strikes = 1 - impd_below(s, s.k_hi);
    o.lower = impd_tail(s, true);
    o.upper = impd_tail(s, false);
    return o;
}

EvenMove even_move(const Slice& s, double spot) {
    EvenMove m;
    if (!s.usable() || !std::isfinite(spot) || spot <= 0)
        return m;
    for (const double width : {1.3, 1.0, 0.7}) { // a nearer one when the strikes do not reach that far
        const double move = std::max(1.0, std::round(100 * width * s.sd())) / 100;
        const double fall = chance_below(s, spot * (1 - move));
        const double rise = 1 - chance_below(s, spot * (1 + move));
        if (!std::isfinite(fall) || !std::isfinite(rise))
            continue;
        m.move = move;
        m.fall = fall;
        m.rise = rise;
        break;
    }
    return m;
}

QVector<OutlookFact> outlook_facts(const Slice& s, double spot) {
    using Kind = OutlookFact::Kind;
    QVector<OutlookFact> out;
    const auto add = [&out](Kind kind, double weight, double a, double b, double c = kNoChance) {
        OutlookFact f;
        f.kind = kind;
        f.weight = weight;
        f.a = a;
        f.b = b;
        f.c = c;
        out.append(f);
    };
    const Outlook o = outlook(s);
    const EvenMove m = even_move(s, spot);
    if (m.fall > 0 || m.rise > 0) {
        const double most = std::max(m.fall, m.rise);
        const double least = std::min(m.fall, m.rise);
        add(most > 1.25 * least ? Kind::FallAgainstRise : Kind::FallLikeRise, 60, m.move, m.fall, m.rise);
    }
    if (o.lower.times() >= 1.15)
        add(Kind::FallDearer, 55, o.lower.price, o.lower.implied, o.lower.plain);
    else if (o.lower.times() <= 0.87)
        add(Kind::FallCheaper, 55, o.lower.price, o.lower.implied, o.lower.plain);
    if (o.below_strikes >= 0.05)
        add(Kind::StrikesEndLow, 40, s.lowest(), o.below_strikes);
    if (o.above_strikes >= 0.05)
        add(Kind::StrikesEndHigh, 39, s.highest(), o.above_strikes);
    std::stable_sort(out.begin(), out.end(),
                     [](const OutlookFact& x, const OutlookFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::options::implied

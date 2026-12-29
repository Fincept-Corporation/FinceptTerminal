#pragma once
// ImpliedDistribution — the chances that the option prices of one expiry give to every price at expiry.
//
// Undiscounted, a put struck at K is worth E[max(K - S, 0)], so its slope in K is the chance that S ends
// below K (Breeden & Litzenberger 1978). With the smile as total variance w(k), k = ln(K / F), that slope
// has a closed form, and nothing has to be integrated:
//     P(S < K) = N(-d2) + n(d2) * w'(k) / (2 sqrt(w)),    d2 = -k / sqrt(w) - sqrt(w) / 2
// Its derivative in k is the density g(k) * n(d2) / sqrt(w) of Gatheral & Jacquier (2014).
//
// These are RISK-NEUTRAL chances. They hold what buyers pay for protection as well as what they expect, so
// falls come out likelier here than they turn out to be: they price a risk, they do not forecast it.
//
// Between the lowest and the highest quoted strike only: beyond them the fitted smile is an extrapolation,
// and the answer is NaN. Beside every figure stands its counterpart in a plain bell curve (lognormal, same
// forward, same at-the-money volatility), which shows what the shape of the smile adds.
//
// Pure (Qt Core only), unit-tested by tests/tst_implied_distribution.cpp. Chances are 0..1, prices are in
// the currency of the underlying.

#include "services/options/VolSurface.h"

#include <QVector>

#include <limits>

namespace fincept::services::options::implied {

inline constexpr double kNoChance = std::numeric_limits<double>::quiet_NaN();

/// The fitted smile of one expiry.
struct Slice {
    vol::SviParams svi;
    double forward = 0;
    double years = 0;
    double k_lo = 0; ///< ln(K / forward) of the lowest and the highest quoted strike
    double k_hi = 0;
    bool usable() const;
    double lowest() const; ///< the lowest quoted strike
    double highest() const;
    /// Standard deviation of ln(price) until expiry at the money.
    double sd() const;
};

/// Chance of ending below `price`.
double chance_below(const Slice& s, double price);
/// The price below which the outcome lies with this chance; NaN when it lies beyond the quoted strikes.
double price_at(const Slice& s, double chance);
/// The same two of the plain bell curve, for any price above 0.
double plain_below(const Slice& s, double price);
double plain_price_at(const Slice& s, double chance);

struct DensityPoint {
    double price = 0;
    double implied = 0; ///< chance per 1 % of the forward at this price
    double plain = 0;
};
/// Evenly spaced prices from `lo` to `hi`, or to the ends of the quoted strikes where those lie inside.
QVector<DensityPoint> density(const Slice& s, double lo, double hi, int points = 161);

/// Where the plain curve has 5 % (10 % when the strikes do not reach that far) beyond a price: what the
/// options say about the same price.
struct Tail {
    double price = kNoChance;
    double plain = kNoChance;
    double implied = kNoChance;
    /// 1.6 = the options price it 1.6 times as likely as the plain curve does.
    double times() const { return plain > 0 ? implied / plain : kNoChance; }
};

struct Outlook {
    double q05 = kNoChance; ///< NaN when beyond the quoted strikes
    double q25 = kNoChance;
    double median = kNoChance;
    double q75 = kNoChance;
    double q95 = kNoChance;
    double below_strikes = kNoChance; ///< chance of ending below the lowest quoted strike
    double above_strikes = kNoChance;
    Tail lower;
    Tail upper;
};
Outlook outlook(const Slice& s);

/// The same distance down and up from today's price: about 1.3 standard deviations, in whole per cent.
struct EvenMove {
    double move = kNoChance; ///< fraction of `spot`
    double fall = kNoChance; ///< chance of ending at least that much lower
    double rise = kNoChance; ///< ... higher
};
EvenMove even_move(const Slice& s, double spot);

/// A fact ready to be put into words; `weight` orders them, highest first.
struct OutlookFact {
    enum class Kind {
        FallDearer,      ///< below a the options say b, a plain curve c, and b is clearly more
        FallCheaper,     ///< b is clearly less
        FallAgainstRise, ///< a fall of a or more at b, a rise of a or more at c: clearly apart
        FallLikeRise,    ///< the same, about alike
        StrikesEndLow,   ///< the lowest quoted strike is a, and b lies below it
        StrikesEndHigh,  ///< the highest one is a, and b lies above it
    };
    Kind kind = Kind::FallLikeRise;
    double weight = 0;
    double a = kNoChance;
    double b = kNoChance;
    double c = kNoChance;
};
QVector<OutlookFact> outlook_facts(const Slice& s, double spot);

} // namespace fincept::services::options::implied

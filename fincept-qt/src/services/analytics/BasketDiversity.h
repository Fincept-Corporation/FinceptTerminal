#pragma once
// BasketDiversity — how much a basket of names really diversifies, from their daily returns over the same days:
// how many independent things it amounts to, which pairs are nearly the same and which offset each other, who
// carries the risk, and how much calmer the mix was than its names.
//
// The mix holds equal parts of every name, put back to equal parts every day; costs are left out. It describes
// the days given and forecasts nothing.
//
// Pure (Qt Core only), unit-tested by tests/tst_basket_diversity.cpp. Returns, volatilities (a year) and
// shares are FRACTIONS, losses negative; NaN = no answer.

#include <QVector>

#include <limits>

namespace fincept::services::analytics::basket {

inline constexpr double kNoShare = std::numeric_limits<double>::quiet_NaN();
/// Common days it takes before anything is worked out, and before the margins stop being wide.
inline constexpr int kEnoughDays = 20;
inline constexpr int kSolidDays = 120;

/// Correlation of two names with the range luck allows (95 %, Fisher's z; days taken as independent).
struct Pair {
    int a = -1;
    int b = -1;
    double r = kNoShare;
    double low = kNoShare;
    double high = kNoShare;
};

struct Member {
    int at = -1; ///< index of the name
    double volatility = kNoShare;
    /// Its share of the mix's variance; all of them add up to 1. Below zero it lowers the risk.
    double risk_share = kNoShare;
    double beta = kNoShare;        ///< on the benchmark
    double with_others = kNoShare; ///< average correlation with the other names
};

struct Diversity {
    int names = 0;
    int days = 0;
    double average_correlation = kNoShare;
    double independent = kNoShare; ///< as many unrelated names would be this diverse (1 .. names)
    double first_share = kNoShare; ///< of all movement that one common force explains
    /// What the first force would explain at most if the names had nothing in common, for so few days
    /// (Marchenko and Pastur 1967: (1 + sqrt(names / days))^2 / names).
    double by_luck = kNoShare;

    double mix_volatility = kNoShare;
    double average_volatility = kNoShare;
    double calmer() const { return average_volatility > 0 ? 1 - mix_volatility / average_volatility : kNoShare; }
    double mix_beta = kNoShare;    ///< NaN without a benchmark
    double mix_bad_day = kNoShare; ///< one day in 20 was this bad or worse
    double average_bad_day = kNoShare;
    double mix_fall = kNoShare; ///< deepest fall from a high
    double average_fall = kNoShare;
    int worst_days = 0;             ///< of the mix that `falling_then` looks at
    double falling_then = kNoShare; ///< how many names fell on them, on average

    QVector<Pair> pairs{};     ///< from the closest to the most opposite
    QVector<Member> members{}; ///< the largest share of the risk first
    bool usable() const { return !members.isEmpty(); }
};
/// `returns`: one series per name, all over the same days. `benchmark`: index of the name that betas are
/// measured on, -1 = none. Needs two names that move and kEnoughDays days without a gap.
Diversity diversity(const QVector<QVector<double>>& returns, int benchmark);

/// A fact ready to be put into words; `weight` orders them, highest first. i and j are names.
struct DiversityFact {
    enum class Kind {
        OneForce,      ///< the first force explains a, luck alone up to b
        NoCommonForce, ///< the same, within luck
        SameThing,     ///< i and j are nearly the same position: a = correlation, clearly above 0.9
        Offset,        ///< i and j move against each other: a = correlation, clearly below 0
        NoOffset,      ///< no pair does
        OneCarries,    ///< i carries a of the risk with b of the money, twice as much or more
        Lowers,        ///< i lowers the risk of the mix: a = its share, below 0
        FallTogether,  ///< on the worst n days a of b names fell on average
        ShortHistory,  ///< n days: wide margins
    };
    Kind kind = Kind::OneForce;
    double weight = 0;
    int i = -1;
    int j = -1;
    int n = 0;
    double a = kNoShare;
    double b = kNoShare;
};
QVector<DiversityFact> diversity_facts(const Diversity& d);

} // namespace fincept::services::analytics::basket

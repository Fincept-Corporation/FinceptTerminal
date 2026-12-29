#include "services/analytics/BasketDiversity.h"

#include "services/analytics/SeriesStats.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::analytics::basket {

namespace {

constexpr double kBkdZ95 = 1.959963984540054;
constexpr double kBkdDaysPerYear = 252;
constexpr int kBkdWorstDays = 5;
constexpr double kBkdNearlySame = 0.9;

double bkd_covariance(const QVector<double>& a, const QVector<double>& b) {
    const double ma = mean(a);
    const double mb = mean(b);
    double sum = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        sum += (a.at(i) - ma) * (b.at(i) - mb);
    return sum / double(a.size() - 1);
}

double bkd_deepest_fall(const QVector<double>& returns) {
    double level = 1;
    double high = 1;
    double fall = 0;
    for (const double r : returns) {
        level *= 1 + r;
        high = std::max(high, level);
        fall = std::min(fall, level / high - 1);
    }
    return fall;
}

/// How often luck alone puts a correlation this far above `limit` when the true one is `limit`.
double bkd_by_luck(double r, double limit, int days) {
    return 1 - normal_cdf((std::atanh(r) - std::atanh(limit)) * std::sqrt(days - 3.0));
}

} // namespace

Diversity diversity(const QVector<QVector<double>>& returns, int benchmark) {
    Diversity d;
    d.names = static_cast<int>(returns.size());
    d.days = d.names > 0 ? static_cast<int>(returns.first().size()) : 0;
    if (d.names < 2 || d.days < kEnoughDays)
        return d;
    for (const QVector<double>& s : returns) {
        if (s.size() != d.days || finite_only(s).size() != d.days || !(stdev(s) > 0))
            return d;
    }
    const QVector<QVector<double>> r = correlation_matrix(returns, kEnoughDays);
    d.average_correlation = average_correlation(r);
    d.independent = effective_count(r, d.days);
    d.first_share = first_factor_share(r);
    d.by_luck = std::pow(1 + std::sqrt(double(d.names) / d.days), 2) / d.names;

    for (int a = 0; a < d.names; ++a) {
        for (int b = a + 1; b < d.names; ++b) {
            Pair p{a, b, r.at(a).at(b)};
            const double z = std::atanh(std::clamp(p.r, -1 + 1e-12, 1 - 1e-12));
            const double margin = kBkdZ95 / std::sqrt(d.days - 3.0);
            p.low = std::tanh(z - margin);
            p.high = std::tanh(z + margin);
            d.pairs.append(p);
        }
    }
    std::stable_sort(d.pairs.begin(), d.pairs.end(), [](const Pair& x, const Pair& y) { return x.r > y.r; });

    QVector<double> mix(d.days, 0);
    for (const QVector<double>& s : returns) {
        for (int t = 0; t < d.days; ++t)
            mix[t] += s.at(t) / d.names;
    }
    const double year = std::sqrt(kBkdDaysPerYear);
    const double variance = bkd_covariance(mix, mix);
    const bool against = benchmark >= 0 && benchmark < d.names;
    d.mix_volatility = stdev(mix) * year;
    d.mix_bad_day = quantile(mix, 0.05);
    d.mix_fall = bkd_deepest_fall(mix);
    d.average_volatility = d.average_bad_day = d.average_fall = 0;
    double beta = 0;
    for (int i = 0; i < d.names; ++i) {
        const QVector<double>& s = returns.at(i);
        Member m;
        m.at = i;
        m.volatility = stdev(s) * year;
        // A mix that stands still has no risk to share out.
        m.risk_share = variance > 0 ? bkd_covariance(s, mix) / (d.names * variance) : kNoShare;
        m.beta = against ? line_fit(returns.at(benchmark), s).slope : kNoShare;
        double with = 0;
        for (int j = 0; j < d.names; ++j)
            with += j == i ? 0 : r.at(i).at(j) / (d.names - 1);
        m.with_others = with;
        d.average_volatility += m.volatility / d.names;
        d.average_bad_day += quantile(s, 0.05) / d.names;
        d.average_fall += bkd_deepest_fall(s) / d.names;
        beta += m.beta / d.names;
        d.members.append(m);
    }
    d.mix_beta = beta;
    std::stable_sort(d.members.begin(), d.members.end(),
                     [](const Member& x, const Member& y) { return x.risk_share > y.risk_share; });

    QVector<int> order(d.days);
    for (int t = 0; t < d.days; ++t)
        order[t] = t;
    std::stable_sort(order.begin(), order.end(), [&mix](int x, int y) { return mix.at(x) < mix.at(y); });
    d.worst_days = kBkdWorstDays;
    d.falling_then = 0;
    for (int k = 0; k < d.worst_days; ++k) {
        for (const QVector<double>& s : returns)
            d.falling_then += s.at(order.at(k)) < 0 ? 1.0 / d.worst_days : 0;
    }
    return d;
}

QVector<DiversityFact> diversity_facts(const Diversity& d) {
    using Kind = DiversityFact::Kind;
    QVector<DiversityFact> out;
    if (!d.usable())
        return out;
    const auto say = [&out](DiversityFact f) { out.append(f); };
    say({d.first_share > d.by_luck ? Kind::OneForce : Kind::NoCommonForce, 10, -1, -1, 0, d.first_share, d.by_luck});

    // The closest and the most opposite pair were picked out of all of them: luck gets that many chances.
    const double limit = 0.05 / double(d.pairs.size());
    const Pair& closest = d.pairs.first();
    const Pair& opposite = d.pairs.last();
    if (closest.r > kBkdNearlySame && bkd_by_luck(std::min(closest.r, 1 - 1e-12), kBkdNearlySame, d.days) <= limit)
        say({Kind::SameThing, 9, closest.a, closest.b, 0, closest.r});
    if (opposite.r < 0 && bkd_by_luck(std::min(-opposite.r, 1 - 1e-12), 0, d.days) <= limit)
        say({Kind::Offset, 7, opposite.a, opposite.b, 0, opposite.r});
    else
        say({Kind::NoOffset, 7.5});

    const Member& most = d.members.first();
    const Member& least = d.members.last();
    if (d.names >= 3 && most.risk_share >= 2.0 / d.names)
        say({Kind::OneCarries, 8, most.at, -1, 0, most.risk_share, 1.0 / d.names});
    if (least.risk_share < 0)
        say({Kind::Lowers, 6, least.at, -1, 0, least.risk_share});
    say({Kind::FallTogether, 5, -1, -1, d.worst_days, d.falling_then, double(d.names)});
    if (d.days < kSolidDays)
        say({Kind::ShortHistory, 1, -1, -1, d.days});
    std::stable_sort(out.begin(), out.end(),
                     [](const DiversityFact& x, const DiversityFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::analytics::basket

#include "services/ai_quant_lab/ViewShift.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::quant {

namespace {

constexpr double kVshNothing = 0.0005; // a twentieth of a percentage point is no move
constexpr double kVshNoWeight = 0.005; // half a percent is no holding

double vsh_spread(const QVector<AssetShift>& assets, double AssetShift::*field) {
    double sum = 0;
    double squares = 0;
    for (const AssetShift& a : assets) {
        if (!std::isfinite(a.*field))
            return kNoShift;
        sum += a.*field;
        squares += (a.*field) * (a.*field);
    }
    return squares > 0 ? sum * sum / squares : kNoShift;
}

} // namespace

ViewShift view_shift(const QMap<QString, double>& prior, const QMap<QString, double>& posterior,
                     const QMap<QString, double>& weights, const QMap<QString, double>& market,
                     const QMap<QString, double>& views, int views_counted) {
    ViewShift s;
    for (auto it = posterior.constBegin(); it != posterior.constEnd(); ++it) {
        AssetShift a;
        a.asset = it.key();
        a.posterior = it.value();
        a.prior = prior.value(a.asset, kNoShift);
        a.weight = weights.value(a.asset, kNoShift);
        a.market_weight = market.value(a.asset, kNoShift);
        a.view = views.value(a.asset, kNoShift);
        if (std::isfinite(a.prior) && std::isfinite(a.posterior))
            s.assets.append(a);
    }
    std::stable_sort(s.assets.begin(), s.assets.end(), [](const AssetShift& a, const AssetShift& b) {
        return std::abs(a.shift()) > std::abs(b.shift());
    });
    s.views = views_counted;
    s.names_views = !views.isEmpty();
    s.spread_before = vsh_spread(s.assets, &AssetShift::market_weight);
    s.spread_after = vsh_spread(s.assets, &AssetShift::weight);
    return s;
}

QVector<ViewFact> view_facts(const ViewShift& s) {
    using Kind = ViewFact::Kind;
    QVector<ViewFact> out;
    const auto add = [&out](Kind kind, double weight, const QStringList& names, double a = kNoShift,
                            double b = kNoShift) {
        ViewFact f;
        f.kind = kind;
        f.weight = weight;
        f.names = names;
        f.a = a;
        f.b = b;
        out.append(f);
    };
    if (!s.valid())
        return out;
    const AssetShift& most = s.assets.first();
    if (std::abs(most.shift()) < kVshNothing) {
        add(Kind::NoView, 100, {});
    } else {
        // Assets are sorted by how far they moved: the first one nobody had a view on.
        const auto silent =
            std::find_if(s.assets.cbegin(), s.assets.cend(), [](const AssetShift& a) { return std::isnan(a.view); });
        const bool unasked = s.names_views && silent != s.assets.cend() && std::abs(silent->shift()) >= kVshNothing;
        const bool first = unasked && silent == s.assets.cbegin();
        add(first ? Kind::MovedUnasked : Kind::Moved, 90, {most.asset}, most.prior, most.posterior);
        if (unasked && !first)
            add(Kind::Spilled, 70, {silent->asset}, silent->shift());
    }
    const AssetShift* changed = nullptr;
    QStringList without;
    for (const AssetShift& a : s.assets) {
        const double change = a.weight - a.market_weight;
        if (std::isfinite(change) &&
            (!changed || std::abs(change) > std::abs(changed->weight - changed->market_weight)))
            changed = &a;
        if (a.weight < kVshNoWeight)
            without.append(a.asset);
    }
    if (changed && std::abs(changed->weight - changed->market_weight) >= kVshNoWeight)
        add(changed->weight > changed->market_weight ? Kind::WeightGrew : Kind::WeightShrank, 80, {changed->asset},
            changed->market_weight, changed->weight);
    if (s.spread_after < 0.7 * s.spread_before)
        add(Kind::Narrower, 60, {}, s.spread_before, s.spread_after);
    if (!without.isEmpty())
        add(Kind::LeftOut, 50, without);
    std::stable_sort(out.begin(), out.end(), [](const ViewFact& a, const ViewFact& b) { return a.weight > b.weight; });
    return out;
}

} // namespace fincept::services::quant

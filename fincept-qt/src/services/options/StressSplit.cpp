#include "services/options/StressSplit.h"

#include <algorithm>
#include <cmath>

namespace fincept::services::options::stress {

namespace {

constexpr double kStspTooMuch = 0.25; // share of the rest from which the Greeks no longer explain a result

/// The largest part with the sign of `side` among those with a name of their own; -1 = none.
int stsp_largest(const Split& s, double side) {
    int best = -1;
    for (int i = 0; i < static_cast<int>(Part::Rest); ++i) {
        if (s.value[i] * side > 0 && (best < 0 || std::abs(s.value[i]) > std::abs(s.value[best])))
            best = i;
    }
    return best;
}

/// The named part most of the result comes from; -1 = none, or the unexplained rest is larger.
int stsp_driver(const Split& s) {
    const double side = s.result < 0 ? -1 : 1;
    const int best = stsp_largest(s, side);
    return best >= 0 && s.of(Part::Rest) * side > std::abs(s.value[best]) ? -1 : best;
}

} // namespace

double Split::gross() const {
    double sum = 0;
    for (const double v : value)
        sum += std::abs(v);
    return sum;
}

double Split::unexplained() const {
    const double all = gross();
    return all > 0 ? std::abs(of(Part::Rest)) / all : 0;
}

Split split(const Greeks& g, double spot, const scenario::Shock& shock, double result) {
    Split s;
    const double ds = spot * shock.spot_pct / 100;
    const double parts[] = {g.delta * ds, 0.5 * g.gamma * ds * ds, g.vega_pt * shock.vol_pts,
                            g.theta_day * std::max(shock.days, 0.0), g.rho_pct * shock.rate_bp / 100};
    double sum = 0;
    for (const double v : parts)
        sum += v;
    if (!std::isfinite(sum) || !std::isfinite(result))
        return s;
    std::copy(std::begin(parts), std::end(parts), std::begin(s.value));
    s.value[static_cast<int>(Part::Rest)] = result - sum;
    s.result = result;
    return s;
}

int worst_case(const QVector<Case>& cases) {
    int worst = -1;
    for (int i = 0; i < cases.size(); ++i) {
        if (worst < 0 || cases.at(i).parts.result < cases.at(worst).parts.result)
            worst = i;
    }
    return worst;
}

QVector<Fact> facts(const QVector<Case>& cases, int selected) {
    using Kind = Fact::Kind;
    QVector<Fact> out;
    const auto add = [&out](Kind kind, double weight, int index) -> Fact& {
        Fact f;
        f.kind = kind;
        f.weight = weight;
        f.index = index;
        out.append(f);
        return out.last();
    };
    const int worst = worst_case(cases);
    if (worst < 0)
        return out;

    // The selected case.
    if (selected >= 0 && selected < cases.size()) {
        const Split& s = cases.at(selected).parts;
        const double side = s.result < 0 ? -1 : 1;
        const int main = stsp_driver(s);
        if (main >= 0) {
            Fact& f = add(Kind::MainDriver, 70, selected);
            f.part = static_cast<Part>(main);
            f.a = s.value[main];
            f.b = s.result;
        }
        const int against = stsp_largest(s, -side);
        // Small counterweights are noise.
        if (against >= 0 && std::abs(s.value[against]) >= 0.1 * s.gross()) {
            Fact& f = add(Kind::Offset, 60, selected);
            f.part = static_cast<Part>(against);
            f.a = s.value[against];
        }
        if (s.unexplained() >= kStspTooMuch || (main < 0 && s.of(Part::Rest) * side > 0)) {
            Fact& f = add(Kind::Unexplained, 65, selected);
            f.a = s.of(Part::Rest);
            f.b = s.unexplained();
        }
    }

    // The whole list. With one scenario it would say the same again.
    if (cases.size() < 2)
        return out;
    const double low = cases.at(worst).parts.result;
    add(low < 0 ? Kind::Worst : Kind::NoLoss, 50, worst).a = low;
    int times[kParts] = {};
    int moved = 0;
    for (const Case& c : cases) {
        if (c.parts.gross() <= 0)
            continue;
        ++moved;
        const int main = stsp_driver(c.parts);
        if (main >= 0)
            ++times[main];
    }
    const auto top = std::max_element(std::begin(times), std::end(times));
    if (moved >= 4 && *top * 2 > moved) {
        Fact& f = add(Kind::SameDriver, 40, -1);
        f.part = static_cast<Part>(top - std::begin(times));
        f.n = *top;
        f.m = moved;
    }
    std::stable_sort(out.begin(), out.end(), [](const Fact& x, const Fact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::options::stress

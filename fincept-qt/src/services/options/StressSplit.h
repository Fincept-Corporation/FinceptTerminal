#pragma once
// StressSplit — what a stress result of an option position is made of: the move of the price, the curvature
// of the position, volatility, time, interest rates, and a rest.
//
// The parts are the terms of a Taylor expansion at the position's Greeks of today:
//     price       delta * dS                  curvature  1/2 * gamma * dS^2
//     volatility  vega * volatility points    time       theta * days          rates  rho * dr
// The Greeks are those before the shock, so the parts are exact for small moves only. What they leave of the
// revalued result is the rest: the Greeks change on the way, and a large rest says that they changed a lot.
//
// Pure (Qt Core only), unit-tested by tests/tst_stress_split.cpp. Every figure is in the currency of the
// position, for the whole position.

#include "services/options/ScenarioMath.h"

#include <QString>
#include <QVector>

namespace fincept::services::options::stress {

/// Greeks of the whole position before any shock (StrategyMath::PositionGreeks).
struct Greeks {
    double delta = 0; ///< per 1.00 of the underlying
    double gamma = 0;
    double vega_pt = 0;   ///< per volatility point
    double theta_day = 0; ///< per calendar day
    double rho_pct = 0;   ///< per 1 % of interest
};

enum class Part { Price, Curvature, Volatility, Time, Rates, Rest };
inline constexpr int kParts = 6;

struct Split {
    double value[kParts] = {}; ///< by Part
    double result = 0;         ///< the revalued profit or loss; the parts add up to it
    double of(Part p) const { return value[static_cast<int>(p)]; }
    /// All parts without their signs: what they would come to if none offset another.
    double gross() const;
    /// Share of the rest in that, 0..1: from about a quarter on the Greeks no longer explain the result.
    double unexplained() const;
};
/// NaN or infinite inputs give an all-zero split.
Split split(const Greeks& greeks, double spot, const scenario::Shock& shock, double result);

/// One stress scenario with its split.
struct Case {
    QString name{};
    scenario::Shock shock{};
    Split parts{};
};

/// A fact ready to be put into words; `weight` orders them, highest first.
struct Fact {
    enum class Kind {
        Worst,       ///< the scenario `index` loses most: a
        NoLoss,      ///< no scenario loses; a = the smallest gain
        MainDriver,  ///< of `index`: `part` with a, of the result b; not when the rest is larger
        Offset,      ///< of `index`: `part` with a works against the result
        Unexplained, ///< of `index`: the rest is a, a share b of all parts
        SameDriver,  ///< `part` is the largest part in n of m scenarios
    };
    Kind kind = Kind::Worst;
    double weight = 0;
    int index = -1;
    Part part = Part::Price;
    double a = 0;
    double b = 0;
    int n = 0;
    int m = 0;
};
/// The case that loses most (or gains least); -1 for an empty list.
int worst_case(const QVector<Case>& cases);
/// What to say about the whole list and about the selected case.
QVector<Fact> facts(const QVector<Case>& cases, int selected);

} // namespace fincept::services::options::stress

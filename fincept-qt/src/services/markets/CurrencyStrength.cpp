#include "services/markets/CurrencyStrength.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services {

double move_against_usd(const QString& code, const QString& leg, double change_pct) {
    const double r = change_pct / 100;
    if (!std::isfinite(r) || r <= -1 || leg.isEmpty())
        return std::numeric_limits<double>::quiet_NaN();
    return leg.startsWith(code + QLatin1String("USD")) || leg.startsWith(code + QLatin1String("-USD"))
               ? r
               : 1 / (1 + r) - 1;
}

CurrencyBoard currency_board(const QVector<QPair<QString, double>>& moves) {
    CurrencyBoard out;
    QVector<QPair<QString, double>> known;
    for (const auto& m : moves) {
        if (std::isfinite(m.second) && m.second > -1)
            known.append(m);
        else
            out.missing.append(m.first);
    }
    if (known.size() < 3)
        return out; // with two, one is up by what the other is down
    for (const auto& a : std::as_const(known)) {
        CurrencyStrength s;
        s.code = a.first;
        for (const auto& b : std::as_const(known)) {
            if (&a != &b)
                s.percent += ((1 + a.second) / (1 + b.second) - 1) * 100;
        }
        s.percent /= double(known.size() - 1);
        out.currencies.append(s);
    }
    std::stable_sort(out.currencies.begin(), out.currencies.end(),
                     [](const CurrencyStrength& a, const CurrencyStrength& b) { return a.percent > b.percent; });
    const auto [low, high] = std::minmax_element(known.cbegin(), known.cend(),
                                                 [](const auto& a, const auto& b) { return a.second < b.second; });
    out.widest = ((1 + high->second) / (1 + low->second) - 1) * 100;
    return out;
}

} // namespace fincept::services

#pragma once
// ArenaMetrics — leaderboard performance statistics for one agent, from its
// per-round equity snapshots. Pure functions (selftest-covered).
//
// Conventions, stated once because they decide what the numbers mean:
//   • Return    = (equity − starting capital) / starting capital, in %.
//   • Max DD    = largest peak-to-trough fall as a % of the running peak; the
//                 starting capital is the first peak, so an agent that only
//                 ever lost money shows its full loss as drawdown. Reported ≥ 0.
//   • Sharpe    = mean / sample-stdev of the per-round simple returns between
//                 consecutive snapshots, PER ROUND and with its sampling error,
//                 risk-free rate 0. Not annualised: a year has 175,200 rounds of
//                 three minutes, which multiplies the ratio and its error by 419;
//                 after ten rounds the error alone would be ±132. Undefined —
//                 shown as "—" — until kArenaMinSharpeReturns returns exist or
//                 when the returns do not vary.

#include "services/analytics/SeriesStats.h"

#include <QPointF>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace fincept::arena {

inline constexpr int kArenaMinSharpeReturns = 20; ///< what sharpe_evidence() asks for

struct ArenaPerformance {
    double return_pct = 0;
    double max_drawdown_pct = 0;
    double sharpe = 0;       // per round
    double sharpe_error = 0; // the true ratio is most likely within two of these
    bool sharpe_valid = false;
    int returns_used = 0; // per-round returns behind the Sharpe estimate

    /// Further from zero than luck usually gets.
    bool sharpe_stands_out() const { return sharpe_valid && std::abs(sharpe) >= 2.0 * sharpe_error; }
};

/// `snapshots`: x = timestamp (ms since epoch), y = equity, oldest first.
/// `current_equity`: live equity when the competition is running (counts for
/// return and drawdown, not for Sharpe — its interval is not a full round);
/// pass NaN when unknown.
inline ArenaPerformance compute_arena_performance(const QVector<QPointF>& snapshots, double capital,
                                                  double current_equity) {
    ArenaPerformance p;
    if (capital <= 0)
        return p;

    // Return: live equity when known, else the last settled round, else flat.
    double last = capital;
    if (!snapshots.isEmpty())
        last = snapshots.last().y();
    if (std::isfinite(current_equity))
        last = current_equity;
    p.return_pct = (last - capital) / capital * 100.0;

    // Max drawdown over capital → snapshots → live equity.
    double peak = capital;
    double worst = 0;
    auto visit = [&peak, &worst](double e) {
        peak = std::max(peak, e);
        if (peak > 0)
            worst = std::max(worst, (peak - e) / peak);
    };
    for (const auto& s : snapshots)
        visit(s.y());
    if (std::isfinite(current_equity))
        visit(current_equity);
    p.max_drawdown_pct = worst * 100.0;

    // Sharpe from consecutive snapshots.
    QVector<double> rets;
    rets.reserve(snapshots.size());
    for (int i = 1; i < snapshots.size(); ++i) {
        const double prev = snapshots[i - 1].y();
        if (prev > 0)
            rets.append(snapshots[i].y() / prev - 1.0);
    }
    p.returns_used = int(rets.size());
    const auto evidence = services::analytics::sharpe_evidence(rets, 1.0); // one period = one round
    p.sharpe_valid =
        evidence.n >= kArenaMinSharpeReturns && std::isfinite(evidence.sharpe) && std::isfinite(evidence.error);
    if (p.sharpe_valid) {
        p.sharpe = evidence.sharpe;
        p.sharpe_error = evidence.error;
    }
    return p;
}

} // namespace fincept::arena

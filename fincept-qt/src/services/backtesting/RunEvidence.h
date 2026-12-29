// src/services/backtesting/RunEvidence.h
//
// Two questions the metrics of a backtest leave open:
//   * one run: how often does luck alone give a ratio this good, and what would the best of several
//     worthless variants have shown?
//   * several runs: how different are they really, does one beat the baseline by more than luck, and
//     what would an equal mix of them have given?
//
// Pure (Qt Core only), unit-tested by tests/tst_run_evidence.cpp. Returns, rates and volatilities are
// fractions, times epoch milliseconds (UTC), NaN = not known.
#pragma once

#include "services/analytics/SeriesStats.h"

#include <QDate>
#include <QVector>

#include <limits>

namespace fincept::services::backtest {

inline constexpr double kNoEvidence = std::numeric_limits<double>::quiet_NaN();
/// Returns before a run is judged at all.
inline constexpr int kMinRunReturns = 60;

// ── One run ──────────────────────────────────────────────────────────────────

/// The Sharpe ratio (annualised) the best of `tries` strategies without any skill shows on average in a
/// record of this length (Bailey and Lopez de Prado 2014); NaN for fewer than 2 tries or returns.
double lucky_best(int tries, int returns, double periods_per_year);
/// How often the best of `tries` strategies without any skill does as well as `e` by luck.
double lucky_best_chance(const analytics::SharpeEvidence& e, int tries);

struct RunEvidence {
    analytics::SharpeEvidence over_cash;
    analytics::SharpeEvidence over_benchmark; ///< of growth (log) returns above the benchmark's; n = 0 without one
    double lucky_10 = kNoEvidence;            ///< lucky_best() of 10 tries
    double lucky_100 = kNoEvidence;
    /// Correlation of each return with the one before. When it is above what chance gives, `repeats` is
    /// set and the margins of error are widened by it: such a record holds less than its length says.
    double repeat = kNoEvidence;
    bool repeats = false;
    int returns = 0;
    bool judged() const { return returns >= kMinRunReturns && over_cash.n > 0; }
};
/// `returns` per bar, `benchmark` levels at the same bars (may be empty), `risk_free` per year (NaN = 0).
RunEvidence run_evidence(const QVector<double>& returns, const QVector<double>& benchmark, double risk_free,
                         double periods_per_year);

// ── Several runs ─────────────────────────────────────────────────────────────

struct ComparedRun {
    QVector<double> t; ///< ascending
    QVector<double> equity;
};

/// What a run gave on the days all runs have.
struct RunOutcome {
    double total = kNoEvidence;      ///< return over all of them
    double annual = kNoEvidence;     ///< the same per year; NaN under one year
    double volatility = kNoEvidence; ///< a year
    double sharpe = kNoEvidence;
    double max_drawdown = kNoEvidence; ///< <= 0
};

struct RunComparison {
    int returns = 0; ///< between the days every run has a value for; 0 = nothing in common
    QDate from{};
    QDate to{};
    double periods_per_year = kNoEvidence;
    QVector<RunOutcome> runs;             ///< in the order given; empty when there are fewer than 20 returns
    RunOutcome mix;                       ///< equal parts of every run, put back to equal parts at each of those days
    QVector<QVector<double>> correlation; ///< of the returns
    double average_correlation = kNoEvidence;
    double effective_count = kNoEvidence; ///< how many different strategies the runs amount to
    /// Each run's growth above the baseline's; n = 0 for the baseline and for a run that equals it.
    QVector<analytics::SharpeEvidence> versus_baseline;
    bool valid() const { return !runs.isEmpty(); }
};
/// Runs on different calendars or bars are brought together on the days all of them have (the last
/// value of a day). A run without values leaves nothing in common.
RunComparison compare_runs(const QVector<ComparedRun>& runs, int baseline, double risk_free);

// ── What is worth saying ─────────────────────────────────────────────────────

struct RunFact {
    enum class Kind {
        // One run
        MadeUpPrices, ///< the run is on synthetic data
        TooShort,     ///< n returns
        ByLuck,   ///< a = how often luck alone gives this ratio, b = years of record, c = years until 5 % (NaN: never)
        NoReturn, ///< the ratio is not above zero; b = years
        LeadByLuck,    ///< the same against the benchmark: a, b, c
        NoLead,        ///< no better than the benchmark, within chance; a = how often bad luck gives this
        LagBeyondLuck, ///< worse than the benchmark by more than chance; a as above
        ManyTries,     ///< how often the best of 10 (a) and of 100 (b) worthless variants does as well by luck
        // Several runs
        FewDays,        ///< n common returns
        AsOne,          ///< runs n and m move together: a = correlation
        Pair,           ///< there are two runs and they differ: a = correlation
        HowMany,        ///< the m runs amount to a different ones
        BestVersusBase, ///< run n against the baseline: a = how often luck gives that lead, b = years
        NoneBeatsBase,  ///< no run has done better than the baseline
        MixHelps,       ///< the mix has a better ratio (a) than the best single run n (b); c = its volatility
        MixDoesNot,     ///< same fields
    };
    Kind kind = Kind::ByLuck;
    double weight = 0;
    double a = kNoEvidence;
    double b = kNoEvidence;
    double c = kNoEvidence;
    int n = 0;
    int m = 0;
    int tries = 1; ///< BestVersusBase: the runs the best one was picked from; a and c allow for them
};
/// Most important first.
QVector<RunFact> run_facts(const RunEvidence& e, bool synthetic);
QVector<RunFact> comparison_facts(const RunComparison& c, int baseline);

} // namespace fincept::services::backtest

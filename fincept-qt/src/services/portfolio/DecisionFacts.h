// src/services/portfolio/DecisionFacts.h
//
// What the DECISIONS view can say about a book, on top of PortfolioDecisions.h (the same money in
// the benchmark, closed sales, trimming): how far the result can be told from luck, how deep the
// book fell and how long it took to come back, and which of all this is worth a sentence.
//
// Pure (Qt Core only), unit-tested by tests/tst_decision_facts.cpp. Money is in the portfolio's base
// currency; returns, depths, weights, rates and volatilities are fractions; NaN = not known.
#pragma once

#include "services/analytics/SeriesStats.h"
#include "services/portfolio/PortfolioDecisions.h"

#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::portfolio {

// ── The benchmark ────────────────────────────────────────────────────────────

struct BenchmarkLeg {
    QString symbol{};
    double share = 1; ///< of the blend, fraction; the legs add up to 1
};
/// "SPY" or "SPY:60,AGG:40" taken apart; empty when the text is neither.
QVector<BenchmarkLeg> benchmark_legs(const QString& spec);
/// A part of it is an index without dividends, so a book that receives them looks better than it did.
bool is_price_index(const QString& spec);
/// The benchmark's return over each observation, from the last level at or before its two days (not
/// older than a week); NaN where there is none. `dates` ("yyyy-MM-dd") ascending.
QVector<double> benchmark_returns(const QVector<PerfObservation>& observations, const QStringList& dates,
                                  const QVector<double>& levels);

// ── Skill or luck ────────────────────────────────────────────────────────────

/// Returns before a record says anything about skill (three months of trading days).
inline constexpr int kEarlyRecord = 60;

/// How far the book's Sharpe ratio can be told from luck; `risk_free` per year. An observation over
/// several trading days (no value was stored in between) counts as that many days of drift and of
/// variance, as in PortfolioPerformance.h, and the record is as long as the time it covers.
services::analytics::SharpeEvidence evidence_over_cash(const QVector<PerfObservation>& observations, double risk_free,
                                                       double periods_per_year);
/// The same for the return above the benchmark's (from benchmark_returns()): whether the choices
/// added something, not whether the market went up. Measured on growth (log) returns, so that it
/// points the way the compounded results do: a better average day is worth nothing when larger
/// swings take it back.
services::analytics::SharpeEvidence evidence_over_benchmark(const QVector<PerfObservation>& observations,
                                                            const QVector<double>& benchmark, double periods_per_year);

// ── The falls ────────────────────────────────────────────────────────────────

/// From a high until the book is worth as much again; deposits and withdrawals do not count.
struct BookFall {
    QDate high{}; ///< last day at the high
    QDate low{};
    QDate back{};                 ///< invalid: not back yet
    double depth = 0;             ///< low / high − 1
    int days_down = 0;            ///< calendar days from the high to the low
    int days_total = 0;           ///< from the high until it was back, or until the last day of the record
    double benchmark = kNoAnswer; ///< what the benchmark did from the high to the low
    bool open() const { return !back.isValid(); }
};

struct FallRecord {
    QVector<BookFall> falls; ///< deepest first
    int observations = 0;    ///< 0 = too short a record
    double below_high = 0;   ///< today against the best day so far, <= 0
    QDate high_on{};
    QDate last{};
    bool valid() const { return observations > 0; }
    /// The gain that brings the book back to its high; NaN when next to nothing is left of it.
    double needed() const { return below_high > -0.999 ? 1 / (1 + below_high) - 1 : kNoAnswer; }
};
/// Falls of at least `min_depth` (positive), from the observations the drawdown of the PERF/RISK view is
/// measured on. Needs five of them.
FallRecord fall_record(const QVector<PerfObservation>& observations, const QStringList& dates,
                       const QVector<double>& levels, double min_depth = 0.01);

// ── What is worth saying ─────────────────────────────────────────────────────

struct DecisionInput {
    BenchmarkMirror mirror;
    QString benchmark{}; ///< as the portfolio's settings write it
    services::analytics::SharpeEvidence over_cash;
    services::analytics::SharpeEvidence over_benchmark;
    FallRecord falls;
    SaleRecord sales;
    QVector<TrimEffect> trims;
    double coverage = 1;  ///< share of the book the risk figures know
    int observations = 0; ///< returns in the record
    int suspect = 0;      ///< days whose move is too large to be a result (TwrPoint::suspect)
    QDate suspect_on{};   ///< the first of them
};

/// A fact about the book, ready to be put into words. `weight` orders them, highest first.
struct DecisionFact {
    enum class Kind {
        // Against the same money in the benchmark: a = book − benchmark, b = the book, c = the
        // benchmark side (money), n = days money moved, from .. to.
        Ahead,
        Behind,
        Level,          ///< less than 1 % apart
        ComparisonEnds, ///< n = BenchmarkMirror::Stop, from = the day
        PriceIndex,     ///< the benchmark leaves dividends out
        EarlyDays,      ///< n returns only
        Suspect,        ///< n days that look like money nobody recorded, from = the first

        // Skill or luck: a = how often luck alone gives a ratio this good (this bad for LagBeyondLuck) in
        // a record of b years, c = years at this ratio until that is 5 % (NaN: never), n = 1 against the
        // benchmark, 0 against cash.
        LeadBeyondLuck, ///< a <= 5 %
        LeadMaybeLuck,  ///< more often than that
        NoLead,         ///< no better than the benchmark, but within what chance explains
        LagBeyondLuck,  ///< a <= 5 %
        // Money and return disagree, which only deposits and withdrawals can bring about: the better
        // days came when more (less) money was in the book.
        AheadByTiming,  ///< ahead in money, behind in return
        BehindByTiming, ///< the other way round

        BelowHigh,   ///< a = distance (negative), b = gain needed, c = median days, n = earlier falls as deep, from
        AtHigh,      ///< within 1 %; from = the day of the high
        DeepestFall, ///< a = depth, b = the benchmark meanwhile, n = days until back (−1 = not yet), from .. to

        TrimFirst, ///< name; a = weight, b = share of the risk, c = change of the yearly volatility per 1 % moved
        EvenRisk,  ///< no holding carries much more risk than money; n = holdings
        Hedge,     ///< name lowers the risk of the book; a = weight, b = share of the risk (negative)

        WinnersSuffice,    ///< a = share of winners, b = share needed at this payoff, n winners of m
        WinnersFallShort,  ///< same
        AllWon,            ///< n
        AllLost,           ///< n
        LosersKeptLonger,  ///< median days: a = losers, b = winners; n losers, m winners
        WinnersKeptLonger, ///< same
        OneSale,           ///< without name's gain a the sum b would not be positive
        FewSales,          ///< n
        SalesLeftOut,      ///< n without an exchange rate or a cost
        RiskCoverage,      ///< a = share of the book with a risk figure
    };
    Kind kind = Kind::Level;
    double weight = 0;
    double a = kNoAnswer;
    double b = kNoAnswer;
    double c = kNoAnswer;
    int n = 0;
    int m = 0;
    QDate from{};
    QDate to{};
    QString name{};
};
/// Closed sales before a record of them says something about habits.
inline constexpr int kHabitSales = 10;
/// Most important first; one statement per figure, and none that contradicts another. Skill needs
/// kEarlyRecord returns, habits need kHabitSales.
QVector<DecisionFact> decision_facts(const DecisionInput& in);

} // namespace fincept::portfolio

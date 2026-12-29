// src/services/portfolio/PortfolioDecisions.h
//
// Three questions an investor asks about a book, answered from what the portfolio screen already
// holds (NAV history with its flows, benchmark levels, closed lots, ex-ante risk per holding):
//   * did picking and timing beat putting the same money into the benchmark on the same days?
//   * what does the record of closed positions look like?
//   * selling which holding would calm the book most?
//
// Pure (Qt Core only), unit-tested by tests/tst_portfolio_decisions.cpp. Money is in the
// portfolio's base currency; shares and volatilities are fractions unless a name says otherwise.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::portfolio {

inline constexpr double kNoAnswer = std::numeric_limits<double>::quiet_NaN();

// ── The same money in the benchmark ──────────────────────────────────────────

struct MirrorPoint {
    QDate date;
    double book = 0;   ///< what the book was worth
    double mirror = 0; ///< what the same deposits and withdrawals would be worth in the benchmark
};

/// A shadow book that starts with the book's first value in units of the benchmark, buys units
/// with every deposit and sells units for every withdrawal, at the close of the day the book
/// recorded them. Taxes and fees are in the book's side only: the benchmark is an index level.
struct BenchmarkMirror {
    /// Why the comparison ends before the book does.
    enum class Stop {
        None,
        NoBenchmark, ///< no benchmark level within a week of a date
        UnknownFlow, ///< money moved in a currency whose rate that day is not known
        Overdrawn,   ///< more was withdrawn than the benchmark would have held
    };
    QVector<MirrorPoint> points; ///< empty or one point = no comparison
    double started_with = 0;
    double added = 0;     ///< deposits after the start
    double withdrawn = 0; ///< positive
    int flows = 0;
    Stop stop = Stop::None;
    QDate stopped_on;

    bool valid() const { return points.size() >= 2; }
    /// Book minus benchmark at the end: what the decisions were worth, in money.
    double value_added() const { return valid() ? points.last().book - points.last().mirror : kNoAnswer; }
    /// The same per unit of money put in.
    double value_added_share() const {
        return valid() && started_with + added > 0 ? value_added() / (started_with + added) : kNoAnswer;
    }
};
/// `series`: ComputedMetrics::twr_series of one window. `bench_dates` ("yyyy-MM-dd") ascending with
/// `bench_levels` in the base currency.
BenchmarkMirror benchmark_mirror(const QVector<TwrPoint>& series, const QStringList& bench_dates,
                                 const QVector<double>& bench_levels);

// ── The record of closed positions ───────────────────────────────────────────

/// One sale: all the lots a SELL row consumed.
struct ClosedSale {
    QString sell_id;
    QString symbol;
    QDate closed;
    double cost = 0;
    double gain = 0;
    int held_days = 0; ///< average over the units sold
    double return_share() const { return cost > 0 ? gain / cost : kNoAnswer; }
};

struct SaleRecord {
    QVector<ClosedSale> sales; ///< in the order they were closed; only those whose gain is known
    int unknown = 0;           ///< sales left out: no exchange rate for a day, or no cost
    int wins = 0;
    int losses = 0;
    double won = 0;  ///< gains added up
    double lost = 0; ///< losses added up, positive
    double net = 0;
    double median_days_won = kNoAnswer;
    double median_days_lost = kNoAnswer;

    int count() const { return static_cast<int>(sales.size()); }
    double win_rate() const { return count() > 0 ? double(wins) / count() : kNoAnswer; }
    double average_win() const { return wins > 0 ? won / wins : kNoAnswer; }
    double average_loss() const { return losses > 0 ? lost / losses : kNoAnswer; } ///< positive
    /// Average win / average loss.
    double payoff() const { return wins > 0 && losses > 0 ? average_win() / average_loss() : kNoAnswer; }
    double profit_factor() const { return lost > 0 ? won / lost : kNoAnswer; }
    /// The share of winners that breaks even at this payoff.
    double break_even_rate() const { return wins > 0 && losses > 0 ? 1 / (1 + payoff()) : kNoAnswer; }
    /// Losers were kept at least half as long again as winners, with five of each: gains are cut
    /// short and losses left to run.
    bool holds_losers_longer() const {
        return wins >= 5 && losses >= 5 && median_days_lost > 1.5 * median_days_won && median_days_lost > 5;
    }
};
SaleRecord sale_record(const QVector<RealizedLot>& realized);

// ── What to trim ─────────────────────────────────────────────────────────────

struct TrimEffect {
    QString symbol;
    double weight = 0;     ///< of the holdings with a risk figure, fraction
    double risk_share = 0; ///< of the book's variance, fraction
    /// Change of the book's annual volatility (fraction, negative = calmer) when `slice` of the book
    /// moves out of this holding: into the others in proportion, or into cash. First-order: right for
    /// a small slice, not for selling out.
    double into_others = 0;
    double into_cash = 0;
    /// Risk share / weight: 2 = each unit of money here carries twice the book's average risk.
    double intensity() const { return weight > 0 ? risk_share / weight : kNoAnswer; }
};
/// Holdings with a weight and a risk contribution, the one whose trimming calms the book most first.
/// Weights are scaled to the covered holdings. `slice` is a fraction of the book.
QVector<TrimEffect> trim_effects(const QVector<HoldingWithQuote>& holdings, const MarketAnalytics& risk,
                                 double slice = 0.01);

} // namespace fincept::portfolio

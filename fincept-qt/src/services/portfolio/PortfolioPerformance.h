// src/services/portfolio/PortfolioPerformance.h
//
// Realised performance of a book from its NAV history and its external flows:
// time-weighted return (TWR), money-weighted return (XIRR), period windows and
// the risk/return statistics every portfolio view shows. Pure (Qt Core only), so
// it is unit-testable and runs on a worker thread.
//
// TWR — one rule for every period between two stored NAVs, V0 (d0) and V1 (d1):
//
//   r = (V1 − V0 − ΣF) / C        F = external flow, + = money into the book
//
//   C, the capital at work, is the average over the DAYS of the period of
//   (book value at the open + money that came in that day).
//   * Days are the calendar's trading days, any other day the book traded on, and d1.
//     A weekend or holiday in between is not a day: Friday → Monday is one day, and money
//     that arrives on a Saturday works from Monday.
//   * Money enters at the START of its day and leaves at its END: a first BUY of q at p
//     closing at c returns c/p − 1, and what is sold counts until the close.
//   * What is sold pays for what is bought the same day (up to what the book was worth), so
//     switching holdings does not count the same money twice.
//   * Days holding under a tenth of the period's largest capital are left out of the average:
//     a book that was empty (or down to a remainder) for weeks and is then funded again is
//     measured on the money it works with, from the close before that money went in.
//   * Dividends, interest, stand-alone fees and taxes are return, not capital. On a day with
//     nothing invested they belong to no capital and stay out of the TWR (`unattributed`);
//     the money-weighted return has them.
//   For consecutive trading days this is exact. A period of several days in which money
//   moved is a Modified Dietz `estimate`: no value is stored at the time of the flow.
//   No capital at work, or a flow without an FX rate: the return is undefined (invalid).
//   A book that lost everything returns −100 %. An implausibly large return is KEPT and
//   flagged `suspect` (likely an unrecorded deposit / withdrawal or a bad price).
//
// MWR — the internal rate of return of the same flows on their calendar dates, with V0 paid
// in at the start and V1 received at the end; it runs from the first money in the window.
//
// Statistics (see ComputedMetrics in PortfolioTypes.h for the definitions): the
// TWR periods are compounded onto the trading days of one calendar venue (the
// benchmark's), annualised with that venue's trading days per year. An observation that
// spans k trading days (no NAV stored in between) counts as k days of drift and k days of
// variance, so a gap neither inflates nor deflates volatility, Sharpe or beta.
#pragma once

#include "screens/portfolio/PortfolioTypes.h"
#include "services/portfolio/PortfolioLots.h"

#include <QDate>
#include <QPair>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

namespace fincept::portfolio {

/// "MTD", "QTD", "YTD", "1Y", "3Y", "5Y", "ALL".
QString perf_window_key(PerfWindow w);
/// Inverse of perf_window_key (case-insensitive; also "1M"→MTD is NOT accepted). Unknown -> All.
PerfWindow perf_window_from_key(const QString& key);
/// Date whose close is the window's base point (MTD: last day of the previous month,
/// QTD: of the previous quarter, YTD: Dec 31, nY: same date n years back). Invalid for All.
QDate perf_window_base_date(PerfWindow w, const QDate& as_of);

/// Trading days of a calendar. An empty function means Monday to Friday.
using TradingDayFn = std::function<bool(const QDate&)>;

/// Flow-adjusted return series (rules above). Snapshots in any order; one per date
/// (the last for a date wins). Flows outside (first, last] snapshot are ignored.
QVector<TwrPoint> build_twr(const QVector<PortfolioSnapshot>& snapshots, const QVector<ExternalFlow>& flows,
                            const TradingDayFn& is_trading_day = {});

/// The history from its true beginning: a NAV of 0 at the close before the first money went
/// in, and no row from before that. Without it the first day (purchase price → close, and
/// the purchase fees) is missing from the return. Only right for a book the ledger accounts
/// for completely (ledger_gaps() is empty).
QVector<PortfolioSnapshot> nav_from_inception(const QVector<PortfolioSnapshot>& snapshots,
                                              const QVector<ExternalFlow>& flows,
                                              const TradingDayFn& is_trading_day = {});

/// Per-trading-day statistics of observations that may span several days each.
struct PerfMoments {
    double mean = 0;     ///< Σr / Σk
    double sd = 0;       ///< √( Σ (r − k·mean)² / k / (n − 1) )
    double downside = 0; ///< √( Σ min(r − k·floor, 0)² / k / n )
};
PerfMoments perf_moments(const PerfObservation* obs, int n, double floor_per_day = 0.0);
/// Slope of the observations on the benchmark's returns over the same spans (weighted by
/// 1/k); pairs with a non-finite benchmark return are skipped. nullopt when fewer than
/// `min_pairs` remain or the benchmark did not move.
std::optional<double> perf_beta(const PerfObservation* obs, const double* benchmark, int n, int min_pairs = 2);

/// Internal rate of return of dated cash flows (investor's view: contributions
/// negative, receipts positive), annual, compounding on 365.25-day years.
/// nullopt when there is no sign change or no root in (-99.99 %, 1e6 %).
std::optional<double> xirr(const QVector<QPair<QDate, double>>& flows);

/// What a daily level (an index, a price) did from its first to its last day, by the definitions of
/// level_stats() in scripts/ffn_analysis.py: its figures can stand next to that script's.
struct LevelStats {
    double total_return = 0;      ///< fraction
    std::optional<double> cagr;   ///< over 365.25-day years; absent for a span under kLevelMinCagrDays
    double volatility = 0;        ///< standard deviation of the daily returns × √(trading days a year)
    std::optional<double> sharpe; ///< (mean daily return − risk-free per day) / its deviation × √(days a year)
    double max_drawdown = 0;      ///< deepest fall from a peak, the first level included; <= 0
    QDate start;
    QDate end;
};
/// From the first level dated `from` or later (invalid = the first of all). `dates` ascending;
/// levels that are not positive numbers are skipped. nullopt with fewer than three levels.
std::optional<LevelStats> level_stats(const QStringList& dates, const QVector<double>& levels, const QDate& from,
                                      double risk_free, double periods_per_year);

struct PerfInputs {
    QVector<PortfolioSnapshot> snapshots; ///< whole stored history
    QVector<ExternalFlow> flows;          ///< from replay_ledger()
    /// The ledger accounts for the whole book: measure from the first money in it
    /// (nav_from_inception) instead of from the first stored close.
    bool from_inception = false;
    PerfWindow window = PerfWindow::All;
    QDate as_of; ///< invalid = last snapshot date

    /// Benchmark level in the base currency, ascending dates (may be empty).
    QStringList benchmark_dates;
    QVector<double> benchmark_levels;

    double risk_free = 0;        ///< annual fraction
    double periods_per_year = 252;
    QString calendar_id;         ///< e.g. "NYSE" — reported only
    TradingDayFn is_trading_day; ///< observation days
};

/// Fills the realised (TWR / MWR / benchmark-relative) fields of ComputedMetrics:
/// sharpe, sortino, realised_volatility, max_drawdown, total_return,
/// annualized_return, calmar, current_drawdown, win_rate, best/worst_period,
/// benchmark_return, excess_return, tracking_error, information_ratio, treynor,
/// r_squared, realised_beta, alpha, up/down_capture, mwr, mwr_period, window,
/// periods_per_year, calendar, perf_* counts and dates, notes, twr_series and observations
/// (of the window). Leaves every ex-ante / holdings-based field untouched.
void compute_realised_metrics(const PerfInputs& in, ComputedMetrics& m);

/// Minimum observations before vol / Sharpe / Sortino / beta are shown.
inline constexpr int kPerfMinObservations = 20;
/// Minimum observations before max drawdown / win rate are shown.
inline constexpr int kPerfMinDrawdownObservations = 5;
/// Annualised figures only for windows of at least this many calendar days (GIPS).
inline constexpr int kPerfMinAnnualiseDays = 365;
/// The same for a downloaded year of prices, which runs 360 to 364 days from its first to its last trading
/// day (CAGR_MIN_SPAN_DAYS in scripts/ffn_analysis.py).
inline constexpr int kLevelMinCagrDays = 350;
/// |return| above this times √(trading days) is flagged suspect (kept).
inline constexpr double kPerfSuspectReturn = 0.25;
/// Days with less than this share of a period's largest capital are left out of its average.
inline constexpr double kPerfThinShare = 0.10;
/// Days with less than this share count as "nothing invested".
inline constexpr double kPerfEmptyShare = 0.001;
/// A window's base point may lie this many trading days before the window's start.
inline constexpr int kPerfMaxBaseDrift = 3;

} // namespace fincept::portfolio

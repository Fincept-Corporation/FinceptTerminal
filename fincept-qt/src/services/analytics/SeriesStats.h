#pragma once
// SeriesStats — the sample statistics the insight panels share: order statistics, tail risk,
// drawdown episodes, rolling windows, correlation structure, volatility cones, recurring patterns
// and lead / lag.
//
// Pure (Qt Core only: no clock, no I/O), unit-tested by tests/tst_series_stats.cpp. Conventions:
//   * returns are FRACTIONS (0.01 = 1 %), losses negative; drawdown depths are <= 0;
//   * NaN means "no value". It is skipped where a sample is summarised, passed on where a series
//     is transformed, and is the answer where a sample is too small (each function says from when);
//   * standard deviations divide by n - 1; quantiles interpolate between order statistics;
//   * a transformed series has the length of its input, so index i stays the same day.
//
// Indicators on price bars (moving averages, RSI, ATR, relative strength, monthly seasonality)
// are in services/equity/EquityTechnicalMath.h; a portfolio's own return and risk figures in
// services/portfolio/PortfolioPerformance.h.

#include <QVector>

#include <limits>

namespace fincept::services::analytics {

inline constexpr double kNoStat = std::numeric_limits<double>::quiet_NaN();

// ── One sample ───────────────────────────────────────────────────────────────

/// The finite values of `v`, in their order.
QVector<double> finite_only(const QVector<double>& v);
double mean(const QVector<double>& v);
/// NaN with fewer than two values.
double stdev(const QVector<double>& v);
/// q in 0..1; NaN for an empty sample.
double quantile(const QVector<double>& v, double q);
double quantile_sorted(const QVector<double>& sorted, double q);
double median(const QVector<double>& v);
/// Where `value` stands in `sample`, 0..100: the share below it plus half the share equal to it.
double percentile_rank(const QVector<double>& sample, double value);
/// (value − mean) / standard deviation; NaN when the sample does not move.
double zscore(const QVector<double>& sample, double value);

struct Moments {
    int n = 0;
    double mean = kNoStat;
    double sd = kNoStat;
    double skew = kNoStat;        ///< bias-corrected (as Excel's SKEW); from 3 values on
    double excess_kurt = kNoStat; ///< bias-corrected (as Excel's KURT); normal = 0; from 4 values on
};
Moments moments(const QVector<double>& v);

// ── Returns ──────────────────────────────────────────────────────────────────

/// level[i] / level[i−1] − 1; NaN at 0 and wherever one of the two is missing or not positive.
QVector<double> simple_returns(const QVector<double>& level);
QVector<double> log_returns(const QVector<double>& level);

/// The two ends of a sample of returns, read off the sample itself (no distribution assumed).
struct TailRisk {
    int n = 0;
    double q05 = kNoStat;  ///< one day in 20 is this bad or worse
    double q01 = kNoStat;  ///< one in 100; needs 100 returns
    double es05 = kNoStat; ///< average of the returns at or below q05
    double es01 = kNoStat;
    double q95 = kNoStat;  ///< the good end
    double es95 = kNoStat; ///< average of the returns at or above q95
    double worst = kNoStat;
    double best = kNoStat;
    double normal_q05 = kNoStat; ///< what a normal distribution with this mean and sd would give
    double normal_q01 = kNoStat;
    /// Returns beyond three standard deviations, and how many a normal distribution would have.
    int beyond_3sd = 0;
    double expected_beyond_3sd = 0;
    /// Average gain in the good tail / average loss in the bad one; above 1 the surprises are pleasant.
    double tail_ratio = kNoStat;
};
/// Needs at least 20 returns; n = 0 otherwise.
TailRisk tail_risk(const QVector<double>& returns);

// ── Drawdowns ────────────────────────────────────────────────────────────────

/// One fall from a high until that high is regained. Indexes into the input series.
struct DrawdownEpisode {
    int peak = 0;
    int trough = 0;
    int recovery = -1; ///< first value at or above the peak again; −1 = still below it
    double depth = 0;  ///< trough / peak − 1
    bool open() const { return recovery < 0; }
};
/// Every episode at least `min_depth` deep (a positive fraction: 0.05 = 5 %), in time order.
/// Missing and non-positive levels are skipped.
QVector<DrawdownEpisode> drawdown_episodes(const QVector<double>& level, double min_depth = 0.0);
/// Fall from the running high at every index (<= 0); NaN where the level is missing.
QVector<double> underwater(const QVector<double>& level);

// ── Rolling windows ──────────────────────────────────────────────────────────
// The value at i covers the last `window` entries up to i; NaN until a window is full and while
// fewer than 80 % of its entries are there.

QVector<double> rolling_mean(const QVector<double>& v, int window);
QVector<double> rolling_stdev(const QVector<double>& v, int window);
/// Pairs with one side missing are left out of both.
QVector<double> rolling_correlation(const QVector<double>& a, const QVector<double>& b, int window);
/// Slope of a on b.
QVector<double> rolling_beta(const QVector<double>& a, const QVector<double>& b, int window);
/// The percentile rank of each value among the `window` values that end with it.
QVector<double> rolling_rank(const QVector<double>& v, int window);

// ── Dependence ───────────────────────────────────────────────────────────────

/// Pearson correlation of the pairs both series have; NaN with fewer than `min_pairs` of them.
double correlation(const QVector<double>& a, const QVector<double>& b, int min_pairs = 20);
/// All pairs; the diagonal is 1 for a series that moves at all.
QVector<QVector<double>> correlation_matrix(const QVector<QVector<double>>& series, int min_pairs = 20);
/// Mean of the entries off the diagonal that exist.
double average_correlation(const QVector<QVector<double>>& matrix);
/// How many independent things N correlated ones amount to: 1 when all move as one, N when none
/// are related (exponential of the entropy of the matrix' eigenvalues). NaN when an entry is missing.
/// `observations`: how many values stand behind each correlation. Over a short history unrelated series
/// look related by chance and the count comes out far too low (200 names over 62 days: 52); the part of
/// the eigenvalues that chance alone explains (Marchenko-Pastur) then counts as unrelated. 0 = as it is.
double effective_count(const QVector<QVector<double>>& matrix, int observations = 0);
/// Share of all movement one common factor explains (largest eigenvalue / N), 0..1.
double first_factor_share(const QVector<QVector<double>>& matrix);

struct LineFit {
    int n = 0;
    double slope = kNoStat;
    double intercept = kNoStat;
    double r2 = kNoStat;
    double t = kNoStat; ///< slope / its standard error
};
/// Least squares of y on x over the pairs both have; needs 3 and some spread in x.
LineFit line_fit(const QVector<double>& x, const QVector<double>& y);

/// Correlation of `a` with `b` shifted by every lag in −max_lag..max_lag. At lag k > 0, a[i] is
/// paired with b[i − k]: a high value there means b moved k steps BEFORE a.
struct LeadLag {
    QVector<int> lag;
    QVector<double> corr; ///< NaN where fewer than `min_pairs` pairs remain
    int best_lag = 0;     ///< largest |correlation|
    double best = kNoStat;
    double at_zero = kNoStat;
    int pairs = 0; ///< at lag 0
    /// |correlation| that chance alone exceeds one time in 20 (2 / √pairs): below it is noise.
    double noise = kNoStat;
};
LeadLag lead_lag(const QVector<double>& a, const QVector<double>& b, int max_lag, int min_pairs = 12);

// ── Volatility ───────────────────────────────────────────────────────────────

/// Realised volatility over one horizon against every earlier window of the same length.
struct ConePoint {
    int horizon = 0; ///< returns per window
    int windows = 0; ///< overlapping windows measured
    double p05 = kNoStat;
    double p25 = kNoStat;
    double p50 = kNoStat;
    double p75 = kNoStat;
    double p95 = kNoStat;
    double current = kNoStat; ///< the latest window
    double rank = kNoStat;    ///< its percentile rank, 0..100
};
/// Annualised (× √periods_per_year) fractions. A horizon with fewer than 30 windows is left out.
QVector<ConePoint> volatility_cone(const QVector<double>& returns, const QVector<int>& horizons,
                                   double periods_per_year);

/// Volatility that weighs recent returns more (weight of a return halves every `half_life`
/// returns), annualised; NaN with fewer than 10 returns.
double weighted_volatility(const QVector<double>& returns, double half_life, double periods_per_year);

// ── Skill or luck ────────────────────────────────────────────────────────────

/// How far a Sharpe ratio measured on this many returns can be trusted. The ratio's sampling error
/// allows for fat tails and skew (Mertens 2002; Bailey and Lopez de Prado 2012) but not for returns
/// that depend on the ones before, nor for having picked the best of several strategies: both make
/// the evidence weaker than it looks here.
struct SharpeEvidence {
    int n = 0;
    double years = kNoStat;
    double sharpe = kNoStat; ///< annualised
    double error = kNoStat;  ///< its standard error, annualised: the true ratio is within ±2 of these
    /// 1 less how often luck alone (a true ratio of zero) gives a ratio at least this good, 0..1. It is NOT
    /// the chance that the true ratio is positive: that also depends on what was likely beforehand.
    double above_zero = kNoStat;
    double by_luck() const { return 1 - above_zero; }
    /// Years at this ratio until luck alone does as well in 5 % of cases; NaN when it is not positive.
    double years_needed = kNoStat;
};
/// `excess`: returns per period over the risk-free rate, as fractions. Needs 20 that vary.
SharpeEvidence sharpe_evidence(const QVector<double>& excess, double periods_per_year);

/// Standard normal distribution function.
double normal_cdf(double z);
/// ln Γ(x) for x > 0; ln n! is log_gamma(n + 1). std::lgamma writes a global: not safe from two threads.
double log_gamma(double x);

// ── Recurring patterns ───────────────────────────────────────────────────────

/// A group of returns (one weekday, one hour, one calendar month) and whether it differs from zero
/// by more than chance.
struct Effect {
    int n = 0;
    int up = 0; ///< returns above zero
    double mean = kNoStat;
    double median = kNoStat;
    double sd = kNoStat;
    double t = kNoStat; ///< mean / (sd / √n); from 5 returns on
    double hit() const { return n > 0 ? double(up) / n : kNoStat; }
    /// |t| >= 2 on at least 20 returns. With several groups looked at, one in 20 passes by luck.
    bool stands_out() const { return n >= 20 && t == t && (t >= 2.0 || t <= -2.0); }
};
Effect effect_of(const QVector<double>& sample);

} // namespace fincept::services::analytics

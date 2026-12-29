#include "services/analytics/SeriesStats.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>

namespace fincept::services::analytics {

namespace {

bool serst_ok(double v) {
    return std::isfinite(v);
}

/// Whether a spread is more than the rounding error of values around `level`: the standard deviation of
/// a hundred equal returns comes out as 1e-18, not 0, and dividing by it gives absurd ratios.
bool serst_moves(double sd, double level) {
    return sd > 0 && sd > 1e-12 * std::abs(level);
}

QVector<double> serst_sorted(const QVector<double>& v) {
    QVector<double> s = finite_only(v);
    std::sort(s.begin(), s.end());
    return s;
}

/// Sums over the pairs of a window; everything second-order is about the pairs' own means.
struct SerstPairs {
    int n = 0;
    double ma = 0;
    double mb = 0;
    double saa = 0;
    double sbb = 0;
    double sab = 0;
    bool a_moves() const { return n > 0 && serst_moves(std::sqrt(saa / n), ma); }
    bool b_moves() const { return n > 0 && serst_moves(std::sqrt(sbb / n), mb); }
};

SerstPairs serst_pairs(const QVector<double>& a, const QVector<double>& b, qsizetype from, qsizetype to) {
    SerstPairs s;
    for (qsizetype i = from; i < to; ++i) {
        if (!serst_ok(a.at(i)) || !serst_ok(b.at(i)))
            continue;
        ++s.n;
        s.ma += a.at(i);
        s.mb += b.at(i);
    }
    if (s.n == 0)
        return s;
    s.ma /= s.n;
    s.mb /= s.n;
    for (qsizetype i = from; i < to; ++i) {
        if (!serst_ok(a.at(i)) || !serst_ok(b.at(i)))
            continue;
        const double da = a.at(i) - s.ma;
        const double db = b.at(i) - s.mb;
        s.saa += da * da;
        s.sbb += db * db;
        s.sab += da * db;
    }
    return s;
}

double serst_corr(const SerstPairs& s) {
    if (!s.a_moves() || !s.b_moves())
        return kNoStat;
    return std::clamp(s.sab / std::sqrt(s.saa * s.sbb), -1.0, 1.0);
}

int serst_need(int window) {
    return std::max(2, static_cast<int>(std::ceil(0.8 * window)));
}

template <class Fn>
QVector<double> serst_rolling2(const QVector<double>& a, const QVector<double>& b, int window, Fn value) {
    const qsizetype n = std::min(a.size(), b.size());
    QVector<double> out(a.size(), kNoStat);
    if (window < 2)
        return out;
    const int need = serst_need(window);
    for (qsizetype i = window - 1; i < n; ++i) {
        const SerstPairs s = serst_pairs(a, b, i - window + 1, i + 1);
        if (s.n >= need)
            out[i] = value(s);
    }
    return out;
}

/// Eigenvalues of a symmetric matrix by Jacobi rotations (N up to a few dozen).
QVector<double> serst_eigenvalues(QVector<QVector<double>> m) {
    const int n = static_cast<int>(m.size());
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                off += m[i][j] * m[i][j];
        if (off < 1e-18)
            break;
        for (int p = 0; p < n - 1; ++p) {
            for (int q = p + 1; q < n; ++q) {
                if (std::abs(m[p][q]) < 1e-15)
                    continue;
                const double theta = (m[q][q] - m[p][p]) / (2 * m[p][q]);
                const double t = (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1));
                const double c = 1 / std::sqrt(t * t + 1);
                const double s = t * c;
                for (int k = 0; k < n; ++k) {
                    const double kp = m[k][p];
                    const double kq = m[k][q];
                    m[k][p] = c * kp - s * kq;
                    m[k][q] = s * kp + c * kq;
                }
                for (int k = 0; k < n; ++k) {
                    const double pk = m[p][k];
                    const double qk = m[q][k];
                    m[p][k] = c * pk - s * qk;
                    m[q][k] = s * pk + c * qk;
                }
            }
        }
    }
    QVector<double> out;
    out.reserve(m.size());
    for (int i = 0; i < n; ++i)
        out.append(m[i][i]);
    return out;
}

/// Eigenvalues as shares of their sum; empty when the matrix is not square or has a gap.
QVector<double> serst_factor_shares(const QVector<QVector<double>>& matrix) {
    const qsizetype n = matrix.size();
    if (n == 0)
        return {};
    for (const auto& row : matrix) {
        if (row.size() != n || !std::all_of(row.cbegin(), row.cend(), serst_ok))
            return {};
    }
    QVector<double> values = serst_eigenvalues(matrix);
    double total = 0;
    for (double& v : values) {
        v = std::max(0.0, v); // rounding, or a matrix built from pairs of different lengths
        total += v;
    }
    if (!(total > 0))
        return {};
    for (double& v : values)
        v /= total;
    return values;
}

/// Evens out the shares that correlations of `observations` values show without any relation: those
/// inside the band of Marchenko and Pastur. A share above it is a common factor; one below it says that
/// two series are nearly the same, so both stay as they are.
void serst_spread_noise(QVector<double>* shares, int observations) {
    std::sort(shares->begin(), shares->end(), std::greater<>());
    const qsizetype n = shares->size();
    double rest = std::accumulate(shares->cbegin(), shares->cend(), 0.0);
    qsizetype first = 0; // the first share that chance explains
    double mean = 0;
    double width = 0;
    for (; first < n; ++first) {
        const double left = static_cast<double>(n - first);
        mean = rest / left;
        width = std::sqrt(left / observations);
        if (shares->at(first) <= mean * (1 + width) * (1 + width))
            break;
        rest -= shares->at(first);
    }
    // With more series than observations some shares are zero for lack of values, not for likeness.
    const double low = width < 1 ? mean * (1 - width) * (1 - width) : -1;
    qsizetype end = n;
    while (end > first && shares->at(end - 1) < low)
        rest -= shares->at(--end);
    for (qsizetype i = first; i < end; ++i)
        (*shares)[i] = rest / static_cast<double>(end - first);
}

} // namespace

// ── One sample ───────────────────────────────────────────────────────────────

QVector<double> finite_only(const QVector<double>& v) {
    QVector<double> out;
    out.reserve(v.size());
    for (double x : v) {
        if (serst_ok(x))
            out.append(x);
    }
    return out;
}

double mean(const QVector<double>& v) {
    double sum = 0;
    int n = 0;
    for (double x : v) {
        if (serst_ok(x)) {
            sum += x;
            ++n;
        }
    }
    return n > 0 ? sum / n : kNoStat;
}

double stdev(const QVector<double>& v) {
    const double m = mean(v);
    double ss = 0;
    int n = 0;
    for (double x : v) {
        if (serst_ok(x)) {
            ss += (x - m) * (x - m);
            ++n;
        }
    }
    return n >= 2 ? std::sqrt(ss / (n - 1)) : kNoStat;
}

double quantile_sorted(const QVector<double>& sorted, double q) {
    if (sorted.isEmpty())
        return kNoStat;
    const double pos = std::clamp(q, 0.0, 1.0) * double(sorted.size() - 1);
    const auto lo = static_cast<qsizetype>(std::floor(pos));
    const auto hi = static_cast<qsizetype>(std::ceil(pos));
    return sorted.at(lo) + (sorted.at(hi) - sorted.at(lo)) * (pos - double(lo));
}

double quantile(const QVector<double>& v, double q) {
    return quantile_sorted(serst_sorted(v), q);
}

double median(const QVector<double>& v) {
    return quantile(v, 0.5);
}

double percentile_rank(const QVector<double>& sample, double value) {
    if (!serst_ok(value))
        return kNoStat;
    int n = 0;
    int below = 0;
    int equal = 0;
    for (double x : sample) {
        if (!serst_ok(x))
            continue;
        ++n;
        if (x < value)
            ++below;
        else if (x == value)
            ++equal;
    }
    return n > 0 ? 100.0 * (below + 0.5 * equal) / n : kNoStat;
}

double zscore(const QVector<double>& sample, double value) {
    const double sd = stdev(sample);
    const double m = mean(sample);
    return serst_ok(value) && serst_moves(sd, m) ? (value - m) / sd : kNoStat;
}

Moments moments(const QVector<double>& v) {
    Moments m;
    const QVector<double> x = finite_only(v);
    m.n = static_cast<int>(x.size());
    if (m.n == 0)
        return m;
    m.mean = mean(x);
    m.sd = stdev(x);
    if (m.n < 3 || !serst_moves(m.sd, m.mean))
        return m;
    double s3 = 0;
    double s4 = 0;
    for (double value : x) {
        const double z = (value - m.mean) / m.sd;
        s3 += z * z * z;
        s4 += z * z * z * z;
    }
    const double n = m.n;
    m.skew = n / ((n - 1) * (n - 2)) * s3;
    if (m.n >= 4)
        m.excess_kurt = n * (n + 1) / ((n - 1) * (n - 2) * (n - 3)) * s4 - 3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3));
    return m;
}

// ── Returns ──────────────────────────────────────────────────────────────────

QVector<double> simple_returns(const QVector<double>& level) {
    QVector<double> out(level.size(), kNoStat);
    for (qsizetype i = 1; i < level.size(); ++i) {
        const double a = level.at(i - 1);
        const double b = level.at(i);
        if (serst_ok(a) && serst_ok(b) && a > 0 && b > 0)
            out[i] = b / a - 1;
    }
    return out;
}

QVector<double> log_returns(const QVector<double>& level) {
    QVector<double> out = simple_returns(level);
    for (double& r : out)
        r = std::log1p(r); // NaN stays NaN
    return out;
}

TailRisk tail_risk(const QVector<double>& returns) {
    TailRisk t;
    const QVector<double> s = serst_sorted(returns);
    const int n = static_cast<int>(s.size());
    if (n < 20)
        return t;
    t.n = n;
    t.worst = s.first();
    t.best = s.last();
    const auto tail_mean = [&s](double limit, bool lower) {
        double sum = 0;
        int k = 0;
        for (double v : s) {
            if (lower ? v <= limit : v >= limit) {
                sum += v;
                ++k;
            }
        }
        return k > 0 ? sum / k : kNoStat;
    };
    t.q05 = quantile_sorted(s, 0.05);
    t.es05 = tail_mean(t.q05, true);
    t.q95 = quantile_sorted(s, 0.95);
    t.es95 = tail_mean(t.q95, false);
    if (n >= 100) {
        t.q01 = quantile_sorted(s, 0.01);
        t.es01 = tail_mean(t.q01, true);
    }
    const double m = mean(s);
    const double sd = stdev(s);
    if (serst_moves(sd, m)) {
        t.normal_q05 = m - 1.6448536269514722 * sd;
        t.normal_q01 = m - 2.3263478740408408 * sd;
        t.beyond_3sd = static_cast<int>(
            std::count_if(s.cbegin(), s.cend(), [m, sd](double v) { return std::abs(v - m) > 3 * sd; }));
        t.expected_beyond_3sd = 0.0026997960632601866 * n;
    }
    if (t.es05 < 0 && t.es95 > 0)
        t.tail_ratio = t.es95 / -t.es05;
    return t;
}

// ── Drawdowns ────────────────────────────────────────────────────────────────

QVector<double> underwater(const QVector<double>& level) {
    QVector<double> out(level.size(), kNoStat);
    double high = 0;
    for (qsizetype i = 0; i < level.size(); ++i) {
        const double v = level.at(i);
        if (!serst_ok(v) || v <= 0)
            continue;
        high = std::max(high, v);
        out[i] = v / high - 1;
    }
    return out;
}

QVector<DrawdownEpisode> drawdown_episodes(const QVector<double>& level, double min_depth) {
    QVector<DrawdownEpisode> out;
    DrawdownEpisode now;
    double high = 0;
    double low = 0;
    bool falling = false;
    const auto close = [&](int recovery) {
        now.recovery = recovery;
        if (now.depth <= -std::max(0.0, min_depth))
            out.append(now);
        falling = false;
    };
    for (qsizetype i = 0; i < level.size(); ++i) {
        const double v = level.at(i);
        if (!serst_ok(v) || v <= 0)
            continue;
        const int at = static_cast<int>(i);
        if (v >= high) {
            if (falling)
                close(at);
            high = v;
            now = DrawdownEpisode();
            now.peak = now.trough = at; // the last day at the high is where the fall starts
            continue;
        }
        if (!falling || v < low) {
            low = v;
            now.trough = at;
            now.depth = v / high - 1;
        }
        falling = true;
    }
    if (falling)
        close(-1);
    return out;
}

// ── Rolling windows ──────────────────────────────────────────────────────────

QVector<double> rolling_mean(const QVector<double>& v, int window) {
    QVector<double> out(v.size(), kNoStat);
    if (window < 1)
        return out;
    const int need = window == 1 ? 1 : serst_need(window);
    for (qsizetype i = window - 1; i < v.size(); ++i) {
        const QVector<double> w = finite_only(v.mid(i - window + 1, window));
        if (w.size() >= need)
            out[i] = mean(w);
    }
    return out;
}

QVector<double> rolling_stdev(const QVector<double>& v, int window) {
    QVector<double> out(v.size(), kNoStat);
    if (window < 2)
        return out;
    const int need = serst_need(window);
    for (qsizetype i = window - 1; i < v.size(); ++i) {
        const QVector<double> w = finite_only(v.mid(i - window + 1, window));
        if (w.size() >= need)
            out[i] = stdev(w);
    }
    return out;
}

QVector<double> rolling_correlation(const QVector<double>& a, const QVector<double>& b, int window) {
    return serst_rolling2(a, b, window, serst_corr);
}

QVector<double> rolling_beta(const QVector<double>& a, const QVector<double>& b, int window) {
    return serst_rolling2(a, b, window, [](const SerstPairs& s) { return s.b_moves() ? s.sab / s.sbb : kNoStat; });
}

QVector<double> rolling_rank(const QVector<double>& v, int window) {
    QVector<double> out(v.size(), kNoStat);
    if (window < 2)
        return out;
    const int need = serst_need(window);
    for (qsizetype i = window - 1; i < v.size(); ++i) {
        if (!serst_ok(v.at(i)))
            continue;
        const QVector<double> w = finite_only(v.mid(i - window + 1, window));
        if (w.size() >= need)
            out[i] = percentile_rank(w, v.at(i));
    }
    return out;
}

// ── Dependence ───────────────────────────────────────────────────────────────

double correlation(const QVector<double>& a, const QVector<double>& b, int min_pairs) {
    const SerstPairs s = serst_pairs(a, b, 0, std::min(a.size(), b.size()));
    return s.n >= std::max(2, min_pairs) ? serst_corr(s) : kNoStat;
}

QVector<QVector<double>> correlation_matrix(const QVector<QVector<double>>& series, int min_pairs) {
    const qsizetype n = series.size();
    QVector<QVector<double>> m(n, QVector<double>(n, kNoStat));
    for (qsizetype i = 0; i < n; ++i) {
        if (serst_moves(stdev(series.at(i)), mean(series.at(i))))
            m[i][i] = 1;
        for (qsizetype j = i + 1; j < n; ++j)
            m[i][j] = m[j][i] = correlation(series.at(i), series.at(j), min_pairs);
    }
    return m;
}

double average_correlation(const QVector<QVector<double>>& matrix) {
    double sum = 0;
    int k = 0;
    for (qsizetype i = 0; i < matrix.size(); ++i) {
        for (qsizetype j = i + 1; j < matrix.at(i).size(); ++j) {
            if (serst_ok(matrix.at(i).at(j))) {
                sum += matrix.at(i).at(j);
                ++k;
            }
        }
    }
    return k > 0 ? sum / k : kNoStat;
}

double effective_count(const QVector<QVector<double>>& matrix, int observations) {
    QVector<double> shares = serst_factor_shares(matrix);
    if (shares.isEmpty())
        return kNoStat;
    if (observations > 1)
        serst_spread_noise(&shares, observations);
    double entropy = 0;
    for (double p : shares) {
        if (p > 1e-15)
            entropy -= p * std::log(p);
    }
    return std::exp(entropy);
}

double first_factor_share(const QVector<QVector<double>>& matrix) {
    const QVector<double> shares = serst_factor_shares(matrix);
    return shares.isEmpty() ? kNoStat : *std::max_element(shares.cbegin(), shares.cend());
}

LineFit line_fit(const QVector<double>& x, const QVector<double>& y) {
    LineFit f;
    const SerstPairs s = serst_pairs(x, y, 0, std::min(x.size(), y.size()));
    f.n = s.n;
    if (s.n < 3 || !s.a_moves())
        return f;
    f.slope = s.sab / s.saa;
    f.intercept = s.mb - f.slope * s.ma;
    f.r2 = s.b_moves() ? std::clamp(s.sab * s.sab / (s.saa * s.sbb), 0.0, 1.0) : 0.0;
    const double rest = std::max(0.0, s.sbb - f.slope * s.sab);
    const double se = std::sqrt(rest / (s.n - 2) / s.saa);
    if (serst_moves(se, f.slope)) // points exactly on a line have no error to divide by
        f.t = f.slope / se;
    return f;
}

LeadLag lead_lag(const QVector<double>& a, const QVector<double>& b, int max_lag, int min_pairs) {
    LeadLag out;
    const int n = static_cast<int>(std::min(a.size(), b.size()));
    max_lag = std::clamp(max_lag, 0, std::max(0, n - 1));
    for (int lag = -max_lag; lag <= max_lag; ++lag) {
        QVector<double> x;
        QVector<double> y;
        for (int i = std::max(0, lag); i < std::min(n, n + lag); ++i) {
            if (serst_ok(a.at(i)) && serst_ok(b.at(i - lag))) {
                x.append(a.at(i));
                y.append(b.at(i - lag));
            }
        }
        const double c = correlation(x, y, min_pairs);
        out.lag.append(lag);
        out.corr.append(c);
        if (lag == 0) {
            out.at_zero = c;
            out.pairs = static_cast<int>(x.size());
            if (out.pairs > 0)
                out.noise = 2.0 / std::sqrt(double(out.pairs));
        }
        // Ties go to the shortest shift.
        if (serst_ok(c) &&
            (!serst_ok(out.best) || std::abs(c) > std::abs(out.best) + 1e-12 ||
             (std::abs(std::abs(c) - std::abs(out.best)) <= 1e-12 && std::abs(lag) < std::abs(out.best_lag)))) {
            out.best = c;
            out.best_lag = lag;
        }
    }
    return out;
}

// ── Volatility ───────────────────────────────────────────────────────────────

QVector<ConePoint> volatility_cone(const QVector<double>& returns, const QVector<int>& horizons,
                                   double periods_per_year) {
    QVector<ConePoint> out;
    const double scale = std::sqrt(periods_per_year);
    for (int h : horizons) {
        if (h < 2)
            continue;
        const QVector<double> vol = rolling_stdev(returns, h);
        const QVector<double> sorted = serst_sorted(vol);
        if (sorted.size() < 30)
            continue;
        ConePoint c;
        c.horizon = h;
        c.windows = static_cast<int>(sorted.size());
        c.p05 = quantile_sorted(sorted, 0.05) * scale;
        c.p25 = quantile_sorted(sorted, 0.25) * scale;
        c.p50 = quantile_sorted(sorted, 0.50) * scale;
        c.p75 = quantile_sorted(sorted, 0.75) * scale;
        c.p95 = quantile_sorted(sorted, 0.95) * scale;
        c.current = vol.last() * scale;
        c.rank = percentile_rank(sorted, vol.last());
        out.append(c);
    }
    return out;
}

double weighted_volatility(const QVector<double>& returns, double half_life, double periods_per_year) {
    const QVector<double> r = finite_only(returns);
    if (r.size() < 10 || !(half_life > 0))
        return kNoStat;
    const double decay = std::exp2(-1.0 / half_life);
    double weight = 1;
    double total = 0;
    double sum = 0;
    // About zero, as usual for short horizons: a daily mean is noise next to a daily move.
    for (qsizetype i = r.size() - 1; i >= 0; --i) {
        sum += weight * r.at(i) * r.at(i);
        total += weight;
        weight *= decay;
    }
    return std::sqrt(sum / total * periods_per_year);
}

// ── Skill or luck ────────────────────────────────────────────────────────────

double normal_cdf(double z) {
    return 0.5 * std::erfc(-z / std::sqrt(2.0));
}

double log_gamma(double x) {
    double shift = 0;
    for (; x < 10; ++x) // Γ(x) = Γ(x + 1) / x, up to where the series is good to 1e-14
        shift -= std::log(x);
    const double r = 1 / (x * x);
    const double series = (1.0 / 12 - r * (1.0 / 360 - r * (1.0 / 1260 - r * (1.0 / 1680 - r / 1188)))) / x;
    return shift + (x - 0.5) * std::log(x) - x + 0.91893853320467274178 + series; // ln √(2π)
}

SharpeEvidence sharpe_evidence(const QVector<double>& excess, double periods_per_year) {
    SharpeEvidence e;
    const QVector<double> r = finite_only(excess);
    const Moments m = moments(r);
    if (m.n < 20 || !serst_moves(m.sd, m.mean) || !(periods_per_year > 0))
        return e;
    // All per period first; the plain (not bias-corrected) skew and kurtosis belong in the formula.
    double s3 = 0;
    double s4 = 0;
    double s2 = 0;
    for (double x : r) {
        const double d = x - m.mean;
        s2 += d * d;
        s3 += d * d * d;
        s4 += d * d * d * d;
    }
    const double n = m.n;
    const double var = s2 / n;
    const double skew = s3 / n / std::pow(var, 1.5);
    const double kurt = s4 / n / (var * var);
    const double s = m.mean / m.sd;
    const double spread = std::max(1e-12, 1 - skew * s + (kurt - 1) / 4 * s * s);
    e.n = m.n;
    e.years = n / periods_per_year;
    e.sharpe = s * std::sqrt(periods_per_year);
    e.error = std::sqrt(spread / (n - 1) * periods_per_year);
    e.above_zero = normal_cdf(s * std::sqrt(n - 1) / std::sqrt(spread));
    if (s > 0) {
        constexpr double kZ95 = 1.6448536269514722;
        e.years_needed = (1 + spread * (kZ95 / s) * (kZ95 / s)) / periods_per_year;
    }
    return e;
}

// ── Recurring patterns ───────────────────────────────────────────────────────

Effect effect_of(const QVector<double>& sample) {
    Effect e;
    const QVector<double> s = serst_sorted(sample);
    e.n = static_cast<int>(s.size());
    if (e.n == 0)
        return e;
    e.up = static_cast<int>(std::count_if(s.cbegin(), s.cend(), [](double v) { return v > 0; }));
    e.mean = mean(s);
    e.median = quantile_sorted(s, 0.5);
    e.sd = stdev(s);
    if (e.n >= 5 && serst_moves(e.sd, e.mean))
        e.t = e.mean / (e.sd / std::sqrt(double(e.n)));
    return e;
}

} // namespace fincept::services::analytics

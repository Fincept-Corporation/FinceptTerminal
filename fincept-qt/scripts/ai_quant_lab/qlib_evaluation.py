"""
AI Quant Lab - Qlib Evaluation Module
Complete implementation of factor and model evaluation including:
- Information Coefficient (IC) Analysis
- Alpha Factor Evaluation
- Risk Metrics and Attribution
- Performance Analysis
- Factor Combination and Selection
"""

import json
import os
import sys
from typing import Dict, List, Any, Optional, Union, Tuple
import warnings
warnings.filterwarnings('ignore')

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import fincept_json

try:
    import pandas as pd
    import numpy as np
    from scipy import stats
    from scipy.stats import spearmanr, pearsonr
    PANDAS_AVAILABLE = True
except ImportError:
    PANDAS_AVAILABLE = False
    pd = None
    np = None
    stats = None

# Nothing here uses qlib; it used to be imported (several seconds of cold start on
# every call) only to report a flag. check_status looks for it without importing it.
def _qlib_installed() -> bool:
    import importlib.util
    return importlib.util.find_spec("qlib") is not None


def downside_deviation(returns, target: float = 0.0, periods: int = 252) -> float:
    """Annualised downside deviation: sqrt(mean(min(r - target, 0)^2)) over ALL periods.

    The standard deviation of the losing days alone measures how much the losses differ from each
    other: equal losses give 0, whatever their size and however many there are.
    """
    shortfall = np.minimum(np.asarray(returns, dtype=float) - target, 0.0)
    return float(np.sqrt(np.mean(shortfall ** 2)) * np.sqrt(periods)) if shortfall.size else 0.0


# Fewer independent stretches than this cannot tell skill from luck.
MIN_INDEPENDENT = 10
CHANCE_LEVEL = 0.05


def beats_by_more_than_chance(gains, horizon: int = 1, tried: int = 1) -> Dict[str, Any]:
    """Is a forecast better than a reference, beyond what chance explains?

    gains: loss of the reference minus loss of the forecast, one per hold-out row, in time order.

    One-sided Diebold-Mariano test with the small-sample correction of Harvey, Leybourne and
    Newbold. A label looks `horizon` rows ahead, so rows closer than that share days and their gains
    are correlated. The best of `tried` forecasts had that many chances: its p-value counts them
    (Bonferroni). Without both, the best of four models fed with noise "beats" the mean of a year of
    5-day returns four times out of five.

    p_value is None when the hold-out holds fewer than MIN_INDEPENDENT stretches of `horizon` rows.
    """
    g = np.asarray(gains, dtype=float)
    n, h, tried = len(g), max(1, int(horizon)), max(1, int(tried))
    out = {"better": False, "p_value": None, "level": CHANCE_LEVEL, "rows": n, "horizon": h, "tried": tried,
           "rows_needed": MIN_INDEPENDENT * h}
    if n < out["rows_needed"] or not np.all(np.isfinite(g)):
        return out
    mean = float(np.mean(g))
    d = g - mean
    covariances = [float(d[k:] @ d[:n - k]) / n for k in range(h)]
    variance = covariances[0] + 2.0 * sum(covariances[1:])
    if variance <= 0:  # possible for this sum in a small sample: weigh the distant ones less
        variance = covariances[0] + 2.0 * sum((1 - k / h) * c for k, c in enumerate(covariances) if k)
    if variance <= 1e-30:  # the same gain on every row
        p = 0.0 if mean > 0 else 1.0
    else:
        correction = (n + 1 - 2 * h + h * (h - 1) / n) / n
        p = float(stats.t.sf(mean / np.sqrt(variance / n) * np.sqrt(correction), n - 1))
    out["p_value"] = min(1.0, p * tried)
    out["better"] = bool(out["p_value"] < CHANCE_LEVEL)
    return out


class EvaluationService:
    """
    Comprehensive evaluation service for factors and models.

    Features:
    - IC/IR/ICIR analysis
    - Risk-adjusted returns
    - Factor combination
    - Performance attribution
    - Statistical significance testing
    """

    def __init__(self):
        self.evaluation_results = {}

    def calculate_ic_metrics(self,
                             predictions: pd.DataFrame,
                             returns: pd.DataFrame,
                             method: str = "pearson") -> Dict[str, Any]:
        """
        Calculate Information Coefficient metrics.

        IC measures the correlation between predictions and actual returns.

        Args:
            predictions: DataFrame with predictions (datetime x instruments)
            returns: DataFrame with actual returns (datetime x instruments)
            method: Correlation method ('pearson' or 'spearman')

        Returns:
            IC metrics including IC, IC_std, ICIR, IC_series
        """
        if not PANDAS_AVAILABLE:
            return {"success": False, "error": "Pandas not available"}

        if isinstance(predictions, pd.Series):
            # The CLI/panel supplies flat lists, not a datetime x instrument frame.
            return self._ic_metrics_1d(predictions, returns, method)

        try:
            # Align data
            common_dates = predictions.index.intersection(returns.index)
            common_instruments = predictions.columns.intersection(returns.columns)

            pred_aligned = predictions.loc[common_dates, common_instruments]
            ret_aligned = returns.loc[common_dates, common_instruments]

            # Calculate IC for each time period
            ic_series = []
            for date in common_dates:
                pred_values = pred_aligned.loc[date].dropna()
                ret_values = ret_aligned.loc[date].dropna()

                # Align instruments
                common_inst = pred_values.index.intersection(ret_values.index)
                if len(common_inst) < 10:  # Need minimum observations
                    continue

                pred_vals = pred_values[common_inst].values
                ret_vals = ret_values[common_inst].values

                if method == "pearson":
                    ic, _ = pearsonr(pred_vals, ret_vals)
                else:  # spearman (rank IC)
                    ic, _ = spearmanr(pred_vals, ret_vals)

                ic_series.append({"date": str(date), "ic": float(ic)})

            if not ic_series:
                return {"success": False, "error": "No valid IC calculations"}

            # Calculate statistics
            ic_values = [x["ic"] for x in ic_series]
            ic_mean = np.mean(ic_values)
            ic_std = np.std(ic_values)
            icir = ic_mean / ic_std if ic_std > 0 else 0

            # Additional metrics
            ic_positive_rate = sum(1 for ic in ic_values if ic > 0) / len(ic_values)
            ic_significance = self._test_ic_significance(ic_values)

            # Rolling statistics
            ic_arr = np.array(ic_values)
            rolling_ic_mean = pd.Series(ic_arr).rolling(window=20).mean().dropna()

            return {
                "success": True,
                "IC_mean": float(ic_mean),
                "IC_std": float(ic_std),
                "ICIR": float(icir),
                "IC_positive_rate": float(ic_positive_rate),
                "IC_max": float(np.max(ic_values)),
                "IC_min": float(np.min(ic_values)),
                "IC_median": float(np.median(ic_values)),
                "IC_skewness": float(stats.skew(ic_values)),
                "IC_kurtosis": float(stats.kurtosis(ic_values)),
                "p_value": ic_significance["p_value"],
                "is_significant": ic_significance["is_significant"],
                "ic_series": ic_series,
                "rolling_ic_mean": rolling_ic_mean.to_dict(),
                "observations": len(ic_values),
                "method": method
            }

        except Exception as e:
            return {"success": False, "error": f"IC calculation failed: {str(e)}"}

    def calculate_rank_ic(self,
                         predictions: pd.DataFrame,
                         returns: pd.DataFrame) -> Dict[str, Any]:
        """
        Calculate Rank IC (Spearman correlation).

        More robust to outliers than Pearson IC.

        Args:
            predictions: Predicted values
            returns: Actual returns

        Returns:
            Rank IC metrics
        """
        return self.calculate_ic_metrics(predictions, returns, method="spearman")

    # ------------------------------------------------------------------
    # Flat-vector (1-D) evaluation -- what the C++ panel actually sends
    # ------------------------------------------------------------------
    # The DataFrame methods above need a datetime x instrument panel. The panel
    # (and the MCP tools) send two flat lists, which used to crash every call with
    # "'Series' object has no attribute 'columns'" and score every factor 0 / "Very
    # Poor". These helpers evaluate one prediction vector against one return vector.

    @staticmethod
    def _paired(predictions, returns) -> Tuple[np.ndarray, np.ndarray]:
        pair = pd.concat([pd.Series(predictions).reset_index(drop=True),
                          pd.Series(returns).reset_index(drop=True)], axis=1).dropna()
        return pair.iloc[:, 0].astype(float).values, pair.iloc[:, 1].astype(float).values

    def _ic_metrics_1d(self, predictions, returns, method: str = "pearson") -> Dict[str, Any]:
        """IC of one prediction vector against realised returns.

        ``IC_mean`` is the full-sample correlation. Dispersion statistics (std, ICIR,
        positive rate, ...) come from a rolling-window IC series and are only
        meaningful with >= 2 windows, so ``rolling_ic_available`` says whether they
        were computed rather than reporting a made-up zero.
        """
        try:
            x, y = self._paired(predictions, returns)
            n = len(x)
            if n < 3:
                return {"success": False,
                        "error": f"IC needs at least 3 paired observations (got {n})"}
            if np.std(x) == 0 or np.std(y) == 0:
                return {"success": False,
                        "error": "IC is undefined: predictions or returns are constant"}

            corr = spearmanr if method == "spearman" else pearsonr
            ic, p_value = corr(x, y)

            window = max(10, n // 5)
            rolling = []
            if n >= 2 * window:
                for end in range(window, n + 1):
                    xs, ys = x[end - window:end], y[end - window:end]
                    if np.std(xs) == 0 or np.std(ys) == 0:
                        continue
                    rolling.append((end, float(corr(xs, ys)[0])))

            result = {
                "success": True,
                "IC_mean": float(ic),
                "p_value": float(p_value),
                "is_significant": bool(p_value < 0.05),
                "observations": int(n),
                "method": method,
                "rolling_window": int(window),
                "rolling_ic_available": len(rolling) >= 2,
            }
            if len(rolling) >= 2:
                vals = np.array([r[1] for r in rolling])
                std = float(np.std(vals))
                result.update({
                    "IC_std": std,
                    "ICIR": float(np.mean(vals) / std) if std > 0 else 0.0,
                    "IC_positive_rate": float(np.mean(vals > 0)),
                    "IC_max": float(np.max(vals)),
                    "IC_min": float(np.min(vals)),
                    "IC_median": float(np.median(vals)),
                    "IC_skewness": float(stats.skew(vals)),
                    "IC_kurtosis": float(stats.kurtosis(vals)),
                    "ic_series": [{"date": f"obs {end}", "ic": v} for end, v in rolling],
                })
            else:
                result.update({
                    "IC_std": 0.0, "ICIR": 0.0, "IC_positive_rate": 0.0,
                    "IC_max": float(ic), "IC_min": float(ic), "IC_median": float(ic),
                    "IC_skewness": 0.0, "IC_kurtosis": 0.0, "ic_series": [],
                    "note": (f"Only {n} observations: rolling-IC statistics (std, ICIR, positive "
                             f"rate) need at least {2 * window}. IC shown is the full-sample correlation."),
                })
            return result
        except Exception as e:
            return {"success": False, "error": f"IC calculation failed: {str(e)}"}

    def _quantiles_1d(self, factor_values, returns, quantiles: int = 5) -> Dict[str, Any]:
        """Bucket observations by factor value (Q1 = lowest) and compare realised returns.

        Orientation: a predictive factor has returns that INCREASE from Q1 to Q<n>,
        so the long-short leg is top bucket minus bottom bucket.

        spread                  mean return on top-bucket days minus that on bottom-bucket days
        long_short_mean_return  mean DAILY return of the strategy: long on top days, short on
                                bottom days, no position on the others (= spread / buckets)
        long_short_sharpe,      from the same daily returns, flat days included. The bucket
        quantile sharpe         means alone leave out that a bucket is held on one day in
                                `quantiles`: a long-short Sharpe built from them is
                                sqrt(2 * quantiles) too high, 3.2 times at five buckets.
        """
        try:
            x, y = self._paired(factor_values, returns)
            n = len(x)
            quantiles = int(quantiles)
            if n < quantiles * 4:
                return {"success": False,
                        "error": f"Quantile analysis needs at least {quantiles * 4} observations "
                                 f"for {quantiles} buckets (got {n})"}
            labels = pd.qcut(pd.Series(x).rank(method="first"), q=quantiles, labels=False).values

            def daily_sharpe(daily: np.ndarray) -> float:
                sd_daily = float(np.std(daily, ddof=1))
                return float(np.mean(daily) / sd_daily * np.sqrt(252)) if sd_daily > 0 else 0.0

            stats_by_q = {}
            means = []
            for q in range(quantiles):
                vals = y[labels == q]
                if len(vals) == 0:
                    continue
                sd = float(np.std(vals))
                stats_by_q[f"Q{q + 1}"] = {
                    "mean_return": float(np.mean(vals)),
                    "std_return": sd,
                    "sharpe": daily_sharpe(np.where(labels == q, y, 0.0)),
                    "win_rate": float(np.mean(vals > 0)),
                    "observations": int(len(vals)),
                }
                means.append(float(np.mean(vals)))
            top, bottom = labels == quantiles - 1, labels == 0
            spread = float(np.mean(y[top]) - np.mean(y[bottom]))
            long_short = np.where(top, y, np.where(bottom, -y, 0.0))
            steps = len(means) - 1
            return {
                "success": True,
                "quantile_stats": stats_by_q,
                "long_short_mean_return": float(np.mean(long_short)),
                "long_short_sharpe": daily_sharpe(long_short),
                "monotonicity": float(sum(1 for i in range(steps) if means[i + 1] > means[i]) / steps)
                                if steps > 0 else 0.0,
                "spread": spread,
            }
        except Exception as e:
            return {"success": False, "error": f"Factor returns analysis failed: {str(e)}"}

    def analyze_factor_returns(self,
                               factor_values: pd.DataFrame,
                               returns: pd.DataFrame,
                               quantiles: int = 5) -> Dict[str, Any]:
        """
        Analyze returns by factor quantiles.

        Divides universe into quantiles based on factor values and analyzes performance.

        Args:
            factor_values: Factor values (datetime x instruments)
            returns: Forward returns (datetime x instruments)
            quantiles: Number of quantiles to create

        Returns:
            Quantile performance analysis
        """
        if not PANDAS_AVAILABLE:
            return {"success": False, "error": "Pandas not available"}

        if isinstance(factor_values, pd.Series):
            return self._quantiles_1d(factor_values, returns, quantiles)

        try:
            common_dates = factor_values.index.intersection(returns.index)

            quantile_returns = {f"Q{i+1}": [] for i in range(quantiles)}

            for date in common_dates:
                factors = factor_values.loc[date].dropna()
                rets = returns.loc[date].dropna()

                common_inst = factors.index.intersection(rets.index)
                if len(common_inst) < quantiles * 5:
                    continue

                factor_vals = factors[common_inst]
                return_vals = rets[common_inst]

                # Create quantiles
                quantile_labels = pd.qcut(factor_vals, q=quantiles, labels=False, duplicates='drop')

                for q in range(quantiles):
                    q_mask = (quantile_labels == q)
                    q_returns = return_vals[q_mask]
                    if len(q_returns) > 0:
                        quantile_returns[f"Q{q+1}"].append(q_returns.mean())

            # Calculate statistics for each quantile
            quantile_stats = {}
            for q_name, q_rets in quantile_returns.items():
                if len(q_rets) > 0:
                    quantile_stats[q_name] = {
                        "mean_return": float(np.mean(q_rets)),
                        "std_return": float(np.std(q_rets)),
                        "sharpe": float(np.mean(q_rets) / np.std(q_rets) * np.sqrt(252)) if np.std(q_rets) > 0 else 0,
                        "win_rate": float(sum(1 for r in q_rets if r > 0) / len(q_rets)),
                        "observations": len(q_rets)
                    }

            # Long-short strategy (Q1 - Q5)
            if len(quantile_returns["Q1"]) > 0 and len(quantile_returns[f"Q{quantiles}"]) > 0:
                long_short_returns = [
                    q1 - q5 for q1, q5 in zip(quantile_returns["Q1"], quantile_returns[f"Q{quantiles}"])
                ]
                long_short_sharpe = np.mean(long_short_returns) / np.std(long_short_returns) * np.sqrt(252) if np.std(long_short_returns) > 0 else 0
            else:
                long_short_sharpe = 0
                long_short_returns = []

            return {
                "success": True,
                "quantile_stats": quantile_stats,
                "long_short_sharpe": float(long_short_sharpe),
                "long_short_mean_return": float(np.mean(long_short_returns)) if long_short_returns else 0,
                "monotonicity": self._check_monotonicity(quantile_stats),
                "spread": float(quantile_stats["Q1"]["mean_return"] - quantile_stats[f"Q{quantiles}"]["mean_return"]) if quantile_stats else 0
            }

        except Exception as e:
            return {"success": False, "error": f"Factor returns analysis failed: {str(e)}"}

    def calculate_factor_turnover(self,
                                  factor_values: pd.DataFrame,
                                  top_n: int = 50) -> Dict[str, Any]:
        """
        Calculate factor turnover (portfolio stability).

        Low turnover = stable factor rankings.

        Args:
            factor_values: Factor values over time
            top_n: Number of top stocks to track

        Returns:
            Turnover metrics
        """
        if not PANDAS_AVAILABLE:
            return {"success": False, "error": "Pandas not available"}

        if isinstance(factor_values, pd.Series):
            return {"success": False,
                    "error": "Turnover needs a datetime x instrument factor panel, not a flat vector"}

        try:
            dates = sorted(factor_values.index)
            turnovers = []

            for i in range(1, len(dates)):
                prev_date = dates[i-1]
                curr_date = dates[i]

                prev_top = set(factor_values.loc[prev_date].nlargest(top_n).index)
                curr_top = set(factor_values.loc[curr_date].nlargest(top_n).index)

                # Turnover = % of portfolio that changed
                turnover = len(prev_top.symmetric_difference(curr_top)) / top_n
                turnovers.append(turnover)

            return {
                "success": True,
                "mean_turnover": float(np.mean(turnovers)),
                "median_turnover": float(np.median(turnovers)),
                "std_turnover": float(np.std(turnovers)),
                "max_turnover": float(np.max(turnovers)),
                "min_turnover": float(np.min(turnovers)),
                "turnover_series": turnovers,
                "observations": len(turnovers)
            }

        except Exception as e:
            return {"success": False, "error": f"Turnover calculation failed: {str(e)}"}

    def calculate_risk_metrics(self,
                               returns: pd.Series,
                               benchmark_returns: Optional[pd.Series] = None,
                               confidence_level: float = 0.95) -> Dict[str, Any]:
        """
        Calculate comprehensive risk metrics.

        Args:
            returns: Return series
            benchmark_returns: Benchmark returns (optional)
            confidence_level: Confidence level for VaR/CVaR

        Returns:
            Risk metrics dict
        """
        if not PANDAS_AVAILABLE:
            return {"success": False, "error": "Pandas not available"}

        try:
            # Volatility
            volatility = returns.std() * np.sqrt(252)

            downside = downside_deviation(returns)

            # Value at Risk (VaR)
            var = returns.quantile(1 - confidence_level)

            # Conditional VaR (CVaR / Expected Shortfall)
            cvar = returns[returns <= var].mean()

            # Maximum drawdown
            cumulative = (1 + returns).cumprod()
            # The peak includes the starting capital (1.0): a loss on day one is a
            # drawdown too.
            running_max = cumulative.expanding().max().clip(lower=1.0)
            drawdown = (cumulative - running_max) / running_max
            max_drawdown = drawdown.min()

            # Drawdown duration
            in_drawdown = (drawdown < 0).astype(int)
            drawdown_periods = []
            current_period = 0
            for val in in_drawdown:
                if val == 1:
                    current_period += 1
                else:
                    if current_period > 0:
                        drawdown_periods.append(current_period)
                    current_period = 0
            if current_period > 0:
                # Still under water at the last observation — usually the longest
                # episode, and it used to be dropped.
                drawdown_periods.append(current_period)
            max_drawdown_duration = max(drawdown_periods) if drawdown_periods else 0

            metrics = {
                "success": True,
                "volatility": float(volatility),
                "downside_deviation": downside,
                "var_95": float(var),
                "cvar_95": float(cvar),
                "max_drawdown": float(max_drawdown),
                "max_drawdown_duration": int(max_drawdown_duration),
                "skewness": float(stats.skew(returns)),
                "kurtosis": float(stats.kurtosis(returns))
            }

            # Benchmark-relative risk metrics
            if benchmark_returns is not None:
                excess_returns = returns - benchmark_returns
                tracking_error = excess_returns.std() * np.sqrt(252)

                # Beta
                covariance = returns.cov(benchmark_returns)
                benchmark_var = benchmark_returns.var()
                beta = covariance / benchmark_var if benchmark_var > 0 else 0

                # Up/Down capture
                up_market = benchmark_returns > 0
                down_market = benchmark_returns < 0

                up_capture = (returns[up_market].mean() / benchmark_returns[up_market].mean()) if benchmark_returns[up_market].mean() != 0 else 0
                down_capture = (returns[down_market].mean() / benchmark_returns[down_market].mean()) if benchmark_returns[down_market].mean() != 0 else 0

                metrics.update({
                    "tracking_error": float(tracking_error),
                    "beta": float(beta),
                    "up_capture": float(up_capture),
                    "down_capture": float(down_capture)
                })

            return metrics

        except Exception as e:
            return {"success": False, "error": f"Risk metrics calculation failed: {str(e)}"}

    def combine_factors(self,
                       factors: Dict[str, pd.Series],
                       weights: Optional[Dict[str, float]] = None,
                       method: str = "equal_weight",
                       returns: Optional[pd.Series] = None) -> Dict[str, Any]:
        """
        Combine several factors into one composite signal.

        Every factor is z-scored first (otherwise the factor with the largest scale
        dominates the sum), then weighted:
          equal_weight  1/n each
          custom        the caller's weights (one per factor), scaled to sum(|w|) = 1
          ic_weight     w_i proportional to factor i's IC with the forward returns
                        (a negative-IC factor gets a negative weight, i.e. is flipped)
          max_ic        w = C^-1 . ic (C = factor correlation matrix): the weights that
                        maximise the composite's IC (Grinold-Kahn); "optimal" is an alias
        ic_weight / max_ic estimate their weights on the returns supplied and report the
        composite IC on that same sample, i.e. in-sample.

        Args:
            factors: factor name -> values (one value per observation, all the same length)
            weights: custom weights (method "custom")
            method:  see above
            returns: forward returns aligned with the factors (required by ic_weight /
                     max_ic; optional otherwise -- when given, the IC of every factor and of
                     the composite is reported)
        """
        if not PANDAS_AVAILABLE:
            return {"success": False, "error": "Pandas not available"}

        method = str(method or "equal_weight").lower()
        if method == "optimal":
            method = "max_ic"
        if method not in ("equal_weight", "custom", "ic_weight", "max_ic"):
            return {"success": False,
                    "error": f"Unknown method '{method}' -- use equal_weight, custom, ic_weight or max_ic"}
        if not isinstance(factors, dict) or len(factors) < 2:
            return {"success": False, "error": "Combining needs at least two factors"}

        try:
            names = list(factors.keys())
            frame = pd.DataFrame({k: pd.Series(v, dtype=float).reset_index(drop=True)
                                  for k, v in factors.items()})
            lengths = {k: len(v) for k, v in factors.items()}
            if len(set(lengths.values())) != 1:
                return {"success": False,
                        "error": "All factors must have the same number of values; got "
                                 + ", ".join(f"{k}={n}" for k, n in lengths.items())}
            n_obs = len(frame)
            if n_obs < 3:
                return {"success": False, "error": f"Need at least 3 observations per factor; got {n_obs}"}

            std = frame.std(ddof=1)
            flat = [k for k in names if not np.isfinite(std[k]) or std[k] == 0]
            if flat:
                return {"success": False, "error": f"Constant factor(s) cannot be standardised: {', '.join(flat)}"}
            z = (frame - frame.mean()) / std

            ret = None
            if returns is not None and len(returns) > 0:
                ret = pd.Series(returns, dtype=float).reset_index(drop=True)
                if len(ret) != n_obs:
                    return {"success": False,
                            "error": f"returns has {len(ret)} values but each factor has {n_obs}"}

            def ic_of(series: pd.Series) -> Optional[float]:
                mask = series.notna() & ret.notna()
                if mask.sum() < 3 or series[mask].std() == 0 or ret[mask].std() == 0:
                    return None
                return float(np.corrcoef(series[mask], ret[mask])[0, 1])

            factor_ic = {k: ic_of(z[k]) for k in names} if ret is not None else None

            if method == "equal_weight":
                w = pd.Series(1.0 / len(names), index=names)
            elif method == "custom":
                if not isinstance(weights, dict) or not weights:
                    return {"success": False, "error": "method 'custom' needs a weight for every factor"}
                missing = [k for k in names if k not in weights]
                if missing:
                    return {"success": False, "error": f"No weight given for: {', '.join(missing)}"}
                w = pd.Series({k: float(weights[k]) for k in names})
            else:
                if ret is None:
                    return {"success": False,
                            "error": f"method '{method}' estimates its weights from the forward returns -- "
                                     "supply 'returns' (or use equal_weight / custom)"}
                if any(v is None for v in factor_ic.values()):
                    bad = [k for k, v in factor_ic.items() if v is None]
                    return {"success": False,
                            "error": f"IC undefined for: {', '.join(bad)} (too few paired values)"}
                ic_vec = pd.Series(factor_ic)
                if method == "ic_weight":
                    w = ic_vec
                else:
                    corr = z.corr().loc[names, names].values
                    w = pd.Series(np.linalg.pinv(corr) @ ic_vec.loc[names].values, index=names)

            total = float(w.abs().sum())
            if not np.isfinite(total) or total == 0:
                return {"success": False, "error": "All weights are zero -- nothing to combine"}
            w = w / total

            # Rows where a factor is missing use the factors that are present (re-weighted).
            weighted = z.mul(w, axis=1)
            present = z.notna().mul(w.abs(), axis=1).sum(axis=1)
            combined = weighted.sum(axis=1, min_count=1) / present.where(present > 0)

            result = {
                "success": True,
                "method": method,
                "num_factors": len(names),
                "observations": int(n_obs),
                "weights": {k: float(w[k]) for k in names},
                "combined_factor": combined.tolist(),
                "standardised": True,
            }
            if ret is not None:
                result["factor_ic"] = factor_ic
                result["combined_ic"] = ic_of(combined)
                if method in ("ic_weight", "max_ic"):
                    result["in_sample"] = True
                    result["note"] = ("Weights were estimated on these returns and the composite IC is measured "
                                      "on the same sample (in-sample); expect a lower IC out of sample.")
            return result

        except Exception as e:
            return {"success": False, "error": f"Factor combination failed: {str(e)}"}

    def _test_ic_significance(self, ic_series: List[float], alpha: float = 0.05) -> Dict[str, Any]:
        """Test statistical significance of IC"""
        if len(ic_series) < 10:
            return {"is_significant": False, "p_value": 1.0}

        # T-test: H0: mean IC = 0
        t_stat, p_value = stats.ttest_1samp(ic_series, 0)

        return {
            "is_significant": bool(p_value < alpha),
            "p_value": float(p_value),
            "t_statistic": float(t_stat),
            "alpha": alpha
        }

    def _check_monotonicity(self, quantile_stats: Dict[str, Dict]) -> float:
        """Check if returns are monotonic across quantiles"""
        if not quantile_stats:
            return 0.0

        returns = [stats["mean_return"] for stats in quantile_stats.values()]

        # Count monotonic pairs
        monotonic_count = 0
        total_pairs = len(returns) - 1

        for i in range(len(returns) - 1):
            if returns[i] > returns[i+1]:
                monotonic_count += 1

        return monotonic_count / total_pairs if total_pairs > 0 else 0.0

    def generate_evaluation_report(self,
                                   factor_name: str,
                                   predictions: pd.DataFrame,
                                   returns: pd.DataFrame) -> Dict[str, Any]:
        """
        Generate comprehensive evaluation report for a factor.

        Args:
            factor_name: Name of the factor
            predictions: Factor predictions
            returns: Actual returns

        Returns:
            Complete evaluation report
        """
        try:
            report = {
                "factor_name": factor_name,
                "evaluation_date": pd.Timestamp.now().isoformat(),
                "data_range": {
                    "start": str(predictions.index[0]),
                    "end": str(predictions.index[-1]),
                    "periods": len(predictions)
                }
            }

            if isinstance(predictions, pd.Series):
                return self._report_1d(report, predictions, returns)

            # IC Analysis
            ic_metrics = self.calculate_ic_metrics(predictions, returns)
            report["ic_analysis"] = ic_metrics

            # Rank IC
            rank_ic = self.calculate_rank_ic(predictions, returns)
            report["rank_ic_analysis"] = rank_ic

            # Quantile Analysis
            quantile_analysis = self.analyze_factor_returns(predictions, returns)
            report["quantile_analysis"] = quantile_analysis

            # Turnover
            turnover = self.calculate_factor_turnover(predictions)
            report["turnover_analysis"] = turnover

            # Overall score (0-100)
            score = self._calculate_factor_score(ic_metrics, quantile_analysis, turnover)
            self._rate(report, score, ic_metrics)

            return {
                "success": True,
                "report": report
            }

        except Exception as e:
            return {"success": False, "error": f"Report generation failed: {str(e)}"}

    def _report_1d(self, report: Dict[str, Any], predictions, returns) -> Dict[str, Any]:
        """Full evaluation report for flat prediction / return vectors."""
        ic_metrics = self._ic_metrics_1d(predictions, returns, "pearson")
        rank_ic = self._ic_metrics_1d(predictions, returns, "spearman")
        quantile_analysis = self._quantiles_1d(predictions, returns)
        report["ic_analysis"] = ic_metrics
        report["rank_ic_analysis"] = rank_ic
        report["quantile_analysis"] = quantile_analysis
        report["turnover_analysis"] = {}   # undefined without a time x instrument panel

        if not ic_metrics.get("success"):
            return {"success": False, "error": ic_metrics.get("error", "IC calculation failed")}

        # Same point scheme as _calculate_factor_score, but re-based on the components
        # that exist for a flat vector (no turnover; ICIR only with rolling windows),
        # so a good factor is not capped at 60-80 by terms that cannot be computed.
        earned, possible = 0.0, 20.0
        earned += min(abs(ic_metrics.get("IC_mean", 0)) * 400, 20)
        if ic_metrics.get("rolling_ic_available"):
            possible += 20.0
            earned += min(abs(ic_metrics.get("ICIR", 0)) * 5, 20)
        if quantile_analysis.get("success"):
            possible += 40.0
            earned += min(abs(quantile_analysis.get("long_short_sharpe", 0)) * 10, 20)
            earned += quantile_analysis.get("monotonicity", 0) * 20
        self._rate(report, min(earned / possible * 100.0, 100.0), ic_metrics)
        return {"success": True, "report": report}

    # Chance earns points too: on a year of random numbers one factor in seven to one in four
    # still reaches "Good" (60). A factor whose IC may be chance is therefore not rated above
    # "Poor", which leaves the 5% that pass the test by luck.
    UNPROVEN_SCORE = 39.0

    def _rate(self, report: Dict[str, Any], score: float, ic_metrics: Dict[str, Any]) -> None:
        """Write overall_score, rating and rating_limited (held down by an insignificant IC)."""
        limited = score > self.UNPROVEN_SCORE and not ic_metrics.get("is_significant", False)
        if limited:
            score = self.UNPROVEN_SCORE
        report["overall_score"] = score
        report["rating"] = self._get_factor_rating(score)
        report["rating_limited"] = limited

    def _calculate_factor_score(self,
                                ic_metrics: Dict,
                                quantile_metrics: Dict,
                                turnover_metrics: Dict) -> float:
        """Calculate overall factor quality score (0-100)"""
        score = 0.0

        # IC contribution (40 points)
        if ic_metrics.get("success"):
            ic_mean = ic_metrics.get("IC_mean", 0)
            icir = ic_metrics.get("ICIR", 0)
            score += min(abs(ic_mean) * 400, 20)  # Max 20 for IC
            score += min(abs(icir) * 5, 20)       # Max 20 for ICIR

        # Quantile analysis (40 points)
        if quantile_metrics.get("success"):
            sharpe = quantile_metrics.get("long_short_sharpe", 0)
            monotonicity = quantile_metrics.get("monotonicity", 0)
            score += min(abs(sharpe) * 10, 20)    # Max 20 for Sharpe
            score += monotonicity * 20             # Max 20 for monotonicity

        # Turnover (20 points) - lower is better
        if turnover_metrics.get("success"):
            turnover = turnover_metrics.get("mean_turnover", 1.0)
            score += max(20 - turnover * 40, 0)   # Max 20, decreases with turnover

        return min(score, 100.0)

    def _get_factor_rating(self, score: float) -> str:
        """Convert score to rating"""
        if score >= 80:
            return "Excellent"
        elif score >= 60:
            return "Good"
        elif score >= 40:
            return "Fair"
        elif score >= 20:
            return "Poor"
        else:
            return "Very Poor"


def _json_safe(obj):
    """Replace NaN / +-Infinity with None before json.dumps.

    Python emits them as bare ``NaN`` / ``Infinity`` tokens, which are not JSON: the
    terminal's parser rejects the WHOLE payload ("malformed JSON") over one empty cell.
    """
    if isinstance(obj, float):
        return obj if obj == obj and obj not in (float('inf'), float('-inf')) else None
    if isinstance(obj, dict):
        return {k: _json_safe(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_json_safe(v) for v in obj]
    return obj


def main():
    """CLI interface"""
    if len(sys.argv) < 2:
        fincept_json.emit({"success": False, "error": "No command specified"})
        sys.exit(1)

    command = sys.argv[1]
    service = EvaluationService()

    try:
        params = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}

        if command == "check_status":
            result = {
                "success": True,
                "pandas_available": PANDAS_AVAILABLE,
                "qlib_available": _qlib_installed()
            }

        elif command == "calculate_ic":
            predictions = pd.Series(params.get("predictions", []))
            returns = pd.Series(params.get("returns", []))
            method = params.get("method", "pearson")
            result = service.calculate_ic_metrics(predictions, returns, method)

        elif command == "calculate_rank_ic":
            predictions = pd.Series(params.get("predictions", []))
            returns = pd.Series(params.get("returns", []))
            result = service.calculate_rank_ic(predictions, returns)

        elif command == "analyze_factor_returns":
            factor_values = pd.Series(params.get("factor_values", []))
            returns = pd.Series(params.get("returns", []))
            quantiles = params.get("quantiles", 5)
            result = service.analyze_factor_returns(factor_values, returns, quantiles)

        elif command == "calculate_factor_turnover":
            factor_values = pd.Series(params.get("factor_values", []))
            top_n = params.get("top_n", 50)
            result = service.calculate_factor_turnover(factor_values, top_n)

        elif command == "calculate_risk_metrics":
            returns = pd.Series(params.get("returns", []))
            benchmark_returns = pd.Series(params.get("benchmark_returns")) if params.get("benchmark_returns") else None
            confidence_level = params.get("confidence_level", 0.95)
            result = service.calculate_risk_metrics(returns, benchmark_returns, confidence_level)

        elif command == "combine_factors":
            raw = params.get("factors", {})
            if not isinstance(raw, dict):
                raise ValueError('factors must be an object of name -> [values], e.g. {"mom": [...], "value": [...]}')
            factors = {k: pd.Series(v, dtype=float) for k, v in raw.items()}
            weights = params.get("weights")
            method = params.get("method", "equal_weight")
            rets = params.get("returns")
            returns = pd.Series(rets, dtype=float) if rets else None
            result = service.combine_factors(factors, weights, method, returns)

        elif command == "generate_evaluation_report":
            factor_name = params.get("factor_name", "factor")
            predictions = pd.Series(params.get("predictions", []))
            returns = pd.Series(params.get("returns", []))
            result = service.generate_evaluation_report(factor_name, predictions, returns)

        else:
            result = {"success": False, "error": f"Unknown command: {command}"}

        fincept_json.emit(_json_safe(result))

    except Exception as e:
        fincept_json.emit({"success": False, "error": str(e)})
        sys.exit(1)


if __name__ == "__main__":
    if sys.argv[2:3] == ["--stdin"]:  # the terminal's way: a Windows command line ends at 32,767 characters
        sys.argv[2] = sys.stdin.read()
    main()

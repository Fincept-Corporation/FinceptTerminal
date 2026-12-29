# ============================================================================
# Fincept Terminal - Portfolio optimisers and optimiser-based portfolio construction models
#
# Optimisers (LEAN IPortfolioOptimizer: optimize(historical_returns, expected_returns=None,
# covariance=None) -> weights):
#   MinimumVariancePortfolioOptimizer   - minimum variance, weights sum to 1, optional target return
#   UnconstrainedMeanVariancePortfolioOptimizer - inverse(covariance) x expected returns
#   RiskParityPortfolioOptimizer        - equal risk contributions (Spinu's convex formulation)
#   MaximumSharpeRatioPortfolioOptimizer - tangency portfolio
# Models: MeanVarianceOptimizationPortfolioConstructionModel, RiskParityPortfolioConstructionModel.
# Their inputs are daily rate-of-change series of each insight's security over `period` days
# computed from the run's real bars known at decision time (history()). Where no portfolio meets
# the conditions (a target return out of reach), LEAN keeps equal weights; so does this engine.
# The problems are solved exactly, with numpy alone: the same weights on every machine, whichever
# libraries are installed.
# ============================================================================

import sys

from ..algorithm import EqualWeightingPortfolioConstructionModel, _insight_sign
from ..enums import Resolution


def _np():
    import numpy as np
    return np


def _frame(historical_returns):
    import pandas as pd
    if isinstance(historical_returns, pd.DataFrame):
        return historical_returns
    return pd.DataFrame(_np().asarray(historical_returns, dtype=float))


def _extreme_portfolio(gain, lo, hi):
    """Weights within [lo, hi] summing to 1 with the largest gain @ w; None when none sum to 1."""
    np = _np()
    w = lo.copy()
    left = 1.0 - lo.sum()
    if left < -1e-12 or hi.sum() < 1.0 - 1e-12:
        return None
    for i in np.argsort(-gain, kind='stable'):
        add = min(hi[i] - lo[i], max(left, 0.0))
        w[i] += add
        left -= add
    return w


def _least_variance(cov, w, lo, hi, returns=None):
    """The least-variance weights in [lo, hi] with the sum - and, given `returns`, the return - of the
    feasible start `w` (primal active set: solve for the free weights, stop at the first bound hit,
    release a bound that holds the variance up)."""
    np = _np()
    n = len(w)
    size = np.trace(cov) / n
    H = cov / size if size > 0 else np.zeros((n, n))
    H = (H + H.T) / 2.0 + 1e-12 * np.eye(n)       # fewer bars than assets: still one answer
    A = [np.ones(n)]
    if returns is not None:
        spread = returns - returns.mean()
        if np.max(np.abs(spread)) > 1e-14:         # equal returns: the sum already fixes it
            A.append(spread / np.max(np.abs(spread)))
    A = np.array(A)
    m = len(A)
    w = np.clip(w, lo, hi)
    fixed = (w <= lo) | (w >= hi)
    for _ in range(50 * n + 50):
        g = H @ w
        free = np.flatnonzero(~fixed)
        k = len(free)
        K = np.zeros((k + m, k + m))
        K[:k, :k] = H[np.ix_(free, free)]
        K[:k, k:] = A[:, free].T
        K[k:, :k] = A[:, free]
        step = np.linalg.lstsq(K, np.concatenate([-g[free], np.zeros(m)]), rcond=None)[0]
        p = np.zeros(n)
        p[free] = step[:k]
        if np.max(np.abs(p)) < 1e-11:
            y = step[k:] if k else np.linalg.lstsq(A.T, -g, rcond=None)[0]
            pull = g + A.T @ y                     # > 0: more of it raises the variance
            wrong = np.where(fixed & (w <= lo), -pull, np.where(fixed & (w >= hi), pull, 0.0))
            wrong[hi <= lo] = 0.0
            j = int(np.argmax(wrong))
            if wrong[j] <= 1e-9:
                break
            fixed[j] = False
            continue
        room = np.full(n, np.inf)
        up, down = p > 1e-15, p < -1e-15
        room[up] = (hi[up] - w[up]) / p[up]
        room[down] = (lo[down] - w[down]) / p[down]
        j = int(np.argmin(room))
        if room[j] < 1.0:
            w = np.clip(w + max(room[j], 0.0) * p, lo, hi)
            w[j] = hi[j] if p[j] > 0 else lo[j]
            fixed[j] = True
        else:
            w = w + p
    return w


def _least_variance_for(cov, mu, target, lo, hi):
    """_least_variance with the return `target`; None when no such portfolio exists."""
    most, least = _extreme_portfolio(mu, lo, hi), _extreme_portfolio(-mu, lo, hi)
    if most is None:
        return None
    top, bottom = most @ mu, least @ mu
    if not bottom - 1e-12 <= target <= top + 1e-12:
        return None
    share = (target - bottom) / (top - bottom) if top > bottom else 0.0
    return _least_variance(cov, least + min(max(share, 0.0), 1.0) * (most - least), lo, hi, mu)


class MinimumVariancePortfolioOptimizer:
    def __init__(self, minimum_weight=-1.0, maximum_weight=1.0, target_return=0.0):
        self.minimum_weight = float(minimum_weight)
        self.maximum_weight = float(maximum_weight)
        self.target_return = float(target_return)

    def optimize(self, historical_returns, expected_returns=None, covariance=None):
        np = _np()
        df = _frame(historical_returns)
        n = df.shape[1]
        if n == 0:
            return np.array([])
        cov = np.asarray(covariance if covariance is not None else df.cov(), dtype=float)
        mu = np.asarray(expected_returns if expected_returns is not None else df.mean(), dtype=float)
        x0 = np.full(n, 1.0 / n)
        if not np.all(np.isfinite(cov)) or not np.all(np.isfinite(mu)):
            return x0
        w = _least_variance_for(cov, mu, self.target_return, np.full(n, self.minimum_weight),
                                np.full(n, self.maximum_weight))
        return x0 if w is None else w

    Optimize = optimize


class UnconstrainedMeanVariancePortfolioOptimizer:
    def __init__(self, *args, **kwargs):
        pass

    def optimize(self, historical_returns, expected_returns=None, covariance=None):
        np = _np()
        df = _frame(historical_returns)
        cov = np.asarray(covariance if covariance is not None else df.cov(), dtype=float)
        mu = np.asarray(expected_returns if expected_returns is not None else df.mean(), dtype=float)
        return np.linalg.pinv(cov) @ mu

    Optimize = optimize


class MaximumSharpeRatioPortfolioOptimizer:
    def __init__(self, minimum_weight=-1.0, maximum_weight=1.0, risk_free_rate=0.0):
        self.minimum_weight = float(minimum_weight)
        self.maximum_weight = float(maximum_weight)
        self.risk_free_rate = float(risk_free_rate)

    def optimize(self, historical_returns, expected_returns=None, covariance=None):
        np = _np()
        df = _frame(historical_returns)
        n = df.shape[1]
        if n == 0:
            return np.array([])
        cov = np.asarray(covariance if covariance is not None else df.cov(), dtype=float)
        mu = np.asarray(expected_returns if expected_returns is not None else df.mean(), dtype=float)
        x0 = np.full(n, 1.0 / n)
        if not np.all(np.isfinite(cov)) or not np.all(np.isfinite(mu)):
            return x0
        lo, hi = np.full(n, self.minimum_weight), np.full(n, self.maximum_weight)
        most = _extreme_portfolio(mu, lo, hi)
        if most is None or most @ mu <= self.risk_free_rate:
            return x0                              # nothing earns more than the risk-free rate

        def sharpe(target):
            w = _least_variance_for(cov, mu, target, lo, hi)
            v = w @ cov @ w if w is not None else 0.0
            return ((w @ mu - self.risk_free_rate) / np.sqrt(v) if v > 0 else -np.inf), w

        # Up the frontier from its least risky point the ratio rises to one peak and falls again.
        a, b = max(_least_variance(cov, most, lo, hi) @ mu, self.risk_free_rate), most @ mu
        golden = (np.sqrt(5.0) - 1.0) / 2.0
        c, d = b - golden * (b - a), a + golden * (b - a)
        fc, fd = sharpe(c), sharpe(d)
        for _ in range(60):
            if fc[0] >= fd[0]:
                b, d, fd = d, c, fc
                c = b - golden * (b - a)
                fc = sharpe(c)
            else:
                a, c, fc = c, d, fd
                d = a + golden * (b - a)
                fd = sharpe(d)
            if b - a <= 1e-10 * max(1e-6, abs(b)):
                break
        best = max((fc, fd, sharpe(a), sharpe(b)), key=lambda x: x[0])
        return x0 if best[1] is None else best[1]

    Optimize = optimize


class RiskParityPortfolioOptimizer:
    """Weights whose risk contributions are equal (budget 1/n each): minimise
    1/2 w'Sw - sum(b_i log w_i) over w > 0, then scale to sum 1."""

    def __init__(self, minimum_weight=1e-05, maximum_weight=sys.float_info.max):
        self.minimum_weight = float(minimum_weight)
        self.maximum_weight = float(maximum_weight)

    def optimize(self, historical_returns, budget=None, covariance=None):
        np = _np()
        df = _frame(historical_returns)
        n = df.shape[1]
        if n == 0:
            return np.array([])
        cov = np.asarray(covariance if covariance is not None else df.cov(), dtype=float)
        b = np.asarray(budget, dtype=float) if budget is not None else np.full(n, 1.0 / n)
        x0 = np.full(n, 1.0 / n)
        if not np.all(np.isfinite(cov)):
            return x0
        # One weight at a time, each at its exact optimum given the others, until nothing moves.
        lo, hi = self.minimum_weight, min(self.maximum_weight, 1e6)
        var = np.diag(cov)
        w = np.clip(np.sqrt(b / np.where(var > 0, var, 1.0)), lo, hi)
        for _ in range(2000):
            before = w.copy()
            for i in range(n):
                rest = cov[i] @ w - var[i] * w[i]
                if var[i] > 0:
                    x = (np.sqrt(rest * rest + 4.0 * var[i] * b[i]) - rest) / (2.0 * var[i])
                else:                              # it never moved
                    x = b[i] / rest if rest > 0 else hi
                w[i] = min(max(x, lo), hi)
            if np.max(np.abs(w - before)) <= 1e-12 * np.max(np.abs(w)):
                break
        s = np.sum(w)
        return w / s if s > 0 else x0

    Optimize = optimize


def _returns_frame(algorithm, symbols, lookback, period, resolution):
    """Rate of change over `lookback` daily bars of each symbol, the last `period` values complete at the
    algorithm's current time (the run's own bars; no look-ahead)."""
    import pandas as pd
    from ..enums import SecurityType
    cols = {}
    data = getattr(algorithm, '_data', None)
    now = algorithm.time
    for s in symbols:
        key = str(getattr(s, 'value', s)).upper()
        sec = algorithm.securities.get(key)
        sym = getattr(sec, 'symbol', s)
        st = getattr(sym, 'security_type', SecurityType.EQUITY)
        series = data.series(sym, st, getattr(sym, 'market', None)) if data is not None else None
        if series is None:
            continue
        n = series.count_known_at(now)
        lo = max(0, n - (period + lookback))
        closes = series.close[lo:n]
        dates = series.dates[lo:n]
        if len(closes) <= lookback:
            continue
        rets = [closes[i] / closes[i - lookback] - 1.0 for i in range(lookback, len(closes))]
        cols[key] = pd.Series(rets[-period:], index=pd.DatetimeIndex(dates[lookback:])[-period:])
    return pd.DataFrame(cols)


class _OptimizerPortfolioModel(EqualWeightingPortfolioConstructionModel):
    def __init__(self, rebalance=None, portfolio_bias=None, lookback=1, period=63, resolution=None,
                 optimizer=None):
        super().__init__(rebalance, portfolio_bias, resolution)
        self.lookback = int(lookback)
        self.period = int(period)
        self.resolution = resolution if resolution is not None else Resolution.DAILY
        self.optimizer = optimizer
        self._algorithm = None

    def create_targets(self, algorithm, insights):
        self._algorithm = algorithm
        return super().create_targets(algorithm, insights)

    def _weights(self, insights):
        symbols = list(dict.fromkeys(i.symbol for i in insights))
        returns = _returns_frame(self._algorithm, symbols, self.lookback, self.period, self.resolution)
        if returns.shape[1] == 0:
            return {}
        w = self.optimizer.optimize(returns, None, None)
        return dict(zip(returns.columns, list(w)))


class MeanVarianceOptimizationPortfolioConstructionModel(_OptimizerPortfolioModel):
    """LEAN MeanVarianceOptimizationPortfolioConstructionModel(rebalance, portfolio_bias, lookback,
    period, resolution, target_return, optimizer): the optimiser's weights for the active insights'
    securities (default MinimumVariancePortfolioOptimizer with the target return)."""

    def __init__(self, rebalance=None, portfolio_bias=None, lookback=1, period=63, resolution=None,
                 target_return=0.02, optimizer=None):
        from ..algorithm_imports import PortfolioBias as _PB
        bias = portfolio_bias if portfolio_bias is not None else _PB.LONG_SHORT
        lower = 0.0 if int(bias) == int(_PB.LONG) else -1.0
        upper = 0.0 if int(bias) == int(_PB.SHORT) else 1.0
        opt = optimizer or MinimumVariancePortfolioOptimizer(lower, upper, target_return)
        super().__init__(rebalance, bias, lookback, period, resolution, opt)

    def determine_target_percent(self, insights):
        out = {}
        if not insights:
            return out
        weights = self._weights(insights)
        bias = self._portfolio_bias
        for i in insights:
            w = float(weights.get(str(i.symbol).upper(), 0.0) or 0.0)
            if bias is not None and int(bias) != 2:            # not LONG_SHORT: drop the wrong side
                sign = 1 if w > 0 else (-1 if w < 0 else 0)
                if (int(bias) == 0 and sign < 0) or (int(bias) == 1 and sign > 0):
                    w = 0.0
            out[i] = w
        return out


class RiskParityPortfolioConstructionModel(_OptimizerPortfolioModel):
    """LEAN RiskParityPortfolioConstructionModel(rebalance, portfolio_bias, lookback, period, resolution,
    optimizer): long-only risk-parity weights for the active insights' securities."""

    def __init__(self, rebalance=None, portfolio_bias=None, lookback=1, period=252, resolution=None,
                 optimizer=None):
        from ..algorithm_imports import PortfolioBias as _PB
        if portfolio_bias is not None and int(portfolio_bias) == int(_PB.SHORT):
            raise ValueError("Long position must be allowed in RiskParityPortfolioConstructionModel.")
        super().__init__(rebalance, portfolio_bias, lookback, period, resolution,
                         optimizer or RiskParityPortfolioOptimizer())

    def determine_target_percent(self, insights):
        if not insights:
            return {}
        weights = self._weights(insights)
        return {i: float(weights.get(str(i.symbol).upper(), 0.0) or 0.0) for i in insights}

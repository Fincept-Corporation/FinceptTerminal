# The portfolio optimisers against what defines their answers: no weights that keep the conditions
# do better. No other library is asked, scipy least of all: they must work without it.
import importlib.util
import os
import sys

import numpy as np
import pandas as pd
import pytest

from fincept_engine.framework.portfolio_construction import (MaximumSharpeRatioPortfolioOptimizer,
                                                             MinimumVariancePortfolioOptimizer,
                                                             RiskParityPortfolioOptimizer)


@pytest.fixture(autouse=True)
def without_scipy(monkeypatch):
    monkeypatch.setitem(sys.modules, 'scipy', None)
    monkeypatch.setitem(sys.modules, 'scipy.optimize', None)


def returns(n, bars=120, seed=1):
    rng = np.random.default_rng(seed)
    market = rng.normal(0, 0.01, (bars, 1))
    return pd.DataFrame(market * rng.uniform(0.3, 1.4, n) + rng.normal(0, rng.uniform(0.004, 0.02, n), (bars, n))
                        + rng.normal(0.0004, 0.0006, n))


def rivals(w, keep, lo, hi, count=4000, seed=2):
    """Portfolios near `w` within the bounds, for which every row of `keep` @ w stays as it is."""
    rng = np.random.default_rng(seed)
    keep = np.array(keep)
    away = np.eye(len(w)) - np.linalg.pinv(keep) @ keep
    for size in (0.3, 0.03, 0.003):
        for d in rng.normal(0, size, (count // 3, len(w))) @ away:
            if np.all(w + d >= lo) and np.all(w + d <= hi):
                yield w + d


@pytest.mark.parametrize('n,lo,hi', [(2, -1, 1), (5, -1, 1), (5, 0, 1), (8, 0, 0.3)])
def test_minimum_variance_has_the_least_variance_for_its_return(n, lo, hi):
    r = returns(n)
    cov, mu = np.asarray(r.cov()), np.asarray(r.mean())
    target = float(mu.mean())
    w = MinimumVariancePortfolioOptimizer(lo, hi, target).optimize(r)
    assert w.sum() == pytest.approx(1) and w @ mu == pytest.approx(target, abs=1e-12)
    assert w.min() >= lo - 1e-12 and w.max() <= hi + 1e-12
    others = [v @ cov @ v for v in rivals(w, [np.ones(n), mu], lo, hi)]
    assert n == 2 or len(others) > 20
    assert all(v >= w @ cov @ w * (1 - 1e-9) for v in others)


def test_a_return_out_of_reach_keeps_equal_weights():
    assert MinimumVariancePortfolioOptimizer(0, 1, 0.5).optimize(returns(4)) == pytest.approx([0.25] * 4)
    assert MaximumSharpeRatioPortfolioOptimizer(0, 1, 0.5).optimize(returns(4)) == pytest.approx([0.25] * 4)


@pytest.mark.parametrize('n,lo,hi', [(3, -1, 1), (6, 0, 1), (6, 0, 0.35)])
def test_no_portfolio_nearby_has_a_better_sharpe_ratio(n, lo, hi):
    r = returns(n, seed=5)
    r = r - r.mean() + np.linspace(0.0002, 0.0012, n)  # every one of them earns something
    cov, mu = np.asarray(r.cov()), np.asarray(r.mean())
    w = MaximumSharpeRatioPortfolioOptimizer(lo, hi).optimize(r)
    assert w.sum() == pytest.approx(1) and w.min() >= lo - 1e-12 and w.max() <= hi + 1e-12
    best = w @ mu / np.sqrt(w @ cov @ w)
    others = [v @ mu / np.sqrt(v @ cov @ v) for v in rivals(w, [np.ones(n)], lo, hi)]
    assert len(others) > 20 and max(others) <= best + 1e-9


@pytest.mark.parametrize('n', [2, 5, 12])
def test_risk_parity_gives_every_asset_the_same_risk(n):
    r = returns(n)
    cov = np.asarray(r.cov())
    w = RiskParityPortfolioOptimizer().optimize(r)
    risk = w * (cov @ w)
    assert w.sum() == pytest.approx(1) and w.min() > 0
    assert risk / risk.sum() == pytest.approx([1.0 / n] * n, abs=1e-10)


def test_kendall_tau_by_hand():
    path = os.path.join(os.path.dirname(__file__), '..', '..', 'alphas', 'GasAndCrudeOilEnergyCorrelationAlpha.py')
    spec = importlib.util.spec_from_file_location('gas_and_oil', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    tau = module.kendall_tau
    a = np.array([1.0, 2.0, 3.0, 4.0])
    assert tau(a, a) == pytest.approx(1) and tau(a, -a) == pytest.approx(-1)
    assert tau(a, np.array([1.0, 3.0, 2.0, 4.0])) == pytest.approx(4 / 6)              # one pair of six disagrees
    assert tau(a, np.array([1.0, 1.0, 2.0, 3.0])) == pytest.approx(5 / np.sqrt(6 * 5))  # one tie
    assert np.isnan(tau(a, np.ones(4)))

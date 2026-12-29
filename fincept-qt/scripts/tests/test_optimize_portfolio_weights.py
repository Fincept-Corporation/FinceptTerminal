"""Reference checks for optimize_portfolio_weights.py (run: python -m unittest discover -s <this dir>).

Every expected number is worked out by hand in the test that uses it. Uncorrelated assets have
closed forms: minimum volatility is w ~ 1/s^2, and the tangency (max-Sharpe) portfolio is
w ~ (m - rf)/s^2.
"""
import contextlib
import io
import json
import os
import sys
import unittest
from unittest import mock

import numpy as np
import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import optimize_portfolio_weights as opt  # noqa: E402
import portfolio_metrics as pm  # noqa: E402

N_DAYS = 252
# Zero-mean, mutually orthogonal +/-1 patterns: returns built on them have exactly the
# means and variances asked for, and no correlation.
PATTERNS = ([1, 1, -1, -1], [1, -1, 1, -1], [1, -1, -1, 1])


def exact_returns(names, annual_means, annual_vols):
    """252 daily returns whose sample mean x 252 and sample stdev x sqrt(252) are the inputs."""
    index = pd.bdate_range("2025-01-01", periods=N_DAYS)
    cols = {}
    for name, m, s, pattern in zip(names, annual_means, annual_vols, PATTERNS):
        wave = np.tile(pattern, N_DAYS // 4) * s / np.sqrt(N_DAYS) * np.sqrt((N_DAYS - 1) / N_DAYS)
        cols[name] = m / N_DAYS + wave
    return pd.DataFrame(cols, index=index)


def run_main(params, returns):
    """main() on `returns`; (parsed output, the arguments fetch_returns() received)."""
    seen = {}

    def fake_fetch(symbols, period="1y", base="USD", currencies=None, benchmark=""):
        seen.update(symbols=symbols, period=period, base=base, currencies=currencies, benchmark=benchmark)
        return returns, float(N_DAYS), []

    out = io.StringIO()
    with mock.patch.object(opt, "fetch_returns", fake_fetch), \
            mock.patch.object(sys, "argv", ["optimize_portfolio_weights.py"]), \
            mock.patch.object(sys, "stdin", io.StringIO(json.dumps(params))), contextlib.redirect_stdout(out):
        opt.main()
    return json.loads(out.getvalue()), seen


class MaxSharpeTest(unittest.TestCase):
    def test_tangency_of_two_uncorrelated_assets(self):
        # (10% - 2%)/0.04 = 2 and (6% - 2%)/0.01 = 4 -> weights 1/3 and 2/3.
        # Return 7.3333%, variance 0.04/9 + 0.01*4/9 = 0.0088889, Sharpe sqrt(0.4^2 + 0.4^2) = 0.565685.
        cov = np.diag([0.04, 0.01])
        r = opt.run_strategy("max_sharpe", np.array([0.10, 0.06]), cov, 2, rf=0.02)
        self.assertNotIn("fallback", r)
        np.testing.assert_allclose(r["weights"], [1 / 3, 2 / 3], atol=1e-4)
        self.assertAlmostEqual(r["return"], 0.22 / 3, places=5)
        self.assertAlmostEqual(r["sharpe"], 0.32 ** 0.5, places=6)

    def test_all_expected_returns_below_the_risk_free_rate(self):
        # -10 / -10 / -8 % with 20 / 60 / 15 % volatility: -0.14/0.60 is the "best" ratio, so a plain
        # maximiser puts everything into the 60 % asset. Minimum volatility instead:
        # 1/s^2 = 25, 2.77778, 44.44444 (sum 72.22222) -> 34.615 %, 3.846 %, 61.538 %.
        mu, vol = np.array([-0.10, -0.10, -0.08]), np.array([0.20, 0.60, 0.15])
        r = opt.run_strategy("max_sharpe", mu, np.diag(vol ** 2), 3, rf=0.04)
        self.assertEqual(r["fallback"], "min_volatility")
        self.assertAlmostEqual(r["best_return"], -0.08, places=9)
        np.testing.assert_allclose(r["weights"], [0.3461538, 0.0384615, 0.6153846], atol=2e-3)
        self.assertAlmostEqual(r["volatility"], 72.2222222 ** -0.5, places=5)

    def test_one_winner_among_losers(self):
        # Equal weights lose money (-18 % a year), one asset beats the rate: the answer is that
        # asset alone, not the riskiest loser. Sharpe (6 - 4)/10 = 0.2.
        r = opt.run_strategy("max_sharpe", np.array([-0.30, -0.30, 0.06]), np.diag([0.04, 0.64, 0.01]), 3, rf=0.04)
        self.assertNotIn("fallback", r)
        np.testing.assert_allclose(r["weights"], [0, 0, 1], atol=1e-6)
        self.assertAlmostEqual(r["sharpe"], 0.2, places=6)

    def test_best_reachable_return_honours_the_weight_cap(self):
        # Only A (6 %) beats the 4 % rate, but no position may exceed 40 %: the best mix is
        # 0.4*6 + 0.4*3 + 0.2*2 = 4.0 % exactly, which does not beat it.
        bounds = tuple((0.0, 0.4) for _ in range(3))
        r = opt.run_strategy("max_sharpe", np.array([0.06, 0.03, 0.02]), np.diag([0.04, 0.09, 0.01]), 3,
                             extra={"bounds": bounds}, rf=0.04)
        self.assertEqual(r["fallback"], "min_volatility")
        self.assertAlmostEqual(r["best_return"], 0.04, places=9)
        self.assertLessEqual(max(r["weights"]), 0.4 + 1e-9)

    def test_matches_an_independent_solution_on_random_books(self):
        # Max Sharpe, long only, is the scaled solution of: minimise y'Sy with (m - rf)'y = 1, y >= 0.
        from scipy.optimize import nnls
        rng = np.random.default_rng(7)
        checked = 0
        for _ in range(60):
            n = int(rng.integers(3, 8))
            a = rng.normal(size=(n + 3, n)) * rng.uniform(0.05, 0.3, n)
            cov = a.T @ a / (n + 3) + np.eye(n) * 1e-4
            mu = rng.normal(0.02, 0.10, n)
            rf = 0.03
            if mu.max() <= rf + 0.005:
                continue
            # KKT of that problem: the non-negative least-squares fit of L'y to L^-1 (m - rf).
            chol = np.linalg.cholesky(cov)
            y, _ = nnls(chol.T, np.linalg.solve(chol, mu - rf))
            best = y / y.sum()
            best_sharpe = float((best @ mu - rf) / np.sqrt(best @ cov @ best))
            r = opt.run_strategy("max_sharpe", mu, cov, n, rf=rf)
            self.assertNotIn("fallback", r)
            self.assertLess(best_sharpe - r["sharpe"], 1e-4 * max(1.0, best_sharpe))
            checked += 1
        self.assertGreater(checked, 40)


class BlackLittermanTest(unittest.TestCase):
    COV = np.array([[0.0400, 0.0060, 0.0020], [0.0060, 0.0225, 0.0030], [0.0020, 0.0030, 0.0100]])

    def test_equilibrium_returns_make_the_current_mix_optimal(self):
        # With views equal to the prior the posterior is the prior, and the max-Sharpe portfolio on
        # it is today's mix - also with a risk-free rate that is not zero.
        w = np.array([0.5, 0.3, 0.2])
        rf = 0.05
        prior = rf + 2.5 * self.COV @ w
        pi, posterior, _ = opt.black_litterman_returns(prior, self.COV, w, rf, delta=2.5)
        np.testing.assert_allclose(pi, prior, atol=1e-12)
        np.testing.assert_allclose(posterior, prior, atol=1e-9)
        r = opt.run_strategy("black_litterman", prior, self.COV, 3, extra={"bl_returns": posterior}, rf=rf)
        np.testing.assert_allclose(r["weights"], w, atol=2e-3)

    def test_posterior_below_the_rate_falls_back(self):
        r = opt.run_strategy("black_litterman", np.zeros(3), self.COV, 3,
                             extra={"bl_returns": np.array([0.01, 0.02, 0.0])}, rf=0.05)
        self.assertEqual(r["fallback"], "min_volatility")
        low = opt.run_strategy("min_volatility", np.zeros(3), self.COV, 3, rf=0.05)
        np.testing.assert_allclose(r["weights"], low["weights"], atol=1e-6)


class MainTest(unittest.TestCase):
    NAMES = ["AAA", "BBB", "CCC"]
    FALLING = ([-0.10, -0.10, -0.08], [0.20, 0.60, 0.15])
    PARAMS = {"symbols": NAMES, "weights": [0.5, 0.25, 0.25], "method": "max_sharpe"}

    def test_falling_market_end_to_end(self):
        root, _ = run_main(dict(self.PARAMS, risk_free_rate=0.04, base_currency="EUR"),
                           exact_returns(self.NAMES, *self.FALLING))
        self.assertEqual(root["strategy"], "max_sharpe")
        self.assertEqual(root["strategy_used"], "min_volatility")
        self.assertAlmostEqual(root["weights"]["AAA"], 0.3461538, delta=2e-3)
        self.assertAlmostEqual(root["weights"]["BBB"], 0.0384615, delta=2e-3)
        self.assertAlmostEqual(root["weights"]["CCC"], 0.6153846, delta=2e-3)
        self.assertEqual(root["comparison"]["max_sharpe"]["fallback"], "min_volatility")
        self.assertNotIn("fallback", root["comparison"]["min_volatility"])
        self.assertTrue(any("-8.00%" in w and "4.00%" in w for w in root["warnings"]), root["warnings"])
        # No frontier point has a positive Sharpe ratio, so there is no max-Sharpe point to mark.
        self.assertTrue(root["frontier"])
        self.assertTrue(all(p["sharpe"] is None or p["sharpe"] < 0 for p in root["frontier"]))

    def test_unknown_rate_and_currency_are_said(self):
        returns = exact_returns(self.NAMES, [0.10, 0.12, 0.06], [0.20, 0.30, 0.10])
        root, seen = run_main(dict(self.PARAMS), returns)
        self.assertEqual(root["risk_free_rate"], 0.0)
        self.assertFalse(root["risk_free_known"])
        self.assertTrue(any("risk-free rate" in w and "0%" in w for w in root["warnings"]))
        self.assertEqual(seen["base"], "USD")
        self.assertTrue(any("base currency" in w and "US dollars" in w for w in root["warnings"]))
        # Tangency at rf = 0: 0.10/0.04 = 2.5, 0.12/0.09 = 1.3333, 0.06/0.01 = 6 -> 25.424 / 13.559 / 61.017 %.
        self.assertAlmostEqual(root["weights"]["AAA"], 2.5 / 9.833333, delta=1e-3)
        self.assertAlmostEqual(root["weights"]["CCC"], 6.0 / 9.833333, delta=1e-3)

    def test_portfolio_context_reaches_the_download(self):
        returns = exact_returns(self.NAMES, [0.10, 0.12, 0.06], [0.20, 0.30, 0.10])
        root, seen = run_main(dict(self.PARAMS, risk_free_rate=0.065, base_currency="INR", benchmark="^NSEI",
                                   currencies={"AAA": "USD", "BBB": "GBp"}, periods_per_year=248), returns)
        self.assertEqual(seen["base"], "INR")
        self.assertEqual(seen["currencies"], {"AAA": "USD", "BBB": "GBp"})
        self.assertEqual(seen["benchmark"], "^NSEI")
        self.assertEqual(root["base_currency"], "INR")
        self.assertEqual(root["periods_per_year"], 248)
        self.assertTrue(root["risk_free_known"])
        self.assertEqual(root["warnings"], [])

    def test_bad_rate_is_refused(self):
        for bad in ("abc", 4.0, float("nan")):
            root, _ = run_main(dict(self.PARAMS, risk_free_rate=bad), exact_returns(self.NAMES, *self.FALLING))
            self.assertIn("risk_free_rate", root["error"])

    def test_black_litterman_compares_like_with_like(self):
        returns = exact_returns(self.NAMES, [0.10, 0.12, 0.06], [0.20, 0.30, 0.10])
        root, _ = run_main(dict(self.PARAMS, method="b-l_model", risk_free_rate=0.02, base_currency="USD"), returns)
        w = {"AAA": 0.5, "BBB": 0.25, "CCC": 0.25}
        on_posterior = sum(w[s] * root["posterior_returns"][s] for s in w)
        self.assertAlmostEqual(root["current_on_result_returns"]["return"], on_posterior, places=9)
        self.assertAlmostEqual(root["current"]["return"], 0.5 * 0.10 + 0.25 * 0.12 + 0.25 * 0.06, places=9)


class CurrencyTest(unittest.TestCase):
    def test_a_foreign_stock_carries_its_currency(self):
        # A US stock that does not move, while a dollar gets 0.1 % dearer in rupees every day:
        # the rupee investor earns 0.1 % a day, the dollar investor nothing.
        index = pd.bdate_range("2025-01-01", periods=60)
        rupees = 80.0 * 1.001 ** np.arange(len(index))
        frame = pd.DataFrame({
            ("AAPL", "Close"): np.full(len(index), 200.0),
            ("^NSEI", "Close"): 20000.0 + np.arange(len(index)),
            ("SPY", "Close"): 500.0 + np.arange(len(index)),
            ("USDINR=X", "Close"): rupees,
        }, index=index)
        with mock.patch.object(pm, "download", lambda tickers, **kw: frame[[c for c in frame if c[0] in tickers]]):
            inr, _, _ = opt.fetch_returns(["AAPL"], "1y", "INR", {"AAPL": "USD"}, "^NSEI")
            usd, _, _ = opt.fetch_returns(["AAPL"], "1y", "USD", {"AAPL": "USD"}, "SPY")
        np.testing.assert_allclose(inr["AAPL"].values, 0.001, atol=1e-12)
        np.testing.assert_allclose(usd["AAPL"].values, 0.0, atol=1e-12)


if __name__ == "__main__":
    unittest.main()

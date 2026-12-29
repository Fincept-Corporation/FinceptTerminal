"""AI Quant Lab statistics (run: python -m unittest discover -s <this dir>).

Expected numbers are worked out by hand in the test that uses them; where a statistic must not
reward chance, the test feeds it noise.
"""
import contextlib
import importlib.util
import io
import json
import os
import sys
import unittest
from unittest import mock

import numpy as np
import pandas as pd

from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, ".."))
for folder in (SCRIPTS, os.path.join(SCRIPTS, "ai_quant_lab")):
    sys.path.insert(0, folder)

import qlib_evaluation  # noqa: E402
import qlib_portfolio_opt  # noqa: E402
import qlib_reporting  # noqa: E402
import qlib_strategy  # noqa: E402


def run_cli(module, command, params):
    """The module's command line as the terminal calls it; returns the JSON it prints."""
    out = io.StringIO()
    argv = [module.__name__ + ".py", command, json.dumps(params)]
    with mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(out):
        try:
            module.main()
        except SystemExit:
            pass
    return json.loads(out.getvalue())


class BlackLitterman(unittest.TestCase):
    """Two assets, half the market each, delta 2.5, risk-free 2%.

    Uncorrelated variances 0.04 and 0.09: the equilibrium is
    0.02 + 2.5 * (0.5 * 0.04, 0.5 * 0.09) = (7%, 13.25%).
    """
    COV = [[0.04, 0.0], [0.0, 0.09]]

    def solve(self, views, confidences, cov=None):
        names = ["A", "B"]
        out = qlib_portfolio_opt.PortfolioOptimizationService().black_litterman(
            market_caps=pd.Series([100.0, 100.0], index=names),
            cov_matrix=pd.DataFrame(cov or self.COV, index=names, columns=names),
            views=views, view_confidences=confidences, risk_free_rate=0.02)
        self.assertTrue(out["success"], out)
        return out

    def test_equilibrium_is_a_total_return(self):
        eq = self.solve({}, {})["equilibrium_returns"]
        self.assertAlmostEqual(eq["A"], 0.07, places=12)
        self.assertAlmostEqual(eq["B"], 0.1325, places=12)

    def test_confidence_is_the_share_of_the_way_to_the_view(self):
        for c in (0.1, 0.25, 0.6, 0.9, 0.999):
            post = self.solve({"A": 0.12}, {"A": c})["posterior_returns"]
            self.assertAlmostEqual(post["A"], 0.07 + c * (0.12 - 0.07), places=12)
            self.assertAlmostEqual(post["B"], 0.1325, places=12)

    def test_zero_confidence_changes_nothing(self):
        without, ignored = self.solve({}, {}), self.solve({"A": 0.50, "B": -0.30}, {"A": 0, "B": 0})
        self.assertEqual(ignored["posterior_returns"], without["posterior_returns"])
        self.assertEqual(ignored["weights"], without["weights"])
        self.assertEqual(ignored["views_incorporated"], 0)
        self.assertEqual(without["posterior_returns"], without["equilibrium_returns"])

    def test_full_confidence_pins_the_estimate(self):
        cov = [[0.04, 0.03], [0.03, 0.09]]
        post = self.solve({"A": 0.12, "B": 0.01}, {"A": 1, "B": 1}, cov)["posterior_returns"]
        self.assertAlmostEqual(post["A"], 0.12, places=12)
        self.assertAlmostEqual(post["B"], 0.01, places=12)

    def test_a_view_spreads_by_covariance(self):
        # Equilibrium of A: 0.02 + 2.5 * 0.5 * (0.04 + 0.03) = 0.1075. The view of 0.1475 at one
        # half moves it by 0.02, and B by cov/var = 0.75 of that.
        cov = [[0.04, 0.03], [0.03, 0.09]]
        out = self.solve({"A": 0.1475}, {"A": 0.5}, cov)
        self.assertAlmostEqual(out["posterior_returns"]["A"], 0.1275, places=12)
        self.assertAlmostEqual(out["posterior_returns"]["B"] - out["equilibrium_returns"]["B"], 0.015, places=12)

    def test_confidences_belong_to_their_asset_not_to_their_position(self):
        post = self.solve({"A": 0.12, "B": 0.0}, {"B": 0, "A": 1})["posterior_returns"]
        self.assertAlmostEqual(post["A"], 0.12, places=12)
        self.assertAlmostEqual(post["B"], 0.1325, places=12)

    def test_a_bad_view_is_refused(self):
        base = {"market_caps": [1, 1], "cov_matrix": self.COV, "assets": ["A", "B"]}
        percent = run_cli(qlib_portfolio_opt, "black_litterman", {**base, "views": [0.1], "view_confidences": [80]})
        self.assertFalse(percent["success"])
        self.assertIn("between 0 and 1", percent["error"])
        stranger = run_cli(qlib_portfolio_opt, "black_litterman",
                           {**base, "views": {"C": 0.1}, "view_confidences": {"C": 0.5}})
        self.assertFalse(stranger["success"])
        self.assertIn("C", stranger["error"])

    def test_command_line(self):
        out = run_cli(qlib_portfolio_opt, "black_litterman",
                      {"market_caps": [1, 1], "cov_matrix": self.COV, "assets": ["A", "B"], "views": [0.12],
                       "view_confidences": [0.6], "risk_free_rate": 0.02})
        self.assertAlmostEqual(out["posterior_returns"]["A"], 0.10, places=12)
        self.assertEqual(out["risk_free_rate"], 0.02)


class Alpha(unittest.TestCase):
    def metrics(self, returns, benchmark, rf=0.02):
        out = qlib_strategy.StrategyService().calculate_portfolio_metrics(pd.Series(returns), pd.Series(benchmark), rf)
        self.assertTrue(out["success"], out)
        return out

    def test_a_copy_of_the_benchmark_has_none(self):
        rng = np.random.default_rng(3)
        for annual_vol in (0.05, 0.20, 0.60):
            r = rng.normal(0.08 / 252, annual_vol / np.sqrt(252), 1260)
            out = self.metrics(r, r)
            self.assertAlmostEqual(out["beta"], 1.0, places=12)
            self.assertAlmostEqual(out["alpha"], 0.0, places=12)  # was -0.02 and -0.18 at 20% and 60%

    def test_leverage_is_not_alpha(self):
        # Twice the benchmark, half of it borrowed at the risk-free rate.
        b = np.random.default_rng(4).normal(0.0004, 0.012, 756)
        out = self.metrics(2 * b - 0.02 / 252, b)
        self.assertAlmostEqual(out["beta"], 2.0, places=12)
        self.assertAlmostEqual(out["alpha"], 0.0, places=12)

    def test_a_steady_edge_is_alpha(self):
        b = np.random.default_rng(5).normal(0.0004, 0.012, 756)
        self.assertAlmostEqual(self.metrics(b + 0.0004, b)["alpha"], 0.0004 * 252, places=12)


class ExcessReturnAndAlpha(unittest.TestCase):
    """Quant Reporting, cumulative returns: what is above the benchmark is not yet alpha."""

    def report(self, returns, benchmark):
        return qlib_reporting.op_cumulative_returns({"returns": list(returns), "benchmark_returns": list(benchmark)})

    def test_twice_the_benchmark_has_an_excess_return_and_no_alpha(self):
        b = np.random.default_rng(6).normal(0.0008, 0.01, 504)
        out = self.report(2 * b, b)
        self.assertAlmostEqual(out["excess_return_pct"],
                               (np.prod(1 + 2 * b) - np.prod(1 + b)) * 100, places=9)
        self.assertGreater(out["excess_return_pct"], 10)  # the figure that was labelled ALPHA
        self.assertAlmostEqual(out["beta"], 2.0, places=12)
        self.assertAlmostEqual(out["alpha_pct"], 0.0, places=9)

    def test_a_steady_edge_by_hand(self):
        b = np.random.default_rng(7).normal(0.0, 0.01, 252)
        out = self.report(b + 0.0004, b)
        self.assertAlmostEqual(out["beta"], 1.0, places=12)
        self.assertAlmostEqual(out["alpha_pct"], 0.04 * 252, places=9)  # 0.04% a day

    def test_a_flat_benchmark_leaves_both_open(self):
        out = self.report([0.01, -0.01, 0.02, 0.0, 0.01], [0.0] * 5)
        self.assertIsNone(out["beta"])
        self.assertIsNone(out["alpha_pct"])


class Sortino(unittest.TestCase):
    """Returns +1%, -1%, +2%, -1%: the shortfalls below 0 are 0, 1%, 0, 1%, so the downside
    deviation is sqrt(2 * 0.0001 / 4) = 0.7071% a day. Both losses are equal: their spread is 0."""
    RETURNS = [0.01, -0.01, 0.02, -0.01]

    def test_downside_deviation_by_hand(self):
        daily = np.sqrt(2 * 0.0001 / 4)
        self.assertAlmostEqual(qlib_evaluation.downside_deviation(self.RETURNS), daily * np.sqrt(252), places=12)
        self.assertAlmostEqual(qlib_evaluation.downside_deviation(self.RETURNS, periods=1), daily, places=12)
        self.assertAlmostEqual(qlib_evaluation.downside_deviation([0.0, 0.02], 0.01, 1), np.sqrt(0.0001 / 2), places=12)
        self.assertEqual(qlib_evaluation.downside_deviation([0.01, 0.0]), 0.0)
        self.assertEqual(qlib_evaluation.downside_deviation([]), 0.0)

    def test_losing_more_often_is_worse(self):
        """The same losses on one day in four or on one in two, the same mean: the spread of the
        losing days is equal, the downside deviation is sqrt(2) times as large."""
        losses = -np.abs(np.random.default_rng(8).normal(0.01, 0.002, 100))
        rare = np.r_[np.full(300, 0.004), losses]
        often = np.r_[np.full(100, (200 * rare.mean() - losses.sum()) / 100), losses]
        self.assertAlmostEqual(np.mean(rare), np.mean(often), places=12)
        self.assertAlmostEqual(qlib_evaluation.downside_deviation(often) / qlib_evaluation.downside_deviation(rare),
                               np.sqrt(2), places=12)

    def test_strategy_metrics(self):
        service = qlib_strategy.StrategyService()
        out = service.calculate_portfolio_metrics(pd.Series(self.RETURNS), risk_free_rate=0.0)
        self.assertAlmostEqual(out["sortino_ratio"],
                               out["annual_return"] / qlib_evaluation.downside_deviation(self.RETURNS), places=9)
        self.assertIsNone(service.calculate_portfolio_metrics(pd.Series([0.01, 0.02, 0.01]),
                                                              risk_free_rate=0.0)["sortino_ratio"])

    def test_a_ratio_without_a_denominator_is_not_zero(self):
        metrics = qlib_strategy.StrategyService().calculate_portfolio_metrics
        never_fell = metrics(pd.Series([0.01, 0.02, 0.01]), pd.Series([0.01, 0.02, 0.01]))
        self.assertIsNone(never_fell["calmar_ratio"])
        self.assertIsNone(never_fell["information_ratio"])  # a copy of its benchmark
        self.assertEqual(never_fell["n_observations"], 3)
        constant = metrics(pd.Series([0.01] * 4), pd.Series([0.0] * 4))
        for key in ("sharpe_ratio", "beta", "alpha"):
            self.assertIsNone(constant[key], key)

    def test_gs_risk_report(self):
        with mock.patch.object(sys, "path", [os.path.join(SCRIPTS, "Analytics", "gs_quant_wrapper"), *sys.path]):
            from risk_analytics import RiskAnalytics, RiskConfig
            risk = RiskAnalytics(RiskConfig())
        self.assertAlmostEqual(risk._calculate_sortino(pd.Series(self.RETURNS)),
                               0.0025 * 252 / qlib_evaluation.downside_deviation(self.RETURNS), places=9)
        self.assertIsNone(risk._calculate_sortino(pd.Series([0.01, 0.02])))
        self.assertIsNone(risk._calculate_calmar(pd.Series([0.01, 0.02])))


class TimeGreeks(unittest.TestCase):
    """What a day of time passing does to an option: all of them must point the same way in time."""

    def test_against_the_next_day(self):
        with mock.patch.object(sys, "path", [os.path.join(SCRIPTS, "Analytics", "gs_quant_wrapper"),
                                             os.path.join(SCRIPTS, "Analytics"), *sys.path]):
            import gs_quant_service

            def greeks(spot, years, kind):
                return gs_quant_service.op_greeks({"spot": spot, "strike": 100, "expiry": years, "rate": 0.05,
                                                   "vol": 0.27, "dividend_yield": 0.02, "option_type": kind})["greeks"]

            step = 0.01 / 365  # a hundredth of a day
            for spot in (85, 100, 105, 120):
                for kind in ("call", "put"):
                    now, later = greeks(spot, 0.4, kind), greeks(spot, 0.4 - step, kind)
                    for name, moved in (("delta", "charm"), ("vega", "veta"), ("gamma", "color")):
                        with self.subTest(spot=spot, kind=kind, greek=moved):
                            change = (later[name] - now[name]) / 0.01
                            self.assertAlmostEqual(now[moved] / change, 1.0, places=2)


class Rsi(unittest.TestCase):
    """One RSI everywhere: Wilder's, at any price level."""

    def setUp(self):
        paths = [os.path.join(SCRIPTS, "vision_quant"), os.path.join(SCRIPTS, "Analytics", "technical_analysis")]
        with mock.patch.object(sys, "path", [*paths, *sys.path]):
            from momentum_indicators import wilder_rsi as chart_rsi
            from utils import wilder_rsi
        self.addCleanup(sys.modules.pop, "utils", None)  # a name other folders use as well
        self.vision, self.chart = wilder_rsi, chart_rsi
        self.close = 100 * np.exp(np.cumsum(np.random.default_rng(1).normal(0, 0.02, 400)))

    def test_the_vision_strategy_reads_the_rsi_of_the_chart(self):
        np.testing.assert_allclose(self.vision(self.close)[14:], self.chart(self.close).to_numpy()[14:], atol=1e-9)

    def test_a_cheap_coin(self):
        for rsi in (self.vision, self.chart):
            np.testing.assert_allclose(np.asarray(rsi(self.close * 5e-12))[14:], np.asarray(rsi(self.close))[14:],
                                       atol=1e-6)

    def test_edges(self):
        self.assertEqual(self.vision(np.full(40, 50.0))[-1], 50.0)  # it was 0: "oversold"
        self.assertEqual(self.vision(np.arange(1.0, 41.0))[-1], 100.0)
        self.assertEqual(self.vision(np.arange(40.0, 0.0, -1.0))[-1], 0.0)
        self.assertEqual(list(self.vision(np.arange(5.0))), [50.0] * 5)


class MoreThanChance(unittest.TestCase):
    """beats_by_more_than_chance: the rule behind every BEATS BASELINE."""
    judge = staticmethod(qlib_evaluation.beats_by_more_than_chance)

    @staticmethod
    def gains_of_noise(rng, models, horizon=5, rows=250, edge=0.0):
        """`horizon`-day returns of independent days, `models` slow-moving forecasts around the mean
        (what a fitted model gives) and the gain of the best of them over that mean."""
        days = rng.normal(0.0003, 0.015, rows + horizon + 99)
        y = np.convolve(days, np.ones(horizon), "valid")[:rows + 100]
        best = None
        for _ in range(models):
            z = np.convolve(rng.normal(size=rows + 139), np.ones(40) / np.sqrt(40), "valid")
            forecast = y[:100].mean() + 0.12 * y.std() * z + edge * (y - y.mean())
            gain = (y[100:] - y[:100].mean()) ** 2 - (y[100:] - forecast[100:]) ** 2
            best = gain if best is None or gain.mean() > best.mean() else best
        return best

    def test_noise(self):
        rng, any_excess, passed = np.random.default_rng(41), 0, 0
        for _ in range(400):
            g = self.gains_of_noise(rng, models=4)
            any_excess += g.mean() > 0
            passed += self.judge(g, horizon=5, tried=4)["better"]
        self.assertGreater(any_excess, 240)  # what used to be called BEATS BASELINE
        self.assertLessEqual(passed, 28)     # 5% of 400 is 20

    def test_a_real_edge_is_seen(self):
        rng = np.random.default_rng(42)
        seen = sum(self.judge(self.gains_of_noise(rng, models=4, edge=0.15), 5, 4)["better"] for _ in range(100))
        self.assertGreater(seen, 95)

    def test_without_overlap_it_is_the_t_test(self):
        from scipy import stats
        g = np.random.default_rng(43).normal(0.1, 1.0, 120)
        alone = self.judge(g)["p_value"]
        self.assertAlmostEqual(alone, stats.ttest_1samp(g, 0, alternative="greater").pvalue, places=12)
        self.assertAlmostEqual(self.judge(g, tried=3)["p_value"], min(1.0, 3 * alone), places=12)

    def test_overlap_makes_it_harder(self):
        g = np.convolve(np.random.default_rng(44).normal(0.12, 1.0, 254), np.ones(5) / 5, "valid")
        self.assertLess(self.judge(g, horizon=1)["p_value"], self.judge(g, horizon=5)["p_value"])

    def test_too_few_rows_to_tell(self):
        for rows, horizon in ((9, 1), (49, 5), (199, 20), (0, 1)):
            out = self.judge(np.ones(rows), horizon)
            self.assertIsNone(out["p_value"])
            self.assertFalse(out["better"])
            self.assertEqual(out["rows_needed"], 10 * horizon)

    def test_edges(self):
        self.assertTrue(self.judge(np.full(30, 0.5))["better"])
        self.assertFalse(self.judge(np.full(30, -0.5))["better"])
        self.assertFalse(self.judge(np.zeros(30))["better"])
        self.assertIsNone(self.judge(np.r_[np.ones(30), np.nan])["p_value"])


@unittest.skipUnless(importlib.util.find_spec("sklearn"), "scikit-learn is not installed")
class ModelSelection(unittest.TestCase):
    """The lab's own commands on a dataset nothing predicts, and on one that something does."""
    HORIZON = 5

    def manager(self, seed, edge):
        import qlib_meta_learning
        rng = np.random.default_rng(seed)
        rows = 750
        features = np.stack([np.convolve(rng.normal(size=rows + 9), np.ones(10) / np.sqrt(10), "valid")
                             for _ in range(4)], axis=1)
        days = rng.normal(0.0003, 0.012, rows + self.HORIZON - 1)
        y = np.convolve(days, np.ones(self.HORIZON), "valid") + edge * features[:, 0]
        cut = 500
        info = {"horizon": self.HORIZON, "ticker": "TEST", "start_date": "", "end_date": "", "target": "",
                "task_type": "regression", "bars": rows, "train_period": [], "test_period": [], "source": "test"}

        class InMemory(qlib_meta_learning.MetaLearningManager):
            def __init__(self):
                self.trained_models, self.evaluation_results, self.datasets = {}, {}, {}
                self.best_model_id = self.load_warning = None
                self.CACHE_DIR = Path("not-written")

            def _save_state(self):
                pass

            def _dataset(self, spec):
                up = spec["task_type"] == "classification"
                label = (y > 0).astype(int) if up else y
                ds = {"X_train": features[:cut - 5], "y_train": label[:cut - 5], "X_test": features[cut:],
                      "y_test": label[cut:], "info": dict(info, task_type=spec["task_type"])}
                self.datasets["d"] = ds
                return dict(ds, id="d")

        def public(i):
            return dict(i)

        patcher = mock.patch.object(qlib_meta_learning, "_public_data", public)
        patcher.start()
        self.addCleanup(patcher.stop)
        return InMemory()

    def test_noise_does_not_beat_the_baseline(self):
        praised = 0
        for seed in range(12):
            for task in ("regression", "classification"):
                out = self.manager(seed, 0.0).run_model_selection(["random_forest"], task, {"ticker": "TEST"})
                self.assertTrue(out["success"], out)
                self.assertEqual(out["baseline_test"]["horizon"], self.HORIZON)
                self.assertEqual(out["baseline_test"]["tried"], 1)
                praised += out["beats_baseline"]
        self.assertLessEqual(praised, 4)

    def test_a_predictable_return_does(self):
        for task in ("regression", "classification"):
            out = self.manager(1, 0.03).run_model_selection(["random_forest"], task, {"ticker": "TEST"})
            self.assertTrue(out["beats_baseline"], out["baseline_test"])

    def test_tuning_says_it_itself(self):
        out = self.manager(2, 0.0).hyperparameter_tuning(
            "random_forest", {"max_depth": [2, 3]}, "regression", "grid", {"ticker": "TEST"}, cv=3)
        self.assertTrue(out["success"], out)
        self.assertIs(out["beats_baseline"], out["baseline_test"]["better"])

    def test_an_ensemble_is_compared_with_its_best_member(self):
        m = self.manager(3, 0.03)
        first = m.run_model_selection(["random_forest"], "regression", {"ticker": "TEST"})["best_model_key"]
        # A second member without another library: the same trees, one level deep.
        from sklearn.ensemble import RandomForestRegressor
        ds = m._dataset({"task_type": "regression"})
        weak = RandomForestRegressor(n_estimators=20, max_depth=1, random_state=1).fit(ds["X_train"], ds["y_train"])
        import qlib_meta_learning
        pred, _ = qlib_meta_learning._predict(weak, "regression", ds["X_test"])
        m.trained_models["weak"] = weak
        m.evaluation_results["weak"] = {"model_id": "weak", "task_type": "regression", "dataset_id": "d",
                                        "metrics": qlib_meta_learning._metrics("regression", ds["y_test"], pred)}
        m.evaluation_results[first]["dataset_id"] = "d"
        out = m.create_ensemble([first, "weak"], "voting")
        self.assertTrue(out["success"], out)
        self.assertGreater(out["score"], out["best_member_score"])  # 0.370 to 0.355, and still:
        self.assertGreater(out["member_test"]["p_value"], 0.1)
        self.assertFalse(out["beats_best_member"])


def momentum_of_a_random_walk(rng, n):
    """The factor tab's default input: 20-day momentum of prices that nothing predicts."""
    r = rng.normal(0.0004, 0.015, n + 21)
    price = np.cumprod(1 + r)
    return price[20:-1] / price[:-21] - 1, r[21:]


class LongShortSharpe(unittest.TestCase):
    # Twenty days, five buckets of four. +1% on each day of the top bucket, -1% on each of the
    # bottom one, 0 in between: the strategy earns 1% on 8 days of 20.
    FACTOR = np.arange(20.0)
    RETURNS = np.r_[np.full(4, -0.01), np.zeros(12), np.full(4, 0.01)]
    # mean 0.004; variance (8 * 0.006^2 + 12 * 0.004^2) / 19
    SHARPE = 0.004 / np.sqrt((8 * 0.006 ** 2 + 12 * 0.004 ** 2) / 19) * np.sqrt(252)

    def quantiles(self, x, y):
        out = qlib_evaluation.EvaluationService()._quantiles_1d(pd.Series(x), pd.Series(y))
        self.assertTrue(out["success"], out)
        return out

    def test_by_hand(self):
        out = self.quantiles(self.FACTOR, self.RETURNS)
        self.assertAlmostEqual(out["long_short_sharpe"], self.SHARPE, places=9)
        self.assertAlmostEqual(out["long_short_mean_return"], 0.004, places=12)
        self.assertAlmostEqual(out["spread"], 0.02, places=12)
        self.assertEqual([out["quantile_stats"][f"Q{q}"]["mean_return"] for q in (1, 3, 5)], [-0.01, 0.0, 0.01])
        # Q5 alone: 1% on 4 days of 20
        alone = 0.002 / np.sqrt((4 * 0.008 ** 2 + 16 * 0.002 ** 2) / 19) * np.sqrt(252)
        self.assertAlmostEqual(out["quantile_stats"]["Q5"]["sharpe"], alone, places=9)

    def test_both_modules_agree(self):
        x, y = momentum_of_a_random_walk(np.random.default_rng(11), 250)
        report = qlib_reporting.op_factor_quantiles({"predictions": list(x), "returns": list(y)})
        self.assertAlmostEqual(report["long_short_sharpe_annualized"], self.quantiles(x, y)["long_short_sharpe"],
                               places=9)

    def test_noise_scatters_as_a_sharpe_ratio_must(self):
        """The annualised Sharpe of n days without skill has a standard error of sqrt(252 / n)."""
        rng, n = np.random.default_rng(12), 252
        found = [self.quantiles(rng.normal(size=n), rng.normal(0, 0.015, n))["long_short_sharpe"] for _ in range(600)]
        self.assertAlmostEqual(float(np.std(found)), 1.0, delta=0.12)  # it was 3.2


class FactorRating(unittest.TestCase):
    def rate(self, x, y):
        out = qlib_evaluation.EvaluationService().generate_evaluation_report("f", pd.Series(x), pd.Series(y))
        self.assertTrue(out["success"], out)
        return out["report"]

    def test_noise_is_not_rated_good(self):
        rng = np.random.default_rng(13)
        reports = [self.rate(*momentum_of_a_random_walk(rng, 252)) for _ in range(60)]
        good = sum(r["rating"] in ("Good", "Excellent") for r in reports)
        self.assertLessEqual(good, 7)  # it was every second one
        for r in reports:
            if r["ic_analysis"]["p_value"] >= 0.05:
                self.assertLess(r["overall_score"], 40)
                self.assertIn(r["rating"], ("Poor", "Very Poor"))

    def test_a_real_signal_keeps_its_rating(self):
        rng = np.random.default_rng(14)
        x = rng.normal(size=504)
        report = self.rate(x, 0.005 * x + rng.normal(0, 0.015, 504))
        self.assertIn(report["rating"], ("Good", "Excellent"))
        self.assertFalse(report["rating_limited"])

    def test_the_limit_is_reported(self):
        rng = np.random.default_rng(15)
        limited = [r for r in (self.rate(rng.normal(size=60), rng.normal(size=60)) for _ in range(40))
                   if r["rating_limited"]]
        self.assertTrue(limited)
        self.assertTrue(all(r["overall_score"] == 39.0 and r["rating"] == "Poor" for r in limited))


class ReportVerdicts(unittest.TestCase):
    def verdicts(self, x, y):
        data = {"predictions": list(x), "returns": list(y)}
        return (qlib_reporting.op_ic_analysis(data)["ic_verdict"],
                qlib_reporting.op_model_performance(data)["verdict"],
                qlib_reporting.op_factor_quantiles(data)["verdict"])

    def test_noise(self):
        rng, praised = np.random.default_rng(16), 0
        for _ in range(60):
            # Four per cent a day, so that a spread by chance is large
            found = self.verdicts(rng.normal(size=126), rng.normal(0, 0.04, 126))
            praised += sum(v != "NOT SIGNIFICANT" for v in found)
        self.assertLessEqual(praised / 180, 0.10)

    def test_a_real_signal(self):
        rng = np.random.default_rng(17)
        x = rng.normal(size=504)
        self.assertNotIn("NOT SIGNIFICANT", self.verdicts(x, 0.01 * x + rng.normal(0, 0.02, 504)))

    def test_a_constant_prediction_is_not_significant(self):
        y = np.random.default_rng(18).normal(0, 0.01, 60)
        out = qlib_reporting.op_model_performance({"predictions": [1.0] * 60, "returns": list(y)})
        self.assertEqual((out["pearson_ic"], out["pearson_p_value"]), (0.0, 1.0))
        self.assertEqual(out["verdict"], "NOT SIGNIFICANT")

    def test_without_scipy_the_p_values_are_close(self):
        rng = np.random.default_rng(19)
        x = rng.normal(size=200)
        y = 0.12 * x + rng.normal(size=200)
        exact, exact_mean = qlib_reporting._correlation(x, y), qlib_reporting._mean_p_value(y)
        with mock.patch.object(qlib_reporting, "SCIPY_OK", False):
            rough, rough_mean = qlib_reporting._correlation(x, y), qlib_reporting._mean_p_value(y)
        np.testing.assert_allclose(rough, exact, atol=0.005)
        self.assertAlmostEqual(rough_mean, exact_mean, delta=0.005)


class GsValueAtRisk(unittest.TestCase):
    def var(self, returns, confidence=0.95):
        with mock.patch.object(sys, "path", [os.path.join(SCRIPTS, "Analytics", "gs_quant_wrapper"), *sys.path]):
            import gs_quant_service
            return gs_quant_service.op_var_analysis(
                {"returns": list(returns), "position_value": 100.0, "confidence": confidence})

    def test_a_calm_past_does_not_put_cvar_below_var(self):
        """Four calm years before a wild one: the last year alone had a VaR above the whole period's CVaR."""
        rng = np.random.default_rng(31)
        out = self.var(np.r_[rng.normal(0, 0.004, 1008), rng.normal(0, 0.05, 252)])
        self.assertGreaterEqual(out["cvar"]["var_amount"], out["historical_var"]["var_amount"])
        self.assertEqual(out["n_observations"], 1260)

    def test_historical_var_by_hand(self):
        # -50 ... +50 basis points in steps of one, 101 days: the 5% quantile is -45 and the mean of
        # the six days at or below it is -47.5.
        out = self.var(np.arange(-50, 51) / 10000.0)
        self.assertAlmostEqual(out["historical_var"]["var_percentage"], -0.45, places=9)
        self.assertAlmostEqual(out["cvar"]["var_percentage"], -0.475, places=9)


@unittest.skipUnless(importlib.util.find_spec("sklearn"), "scikit-learn is not installed")
class PriceRegression(unittest.TestCase):
    """CFA Quant: a model of price levels is worth something only if it beats the last price."""

    def cfa(self, command, params):
        folder = os.path.join(SCRIPTS, "Analytics")
        with mock.patch.object(sys, "path", [folder, *sys.path]):
            import quant_analytics_cli
            return run_cli(quant_analytics_cli, command, params)

    def learn(self, prices, **more):
        out = self.cfa("supervised_learning", {"data": list(prices), "algorithms": ["ridge"], **more})
        self.assertTrue(out["success"], out)
        return out["result"]["value"]["ridge"], out["result"]["metadata"]

    def test_random_walks_have_a_high_r2_and_no_skill(self):
        rng, r2, praised = np.random.default_rng(21), [], 0
        for _ in range(60):
            model, meta = self.learn(100 * np.cumprod(1 + rng.normal(0.0003, 0.015, 252)))
            r2.append(model["r2_score"])
            praised += model["beats_baseline"]
        self.assertGreater(np.median(r2), 0.7)  # what the panel used to colour green
        self.assertLessEqual(praised, 4)

    def test_the_baseline_by_hand(self):
        # Ten steps of +1 and then -1 at the end of the test window. The last value is wrong by 1
        # every time: RMSE 1.
        prices = np.r_[np.arange(100.0, 160.0), np.arange(158.0, 148.0, -1.0)]
        model, meta = self.learn(prices, n_lags=2)
        self.assertAlmostEqual(meta["last_value_rmse"], 1.0, places=12)
        self.assertAlmostEqual(model["skill_vs_last_value"], 1.0 - model["mse"], places=12)

    def test_a_predictable_series_beats_the_last_value(self):
        rng = np.random.default_rng(22)
        r = np.zeros(756)
        for t in range(1, len(r)):
            r[t] = 0.6 * r[t - 1] + rng.normal(0, 0.01)
        model, _ = self.learn(100 * np.exp(np.cumsum(r)))
        self.assertGreater(model["skill_vs_last_value"], 0.15)
        self.assertTrue(model["beats_baseline"])

    def test_model_evaluation_compares_on_the_same_windows(self):
        rng, praised, behind = np.random.default_rng(23), 0, 0
        for _ in range(40):
            prices = 100 * np.cumprod(1 + rng.normal(0.0003, 0.015, 252))
            meta = self.cfa("model_evaluation", {"data": list(prices), "model_type": "ridge"})["result"]["metadata"]
            praised += meta["beats_baseline"]
            behind += meta["mean_cv_score"] < meta["last_value_cv_score"]
        self.assertLessEqual(praised, 3)
        self.assertGreater(behind, 30)  # five small folds: repeating the last value nearly always scores higher

    def test_a_classifier_of_coin_flips_does_not_beat_the_majority(self):
        rng, praised = np.random.default_rng(24), 0
        for _ in range(40):
            out = self.cfa("supervised_learning",
                           {"data": list(100 * np.cumprod(1 + rng.normal(0, 0.015, 252))), "algorithms": ["ridge"],
                            "problem_type": "classification"})
            praised += out["result"]["value"]["ridge"]["beats_baseline"]
        self.assertLessEqual(praised, 4)

    def test_the_best_of_five_has_had_five_chances(self):
        with mock.patch.object(sys, "path", [os.path.join(SCRIPTS, "Analytics"), *sys.path]):
            from quant.quant_modules_3042 import AdvancedQuantAnalyzer as Quant
        rng, once, all_five = np.random.default_rng(26), 0, 0
        for _ in range(600):
            gains = [rng.normal(0, 1, 60) for _ in range(5)]
            once += any(Quant._better_than_chance(g) for g in gains)
            all_five += any(Quant._better_than_chance(g, 5) for g in gains)
        self.assertGreater(once, 100)       # 23% of 600 is 136
        self.assertLessEqual(all_five, 45)  # 5% is 30

    def test_given_features_have_no_last_value(self):
        x = np.random.default_rng(25).normal(size=(60, 2))
        out = self.cfa("supervised_learning", {"X": x.tolist(), "y": (x @ [1.0, 2.0]).tolist(), "algorithms": ["ridge"]})
        self.assertNotIn("last_value_rmse", out["result"]["metadata"])
        self.assertNotIn("skill_vs_last_value", out["result"]["value"]["ridge"])


if __name__ == "__main__":
    unittest.main()

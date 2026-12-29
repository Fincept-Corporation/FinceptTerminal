"""Reference checks for ffn_analysis.py: the book and its benchmark are measured over the same days by the
same rules. Fixed prices, no network.

Run:  python -m pytest -q scripts/tests/test_ffn_analysis.py
"""
import math
import os
import statistics
import sys
import unittest
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import ffn_analysis as fa  # noqa: E402
import portfolio_metrics as pm  # noqa: E402

FIGURES = ("total_return", "cagr", "volatility", "sharpe", "sortino", "max_drawdown")


def wave(first, days, drift, swing, freq="B"):
    """A price that drifts by `drift` a day and swings around that by `swing`."""
    dates = pd.date_range(first, periods=days, freq=freq)
    price, out = 100.0, {}
    for i, d in enumerate(dates):
        price *= 1.0 + drift + swing * math.sin(i * 1.7)
        out[d] = price
    return pd.Series(out)


def run(closes, weights, bench="IDX", rf=0.04, ppy=None):
    frame = pd.DataFrame({(t, "Close"): s for t, s in closes.items()})
    with mock.patch.object(pm, "download", lambda *a, **k: frame), mock.patch.object(fa, "RISK_FREE_RATE", rf):
        return fa.compute_ffn(list(weights), weights, "1y", "USD", {t: "USD" for t in closes}, bench, ppy)


class SameRuleTest(unittest.TestCase):
    def test_a_book_that_is_the_benchmark_equals_it(self):
        idx = wave("2024-01-01", 262, 0.0006, 0.011)
        out = run({"IDX": idx, "AAA": idx.copy()}, {"AAA": 1.0}, ppy=252.0)
        for key in FIGURES:
            self.assertAlmostEqual(out["book"][key], out["benchmark"][key], places=12, msg=key)
        self.assertEqual(out["benchmark"]["symbol"], "IDX")

    def test_the_figures_themselves(self):
        idx = wave("2024-01-01", 262, 0.0006, 0.011)
        b = run({"IDX": idx, "AAA": idx.copy()}, {"AAA": 1.0}, ppy=252.0)["benchmark"]
        rets = [y / x - 1.0 for x, y in zip(idx.tolist(), idx.tolist()[1:])]
        rf_day = 1.04 ** (1 / 252) - 1
        sd = statistics.stdev(rets)
        self.assertAlmostEqual(b["sharpe"], (statistics.mean(rets) - rf_day) / sd * math.sqrt(252), places=9)
        # The return a year less the risk-free rate, over the volatility, is another number.
        self.assertGreater(abs(b["sharpe"] - (b["cagr"] - 0.04) / b["volatility"]), 0.005)
        self.assertAlmostEqual(b["volatility"], sd * math.sqrt(252), places=12)
        self.assertAlmostEqual(b["total_return"], idx.iloc[-1] / idx.iloc[0] - 1, places=12)
        days = (idx.index[-1] - idx.index[0]).days
        self.assertAlmostEqual(b["cagr"], (idx.iloc[-1] / idx.iloc[0]) ** (365.25 / days) - 1, places=12)

    # The same numbers as tst_portfolio_performance.cpp::a_level_is_measured_like_the_script: until a run has
    # landed the terminal computes the benchmark's figures itself.
    def test_the_numbers_of_the_terminal(self):
        level = pd.Series([100.0, 110.0, 99.0, 108.9],
                          index=pd.to_datetime(["2025-01-01", "2025-05-01", "2025-09-01", "2026-01-01"]))
        with mock.patch.object(fa, "RISK_FREE_RATE", 0.04060401):
            s = fa.level_stats(level, 4)
        self.assertAlmostEqual(s["total_return"], 0.089, places=12)
        self.assertAlmostEqual(s["volatility"], 2 * 0.11547005383792516, places=12)
        self.assertAlmostEqual(s["sharpe"], 0.4041451884327381, places=12)
        self.assertAlmostEqual(s["max_drawdown"], -0.10, places=12)
        self.assertAlmostEqual(s["cagr"], 1.089 ** (365.25 / 365) - 1, places=12)

    def test_a_loss_on_the_first_day_is_a_drawdown(self):
        days = pd.bdate_range("2024-01-01", periods=40)
        price = pd.Series([100.0, 90.0] + [90.0 + 0.1 * i for i in range(38)], index=days)
        out = run({"IDX": wave("2024-01-01", 40, 0.0, 0.01), "AAA": price}, {"AAA": 1.0})
        self.assertAlmostEqual(out["book"]["max_drawdown"], -0.10, places=12)
        self.assertIsNone(out["book"]["cagr"])  # two months are not a year

    def test_both_start_when_the_youngest_holding_does(self):
        idx = wave("2024-01-01", 262, 0.0006, 0.011)
        young = wave("2024-06-03", 152, 0.001, 0.02)
        out = run({"IDX": idx, "AAA": wave("2024-01-01", 262, 0.0002, 0.01), "NEW": young}, {"AAA": 0.5, "NEW": 0.5})
        self.assertEqual(out["meta"]["start"], "2024-06-03")
        self.assertAlmostEqual(out["benchmark"]["total_return"], idx.iloc[-1] / idx["2024-06-03"] - 1, places=12)

    def test_weekend_moves_belong_to_the_next_trading_day(self):
        coin = wave("2024-01-01", 366, 0.0005, 0.02, freq="D")
        idx = wave("2024-01-01", 262, 0.0006, 0.011)
        out = run({"IDX": idx, "BTC-USD": coin}, {"BTC-USD": 1.0}, ppy=252.0)
        on_days = coin.reindex(idx.index)  # what the coin did from one trading day to the next
        rets = (on_days / on_days.shift(1) - 1.0).dropna().tolist()
        self.assertAlmostEqual(out["book"]["volatility"], statistics.stdev(rets) * math.sqrt(252), places=9)
        self.assertAlmostEqual(out["book"]["total_return"], on_days.iloc[-1] / on_days.iloc[0] - 1, places=9)

    def test_a_holiday_of_the_book_is_a_day_without_a_move(self):
        idx = wave("2024-01-01", 262, 0.0006, 0.011)
        closed = idx.index[[40, 41, 90, 150, 200]]
        home = wave("2024-01-01", 262, 0.0002, 0.01).drop(closed)
        out = run({"IDX": idx, "AAA": home}, {"AAA": 1.0}, ppy=252.0)
        rets = home.reindex(idx.index).ffill().pct_change().dropna().tolist()  # 0 while closed
        self.assertEqual(len(rets), 261)
        self.assertAlmostEqual(out["book"]["volatility"], statistics.stdev(rets) * math.sqrt(252), places=9)

    def test_no_benchmark_history(self):
        out = run({"IDX": wave("2024-09-02", 80, 0.0, 0.01), "AAA": wave("2024-01-01", 262, 0.0002, 0.01)}, {"AAA": 1.0})
        self.assertNotIn("benchmark", out)
        self.assertIsNotNone(out["book"]["sharpe"])
        self.assertTrue(any("no comparison" in w for w in out["meta"]["warnings"]))


if __name__ == "__main__":
    unittest.main()

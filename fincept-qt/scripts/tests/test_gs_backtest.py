"""The simple backtests and yearly figures of the GS Quant and Reporting views, on hand-worked series
(run: python -m unittest discover -s <this dir>)."""
import os
import sys
import unittest

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, ".."))
sys.path[:0] = [os.path.join(SCRIPTS, "Analytics", "gs_quant_wrapper"), os.path.join(SCRIPTS, "Analytics"),
                os.path.join(SCRIPTS, "ai_quant_lab"), SCRIPTS]

import gs_quant_service as gs  # noqa: E402
import qlib_reporting as reporting  # noqa: E402


class WinRate(unittest.TestCase):
    def test_it_counts_trades_not_days(self):
        # Bands of 3 days: bought at 80 and sold at 130, bought at 70 and still held at 60. One of two trades won.
        prices = pd.DataFrame({"X": [100.0, 101, 99, 100, 80, 82, 81, 130, 131, 129, 130, 70, 60, 60]},
                              index=pd.bdate_range("2025-01-01", periods=14))
        _, orders, trips = gs._bt_mean_reversion(prices, 1000.0, 0.0, 3)
        self.assertEqual([p > 0 for p in trips], [True, False], (orders, trips))
        self.assertAlmostEqual(trips[0], 1000 * 130 / 80 - 1000)

    def test_buy_and_hold_is_one_trade(self):
        up = {"strategy": "buy_and_hold", "prices": [100 + i * (-1) ** i for i in range(41)]}  # ends at 140
        metrics = gs.op_backtest(up)["metrics"]
        self.assertEqual(metrics["win_rate_pct"], 100.0)

    def test_rebalancing_has_no_round_trips(self):
        metrics = gs.op_backtest({"strategy": "rebalancing", "prices": list(range(100, 160))})["metrics"]
        self.assertIsNone(metrics["win_rate_pct"])


class DaysOfAYear(unittest.TestCase):
    def test_a_coin_that_doubles_in_365_days(self):
        moves = [2 ** (1 / 365) - 1] * 365
        out = reporting.op_cumulative_returns({"returns": moves, "periods_per_year": 365})
        self.assertAlmostEqual(out["annualized_return"], 1.0, places=9)
        wobble = [0.02, -0.01] * 60
        year = gs.op_risk_metrics({"returns": wobble})["volatility_annualized"]
        self.assertAlmostEqual(gs.op_risk_metrics({"returns": wobble, "periods_per_year": 365})["volatility_annualized"],
                               year * (365 / 252) ** 0.5, places=12)

    def test_a_fall_from_the_first_day_counts(self):
        falling = [-0.05, -0.04, -0.03, -0.02] + [0.001] * 30
        bottom = 0.95 * 0.96 * 0.97 * 0.98 - 1
        self.assertAlmostEqual(gs.op_risk_metrics({"returns": falling})["max_drawdown"], bottom, places=12)
        self.assertAlmostEqual(reporting.op_risk_report({"returns": falling})["max_drawdown_pct"], bottom * 100, places=9)


if __name__ == "__main__":
    unittest.main()

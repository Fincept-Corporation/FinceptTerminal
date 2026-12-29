"""Holdings that trade on different days, and other hand-worked portfolio figures
(run: python -m unittest discover -s <this dir>). No network: the price download is replaced."""
import os
import sys
import unittest
from unittest import mock

import numpy as np
import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, ".."))
sys.path.insert(0, SCRIPTS)
sys.path.insert(0, os.path.join(SCRIPTS, "Analytics", "fixedIncome"))

import optimize_portfolio_weights as opt  # noqa: E402
import portfolio_metrics as pm  # noqa: E402
import quantstats_analysis as qs  # noqa: E402

EVERY_DAY = pd.date_range("2024-01-01", "2025-12-31")
WEEKDAYS = pd.bdate_range("2024-01-01", "2025-12-31")


def market(true_beta=1.5):
    """A share, an index and a coin that moves `true_beta` times the index, weekends included."""
    rng = np.random.default_rng(7)
    index_daily = pd.Series(rng.normal(0.0006, 0.010, len(EVERY_DAY)), index=EVERY_DAY)
    coin = 100 * (1 + true_beta * index_daily).cumprod()
    index = (100 * (1 + index_daily).cumprod())[WEEKDAYS]  # the weekend's move shows on Monday
    share = pd.Series(100 * np.cumprod(1 + rng.normal(0.0008, 0.012, len(WEEKDAYS))), index=WEEKDAYS)
    return {"SPY": index, "COIN-USD": coin, "SHARE": share}


def fake_download(prices):
    def download(tickers, **_):
        cols = {("Close", t): prices[t] for t in tickers if t in prices}
        return pd.DataFrame(cols).sort_index()
    return download


class MixedCalendars(unittest.TestCase):
    def setUp(self):
        self.prices = market()
        patcher = mock.patch.object(pm, "download", fake_download(self.prices))
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_the_optimiser_annualises_every_holding_on_its_own_moves(self):
        rets, ppy, _ = opt.fetch_returns(["COIN-USD", "SHARE"], "2y", benchmark="SPY")
        years = (WEEKDAYS[-1] - WEEKDAYS[0]).days / 365.25
        for symbol in ("COIN-USD", "SHARE"):
            close = self.prices[symbol]
            grown = np.log(close.loc[WEEKDAYS[-1]] / close.loc[WEEKDAYS[0]]) / years
            self.assertAlmostEqual(np.log1p(rets[symbol]).mean() * ppy, grown, delta=0.01, msg=symbol)
        self.assertAlmostEqual(rets["SHARE"].std() * ppy ** 0.5, 0.012 * 252 ** 0.5, delta=0.02)
        self.assertAlmostEqual(rets["COIN-USD"].std() * ppy ** 0.5, 1.5 * 0.010 * 365 ** 0.5, delta=0.03)

    def test_a_coin_has_the_same_beta_alone_and_as_the_whole_portfolio(self):
        out = pm.analytics({"symbols": ["COIN-USD"], "weights": [1.0], "benchmark": "SPY", "base": "USD",
                            "period": "2y", "risk_free_rate": 0.04})
        self.assertAlmostEqual(out["holdings"]["COIN-USD"]["beta"], 1.5, delta=0.02)


class Drawdown(unittest.TestCase):
    def test_a_fall_from_the_first_day_counts(self):
        moves = [-0.05, -0.04, -0.03, -0.02] + [0.001] * 26
        r = pd.Series(moves, index=pd.bdate_range("2025-01-01", periods=30))
        bottom = 0.95 * 0.96 * 0.97 * 0.98 - 1
        self.assertAlmostEqual(qs.series_stats(r, 0.0, 252)["risk"]["max_drawdown"], bottom, places=9)
        self.assertAlmostEqual(min(qs._series_block(r, None)["drawdown"]), bottom, places=6)
        self.assertIsNone(qs._drawdown_periods(r)[0]["end"])


class BondLadder(unittest.TestCase):
    def test_a_bonds_own_earlier_coupon_pays_too(self):
        import bond_portfolio
        out = bond_portfolio.CashFlowMatching().match_liabilities(
            [{"date": 1, "amount": 1_050_000}],
            [{"identifier": "A", "maturity": 1, "coupon_rate": 0.05, "price": 1000, "frequency": 2}])
        self.assertAlmostEqual(out["total_cost"], 1_000_000, places=2)  # 1,000 bonds: 25 + 25 + 1,000 each


if __name__ == "__main__":
    unittest.main()

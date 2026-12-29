"""Reference checks for portfolio_metrics.historical_stress: what a holding returned over a window, with and
without its dividends. Fixed prices, no network.

Run:  python -m pytest -q scripts/tests/test_period_moves.py
"""
import os
import sys
import unittest
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import portfolio_metrics as pm  # noqa: E402


def market(closes, dividends=None):
    """A yf.download(auto_adjust=False) frame: closes as traded, 'Adj Close' lowered by the dividends paid later."""
    cols = {}
    for t, c in closes.items():
        s = pd.Series({pd.Timestamp(d): float(v) for d, v in c.items()}).sort_index()
        adj = s.copy()
        for day, cash in (dividends or {}).get(t, {}).items():
            before = s.index < pd.Timestamp(day)
            adj[before] *= 1.0 - cash / s[before].iloc[-1]
        cols[(t, "Close")], cols[(t, "Adj Close")] = s, adj
    return pd.DataFrame(cols)


def moves(closes, dividends=None, currencies=None, base="USD", start="2024-06-03", end="2024-06-07", weights=None):
    seen = {}

    def download(tickers, **kw):
        seen.update(kw)
        return market(closes, dividends)

    symbols = [s for s in closes if s != "IDX" and not s.endswith("=X")]
    with mock.patch.object(pm, "download", download):
        out = pm.historical_stress({"symbols": symbols, "weights": weights or {s: 1.0 for s in symbols},
                                    "currencies": currencies or {}, "base_currency": base, "benchmark": "IDX",
                                    "start": start, "end": end, "nav": 1000.0})
    assert seen["auto_adjust"] is False, "the traded closes are needed"
    return out


DAYS = ["2024-06-03", "2024-06-04", "2024-06-05", "2024-06-06", "2024-06-07"]
FLAT = dict(zip(DAYS, [50.0] * 5))


class PeriodMoveTest(unittest.TestCase):
    def test_price_move_and_dividend_add_up_to_what_the_holding_earned(self):
        # 100 at the start, 2 paid on the 5th (ex-date), 103 at the end.
        out = moves({"AAA": dict(zip(DAYS, [100, 101, 99, 102, 103])), "IDX": FLAT}, {"AAA": {"2024-06-05": 2.0}})
        h = out["holdings"]["AAA"]
        self.assertAlmostEqual(h["price_return"], 0.03, places=12)
        # Reinvested on the ex-date: 1.03 / (1 - 2/101).
        self.assertAlmostEqual(h["return"], 1.03 / (1 - 2 / 101) - 1, places=12)
        # Ten units: 30 from the price and 20 received are the 50 it earned; the total return and the 20
        # would make 71.
        self.assertAlmostEqual(1000 * h["price_return"] + 20, 50.0, places=9)
        self.assertAlmostEqual(1000 * h["return"] + 20, 70.8, places=1)

    def test_without_a_dividend_they_are_the_same(self):
        h = moves({"AAA": dict(zip(DAYS, [100, 101, 99, 102, 103])), "IDX": FLAT})["holdings"]["AAA"]
        self.assertAlmostEqual(h["price_return"], h["return"], places=12)

    def test_the_move_is_in_the_base_currency(self):
        # +3% in pence, the pound from 1.25 to 1.20: 1.03 x 0.96 = 0.9888.
        out = moves({"AAA.L": dict(zip(DAYS, [100, 101, 99, 102, 103])), "IDX": FLAT,
                     "GBPUSD=X": dict(zip(DAYS, [1.25, 1.24, 1.23, 1.22, 1.20]))},
                    {"AAA.L": {"2024-06-05": 2.0}}, currencies={"AAA.L": "GBp"})
        self.assertAlmostEqual(out["holdings"]["AAA.L"]["price_return"], 1.03 * 0.96 - 1, places=12)

    def test_the_replay_of_the_book_keeps_total_returns(self):
        out = moves({"AAA": dict(zip(DAYS, [100, 101, 99, 102, 103])), "BBB": FLAT, "IDX": FLAT},
                    {"AAA": {"2024-06-05": 2.0}}, weights={"AAA": 0.5, "BBB": 0.5})
        self.assertAlmostEqual(out["return"], 0.5 * (1.03 / (1 - 2 / 101) - 1), places=12)
        self.assertEqual((out["coverage"], out["missing"]), (1.0, []))

    def test_a_holding_without_prices_is_named(self):
        late = {"2024-06-06": 10.0, "2024-06-07": 11.0}  # listed inside the window
        out = moves({"AAA": dict(zip(DAYS, [100, 101, 99, 102, 103])), "NEW": late, "IDX": FLAT})
        self.assertEqual(out["missing"], ["NEW"])
        self.assertNotIn("NEW", out["holdings"])
        self.assertAlmostEqual(out["coverage"], 0.5)


if __name__ == "__main__":
    unittest.main()

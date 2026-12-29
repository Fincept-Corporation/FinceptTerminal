"""Surfaces built from Databento prices (run: python -m unittest discover -s <this dir>): each must be
what its name says. No network and no Databento package: see fake_databento.
"""
import json
import math
import os
import sys
import unittest
import unittest.mock
from datetime import date, timedelta

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import databento_provider as provider_module  # noqa: E402
from fake_databento import FakeDatabento, connect, occ  # noqa: E402

DAY = "2026-12-23"
RATE = 0.05
SIGMA = 0.25
SPOT = 100.0
# Expiry -> present value of the dividends paid until then.
DIVIDENDS = {"2026-12-24": 0.0, "2026-12-30": 0.0, "2027-01-22": 0.0, "2027-06-23": 1.0, "2028-12-20": 4.0}
STRIKES = [70.0 + 2.5 * i for i in range(25)]


def days_to(expiry):
    return (date.fromisoformat(expiry) - date.fromisoformat(DAY)).days


def value(side, strike, expiry):
    return provider_module._bs_price(SPOT - DIVIDENDS[expiry], strike, days_to(expiry) / 365.0, RATE, SIGMA, side == "C")


class OptionSurfaceTest(unittest.TestCase):
    def setUp(self):
        self.market = FakeDatabento("2026-12-24T00:00:00")
        self.provider = connect(self, self.market)
        self.market.closes[("ZZZ", DAY)] = [(SPOT, 900), (SPOT + 1, 3)]
        listed = self.market.contracts.setdefault(("ZZZ", DAY), [])
        for expiry in DIVIDENDS:
            for strike in STRIKES:
                for side in ("C", "P"):
                    listed.append((expiry, side, strike))
                    p = value(side, strike, expiry)
                    bid = p - 0.01 if p > 0.02 else 0.0
                    self.market.quotes[(occ("ZZZ", expiry, side, strike), DAY)] = [("15:50", 1.0, 2.0),
                                                                                  ("16:00", bid, p + 0.01)]

    def surface(self, spot=107.0, **kwargs):
        got = self.provider.build_vol_surface("ZZZ", spot, **kwargs)
        json.dumps(got, allow_nan=False)
        return got

    def check_volatility(self, got):
        priced = [o for o in got["options"] if o["mid_price"] >= 0.05]
        self.assertGreater(len(priced), 60)
        for o in priced:
            self.assertAlmostEqual(o["iv"], SIGMA, delta=0.004, msg=str(o))

    def test_the_volatility_put_in_comes_out(self):
        """Dividends, and today's price seven percent above that close, leave no trace."""
        got = self.surface()
        self.assertEqual((got["session_date"], got["spot"]), (DAY, SPOT))
        self.check_volatility(got)
        self.assertEqual(sorted({o["expiry_days"] for o in got["options"]}), sorted(map(days_to, DIVIDENDS)))
        for point in got["skew"]:
            self.assertAlmostEqual(point["skew"], 25.0, delta=0.5)

    def test_the_quotes_for_the_terminal(self):
        chain = self.surface()["chain"]
        self.assertEqual(chain["columns"], ["e", "k", "c", "bid", "ask"])
        self.assertEqual(chain["expirations"], sorted(DIVIDENDS))
        self.assertEqual(chain["underlying"]["quote_time"], f"{DAY}T16:00:00")
        self.assertEqual((chain["underlying"]["price"], chain["notes"]), (SPOT, []))
        e, k, c, bid, ask = next(r for r in chain["rows"] if r[0] == 2 and r[1] == 100.0 and r[2] == 1)
        self.assertAlmostEqual(0.5 * (bid + ask), value("C", 100.0, "2027-01-22"), places=6)
        self.assertTrue(all(0 < r[3] <= r[4] for r in chain["rows"]))

    def test_both_sides_next_to_the_price(self):
        rows = self.surface()["chain"]["rows"]
        for e in range(1, len(DIVIDENDS)):
            pairs = {r[1] for r in rows if r[0] == e and r[2] == 1} & {r[1] for r in rows if r[0] == e and r[2] == 0}
            self.assertEqual(pairs, {95.0, 97.5, 100.0, 102.5, 105.0})

    def test_without_the_underlyings_close(self):
        """No equity dataset: today's price only places the strikes, and the reply says so."""
        self.market.refuses = {"DBEQ.BASIC", "XNAS.ITCH"}
        got = self.surface(spot=103.0)
        self.check_volatility(got)
        self.assertEqual(got["spot"], 103.0)
        self.assertIn("today's price", got["chain"]["notes"][0])
        self.assertIn("No price of ZZZ", self.surface(spot=0.0)["message"])

    def test_a_short_day_ends_at_one(self):
        for key, records in self.market.quotes.items():
            self.market.quotes[key] = [("13:00", records[-1][1], records[-1][2])]
        chain = self.surface()["chain"]
        self.assertEqual(chain["underlying"]["quote_time"], f"{DAY}T13:00:00")

    def test_no_quotes_is_an_error(self):
        self.market.quotes.clear()
        self.assertIn("quoted at the close", self.surface()["message"])
        self.market.refuses = {"cbbo-1m"}
        self.assertIn("403", self.surface()["message"])
        self.market.contracts.clear()
        self.provider = connect(self, self.market)
        self.assertIn("No option definitions", self.surface()["message"])

    def test_dividends(self):
        got = self.provider.build_implied_dividend("ZZZ", 107.0, r=RATE)
        self.assertEqual(got["expirations"], sorted(map(days_to, DIVIDENDS)))
        for expiry, pv in DIVIDENDS.items():
            row = got["z"][got["expirations"].index(days_to(expiry))]
            self.assertAlmostEqual(row[got["strikes"].index(100.0)], pv, delta=0.02)

    def test_liquidity_is_the_spread(self):
        got = self.provider.build_liquidity_heatmap("ZZZ", 107.0)
        cell = got["z"][got["expirations"].index(30)][got["strikes"].index(100.0)]
        self.assertAlmostEqual(cell, 0.02 / value("C", 100.0, "2027-01-22") * 1e4, delta=0.2)

    def test_local_volatility_is_not_implied_volatility(self):
        got = self.provider.build_local_vol("ZZZ", 107.0)
        self.assertTrue(got["error"])
        self.assertNotIn("z", got)

    def test_quotes_without_a_price(self):
        got = self.provider.get_options_quotes("ZZZ")
        self.assertEqual(got["date"], DAY)
        self.assertTrue(got["records"] > 60 and all(0 < q["bid"] <= q["mid_price"] <= q["ask"] for q in got["data"]))

    def test_many_expiries_are_spread_over_the_term(self):
        definitions = [{"raw_symbol": occ("ZZZ", d, side, k), "expiration": d, "instrument_class": side, "strike_price": k}
                       for d in (date(2026, 12, 20) + timedelta(days=n) for n in range(900)) if d.weekday() < 5
                       for d in [d.isoformat()] for k in [50.0 + i for i in range(100)] for side in ("C", "P")]
        picks = self.provider._surface_contracts(definitions, 100.0, DAY)
        expiries = sorted({p["days"] for p in picks})
        self.assertEqual(len(expiries), 10)
        self.assertEqual(expiries[0], 1)
        self.assertGreater(expiries[-1], 720)
        self.assertLessEqual(len(picks), 400)
        self.assertEqual(len({p["symbol"] for p in picks}), len(picks))  # none twice


class FuturesTest(unittest.TestCase):
    def setUp(self):
        self.market = FakeDatabento("2026-12-29T00:00:00")  # Tuesday: Monday 28 is complete
        self.provider = connect(self, self.market)

    def test_realised_volatility(self):
        """One percent up or down a day, with a five percent step where the contract changes."""
        price, sign, day = 70.0, 1, date(2026, 10, 1)
        while day <= date(2026, 12, 28):
            if day.weekday() < 5:
                rolled = day >= date(2026, 12, 18)
                self.market.futures[("CL.c.0", day.isoformat())] = ("CLG7" if rolled else "CLF7",
                                                                   price * (1.05 if rolled else 1.0))
                price *= math.exp(0.01 * sign)
                sign = -sign
            elif day.weekday() == 6:  # the first hour of Monday's session
                self.market.futures[("CL.c.0", day.isoformat())] = ("CLF7", 1.0)
            day += timedelta(days=1)
        for n in range(18, 29):
            self.market.futures[("CL.c.1", f"2026-12-{n}")] = ("CLH7", 71.0)
        got = self.provider.build_commodity_vol("CL", 3)
        self.assertEqual((got["session_date"], got["expirations"], got["strikes"]), ("2026-12-28", [5, 10, 20, 30], [1.0, 2.0, 3.0]))
        for row in got["z"]:
            self.assertAlmostEqual(row[0], 0.01 * math.sqrt(252) * 100, places=2)
            self.assertIsNone(row[2])  # nothing for the third contract: not 0 %
        self.assertEqual([row[1] for row in got["z"]], [0.0, None, None, None])
        self.assertIn("Not enough", self.provider.build_commodity_vol("NG")["message"])

    def test_term_structure_of_one_day(self):
        """Christmas has no session: the prices are those of the day before, all of the same day."""
        self.market.end = "2026-12-26T00:00:00"
        for symbol, day, close in (("CL.c.0", "2026-12-24", 70.0), ("CL.c.2", "2026-12-24", 72.0),
                                   ("CL.c.1", "2026-12-23", 99.0), ("GC.c.0", "2026-12-24", 2600.0)):
            self.market.futures[(symbol, day)] = ("X", close)
        got = self.provider.get_futures_term_structure("CL, GC,NG", 3)
        self.assertEqual((got["error"], got["session_date"]), (False, "2026-12-24"))
        self.assertEqual({root: [c["price"] for c in curve] for root, curve in got["term_structure"].items()},
                         {"CL": [70.0, None, 72.0], "GC": [2600.0, None, None]})
        json.dumps(got, allow_nan=False)
        got = self.provider.get_futures_term_structure("CL", 3, "2026-12-23")
        self.assertEqual(got["session_date"], "2026-12-23")
        self.assertEqual([c["price"] for c in got["term_structure"]["CL"]], [None, 99.0, None])
        self.assertTrue(self.provider.get_futures_term_structure("NG", 3)["error"])
        self.market.refuses.add("GLBX.MDP3")
        self.assertIn("403", self.provider.get_futures_term_structure("CL", 3)["message"])

    def test_crack_spreads_of_one_delivery_month(self):
        """Crude for January is gone already; its products for January still trade."""
        for symbol, raw, close in (("CL.c.0", "CLG7", 70.0), ("CL.c.1", "CLH7", 71.0), ("CL.c.2", "CLJ7", 72.0),
                                   ("RB.c.0", "RBF7", 9.0), ("RB.c.1", "RBG7", 2.0), ("RB.c.2", "RBH7", 2.1),
                                   ("HO.c.0", "HOF7", 9.0), ("HO.c.1", "HOG7", 2.5), ("HO.c.2", "HOH7", 2.4)):
            self.market.futures[(symbol, "2026-12-28")] = (raw, close)
        got = self.provider.build_crack_spread(2)
        self.assertEqual((got["session_date"], got["delivery_months"]), ("2026-12-28", ["2027-02", "2027-03"]))
        self.assertEqual(got["z"], [[14.0, 17.2], [35.0, 29.8], [21.0, 21.4]])
        self.assertTrue(got["spread_types"][2].startswith("3-2-1"))
        del self.market.futures[("HO.c.1", "2026-12-28")], self.market.futures[("HO.c.2", "2026-12-28")]
        self.assertIn("No delivery month", self.provider.build_crack_spread(2)["message"])
        self.market.futures.clear()
        self.assertIn("No prices", self.provider.build_crack_spread(2)["message"])


class EquityBarsTest(unittest.TestCase):
    def setUp(self):
        self.market = FakeDatabento("2026-12-29T00:00:00")
        self.provider = connect(self, self.market)

    def test_one_bar_per_day(self):
        self.market.closes[("SPY", "2026-12-28")] = [(601.0, 40), (600.0, 900), (599.0, 60)]
        with mock_now(date(2026, 12, 29)):
            got = self.provider.get_historical_ohlcv(["SPY"], 5)
        self.assertEqual(len(got["data"]["SPY"]), 1)
        bar = got["data"]["SPY"][0]
        self.assertEqual((bar["close"], bar["open"], bar["volume"]), (600.0, 599.0, 1000))
        self.assertEqual((bar["high"], bar["low"]), (1500.0, -300.0))
        self.assertTrue(bar["date"].startswith("2026-12-28"))

    def test_the_last_day_wanted(self):
        for day, close in (("2026-12-21", 590.0), ("2026-12-23", 600.0), ("2026-12-24", 610.0)):
            self.market.closes[("SPY", day)] = [(close, 900)]
        with mock_now(date(2026, 12, 29)):
            got = self.provider.get_historical_ohlcv(["SPY"], 5, end="2026-12-23")
        self.assertEqual([bar["close"] for bar in got["data"]["SPY"]], [590.0, 600.0])

    def test_worst_moves(self):
        close, days = 100.0, pd.bdate_range("2026-11-02", "2026-12-28")
        for i, day in enumerate(days):
            close *= {10: 0.90, 11: 0.95, 12: 0.95, 13: 1.02, 14: 0.99}.get(i, 1.001)
            self.market.closes[("SPY", day.strftime("%Y-%m-%d"))] = [(close, 900), (1.0, 2)]
        self.market.closes[("NEW", "2026-12-28")] = [(10.0, 5)]
        with mock_now(date(2026, 12, 29)):
            got = self.provider.build_stress_test(["SPY", "NEW"], 60)
        self.assertEqual(got["portfolios"], ["SPY"])  # one close is no history
        worst = dict(zip(got["scenarios"], (row[0] for row in got["z"])))
        self.assertEqual(worst["Worst day"], -10.0)
        self.assertAlmostEqual(worst["Worst 5 days in a row"], (1.001 ** 2 * 0.90 * 0.95 * 0.95 - 1) * 100, places=2)
        self.assertEqual((got["from_date"], got["to_date"]), ("2026-11-02", "2026-12-28"))
        self.assertFalse(any("COVID" in name for name in got["scenarios"]))


class mock_now:
    """`datetime.now()` of the provider stands still."""

    def __init__(self, day):
        real = provider_module.datetime

        class Fixed(real):
            @classmethod
            def now(cls, tz=None):
                return real(day.year, day.month, day.day, 12, 0)

        self.patch = unittest.mock.patch.object(provider_module, "datetime", Fixed)

    def __enter__(self):
        return self.patch.__enter__()

    def __exit__(self, *exc):
        return self.patch.__exit__(*exc)


if __name__ == "__main__":
    unittest.main()

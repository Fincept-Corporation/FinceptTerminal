"""The US option chain from Databento (run: python -m unittest discover -s <this dir>): one expiry,
one session for option, underlying and open interest, and never another symbol's or expiry's cached
prices. No network and no Databento package: see fake_databento.
"""
import json
import os
import sys
import unittest
from datetime import datetime, timedelta, timezone

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import databento_fno_chain as chain  # noqa: E402
from fake_databento import OPRA, FakeDatabento, connect, occ  # noqa: E402


class DatabentoChainTest(unittest.TestCase):
    def setUp(self):
        self.market = FakeDatabento("2026-12-24T00:00:00")  # Thursday: Wednesday 23 is complete
        connect(self, self.market)

    def ask(self, **args):
        reply = chain.get_chain(args)
        json.dumps(reply, allow_nan=False)
        return reply

    def list_expiry(self, symbol, day, expiry, strikes, price):
        """Every strike of one expiry, traded on `day` at price(side, strike), 0.05 wide at the close."""
        listed = self.market.contracts.setdefault((symbol, day), [])
        for strike in strikes:
            for side in ("C", "P"):
                listed.append((expiry, side, strike))
                raw, p = occ(symbol, expiry, side, strike), price(side, strike)
                self.market.closes[(raw, day)] = [(p, 10)]
                self.market.interest[(raw, day)] = 100
                self.market.quotes[(raw, day)] = [("15:58", p - 9, p + 9), ("16:00", p + 0.10, p + 0.15)]

    def spy(self, day="2026-12-23", spot=600.0, **expiries):
        self.market.closes[("SPY", day)] = [(spot - 5, 1), (spot, 900)]  # the busy venue's close counts
        for expiry, base in expiries.items():
            self.list_expiry("SPY", day, expiry.replace("d", "").replace("_", "-"), (595.0, 600.0, 605.0),
                             lambda side, strike, b=base: b + (0.5 if side == "C" else 0.25))

    def test_one_expiry_only(self):
        """Daily expiries: Monday's and Tuesday's 600 calls are two contracts."""
        self.spy(d2026_12_28=1.0, d2026_12_29=2.0, d2026_12_30=3.0)
        got = self.ask(symbol="SPY", expiry="2026-12-29")
        self.assertNotIn("error", got)
        self.assertEqual([r["strike"] for r in got["rows"]], [595.0, 600.0, 605.0])
        self.assertTrue(all(r["ce_ltp"] == 2.5 and r["pe_ltp"] == 2.25 for r in got["rows"]))
        self.assertEqual(got["rows"][1]["ce_symbol"], "SPY   261229C00600000")
        self.assertEqual(got["session_date"], "2026-12-23")
        self.assertEqual(got["spot"], 600.0)

    def test_the_market_at_the_close(self):
        self.spy(d2026_12_29=2.0)
        row = self.ask(symbol="SPY", expiry="2026-12-29")["rows"][0]
        self.assertEqual([round(row[k], 2) for k in ("ce_bid", "ce_ask", "pe_bid", "pe_ask")], [2.6, 2.65, 2.35, 2.4])

    def test_no_made_up_market(self):
        """Without access to quotes there is no bid and ask: the last trade is not both."""
        self.spy(d2026_12_29=2.0)
        self.market.refuses = {"cbbo-1m"}
        row = self.ask(symbol="SPY", expiry="2026-12-29")["rows"][0]
        self.assertEqual([row["ce_bid"], row["ce_ask"], row["pe_bid"], row["pe_ask"]], [0.0] * 4)
        self.assertEqual(row["ce_ltp"], 2.5)

    def test_cached_prices_belong_to_their_contracts(self):
        self.spy(d2026_12_29=2.0, d2026_12_30=3.0)
        self.market.closes[("QQQ", "2026-12-23")] = [(500.0, 9)]
        self.list_expiry("QQQ", "2026-12-23", "2026-12-29", (500.0,), lambda side, strike: 7.0)
        for _ in range(2):  # the second time from the cache
            self.assertEqual(self.ask(symbol="SPY", expiry="2026-12-29")["rows"][0]["ce_ltp"], 2.5)
            self.assertEqual(self.ask(symbol="SPY", expiry="2026-12-30")["rows"][0]["ce_ltp"], 3.5)
            self.assertEqual(self.ask(symbol="QQQ", expiry="2026-12-29")["rows"][0]["ce_ltp"], 7.0)
        for schema in ("ohlcv-1d", "cbbo-1m", "statistics"):
            self.assertEqual(len([a for a in self.market.asked if a[0] == OPRA and a[1] == schema]), 3, schema)

    def test_the_last_session_after_a_holiday_weekend(self):
        """Monday 28 December: Friday was Christmas, so the prices are Thursday's."""
        self.market.end = "2026-12-28T00:00:00"
        self.spy(day="2026-12-24", d2026_12_29=2.0)
        got = self.ask(symbol="SPY", expiry="2026-12-29")
        self.assertEqual(got["session_date"], "2026-12-24")
        self.assertEqual(got["spot"], 600.0)

    def test_an_unfinished_day_is_not_a_session(self):
        self.market.end = "2026-12-24T17:00:00"  # Thursday afternoon
        self.spy(day="2026-12-23", d2026_12_29=2.0)
        self.spy(day="2026-12-24", spot=610.0, d2026_12_29=5.0)
        got = self.ask(symbol="SPY", expiry="2026-12-29")
        self.assertEqual((got["session_date"], got["spot"], got["rows"][0]["ce_ltp"]), ("2026-12-23", 600.0, 2.5))

    def test_a_named_session(self):
        self.spy(day="2026-12-18", spot=590.0, d2026_12_29=4.0)
        self.spy(day="2026-12-23", d2026_12_29=2.0)
        for date in ("2026-12-18", "2026-12-20"):  # Friday, and the Sunday after it
            got = self.ask(symbol="SPY", expiry="2026-12-29", date=date)
            self.assertEqual((got["session_date"], got["spot"], got["rows"][0]["ce_ltp"]), ("2026-12-18", 590.0, 4.5))
        later = self.ask(symbol="SPY", expiry="2026-12-29", date="2027-06-01")
        self.assertEqual(later["session_date"], "2026-12-23")

    def test_the_underlying_of_another_day_is_no_spot(self):
        self.spy(d2026_12_29=2.0)
        del self.market.closes[("SPY", "2026-12-23")]
        self.market.closes[("SPY", "2026-12-22")] = [(480.0, 900)]
        self.assertEqual(self.ask(symbol="SPY", expiry="2026-12-29")["spot"], 0.0)

    def test_the_second_equity_dataset(self):
        self.spy(d2026_12_29=2.0)
        self.market.equity_dataset = "XNAS.ITCH"
        self.market.refuses = {"DBEQ.BASIC"}
        self.assertEqual(self.ask(symbol="SPY", expiry="2026-12-29")["spot"], 600.0)

    def test_volume_of_all_venues_and_untraded_strikes(self):
        self.spy(d2026_12_29=2.0)
        call = occ("SPY", "2026-12-29", "C", 600.0)
        self.market.closes[(call, "2026-12-23")] = [(2.4, 5), (2.6, 70), (float("nan"), 0)]
        for side in ("C", "P"):  # listed, neither traded nor quoted, but held by someone
            raw = occ("SPY", "2026-12-29", side, 605.0)
            self.market.closes[(raw, "2026-12-23")] = self.market.quotes[(raw, "2026-12-23")] = []
        rows = {r["strike"]: r for r in self.ask(symbol="SPY", expiry="2026-12-29")["rows"]}
        self.assertEqual((rows[600.0]["ce_ltp"], rows[600.0]["ce_volume"]), (2.6, 75))
        self.assertEqual((rows[605.0]["ce_ltp"], rows[605.0]["ce_volume"], rows[605.0]["ce_oi"]), (0.0, 0, 100))

    def test_no_open_interest_is_said(self):
        self.spy(d2026_12_29=2.0)
        self.market.refuses = {"statistics"}
        got = self.ask(symbol="SPY", expiry="2026-12-29")
        self.assertFalse(got["oi_available"])
        self.assertEqual(len(got["rows"]), 3)

    def test_a_refused_request_is_not_called_no_trades(self):
        self.spy(d2026_12_29=2.0)
        self.market.refuses = {OPRA + "x", "ohlcv-1d"}
        self.assertIn("403", self.ask(symbol="SPY", expiry="2026-12-29")["error"])
        self.market.refuses = set()
        for table in (self.market.closes, self.market.quotes):
            for key in [k for k in table if k[0] != "SPY"]:
                table[key] = []
        self.assertIn("traded or was quoted on 2026-12-23", self.ask(symbol="SPY", expiry="2026-12-29")["error"])
        self.assertIn("No options found", self.ask(symbol="SPY", expiry="2027-01-15")["error"])
        self.assertIn("required", self.ask(symbol="SPY")["error"])

    def test_the_nearest_strikes_when_there_are_too_many(self):
        self.market.closes[("SPY", "2026-12-23")] = [(600.0, 9)]
        self.list_expiry("SPY", "2026-12-23", "2026-12-29", [450.0 + i for i in range(300)], lambda side, strike: 1.0)
        got = self.ask(symbol="SPY", expiry="2026-12-29")
        strikes = [r["strike"] for r in got["rows"]]
        self.assertEqual((got["contracts_listed"], got["contracts_loaded"]), (600, 400))
        self.assertEqual(strikes, sorted(strikes))
        self.assertEqual(strikes[-1] - strikes[0], len(strikes) - 1)  # no hole
        self.assertTrue(strikes[0] < 505 and strikes[-1] > 695)
        self.assertTrue(all(r["ce_ltp"] > 0 and r["pe_ltp"] > 0 for r in got["rows"]))

    def test_expiries_include_today(self):
        today = (datetime.now(timezone.utc) - timedelta(hours=5)).date()
        gone, soon = today - timedelta(days=1), today + timedelta(days=3)
        for expiry in (soon, today, gone, soon):
            self.list_expiry("SPY", "2026-12-23", expiry.isoformat(), (600.0,), lambda side, strike: 1.0)
        got = chain.list_expiries({"symbol": "SPY"})
        self.assertEqual(got["expiries"], [today.isoformat(), soon.isoformat()])
        self.assertEqual(got["count"], 2)

    def test_expiry_text(self):
        day = datetime(2026, 12, 29)
        for text in ("2026-12-29 00:00:00+00:00", "2026-12-29T21:15:00Z", "2026-12-29",
                     str(int(day.replace(tzinfo=timezone.utc).timestamp()) * 10**9)):
            self.assertEqual(chain._expiry_date({"expiration": text}), day.date())
        for text in ("", "NaT", "0", None):
            self.assertIsNone(chain._expiry_date({"expiration": text}))


if __name__ == "__main__":
    unittest.main()

"""screener_data.py: the technical filters, which the script checks itself on the matches of the
other criteria. Yahoo is replaced by lists; every expected figure is worked out by hand."""

import os
import sys
import tempfile
import time
import unittest
from unittest import mock

os.environ.setdefault("FINCEPT_YAHOO_OFFLINE", "1")
os.environ.setdefault("FINCEPT_DATA_DIR", tempfile.mkdtemp(prefix="fincept-screener-test-"))
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import fincept_yahoo as fy  # noqa: E402
import screener_data as sd  # noqa: E402


def quote(symbol, price=100.0, sma50=80.0, sma200=50.0, high=125.0, low=40.0, volume=3e6, usual=2e6):
    return {"symbol": symbol, "currency": "USD", "regularMarketPrice": price, "fiftyDayAverage": sma50,
            "twoHundredDayAverage": sma200, "fiftyTwoWeekHigh": high, "fiftyTwoWeekLow": low,
            "regularMarketVolume": volume, "averageDailyVolume3Month": usual}


def pages(quotes, total=None):
    """fetch_page() over a list, and the (size, offset) pairs it was asked for."""
    asked = []

    def fetch(size, offset):
        asked.append((size, offset))
        return quotes[offset:offset + size], len(quotes) if total is None else total
    return fetch, asked


class Figures(unittest.TestCase):
    def test_from_the_quote(self):
        t = sd.technicals_from_quote(quote("A"))
        self.assertAlmostEqual(t["vs_sma50_pct"], 25.0)         # 100 / 80
        self.assertAlmostEqual(t["vs_sma200_pct"], 100.0)       # 100 / 50
        self.assertAlmostEqual(t["sma50_vs_sma200_pct"], 60.0)  # 80 / 50
        self.assertAlmostEqual(t["from_52w_high_pct"], -20.0)   # 100 / 125
        self.assertAlmostEqual(t["from_52w_low_pct"], 150.0)    # 100 / 40
        self.assertAlmostEqual(t["rel_volume"], 1.5)

    def test_what_yahoo_does_not_send_is_unknown(self):
        t = sd.technicals_from_quote({"symbol": "A", "regularMarketPrice": 100.0, "fiftyDayAverage": 0})
        self.assertEqual(set(t.values()), {None})
        self.assertEqual(sd.technicals_from_quote(quote("A", volume=0))["rel_volume"], 0.0)  # no trade today

    def test_rsi(self):
        self.assertIsNone(sd.rsi([1.0] * 14))
        self.assertEqual(sd.rsi(list(range(1, 16))), 100.0)
        self.assertEqual(sd.rsi(list(range(20, 5, -1))), 0.0)
        self.assertEqual(sd.rsi([5.0] * 30), 50.0)
        # 14 moves: seven of +2, seven of -1. Averages 1 and 0.5: 100 x 1 / 1.5.
        closes = [100.0]
        for i in range(14):
            closes.append(closes[-1] + (2 if i % 2 == 0 else -1))
        self.assertAlmostEqual(sd.rsi(closes), 66.6667, places=3)
        # One more of +3: up (1 x 13 + 3) / 14 = 1.142857, down 0.5 x 13 / 14 = 0.464286.
        self.assertAlmostEqual(sd.rsi(closes + [closes[-1] + 3]), 71.1111, places=3)

    def test_twenty_day_average(self):
        closes = [10.0] * 30 + [20.0] * 10 + [30.0] * 9 + [40.0]  # last 20: 200 + 270 + 40 = 510, average 25.5
        self.assertAlmostEqual(sd.technicals_from_closes(closes)["vs_sma20_pct"], (40 / 25.5 - 1) * 100)
        self.assertIsNone(sd.technicals_from_closes([10.0] * 19)["vs_sma20_pct"])
        self.assertEqual(sd.technicals_from_closes(None), {"vs_sma20_pct": None, "rsi14": None})


class Scan(unittest.TestCase):
    def test_filters_on_the_quote_need_no_further_request(self):
        fetch, asked = pages([quote("UP"), quote("DOWN", price=70.0), quote("NEW", sma50=None)])
        with mock.patch.object(fy, "spark", side_effect=AssertionError("not needed")):
            res = sd.scan_technicals(fetch, [("vs_sma50_pct", "GT", [0.0])], "Market Cap")
        self.assertEqual([r["symbol"] for r in res["rows"]], ["UP"])
        self.assertAlmostEqual(res["rows"][0]["fields"]["vs_sma50_pct"], 25.0)
        self.assertEqual(asked, [(250, 0)])
        self.assertTrue(res["complete"])
        self.assertIn("1 companies are left out", res["warnings"][0])  # NEW has no 50-day average

    def test_closes_only_for_what_passed_the_rest(self):
        fetch, _ = pages([quote("KEEP"), quote("OUT", price=70.0), quote("WEAK"), quote("SHORT")])
        rising, falling = [float(i) for i in range(1, 41)], [float(i) for i in range(80, 40, -1)]
        with mock.patch.object(fy, "spark", return_value={"KEEP": rising, "WEAK": falling, "SHORT": [1.0, 2.0]}) as s:
            res = sd.scan_technicals(fetch, [("vs_sma50_pct", "GT", [0.0]), ("rsi14", "GTE", [70.0])], "Market Cap")
        s.assert_called_once_with(["KEEP", "WEAK", "SHORT"], "1y", "1d")
        self.assertEqual([r["symbol"] for r in res["rows"]], ["KEEP"])
        self.assertEqual(res["rows"][0]["fields"]["rsi14"], 100.0)
        self.assertTrue(res["complete"])

    def test_every_page_is_read_and_a_company_counts_once(self):
        fetch, asked = pages([quote(f"S{i}") for i in range(300)] + [quote("S0")])
        res = sd.scan_technicals(fetch, [("rel_volume", "GTE", [1.5])], "Market Cap")
        self.assertEqual(asked, [(250, 0), (250, 250)])
        self.assertEqual(len(res["rows"]), 300)
        self.assertTrue(res["complete"])

    def test_the_caps_are_said(self):
        quotes = [quote(f"S{i}") for i in range(40)]
        fetch, asked = pages(quotes)
        with mock.patch.object(sd, "TECH_MATCH_CAP", 30), mock.patch.object(sd, "TECH_CLOSES_CAP", 25), \
                mock.patch.object(fy, "spark", side_effect=lambda syms, *a: {s: [1.0, 2.0] * 20 for s in syms}):
            res = sd.scan_technicals(fetch, [("rsi14", "LTE", [100.0])], "P/E (TTM)")
        self.assertEqual(asked, [(30, 0)])
        self.assertEqual(len(res["rows"]), 25)
        self.assertFalse(res["complete"])
        self.assertFalse(res["partial"])
        self.assertIn("first 30 by P/E (TTM)", res["warnings"][0])
        self.assertIn("first 25 of 30 candidates", res["warnings"][1])

    def test_closes_that_did_not_come_leave_the_answer_incomplete(self):
        fetch, _ = pages([quote(f"S{i}") for i in range(25)])

        def spark(syms, *a):
            if "S20" in syms:
                raise OSError("down")
            return {s: [float(i) for i in range(1, 41)] for s in syms}
        with mock.patch.object(fy, "spark", side_effect=spark):
            res = sd.scan_technicals(fetch, [("rsi14", "GTE", [50.0])], "Market Cap")
        self.assertEqual(len(res["rows"]), 20)
        self.assertEqual((res["complete"], res["partial"]), (False, True))
        self.assertIn("daily closes of 5 companies", res["warnings"][0])
        self.assertEqual(len(res["warnings"]), 1)  # the five are not counted twice


class Queries(unittest.TestCase):
    CRITERIA = {"region": ["us"], "filters": [{"field": "market_cap", "op": "gte", "value": 2e9},
                                              {"field": "rsi14", "op": "btwn", "value": [50, 30]}]}

    def test_yahoo_is_not_asked_for_technicals(self):
        query, used = sd.build_custom_query(self.CRITERIA)
        self.assertEqual(used, ["market_cap"])
        self.assertNotIn("rsi14", str(query))
        self.assertEqual(sd._technical_filters(self.CRITERIA), [("rsi14", "BTWN", [30.0, 50.0])])
        self.assertEqual(sd._describe_technical([("rsi14", "BTWN", [30.0, 50.0])]), ["RSI (14 Days) 30 to 50"])

    def test_a_technical_filter_alone_is_refused_with_the_reason(self):
        with self.assertRaisesRegex(sd.ScreenerError, "matches of the others"):
            sd.build_custom_query({"filters": [{"field": "rsi14", "op": "lt", "value": 30}]})
        with self.assertRaisesRegex(sd.ScreenerError, "value must be a number"):
            sd._technical_filters({"filters": [{"field": "rsi14", "op": "lt", "value": "x"}]})
        with self.assertRaisesRegex(sd.ScreenerError, "cannot sort"):
            sd.run_custom(self.CRITERIA, 50, "rsi14", False, 0)

    def test_pages_are_cut_from_one_check(self):
        posts = []

        def post(_session, body, records, what):
            posts.append((what, body["offset"]))
            if records:
                return {"records": [{"ticker": s, "sector": "Technology"} for s in ("S0", "S1", "S2", "S3")]}
            return {"quotes": [quote(f"S{i}") for i in range(4)], "total": 4}
        closes = {f"S{i}": [100.0 + (i if n % 2 else 0) for n in range(60)] for i in range(4)}
        with mock.patch.object(sd, "_session", return_value=None), mock.patch.object(sd, "_post", side_effect=post), \
                mock.patch.object(fy, "spark", return_value=closes) as spark:
            began = time.time()  # nothing an earlier run of this test left in the cache
            first = sd.run_custom(self.CRITERIA, 2, None, False, 0, began)
            second = sd.run_custom(self.CRITERIA, 2, None, False, 2, began)
        self.assertEqual(first["total"], second["total"])
        self.assertEqual([r["symbol"] for r in first["rows"] + second["rows"]], ["S0"])  # 50; the others are above
        self.assertEqual(first["rows"][0]["fields"], {"rsi14": 50.0})
        self.assertEqual(first["rows"][0]["sector"], "Technology")
        self.assertEqual([c["id"] for c in first["columns"]], ["rsi14"])
        self.assertIn("RSI (14 Days) 30 to 50", first["criteria_text"])
        self.assertTrue(first["complete"])
        self.assertEqual(spark.call_count, 1)
        self.assertEqual(sum(1 for what, _ in posts if what == "screen"), 1)

    def test_catalogue(self):
        fields = {f["id"]: f for f in sd.cmd_fields()["fields"]}
        self.assertFalse(fields["rsi14"]["sortable"])
        self.assertNotIn("sortable", fields["market_cap"])
        self.assertEqual(sd.cmd_fields()["categories"][-1], "Technical")
        self.assertEqual(sd.cmd_fields()["technical_caps"], {"matches": 1000, "closes": 300})


if __name__ == "__main__":
    unittest.main()

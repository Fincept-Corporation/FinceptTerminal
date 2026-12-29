"""What the terminal is told when Yahoo cannot be asked (run: python -m unittest discover -s <this
dir>): saved quotes and bars are served and marked as such, one unanswered request is enough for a
command, and a symbol without data gets the real reason.

No network. The bar cache is the real one, in a temporary data folder; "Yahoo" is a table of
prices that answers, hangs up or throttles as the test says.
"""
import json
import os
import sys
import tempfile
import time
import unittest
from datetime import datetime, timedelta, timezone
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import fincept_yahoo as fy  # noqa: E402
import yfinance_data as yd  # noqa: E402

ps = fy._price_store_module()

NO_ANSWER = "Could not reach Yahoo Finance for {} (Failed to perform, curl: (28) Operation timed out). " \
            "Check the connection."


class Timeout(Exception):
    """curl_cffi's name for a request that got no answer."""


class YFRateLimitError(Exception):
    pass


class Yahoo:
    """The bar cache's downloads: answers with ten sessions of a flat price up to its own clock."""

    def __init__(self):
        self.prices = {}
        self.dividend = 0.0  # paid on the last session
        self.fails = None  # None, "NETWORK" or "RATE_LIMITED"
        self.asked = []
        self.now = datetime.now(timezone.utc)

    def __call__(self, symbol, interval, start, end):
        self.asked.append((symbol, interval))
        if self.fails == "NETWORK":
            raise ps.PriceDataError(symbol, "NETWORK", NO_ANSWER.format(symbol))
        if self.fails == "RATE_LIMITED":
            raise ps.PriceDataError(symbol, "RATE_LIMITED", f"Yahoo Finance is rate-limiting requests for {symbol}")
        if symbol not in self.prices:
            raise ps.PriceDataError(symbol, "UNKNOWN_SYMBOL", f"Yahoo Finance has no symbol {symbol}.")
        last = pd.Timestamp(self.now).tz_localize(None).normalize()
        freq = "D" if interval in ("1d", "1wk", "1mo") else "h"
        index = pd.date_range(end=last, periods=10, freq=freq)
        price = self.prices[symbol]
        frame = pd.DataFrame({"Open": price, "High": price + 1, "Low": price - 1, "Close": price, "Adj Close": price,
                              "Volume": 100, "Dividends": 0.0, "Stock Splits": 0.0}, index=index)
        frame.loc[index[-1], "Dividends"] = self.dividend
        frame.loc[index[:-1], "Adj Close"] = price - self.dividend
        return ps.FetchResult(frame, {"currency": "USD"})


class QuoteServing(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.yahoo = Yahoo()
        self.v7_rows = {}       # what Yahoo's quote endpoint knows
        self.v7_error = None    # the exception its last request ended with
        for patch in (mock.patch.dict(os.environ, {"FINCEPT_DATA_DIR": tmp.name}),
                      mock.patch.object(fy, "_store_obj", None),
                      mock.patch.object(fy, "session", lambda: None),
                      mock.patch.object(fy, "ensure_tz", lambda symbols: None),
                      mock.patch.object(fy, "quote_entries", lambda symbols, refresh=False: dict(self.v7_rows)),
                      mock.patch.object(fy, "last_quote_error", lambda: self.v7_error),
                      mock.patch.object(fy, "status", lambda: {"breaker_open": False}),
                      mock.patch.dict(yd._outage, {"failed": 0, "until": 0.0}),
                      mock.patch.object(yd, "_diag", lambda message: None),
                      mock.patch.object(ps, "_log", lambda message: None)):
            patch.start()
            self.addCleanup(patch.stop)
        store = fy.store()
        self.assertTrue(str(store.root).startswith(tmp.name), store.root)  # never the user's own cache
        store._fetcher = self.yahoo

    def save(self, symbols, days_ago=3, interval="1d", period="1mo"):
        """Bars of `symbols` as a download `days_ago` left them, due for a refresh since."""
        store = fy.store()
        self.yahoo.now -= timedelta(days=days_ago)
        store.clock = lambda: self.yahoo.now
        for symbol, price in symbols.items():
            self.yahoo.prices[symbol] = price
            yd._cached_history(symbol, period=period, interval=interval)
        self.yahoo.now += timedelta(days=days_ago)
        self.yahoo.asked = []

    def batch(self, **payload):
        out = yd.get_batch_all(payload)
        json.dumps(out, allow_nan=False)  # what the daemon sends: no NaN in it
        return out

    def history(self, symbol, interval="1d"):
        return self.batch(histories=[{"symbol": symbol, "period": "1mo", "interval": interval}])["histories"][0]

    @staticmethod
    def quote_row(symbol, price, served, fetched):
        return {"row": {"symbol": symbol, "regularMarketPrice": price, "regularMarketPreviousClose": price - 1,
                        "regularMarketTime": int(time.time()) - 60}, "t": fetched, "src": served}


class Histories(QuoteServing):
    def test_bars_yahoo_refreshed_are_not_marked(self):
        self.save({"AAA": 100.0})
        self.yahoo.prices["AAA"] = 101.0
        got = self.history("AAA")
        self.assertNotIn("stale", got)
        self.assertEqual(got["points"][-1]["close"], 101.0)

    def test_saved_bars_are_served_and_say_so(self):
        self.save({"AAA": 100.0})
        self.yahoo.fails = "NETWORK"
        got = self.history("AAA")
        self.assertIs(got["stale"], True)
        self.assertNotIn("error", got)
        self.assertEqual(got["points"][-1]["close"], 100.0)
        # The closes as traded and the repair from hourly bars need bars too: they do not ask again.
        self.assertEqual(self.yahoo.asked, [("AAA", "1d")])

    def test_nothing_saved_gives_the_reason_after_one_request(self):
        self.yahoo.fails = "NETWORK"
        got = self.history("AAA")
        self.assertEqual((got["points"], got["code"]), ([], "network"))
        self.assertIn("Could not reach Yahoo Finance", got["error"])
        self.assertEqual(self.yahoo.asked, [("AAA", "1d")])

    def test_bars_that_are_not_due_are_served_without_asking(self):
        self.save({"AAA": 100.0}, days_ago=0)
        self.yahoo.fails = "NETWORK"
        got = self.history("AAA")
        self.assertNotIn("stale", got)
        self.assertEqual(self.yahoo.asked, [])

    def test_unknown_symbol_is_not_an_outage(self):
        for symbol in ("NOPE1", "NOPE2", "NOPE3"):
            self.assertEqual(self.history(symbol)["code"], "not_found")
        self.assertIsNone(yd._outage_reason())

    def test_after_two_unanswered_requests_the_rest_does_not_wait(self):
        self.save({"AAA": 1.0, "BBB": 2.0, "CCC": 3.0})
        self.yahoo.fails = "NETWORK"
        self.assertTrue(self.history("AAA")["stale"])
        self.assertTrue(self.history("BBB")["stale"])
        self.yahoo.asked = []
        saved = self.history("CCC")
        self.assertTrue(saved["stale"])
        self.assertEqual(saved["points"][-1]["close"], 3.0)
        never_seen = self.history("DDD")
        self.assertEqual(never_seen["code"], "network")
        self.assertIn("Trying again shortly", never_seen["error"])
        self.assertNotIn("offline", never_seen["error"].lower())  # the cache's own wording means nothing to a user
        self.assertEqual(self.yahoo.asked, [])

        # The pause is over: one request tries again. Unanswered: pause. Answered: back to normal.
        yd._outage["until"] = 0.0
        self.assertTrue(self.history("AAA")["stale"])
        self.assertEqual(len(self.yahoo.asked), 1)
        self.assertIsNotNone(yd._outage_reason())
        yd._outage["until"] = 0.0
        self.yahoo.fails = None
        self.assertNotIn("stale", self.history("AAA"))
        self.assertEqual(yd._outage["failed"], 0)

    def test_throttled_history_passes_on_when_to_ask_again(self):
        self.yahoo.fails = "RATE_LIMITED"
        opens = int(time.time()) + 200
        with mock.patch.object(fy, "status", lambda: {"breaker_open": True, "retry_at": opens, "message": "Throttled."}):
            got = self.history("AAA")
        self.assertEqual((got["code"], got["error"]), ("rate_limited", "Throttled."))
        self.assertTrue(190 <= got["retry_after_s"] <= 200, got["retry_after_s"])
        self.assertIsNone(yd._outage_reason())


    def test_bars_before_a_dividend_carry_the_traded_close_too(self):
        self.yahoo.prices, self.yahoo.dividend = {"AAA": 50.0}, 5.0
        points = self.history("AAA")["points"]
        self.assertEqual([p.get("price_close", p["close"]) for p in points], [50.0] * len(points))
        self.assertLess(points[0]["close"], 46.0)          # what a return over time needs
        self.assertNotIn("price_close", points[-1])        # nothing paid since

    def test_a_chart_of_old_bars_asks_yahoo_once(self):
        self.save({"AAA": 50.0})
        self.yahoo.fails = "NETWORK"
        bars = yd.get_historical_period("AAA", "1mo", "1d")
        self.assertEqual({b["close"] for b in bars}, {50.0})
        self.assertEqual(len(self.yahoo.asked), 1)  # not a second time for the closes as traded


class Sparklines(QuoteServing):
    def spark(self, answer):
        def fake(symbols, period, interval, max_age):
            if isinstance(answer, Exception):
                raise answer
            return {s: v for s, v in answer.items() if s in symbols}
        return mock.patch.object(fy, "spark", fake)

    def test_symbols_without_a_series_come_from_the_bar_cache(self):
        self.yahoo.prices = {"BBB": 5.0}
        with self.spark({"AAA": [1.0, 2.0]}):
            out = self.batch(sparklines=["AAA", "BBB", "NOPE"])
        self.assertEqual(out["sparklines"]["AAA"], [1.0, 2.0])
        self.assertEqual(set(out["sparklines"]["BBB"]), {5.0})
        self.assertEqual(out["sparkline_errors"]["NOPE"]["code"], "not_found")
        self.assertNotIn("sparklines_stale", out)

    def test_a_line_from_bars_shows_prices_as_traded(self):
        self.yahoo.prices, self.yahoo.dividend = {"AAA": 50.0}, 5.0
        with mock.patch.object(fy, "spark", lambda *a, **k: {}):
            out = self.batch(sparklines=["AAA"])
        self.assertEqual(set(out["sparklines"]["AAA"]), {50.0})

    def test_no_answer_means_saved_bars_and_no_further_request(self):
        self.save({"AAA": 1.0, "BBB": 2.0}, interval="1h", period="5d")
        with self.spark(Timeout("Failed to perform, curl: (28) Operation timed out")):
            out = self.batch(sparklines=["AAA", "BBB", "CCC"])
        self.assertEqual(set(out["sparklines"]), {"AAA", "BBB"})
        self.assertEqual(out["sparklines_stale"], ["AAA", "BBB"])
        self.assertEqual(out["sparkline_errors"]["CCC"]["code"], "network")
        self.assertIn("Cannot reach Yahoo Finance", out["sparkline_errors"]["CCC"]["message"])
        self.assertEqual(self.yahoo.asked, [])

    def test_throttled_means_saved_bars_too(self):
        self.save({"AAA": 1.0}, interval="1h", period="5d")
        with self.spark(YFRateLimitError("Too Many Requests. Rate limited. Try after a while.")):
            out = self.batch(sparklines=["AAA", "BBB"])
        self.assertEqual(out["sparklines_stale"], ["AAA"])
        self.assertEqual(out["sparkline_errors"]["BBB"]["code"], "rate_limited")
        self.assertEqual(self.yahoo.asked, [])

    def test_no_series_at_all_is_an_error_with_its_code(self):
        with self.spark(Timeout("Failed to perform, curl: (28) Operation timed out")):
            self.assertEqual(self.batch(sparklines=["AAA", "BBB"])["sparklines"]["code"], "network")
            self.assertIn("error", yd.get_batch_sparklines(["AAA"]))
        self.assertEqual(yd.get_batch_sparklines([]), {})

    def test_the_first_unanswered_bar_request_ends_the_asking(self):
        self.yahoo.fails = "NETWORK"
        with self.spark({}):  # answered, but knows none of them
            out = self.batch(sparklines=["AAA", "BBB", "CCC"])
        self.assertEqual({e["code"] for e in out["sparkline_errors"].values()}, {"network"})
        self.assertEqual(len(self.yahoo.asked), 1)


class Quotes(QuoteServing):
    def quotes(self, *symbols):
        out = self.batch(quotes=list(symbols))
        return {q["symbol"]: q for q in out["quotes"]}, out["quote_errors"]

    def test_an_older_row_keeps_its_time_and_is_marked(self):
        an_hour_ago = int(time.time()) - 3600
        self.v7_rows = {"AAA": self.quote_row("AAA", 10.0, "stale", an_hour_ago),
                        "BBB": self.quote_row("BBB", 20.0, "memory", int(time.time()))}
        rows, errors = self.quotes("AAA", "BBB")
        self.assertEqual((rows["AAA"]["served_from"], rows["AAA"]["timestamp"]), ("stale", an_hour_ago))
        self.assertEqual(rows["BBB"]["served_from"], "memory")
        self.assertEqual(errors, {})

    def test_a_price_from_daily_bars_says_so(self):
        self.yahoo.prices = {"AAA": 50.0}
        rows, _errors = self.quotes("AAA")
        self.assertEqual((rows["AAA"]["price"], rows["AAA"]["served_from"]), (50.0, "bars"))

    def test_a_dividend_is_not_a_change_of_the_day(self):
        self.yahoo.prices, self.yahoo.dividend = {"AAA": 50.0}, 5.0
        rows, _errors = self.quotes("AAA")
        row = rows["AAA"]
        self.assertEqual((row["price"], row["previous_close"], row["change_percent"]), (50.0, 50.0, 0.0))

    def test_bars_that_could_not_be_refreshed_are_old(self):
        self.save({"AAA": 50.0, "BBB": 60.0})
        self.yahoo.fails = "NETWORK"
        rows, errors = self.quotes("AAA", "BBB", "CCC")
        self.assertEqual({s: r["served_from"] for s, r in rows.items()}, {"AAA": "stale", "BBB": "stale"})
        self.assertLess(rows["AAA"]["timestamp"], time.time() - 2 * 86400)
        self.assertEqual(errors["CCC"]["code"], "network")
        self.assertEqual(len(self.yahoo.asked), 1)  # one unanswered request is enough

    def test_quote_host_out_of_reach_but_charts_answer(self):
        self.v7_error = Timeout("Failed to perform, curl: (6) Could not resolve host: query1.finance.yahoo.com")
        self.yahoo.prices = {"AAA": 50.0, "BBB": 60.0}
        rows, errors = self.quotes("AAA", "BBB")
        self.assertEqual({s: r["served_from"] for s, r in rows.items()}, {"AAA": "bars", "BBB": "bars"})
        self.assertEqual(errors, {})

    def test_bars_from_before_an_unanswered_quote_request_are_old(self):
        self.save({"AAA": 50.0}, days_ago=0)  # not due for a refresh, but not what was asked for either
        self.v7_error = Timeout("Failed to perform, curl: (6) Could not resolve host: query1.finance.yahoo.com")
        rows, _errors = self.quotes("AAA")
        self.assertEqual(rows["AAA"]["served_from"], "stale")

    def test_a_quote_request_that_hung_is_not_followed_by_more(self):
        self.save({"AAA": 50.0})
        self.v7_error = Timeout("Failed to perform, curl: (28) Operation timed out")
        with mock.patch.object(yd, "_SLOW_FAILURE_S", 0):
            rows, errors = self.quotes("AAA", "BBB")
        self.assertEqual(rows["AAA"]["served_from"], "stale")
        self.assertEqual(errors["BBB"]["code"], "network")
        self.assertIn("Cannot reach Yahoo Finance", errors["BBB"]["message"])
        self.assertEqual(self.yahoo.asked, [])

    def test_unknown_symbol_keeps_its_reason(self):
        _rows, errors = self.quotes("NOPE")
        self.assertEqual(errors["NOPE"]["code"], "not_found")


if __name__ == "__main__":
    unittest.main()

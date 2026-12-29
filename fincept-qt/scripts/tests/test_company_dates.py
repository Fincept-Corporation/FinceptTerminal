"""equity_research_data.py dates: the next report, ex-dividend and payment day of many companies.

No network: the bulk quote and the per-company calendar are small made-up answers.
"""
import json
import os
import sys
import unittest
from datetime import datetime, timezone
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import equity_research_data as erd  # noqa: E402
import fincept_yahoo as fy  # noqa: E402

NOW = datetime(2026, 12, 28, 15, 0, tzinfo=timezone.utc).timestamp()


def at(*args):
    return datetime(*args, tzinfo=timezone.utc).timestamp()


def quote(symbol, tz="America/New_York", kind="EQUITY", **fields):
    return {"symbol": symbol, "longName": symbol + " Inc.", "quoteType": kind, "exchangeTimezoneName": tz, **fields}


class Dates(unittest.TestCase):
    def setUp(self):
        self.quotes, self.calendars, self.saved, self.asked = {}, {}, {}, []
        self.quote_error = None

        def calendar(symbol, ticker=None):
            self.asked.append(symbol)
            answer = self.calendars[symbol]
            if isinstance(answer, Exception):
                raise answer
            return answer

        for target, name, fake in (
                (fy, "quotes", lambda symbols, refresh=False: {s: self.quotes[s] for s in symbols if s in self.quotes}),
                (fy, "recall", lambda kind, key, max_age: self.saved.get(key)),
                (fy, "last_quote_error", lambda: self.quote_error),
                (erd, "calendar", calendar),
                (erd.time, "time", lambda: NOW)):
            patch = mock.patch.object(target, name, fake)
            patch.start()
            self.addCleanup(patch.stop)

    def rows(self, *symbols, lookups=20):
        answer = erd.get_dates(list(symbols), lookups)
        json.dumps(answer, allow_nan=False)
        return {r["symbol"]: r for r in answer["rows"]}, answer

    def test_the_day_is_the_exchanges(self):
        # 28 January 21:00 UTC is still the 28th in New York and already the 29th in Tokyo.
        when = at(2027, 1, 28, 21, 0)
        self.quotes = {"A": quote("A", earningsTimestampStart=when, earningsTimestampEnd=when, isEarningsDateEstimate=True),
                       "B.T": quote("B.T", "Asia/Tokyo", earningsTimestampStart=when, isEarningsDateEstimate=False)}
        rows, answer = self.rows("A", "B.T")
        self.assertEqual(rows["A"]["earnings_date"], "2027-01-28")
        self.assertIsNone(rows["A"]["earnings_end"])
        self.assertTrue(rows["A"]["earnings_estimated"])
        self.assertEqual(rows["B.T"]["earnings_date"], "2027-01-29")
        self.assertFalse(rows["B.T"]["earnings_estimated"])
        self.assertEqual(rows["A"]["dividends"], "none")
        self.assertEqual(self.asked, [])  # nobody pays: nothing more to ask
        self.assertEqual((answer["pending"], answer["unknown"]), (0, []))

    def test_windows_and_reports_already_out(self):
        self.quotes = {
            "WINDOW": quote("WINDOW", earningsTimestampStart=at(2027, 2, 1, 12), earningsTimestampEnd=at(2027, 2, 5, 12)),
            "OPEN": quote("OPEN", earningsTimestampStart=at(2026, 12, 20, 12), earningsTimestampEnd=at(2027, 1, 4, 12)),
            "TODAY": quote("TODAY", earningsTimestampStart=at(2026, 12, 28, 12)),
            "OUT": quote("OUT", earningsTimestamp=at(2026, 12, 27, 21)),
            "NEVER": quote("NEVER")}
        rows, _ = self.rows(*self.quotes)
        self.assertEqual((rows["WINDOW"]["earnings_date"], rows["WINDOW"]["earnings_end"]), ("2027-02-01", "2027-02-05"))
        self.assertEqual(rows["OPEN"]["earnings_end"], "2027-01-04")  # its last possible day is ahead
        self.assertEqual(rows["TODAY"]["earnings_date"], "2026-12-28")
        for symbol in ("OUT", "NEVER"):
            self.assertIsNone(rows[symbol]["earnings_date"])
            self.assertIsNone(rows[symbol]["earnings_estimated"])

    def test_dividend_days_only_for_payers(self):
        self.quotes = {"PAYS": quote("PAYS", dividendRate=1.0, dividendYield=2.5), "NOT": quote("NOT", dividendRate=0.0),
                       "PAST": quote("PAST", trailingAnnualDividendRate=1.0),
                       "FUND": quote("FUND", kind="ETF", trailingAnnualDividendRate=5.6)}
        self.calendars = {"PAYS": {"Ex-Dividend Date": "2027-02-09", "Dividend Date": "2027-02-12"},
                          "PAST": {"Ex-Dividend Date": "2026-11-10", "Dividend Date": "2026-12-28"}}
        rows, _ = self.rows("PAYS", "NOT", "PAST", "FUND")
        self.assertEqual(self.asked, ["PAYS", "PAST"])
        self.assertEqual((rows["PAYS"]["ex_dividend_date"], rows["PAYS"]["dividend_pay_date"]), ("2027-02-09", "2027-02-12"))
        self.assertEqual(rows["PAYS"]["dividend_yield_pct"], 2.5)
        self.assertEqual((rows["PAST"]["ex_dividend_date"], rows["PAST"]["dividend_pay_date"]), (None, "2026-12-28"))
        self.assertEqual({s: r["dividends"] for s, r in rows.items()},
                         {"PAYS": "known", "NOT": "none", "PAST": "known", "FUND": "not_covered"})

    def test_a_run_asks_for_a_few_and_leaves_the_rest_for_later(self):
        self.quotes = {s: quote(s, dividendRate=1.0) for s in "ABCDE"}
        self.calendars = {s: {"Ex-Dividend Date": "2027-01-05"} for s in "ABCDE"}
        self.saved = {"A": {"Ex-Dividend Date": "2027-01-04"}}
        rows, answer = self.rows(*"ABCDE", lookups=2)
        self.assertEqual(self.asked, ["B", "C"])
        self.assertEqual([rows[s]["dividends"] for s in "ABCDE"], ["known"] * 3 + ["pending"] * 2)
        self.assertEqual(answer["pending"], 2)

    def test_a_refusal_stops_the_run(self):
        self.quotes = {s: quote(s, dividendRate=1.0) for s in "ABC"}
        self.calendars = {"A": RuntimeError("some parser problem"), "B": RuntimeError("Too Many Requests. Rate limited."),
                          "C": {}}
        rows, answer = self.rows(*"ABC")
        self.assertEqual(self.asked, ["A", "B"])
        self.assertEqual([rows[s]["dividends"] for s in "ABC"], ["failed", "failed", "pending"])

    def test_nothing_known(self):
        self.quotes = {"A": quote("A")}
        rows, answer = self.rows("A", "NOPE", " A ", "")
        self.assertEqual(list(rows), ["A"])
        self.assertEqual(answer["unknown"], ["NOPE"])
        self.quotes, self.quote_error = {}, ConnectionError("Failed to connect")
        answer = erd.get_dates(["A"])
        self.assertEqual(answer["code"], "network")
        self.quote_error = None  # Yahoo answered and knows none of them
        self.assertEqual(erd.get_dates(["A"]), {"rows": [], "unknown": ["A"], "pending": 0})


if __name__ == "__main__":
    unittest.main()

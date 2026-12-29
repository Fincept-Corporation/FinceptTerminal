"""economic_calendar.py: one day and the whole week of Forex Factory's export (no network)."""
import os
import sys
import unittest
from datetime import datetime
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import economic_calendar as ec  # noqa: E402

FEED = [
    {"title": "CPI m/m", "country": "USD", "date": "2026-11-12T08:30:00-05:00", "impact": "High", "forecast": "0.3%",
     "previous": "0.2%"},
    {"title": "Bank Holiday", "country": "JPY", "date": "2026-11-09T12:00:00-05:00", "impact": "Holiday"},
    {"title": "Trade Balance", "country": "EUR", "date": "2026-11-10T05:00:00-05:00", "impact": "Low"},
    {"title": "no date"}]


def run(*args, feed=FEED):
    with mock.patch.object(ec, "load_feed", lambda: (feed, 12.7)):
        return ec.main(["economic_calendar.py", *args])


class Calendar(unittest.TestCase):
    def test_the_week_is_everything_in_order(self):
        week = run("week")
        self.assertEqual([e["event"] for e in week["events"]], ["Bank Holiday", "Trade Balance", "CPI m/m"])
        self.assertEqual([e["impact"] for e in week["events"]], [0, 1, 3])
        self.assertEqual(week["events_count"], 3)
        self.assertEqual(week["events"][2]["forecast"], "0.3%")
        self.assertEqual(datetime.fromisoformat(week["events"][2]["datetime"]),
                         datetime.fromisoformat("2026-11-12T08:30:00-05:00"))
        self.assertNotIn("date", week)

    def test_a_day_as_before(self):
        day = datetime.fromisoformat("2026-11-12T08:30:00-05:00").astimezone().date()
        for args in ((day.isoformat(),), ("day", day.isoformat()), (f"nov{day.day}.2026",)):
            answer = run(*args)
            self.assertEqual([e["event"] for e in answer["events"]], ["CPI m/m"])
            self.assertEqual(answer["date"], day.isoformat())
            self.assertTrue(answer["url"].endswith(f"nov{day.day}.2026"))
        self.assertIn("this week only", run("day", "2026-12-24")["error"])

    def test_no_feed(self):
        self.assertIn("empty", run("week", feed=[])["error"])
        self.assertIn("format", run("week", feed={"error": 1})["error"])


if __name__ == "__main__":
    unittest.main()

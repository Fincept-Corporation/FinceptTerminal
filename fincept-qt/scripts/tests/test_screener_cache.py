"""screener_data.py: how old an answer may be, and what it says about its age. Yahoo and the clock are
replaced; the cache is the real one, in a folder of its own."""

import os
import sys
import tempfile
import time
import unittest
import uuid
from unittest import mock

os.environ.setdefault("FINCEPT_YAHOO_OFFLINE", "1")
os.environ.setdefault("FINCEPT_DATA_DIR", tempfile.mkdtemp(prefix="fincept-screener-test-"))
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import fincept_yahoo as fy  # noqa: E402
import screener_data as sd  # noqa: E402

NOON = 1_798_200_000


class Clock:
    def __init__(self, now):
        self.now = now

    def __call__(self):
        return self.now


class AgeOfAnAnswer(unittest.TestCase):
    def setUp(self):
        self.clock = Clock(NOON + 0.4)
        patch = mock.patch.object(time, "time", self.clock)
        patch.start()
        self.addCleanup(patch.stop)
        self.runs = 0
        self.down = False
        self.request = {"id": uuid.uuid4().hex}  # a screen nobody asked for before: the cache outlives the test

    def run_screen(self):
        if self.down:
            raise fy.YahooRateLimited("Too Many Requests")
        self.runs += 1
        return {"rows": [self.runs], "warnings": [], "fetched_at": int(time.time())}

    def ask(self, fresh_since=None):
        return sd._cached_screen("predefined", self.request, self.run_screen, fresh_since)

    def test_kept_for_ten_minutes_with_its_own_time(self):
        self.assertEqual(self.ask()["fetched_at"], NOON)
        self.clock.now += 540
        kept = self.ask()
        self.assertEqual((self.runs, kept["fetched_at"]), (1, NOON))  # nine minutes old, and it says so
        self.assertNotIn("stale", kept)
        self.clock.now += 61
        self.assertEqual(self.ask()["fetched_at"], NOON + 601)
        self.assertEqual(self.runs, 2)

    def test_a_refresh_asks_again(self):
        self.ask()
        self.clock.now += 30
        again = self.ask(fresh_since=int(self.clock.now))
        self.assertEqual((self.runs, again["fetched_at"]), (2, NOON + 30))
        self.assertNotIn("stale", again)
        self.assertEqual(self.ask()["rows"], [2])  # what the refresh brought is there for everybody

    def test_an_answer_of_the_same_check_will_do(self):
        began = NOON - 20
        self.ask(fresh_since=began)
        self.clock.now += 45
        self.ask(fresh_since=began)
        self.assertEqual(self.runs, 1)

    def test_a_refresh_yahoo_does_not_answer_is_called_old(self):
        self.ask()
        self.clock.now += 60
        self.down = True
        old = self.ask(fresh_since=int(self.clock.now))
        self.assertEqual(old["fetched_at"], NOON)
        self.assertTrue(old["stale"])
        self.assertIn("did not answer", old["warnings"][-1])
        self.assertNotIn("stale", self.ask())  # one minute old is what anybody else accepts

    def test_a_page_is_as_old_as_the_check_it_was_cut_from(self):
        cut = {"rows": [], "warnings": [], "fetched_at": NOON - 400}
        with mock.patch.object(self, "run_screen", side_effect=lambda: dict(cut)) as run:
            sd._cached_screen("custom", self.request, self.run_screen)
            self.clock.now += 199
            sd._cached_screen("custom", self.request, self.run_screen)
            self.assertEqual(run.call_count, 1)
            self.clock.now += 2  # ten minutes after the check, not after the page
            out = sd._cached_screen("custom", self.request, self.run_screen)
            self.assertEqual(run.call_count, 2)
        self.assertNotIn("stale", dict(out, fetched_at=self.clock.now))

    def test_the_moment_is_text_or_a_number(self):
        self.assertIsNone(sd._fresh_since(None))
        self.assertEqual(sd._fresh_since("1798200000"), NOON)
        self.assertEqual(sd._fresh_since(NOON), NOON)
        for bad in ("now", "", "-5", "nan", "inf", [1]):
            with self.assertRaises(sd.ScreenerError):
                sd._fresh_since(bad)

    def test_it_is_not_part_of_the_question(self):
        """The same criteria with and without it share one answer."""
        with mock.patch.object(sd, "run_custom", side_effect=lambda *a: self.run_screen()) as run:
            doc = '{"region": ["%s"], "count": 5%s}'
            region = self.request["id"]
            sd.main(["custom", doc % (region, "")])
            self.clock.now += 10
            sd.main(["custom", doc % (region, f', "fresh_since": {NOON - 1}')])
            self.assertEqual(run.call_count, 1)
            sd.main(["custom", doc % (region, f', "fresh_since": {NOON + 10}')])
            self.assertEqual(run.call_count, 2)
            self.assertEqual(run.call_args.args[-1], NOON + 10)  # the check of the technicals follows it too


class Units(unittest.TestCase):
    def test_the_dividend_is_in_the_currency_of_the_listing(self):
        fields = {f["id"]: f for f in sd.cmd_fields()["fields"]}
        self.assertEqual(fields["dividend_ps"]["unit"], "listing_per_share")
        self.assertEqual(fields["dividend_ps"]["unit_label"], "listing ccy / share")
        self.assertEqual(fields["eps_diluted"]["unit_label"], "reporting ccy / share")
        self.assertTrue(all(f["unit_label"] for f in fields.values() if f["unit"] != "score"))


if __name__ == "__main__":
    unittest.main()

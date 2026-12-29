"""Reference checks for portfolio_metrics.nav_replay: the daily value of a book rebuilt from its
ledger, on fixed prices (no network). Expected values are worked out by hand in each test.

June 2024: the 3rd, 10th and 17th are Mondays.
"""
import datetime as dt
import os
import sys
import unittest
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import portfolio_metrics as pm  # noqa: E402

TODAY = dt.date.today().isoformat()


def prices(first, values):
    """Closes on consecutive weekdays from `first`."""
    return dict(zip(pd.bdate_range(first, periods=len(values)), values))


def market(closes, splits=None, spread=0.0):
    """A yf.download() frame: ticker -> {date: close}, ticker -> {ISO date: factor}; lows and highs
    `spread` around the close."""
    cols = {}
    for t, c in closes.items():
        s = pd.Series({pd.Timestamp(d): float(v) for d, v in c.items()}, dtype=float).sort_index()
        cols[(t, "Close")] = s
        cols[(t, "Low")], cols[(t, "High")] = s * (1 - spread), s * (1 + spread)
        cols[(t, "Stock Splits")] = pd.Series(
            {d: float((splits or {}).get(t, {}).get(d.strftime("%Y-%m-%d"), 0.0)) for d in s.index}, dtype=float)
    return pd.DataFrame(cols)


def row(date, typ, symbol="", quantity=0.0, price=0.0, **extra):
    return dict({"date": date, "type": typ, "symbol": symbol, "quantity": quantity, "price": price}, **extra)


def replay(rows, closes, splits=None, base="USD", track_cash=False, spread=0.0, **payload):
    with mock.patch.object(pm, "download", lambda *a, **k: market(closes, splits, spread)):
        out = pm.nav_replay(dict(payload, transactions=rows, base_currency=base, track_cash=track_cash))
    return out, dict(zip(out["dates"], out["navs"]))


class PlainBookTest(unittest.TestCase):
    def test_values_and_empty_days(self):
        out, nav = replay([row("2024-06-04", "BUY", "AAA", 10, 100), row("2024-06-06", "SELL", "AAA", 10, 103)],
                          {"AAA": prices("2024-06-03", [100, 101, 102, 103, 104, 105])})
        # Held at the close of the 4th and 5th; emptied on the 6th, which gets its 0.
        self.assertEqual(nav, {"2024-06-04": 1010.0, "2024-06-05": 1020.0, "2024-06-06": 0.0})
        self.assertEqual(out["empty"], [[None, "2024-06-03"], ["2024-06-07", TODAY]])
        self.assertEqual(out["examined_to"], "2024-06-10")
        self.assertEqual(out["skipped_days"], 0)

    def test_day_trade_from_an_empty_book(self):
        out, nav = replay([row("2024-06-05", "BUY", "AAA", 10, 100), row("2024-06-05", "SELL", "AAA", 10, 105,
                                                                      created_at="2")],
                          {"AAA": prices("2024-06-03", [100, 101, 102, 103])})
        self.assertEqual(nav, {"2024-06-05": 0.0})
        self.assertEqual(out["empty"], [[None, "2024-06-04"], ["2024-06-06", TODAY]])

    def test_reentry(self):
        out, nav = replay([row("2024-06-03", "BUY", "AAA", 10, 100), row("2024-06-04", "SELL", "AAA", 10, 101),
                           row("2024-06-10", "BUY", "AAA", 2, 105)],
                          {"AAA": prices("2024-06-03", [100, 101, 102, 103, 104, 105, 106])})
        self.assertEqual(nav, {"2024-06-03": 1000.0, "2024-06-04": 0.0, "2024-06-10": 210.0, "2024-06-11": 212.0})
        self.assertEqual(out["empty"], [[None, "2024-06-02"], ["2024-06-05", "2024-06-09"]])

    def test_purchase_dated_on_a_weekend(self):
        out, nav = replay([row("2024-06-08", "BUY", "AAA", 10, 100)],
                          {"AAA": prices("2024-06-03", [100, 100, 100, 100, 100, 101])})
        self.assertEqual(nav, {"2024-06-10": 1010.0})
        self.assertEqual(out["empty"], [[None, "2024-06-07"]])

    def test_rounding_left_by_a_full_sale_is_not_a_holding(self):
        out, nav = replay([row("2024-06-03", "BUY", "AAA", 0.1, 100), row("2024-06-03", "BUY", "AAA", 0.2, 100),
                           row("2024-06-04", "SELL", "AAA", 0.3, 100)],
                          {"AAA": prices("2024-06-03", [100, 100, 100])})
        self.assertEqual(nav["2024-06-04"], 0.0)
        self.assertNotIn("2024-06-05", nav)
        self.assertEqual(out["empty"][-1], ["2024-06-05", TODAY])


class UnpricedTest(unittest.TestCase):
    def test_days_with_an_unpriced_holding_are_left_out_not_called_empty(self):
        out, nav = replay([row("2024-06-03", "BUY", "AAA", 10, 100), row("2024-06-05", "BUY", "GONE", 1, 50),
                           row("2024-06-07", "SELL", "GONE", 1, 60)],
                          {"AAA": prices("2024-06-03", [100, 101, 102, 103, 104])})
        self.assertEqual(sorted(nav), ["2024-06-03", "2024-06-04", "2024-06-07"])
        self.assertEqual(out["skipped_days"], 2)
        self.assertEqual(out["missing"], ["GONE"])
        self.assertEqual(out["empty"], [[None, "2024-06-02"]])

    def test_nothing_priced_at_all(self):
        out, nav = replay([row("2024-06-03", "BUY", "GONE", 10, 100), row("2024-06-05", "SELL", "GONE", 10, 100)],
                          {"OTHER": prices("2024-06-03", [1, 1, 1])})
        self.assertEqual(nav, {})
        self.assertNotIn("error", out)
        self.assertEqual(out["empty"], [[None, "2024-06-02"], ["2024-06-06", TODAY]])

    def test_currency_without_a_rate_on_the_purchase_date(self):
        # 10 x 100 USD at 1.25 USD per EUR = 800 EUR. There is no rate before the 5th: those days are
        # left out, and what the shares cost in EUR stays unknown.
        out, nav = replay([row("2024-06-03", "BUY", "AAA", 10, 100)],
                          {"AAA": prices("2024-06-03", [100, 100, 100, 100]),
                           "EURUSD=X": prices("2024-06-05", [1.25, 1.25])}, base="EUR")
        self.assertEqual(nav, {"2024-06-05": 800.0, "2024-06-06": 800.0})
        self.assertEqual(out["costs"], [None, None])
        self.assertEqual(out["skipped_days"], 2)
        self.assertEqual(out["missing_fx"], ["USD"])


class SplitTest(unittest.TestCase):
    """10-for-1 on Monday the 10th; the market data is split-adjusted: 100 throughout, 1,000 as traded."""

    CLOSES = {"SPL": prices("2024-06-03", [100] * 8)}
    SPLITS = {"SPL": {"2024-06-10": 10.0}}

    def flat(self, nav, value):
        self.assertEqual(set(nav.values()), {value})

    def test_missing_split_is_applied_and_reported(self):
        out, nav = replay([row("2024-06-05", "BUY", "SPL", 5, 1000)], self.CLOSES, self.SPLITS)
        self.flat(nav, 5000.0)
        self.assertEqual(out["splits_detected"], [{"date": "2024-06-10", "symbol": "SPL", "factor": 10.0}])

    def test_trade_already_in_new_shares(self):
        # The broker lists the old purchase as 50 shares at 100: the position is right as it is.
        out, nav = replay([row("2024-06-05", "BUY", "SPL", 50, 101)], self.CLOSES, self.SPLITS)
        self.flat(nav, 5000.0)
        self.assertEqual(out["splits_detected"], [])
        self.assertEqual(out["split_notes"], [])

    def test_the_user_says_the_holding_includes_it(self):
        # Entered at a price that fits neither (300): 50 shares, and the user knows they are new ones.
        ledger = [row("2024-06-05", "BUY", "SPL", 50, 300)]
        out, nav = replay(ledger, self.CLOSES, self.SPLITS)
        self.assertEqual(len(out["splits_detected"]), 1)
        self.flat(nav, 50000.0)
        out, nav = replay(ledger, self.CLOSES, self.SPLITS, included_splits=[["spl", "2024-06-10"]])
        self.assertEqual(out["splits_detected"], [])
        self.flat(nav, 5000.0)

    def test_mixed_units_are_reported_not_guessed(self):
        out, nav = replay([row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-06", "BUY", "SPL", 50, 100)],
                          self.CLOSES, self.SPLITS)
        self.assertEqual(nav["2024-06-05"], 5000.0)
        self.assertEqual({v for d, v in nav.items() if d >= "2024-06-06"}, {10000.0})
        self.assertEqual(out["splits_detected"], [])
        self.assertEqual([n["kind"] for n in out["split_notes"]], ["mixed"])

    def test_nothing_held_through_the_split(self):
        out, _ = replay([row("2024-06-04", "BUY", "SPL", 5, 1000), row("2024-06-06", "SELL", "SPL", 5, 1000)],
                        self.CLOSES, self.SPLITS)
        self.assertEqual(out["splits_detected"], [])

    def test_all_splits_since_the_first_trade_are_listed(self):
        split = [{"symbol": "SPL", "date": "2024-06-10", "factor": 10.0}]
        for ledger in ([row("2024-06-05", "BUY", "SPL", 5, 1000)],                                          # missing
                       [row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-07", "SPLIT", "SPL", 10)],   # recorded
                       [row("2024-06-04", "BUY", "SPL", 5, 1000), row("2024-06-06", "SELL", "SPL", 5, 1000)]):  # sold
            self.assertEqual(replay(ledger, self.CLOSES, self.SPLITS)[0]["market_splits"], split)
        out, _ = replay([row("2024-06-11", "BUY", "SPL", 50, 100)], self.CLOSES, self.SPLITS)
        self.assertEqual(out["market_splits"], [])

    def test_recorded_split_moves_to_the_ex_date(self):
        # Recorded on Friday the 7th, three days before the price changed.
        out, nav = replay([row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-07", "SPLIT", "SPL", 10)],
                          self.CLOSES, self.SPLITS)
        self.flat(nav, 5000.0)
        self.assertEqual(out["splits_detected"], [])
        self.assertEqual(out["split_notes"], [])

    def test_trade_between_keeps_the_recorded_date(self):
        rows = pm._ledger_rows([row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-06", "SPLIT", "SPL", 10),
                                row("2024-06-07", "BUY", "SPL", 10, 100)])
        known, unknown, notes = pm._match_recorded_splits(rows, {"SPL": [("2024-06-10", 10.0)]})
        self.assertEqual(known, {("SPL", "2024-06-10")})
        self.assertEqual([r["date"] for r in rows if r["type"] == "SPLIT"], ["2024-06-06"])
        self.assertEqual((unknown, notes), ([], []))

    def test_recorded_factor_differs(self):
        out, _ = replay([row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-10", "SPLIT", "SPL", 2)],
                        self.CLOSES, self.SPLITS)
        self.assertEqual(out["split_notes"], [{"kind": "factor", "symbol": "SPL", "date": "2024-06-10",
                                               "factor": 10.0, "recorded": 2.0}])

    def test_split_the_market_data_does_not_list(self):
        ledger = [row("2024-06-05", "BUY", "SPL", 5, 1000), row("2024-06-10", "SPLIT", "SPL", 10)]
        # Adjusted prices without the event, then prices as traded: 5 x 1,000 = 50 x 100 either way.
        self.flat(replay(ledger, self.CLOSES)[1], 5000.0)
        self.flat(replay(ledger, {"SPL": prices("2024-06-03", [1000] * 5 + [100] * 3)})[1], 5000.0)

    def test_included_splits(self):
        # 4-for-1, then 10-for-1; 10 today was 400 as traded and 100 between the two.
        self.assertEqual(pm._included_splits(395, 10, [4, 10]), 0)
        self.assertEqual(pm._included_splits(104, 10, [4, 10]), 1)
        self.assertEqual(pm._included_splits(9.8, 10, [4, 10]), 2)
        self.assertEqual(pm._included_splits(30, 10, [4, 10]), 0)    # fits nothing: as recorded
        self.assertEqual(pm._included_splits(100, 100, [1.05]), 0)   # a 5 % bonus is a normal day's move
        self.assertEqual(pm._included_splits(200, 100, [0.5]), 0)    # 1-for-2 reverse split: raw was 50
        self.assertEqual(pm._included_splits(100, 100, [0.5]), 1)


class OffMarketTest(unittest.TestCase):
    """Purchases the market of their date did not see."""

    def found(self, out):
        return {r["id"]: (r["value"], r["cost"]) for r in out["off_market"]}

    def test_position_imported_at_its_average_cost(self):
        out, _ = replay([row("2024-06-05", "BUY", "AAA", 10, 50, id="old", fees=1),
                         row("2024-06-05", "BUY", "AAA", 10, 101, id="real")],
                        {"AAA": prices("2024-06-03", [100, 101, 102, 103])}, spread=0.01)
        # 10 shares closed at 102 that day; they had cost 10 x 50 + 1.
        self.assertEqual(out["off_market"], [{"id": "old", "symbol": "AAA", "date": "2024-06-05",
                                              "value": 1020.0, "cost": 501.0}])

    def test_position_taken_over_near_the_market(self):
        # 101 is a price of that day, but the caller knows that nothing was bought.
        out, _ = replay([row("2024-06-05", "BUY", "AAA", 10, 101, id="kind")],
                        {"AAA": prices("2024-06-03", [100, 101, 102, 103])}, in_kind=["kind", "gone"])
        self.assertEqual(self.found(out), {"kind": (1020.0, 1010.0)})

    def test_the_day_before_and_after_count_too(self):
        # Bought after the close on news: 125 against a day of 100, the next one opens there.
        ledger = [row("2024-06-04", "BUY", "AAA", 1, 125, id="late")]
        out, _ = replay(ledger, {"AAA": prices("2024-06-03", [100, 100, 124, 126])}, spread=0.01)
        self.assertEqual(self.found(out), {})
        out, _ = replay(ledger, {"AAA": prices("2024-06-03", [100, 100, 101, 126])}, spread=0.01)
        self.assertEqual(self.found(out), {"late": (100.0, 125.0)})

    def test_weekend_import_is_worth_the_last_close(self):
        out, _ = replay([row("2024-06-08", "BUY", "AAA", 2, 10, id="w")],
                        {"AAA": prices("2024-06-03", [100, 100, 100, 100, 104, 110])})
        self.assertEqual(self.found(out), {"w": (208.0, 20.0)})

    def test_units_and_currencies(self):
        # 500 pence is 5 pounds; 1 pound = 1.25 dollars.
        closes = {"VOD.L": prices("2024-06-03", [500, 500, 500]), "GBPUSD=X": prices("2024-06-03", [1.25] * 3)}
        ledger = [row("2024-06-04", "BUY", "VOD.L", 100, 500, id="pence"),
                  row("2024-06-04", "BUY", "VOD.L", 100, 5, id="pounds", currency="GBP"),
                  row("2024-06-04", "BUY", "VOD.L", 100, 6.25, id="dollars", currency="USD"),
                  row("2024-06-04", "BUY", "VOD.L", 100, 2.5, id="half", currency="GBP")]
        out, _ = replay(ledger, closes)
        self.assertEqual(self.found(out), {"half": (625.0, 312.5)})

    def test_a_split_next_to_the_purchase(self):
        # 10-for-1 on the 10th; 1,000 as traded on the 7th is not "within" 100 to 1,000.
        closes = {"SPL": prices("2024-06-03", [100] * 8)}
        out, _ = replay([row("2024-06-07", "BUY", "SPL", 1, 600, id="x"), row("2024-06-10", "SPLIT", "SPL", 10)],
                        closes, {"SPL": {"2024-06-10": 10.0}})
        self.assertEqual(self.found(out), {"x": (1000.0, 600.0)})


class CashTest(unittest.TestCase):
    def test_tracked_cash_is_part_of_the_book(self):
        out, nav = replay([row("2024-06-03", "DEPOSIT", "", 1000, 1), row("2024-06-04", "BUY", "AAA", 5, 100, fees=2),
                           row("2024-06-06", "SELL", "AAA", 5, 110), row("2024-06-07", "WITHDRAWAL", "", 1048, 1)],
                          {"AAA": prices("2024-06-03", [100, 101, 102, 103, 104, 105])}, track_cash=True)
        # 1,000; 1,000 - 502 + 505; + 510; 498 + 550; nothing left on the 7th.
        self.assertEqual(nav, {"2024-06-03": 1000.0, "2024-06-04": 1003.0, "2024-06-05": 1008.0,
                               "2024-06-06": 1048.0, "2024-06-07": 0.0})
        self.assertEqual(out["empty"], [[None, "2024-06-02"], ["2024-06-08", TODAY]])


if __name__ == "__main__":
    unittest.main()

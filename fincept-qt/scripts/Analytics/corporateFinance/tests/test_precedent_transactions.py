"""Reference checks for valuation/precedent_transactions.py (run: python -m unittest discover -s <this dir>).

Four deals; amounts in millions, everything by hand:

    ONE    value 1,000, revenue 500, EBITDA 100, premium  30%      EV/Revenue 2.0x, EV/EBITDA 10x
    TWO    value 2,400, revenue 800, EBITDA 150, premium  -4%      EV/Revenue 3.0x, EV/EBITDA 16x
    THREE  only an EV/EBITDA of 14x entered, no premium
    FOUR   value 900, EBITDA -20 (a loss: no multiple)

    medians: EV/Revenue (2, 3) 2.5x; EV/EBITDA (10, 16, 14) 14x; premium (30, -4) 13%; deal value 1,000
    target with revenue 400 and EBITDA 80: 1,000 and 1,120; blended (one figure per method) 1,060
    with net income 30 against P/Es of 18x and 22x: 600 for the shares; + 300 net debt = 900
        blended = the median of 1,000, 1,120 and 900 = 1,000; without the net debt the P/E value stays out
"""
import contextlib
import io
import json
import os
import sys
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..")))  # scripts/Analytics

from corporateFinance.valuation import precedent_transactions as pt  # noqa: E402

M = 1e6
ONE = {"target": "ONE", "acquirer": "BIG", "announcement_date": "2025-01-10", "deal_value": 1000 * M,
       "revenue": 500 * M, "ebitda": 100 * M, "premium": 30.0, "pe": 18.0}
TWO = {"target": "TWO", "acquirer": "BIG", "announcement_date": "2025-02-10", "deal_value": 2400 * M,
       "revenue": 800 * M, "ebitda": 150 * M, "premium": -4.0, "pe": 22.0}
THREE = {"target": "THREE", "acquirer": "BIG", "announcement_date": "2025-03-10", "ev_ebitda": 14.0}
FOUR = {"target": "FOUR", "acquirer": "BIG", "announcement_date": "2025-04-10", "deal_value": 900 * M,
        "ebitda": -20 * M}


class FakeDatabase:
    """The deals the user has in the local database."""
    deals = []

    def get_all_deals(self):
        return [dict(d) for d in self.deals]


class PrecedentTransactionsTest(unittest.TestCase):
    def run_cli(self, *argv, deals=()):
        out, code = io.StringIO(), 0
        with mock.patch.object(pt, "MADatabase", FakeDatabase), mock.patch.object(FakeDatabase, "deals", list(deals)), \
                mock.patch.object(sys, "argv", ["precedent_transactions.py", *argv]), contextlib.redirect_stdout(out):
            try:
                pt.main()
            except SystemExit as e:
                code = e.code
        return code, json.loads(out.getvalue(), parse_constant=lambda name: self.fail(f"{name} in the reply"))

    def calculate(self, deals=(), **params):
        code, reply = self.run_cli("calculate", json.dumps(params), deals=deals)
        self.assertEqual((code, reply["success"]), (0, True), reply)
        return reply

    def test_reference_case(self):
        data = self.calculate(target_revenue=400 * M, target_ebitda=80 * M,
                              comparables=[ONE, TWO, THREE, FOUR])["data"]
        middle = data["summary_statistics"]["median"]
        for column, by_hand in (("EV/Revenue", 2.5), ("EV/EBITDA", 14.0), ("Premium 1-Day (%)", 13.0),
                                ("Deal Value ($M)", 1000.0)):
            self.assertAlmostEqual(middle[column], by_hand, msg=column)
        v = data["target_valuation"]["valuations"]
        self.assertAlmostEqual(v["ev_revenue_median"], 1000 * M)
        self.assertAlmostEqual(v["ev_ebitda_median"], 1120 * M)
        self.assertAlmostEqual(v["blended_median"], 1060 * M)
        self.assertAlmostEqual(v["blended_mean"], 1060 * M)

    def test_what_a_deal_does_not_have_is_unknown_not_zero(self):
        data = self.calculate(target_ebitda=80 * M, comparables=[THREE, FOUR])["data"]
        three, four = data["comparables"]
        for column in ("Deal Value ($M)", "EV/Revenue", "EV/EBIT", "P/E", "Premium 1-Day (%)", "Premium 4-Week (%)"):
            self.assertIsNone(three[column], column)
        self.assertIsNone(four["EV/EBITDA"])
        self.assertIsNone(data["summary_statistics"]["median"]["EV/Revenue"])
        self.assertIsNone(data["target_valuation"]["multiples_used"]["ev_revenue"]["ev_revenue_median"])

    def test_deals_with_only_a_multiple(self):
        # The Deal Database counts a verified deal with a multiple as usable: no deal value is needed.
        deals = [dict(THREE, verified=1), dict(ONE, verified=0)]
        data = self.calculate(deals=deals, target_revenue=400 * M, target_ebitda=80 * M)["data"]
        self.assertEqual([r["Target"] for r in data["comparables"]], ["THREE"])
        self.assertIsNone(data["summary_statistics"]["mean"]["Deal Value ($M)"])
        self.assertAlmostEqual(data["target_valuation"]["valuations"]["blended_median"], 1120 * M)

    def test_no_usable_deal_asks_for_some(self):
        reply = self.calculate(deals=[dict(FOUR, verified=1)], target_ebitda=80 * M)
        self.assertEqual(reply["needs_data"]["have"], 0)

    def test_a_value_of_the_shares_joins_the_blend_only_with_the_net_debt(self):
        target = {"revenue": 400 * M, "ebitda": 80 * M, "net_income": 30 * M}
        v = self.calculate(comparables=[ONE, TWO, THREE], **target)["data"]["target_valuation"]["valuations"]
        self.assertAlmostEqual(v["pe_median"], 600 * M)
        self.assertAlmostEqual(v["blended_median"], 1060 * M)
        v = self.calculate(comparables=[ONE, TWO, THREE], net_debt=300 * M,
                           **target)["data"]["target_valuation"]["valuations"]
        self.assertAlmostEqual(v["pe_plus_net_debt_median"], 900 * M)
        self.assertAlmostEqual(v["blended_median"], 1000 * M)

    def test_native_command_reads_deals_the_same_way(self):
        code, reply = self.run_cli("precedent", json.dumps({"ebitda": 80 * M}), json.dumps([ONE, THREE, FOUR]))
        self.assertEqual(code, 0)
        self.assertAlmostEqual(reply["data"]["target_valuation"]["valuations"]["ev_ebitda_median"], 960 * M)  # 12x

    def test_sensitivity_of_a_single_deal(self):
        analyzer = pt.PrecedentTransactionAnalyzer(db=FakeDatabase())
        grid = analyzer.sensitivity_analysis({"ebitda": 80 * M}, [pt._svc_comp_from_deal(THREE)])
        self.assertAlmostEqual(grid["base_valuation"], 1120 * M)
        self.assertEqual(set(grid["multiples_range"]), {14.0})
        self.assertEqual(analyzer.sensitivity_analysis({"ebitda": 80 * M}, [pt._svc_comp_from_deal(FOUR)]), {})


if __name__ == "__main__":
    unittest.main()

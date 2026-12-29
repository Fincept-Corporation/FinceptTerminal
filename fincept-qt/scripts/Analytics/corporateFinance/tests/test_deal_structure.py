"""Collars and contingent value rights, called as the M&A screen calls them.

Every expected value can be checked by hand: the comment beside it shows the sum.

Run:  python -m pytest -q scripts/Analytics/corporateFinance/tests/test_deal_structure.py
"""
import json
import os
import subprocess
import sys
import unittest

DEAL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "deal_structure")
sys.path.insert(0, DEAL)

from collar_mechanisms import CollarMechanism  # noqa: E402
from cvr_valuation import CVRValuation  # noqa: E402


def call(script, command, params):
    out = subprocess.run([sys.executable, "-B", os.path.join(DEAL, script), command, json.dumps(params)],
                         capture_output=True, text=True, timeout=120).stdout
    return json.loads(out)


class CollarTest(unittest.TestCase):
    """Announced at 100 with 0.5 shares for one, floor 85, cap 115."""

    collar = CollarMechanism(100, 1, 0.5)

    def values(self, *prices, **kw):
        out = self.collar.fixed_collar(kw.get("floor", 85), kw.get("cap", 115), list(prices))
        return [round(s["value_per_target_share"], 6) for s in out["scenarios"]]

    def test_value_is_held_at_the_floor_and_at_the_cap(self):
        # 0.5 x 85 = 42.50 and 0.5 x 115 = 57.50, however far the price goes.
        self.assertEqual(self.values(40, 84.99, 85, 100, 115, 115.01, 300), [42.5, 42.5, 42.5, 50.0, 57.5, 57.5, 57.5])

    def test_a_lower_price_never_pays_the_target_more(self):
        values = self.values(*range(50, 160))
        self.assertEqual(values, sorted(values))
        ratios = [s["effective_exchange_ratio"] for s in self.collar.fixed_collar(85, 115, list(range(50, 160)))["scenarios"]]
        self.assertEqual(ratios, sorted(ratios, reverse=True))

    def test_one_sided(self):
        out = self.collar.asymmetric_collar(floor_price=85, price_scenarios=[42.5, 100, 200])
        self.assertEqual([s["effective_exchange_ratio"] for s in out["scenarios"]], [1.0, 0.5, 0.5])  # 0.5 x 85 / 42.5
        self.assertEqual([s["protection_active"] for s in out["scenarios"]], ["floor_active", "no_protection", "no_protection"])

    def test_floating(self):
        # The value of 50 is kept with 50 / price shares, but not with fewer than 0.45 or more than 0.55.
        out = self.collar.floating_collar(0.45, 0.55, [50, 100, 105, 200])
        self.assertEqual([round(s["value_per_target_share"], 6) for s in out["scenarios"]], [27.5, 50.0, 50.0, 90.0])

    def test_as_the_screen_calls_it(self):
        params = {"floor_price": 85, "cap_price": 115, "base_ratio": 0.5, "announcement_price": 100}
        data = call("collar_mechanisms.py", "analyze", params)["data"]
        self.assertEqual(data["value_range"], {"min": 42.5, "max": 57.5, "base": 50.0})
        self.assertEqual(data["missing_inputs"], ["target_shares"])
        self.assertNotIn("total_deal_value", data["scenarios"][0])
        out = call("collar_mechanisms.py", "analyze", dict(params, floor_price=120))
        self.assertFalse(out["success"])
        self.assertIn("below the price cap", out["error"])


class CvrTest(unittest.TestCase):
    def test_a_revenue_target_pays_at_most_the_maximum(self):
        # 10 million with 80% in three years at 12%: 10 x 0.8 / 1.12^3 = 5.694 million.
        params = {"type": "revenue", "max_payout": 10e6, "probability": 0.8, "expiry_years": 3, "discount_rate": 0.12}
        data = call("cvr_valuation.py", "calculate", params)["data"]
        self.assertEqual(data["cvr_type"], "revenue")
        self.assertEqual(data["total_face_value"], 10e6)
        self.assertAlmostEqual(data["total_expected_value"], 8e6 / 1.12 ** 3, places=4)
        # The kind of right does not change its value: the inputs do.
        for kind in ("milestone", "regulatory"):
            other = call("cvr_valuation.py", "calculate", dict(params, type=kind))["data"]
            self.assertAlmostEqual(other["total_expected_value"], data["total_expected_value"], places=4)
        certain = call("cvr_valuation.py", "calculate", dict(params, probability=1.0, discount_rate=0.0))["data"]
        self.assertEqual(certain["total_expected_value"], 10e6)

    def test_nothing_to_pay(self):
        data = call("cvr_valuation.py", "calculate", {"type": "milestone", "max_payout": 0, "probability": 0.5})["data"]
        self.assertEqual((data["total_expected_value"], data["blended_probability"]), (0, 0))

    def test_two_tiers(self):
        cvr = CVRValuation(discount_rate=0.0)
        # 50% x 10 + 20% x (10 + 5) = 8
        self.assertAlmostEqual(cvr.value_earnout_cvr(10, 5, 0.5, 0.2, 2)["total_expected_value"], 8.0)
        with self.assertRaises(ValueError):
            cvr.value_earnout_cvr(10, 5, 0.8, 0.32, 2)


if __name__ == "__main__":
    unittest.main()

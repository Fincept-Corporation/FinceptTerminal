"""Startup valuation methods, called as the M&A screen calls them.

Every expected value can be checked by hand: the comment beside it shows the sum.

Run:  python -m pytest -q scripts/Analytics/corporateFinance/tests/test_startup_valuation.py
"""
import json
import os
import statistics
import subprocess
import sys
import unittest

STARTUP = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "startup_valuation"))


def call(script, command, params):
    out = subprocess.run([sys.executable, "-B", os.path.join(STARTUP, script), command, json.dumps(params)],
                         capture_output=True, text=True, timeout=120).stdout
    return json.loads(out)


def data(script, command, params):
    out = call(script, command, params)
    assert out["success"], out
    return out["data"]


class ScorecardTest(unittest.TestCase):
    def test_weighted_average_of_the_factors(self):
        # The worked example of the method: 125% team, 150% opportunity, 100% product, 75% competition,
        # 80% sales, 100% funding and other: 0.375 + 0.375 + 0.15 + 0.075 + 0.08 + 0.05 + 0.05 = 1.155
        out = data("scorecard_method.py", "calculate",
                   {"baseline": 1.5e6, "assessments": [1.25, 1.5, 1.0, 0.75, 0.8, 1.0, 1.0]})
        self.assertAlmostEqual(out["cumulative_multiplier"], 1.155, places=9)
        self.assertAlmostEqual(out["final_valuation"], 1.5e6 * 1.155, places=3)
        self.assertNotIn("region", out)  # the baseline is the user's

    def test_ends_of_the_scale(self):
        for each in (0.5, 1.0, 1.5):
            out = data("scorecard_method.py", "calculate", {"baseline": 2e6, "assessments": [each] * 7})
            self.assertAlmostEqual(out["final_valuation"], 2e6 * each, places=3)

    def test_without_a_baseline(self):
        out = data("scorecard_method.py", "calculate", {"stage": "growth", "assessments": [1] * 7})
        self.assertEqual((out["final_valuation"], out["region"]), (5e6, "US"))
        self.assertFalse(call("scorecard_method.py", "calculate", {"baseline": 0, "assessments": [1] * 7})["success"])


class VcMethodTest(unittest.TestCase):
    DEAL = {"exit_metric": 50e6, "exit_multiple": 8, "years": 5, "investment": 5e6}

    def test_required_return_is_the_users(self):
        # 400 million / 1.3^5 = 107.732 million after the money, less 5 million.
        out = data("vc_method.py", "calculate", dict(self.DEAL, required_return=0.3))
        self.assertAlmostEqual(out["post_money_valuation"], 400e6 / 1.3 ** 5, places=2)
        self.assertAlmostEqual(out["pre_money_valuation"], 400e6 / 1.3 ** 5 - 5e6, places=2)
        self.assertAlmostEqual(out["investor_return_multiple"], 1.3 ** 5, places=9)
        self.assertNotIn("stage", out["inputs"])
        # Without one, that of the stage: 50% for a series A.
        old = data("vc_method.py", "calculate", self.DEAL)
        self.assertEqual((old["inputs"]["required_ror"], old["inputs"]["stage"]), (50.0, "series_a"))

    def test_no_investment_and_too_large_a_one(self):
        out = data("vc_method.py", "calculate", dict(self.DEAL, investment=0))
        self.assertEqual(out["investor_ownership_pct"], 0)
        out = data("vc_method.py", "calculate", dict(self.DEAL, investment=100e6))  # 400 / 1.5^5 = 52.7 million
        self.assertLess(out["pre_money_valuation"], 0)
        self.assertTrue(out["notes"])
        self.assertIn("exit multiple", call("vc_method.py", "calculate", dict(self.DEAL, exit_multiple=0))["error"])


class FirstChicagoTest(unittest.TestCase):
    CASES = [{"probability": 0.25, "exit_value": 100e6}, {"probability": 0.5, "exit_value": 40e6},
             {"probability": 0.25, "exit_value": 10e6}]  # 25 + 20 + 2.5 = 47.5 million expected

    def test_rate_and_years_are_the_users(self):
        out = data("first_chicago_method.py", "calculate",
                   {"scenarios": self.CASES, "years_to_exit": 3, "discount_rate": 0.25})
        self.assertAlmostEqual(out["expected_present_value"], 47.5e6 / 1.25 ** 3, places=3)
        self.assertEqual((out["discount_rate"], out["scenarios"][0]["exit_year"]), (25.0, 3))
        out = data("first_chicago_method.py", "calculate", {"scenarios": self.CASES, "discount_rate": 0})
        self.assertAlmostEqual(out["expected_present_value"], 47.5e6, places=3)
        out = data("first_chicago_method.py", "calculate", {"scenarios": self.CASES})
        self.assertAlmostEqual(out["expected_present_value"], 47.5e6 / 1.4 ** 5, places=3)

    def test_probabilities_have_to_add_up(self):
        out = call("first_chicago_method.py", "calculate", {"scenarios": self.CASES[:2]})
        self.assertIn("75%", out["error"])


class AllMethodsTest(unittest.TestCase):
    INPUTS = {"berkus_scores": [0.5] * 5, "berkus_max_per_factor": 1e6, "vc_exit_metric": 50e6, "vc_multiple": 8,
              "vc_years": 5, "vc_investment": 5e6, "vc_required_return": 0.5, "rf_base": 3e6, "rf_step": 100e3,
              "scorecard": {"baseline": 4e6, "assessments": [1.25] * 7}, "scenarios": FirstChicagoTest.CASES,
              "fc_years": 3, "fc_discount_rate": 0.25, "risk_assessments": [1, -2] + [0] * 10}

    def test_the_inputs_of_every_tab_count(self):
        out = data("startup_summary.py", "comprehensive", self.INPUTS)
        value = {k: v["valuation"] for k, v in out["valuations_by_method"].items()}
        self.assertAlmostEqual(value["berkus"], 2.5e6)                    # 5 x half of a million
        self.assertAlmostEqual(value["scorecard"], 5e6, places=3)         # 4 million x 1.25
        self.assertAlmostEqual(value["risk_factor"], 2.9e6)               # 3 million + 1 - 2 steps
        self.assertAlmostEqual(value["vc_method"], 400e6 / 1.5 ** 5 - 5e6, places=2)
        # Before the new money, like the other methods.
        self.assertAlmostEqual(value["first_chicago"], 47.5e6 / 1.25 ** 3 - 5e6, places=2)
        summary, values = out["valuation_summary"], list(value.values())
        self.assertAlmostEqual(summary["median"], statistics.median(values), places=2)
        self.assertAlmostEqual(summary["high_low_multiple"], max(values) / min(values))
        self.assertAlmostEqual(summary["coefficient_of_variation_pct"],
                               statistics.stdev(values) / statistics.mean(values) * 100)
        self.assertNotIn("confidence", out["recommendation"])

    def test_median_of_four(self):
        inputs = {k: v for k, v in self.INPUTS.items() if k != "vc_exit_metric"}
        out = data("startup_summary.py", "comprehensive", inputs)
        values = sorted(v["valuation"] for v in out["valuations_by_method"].values())
        self.assertEqual(len(values), 4)
        self.assertAlmostEqual(out["valuation_summary"]["median"], (values[1] + values[2]) / 2, places=3)

    def test_a_round_that_does_not_work_is_left_out(self):
        out = data("startup_summary.py", "comprehensive", dict(self.INPUTS, vc_investment=60e6))
        self.assertEqual(sorted(out["valuations_by_method"]), ["berkus", "risk_factor", "scorecard"])
        self.assertEqual(len(out["notes"]), 2)

    def test_growth_is_not_a_seed(self):
        out = data("startup_summary.py", "comprehensive",
                   {"scorecard": {"stage": "growth", "assessments": [1] * 7}, "berkus_scores": [1] * 5})
        self.assertEqual(out["valuations_by_method"]["scorecard"]["valuation"], 5e6)


class RiskFactorTest(unittest.TestCase):
    def test_step(self):
        params = {"base_valuation": 3e6, "assessments": [2, -1] + [0] * 10}
        self.assertEqual(data("risk_factor_summation.py", "calculate", params)["final_valuation"], 3.25e6)
        params["adjustment_per_step"] = 1e6
        self.assertEqual(data("risk_factor_summation.py", "calculate", params)["final_valuation"], 4e6)


if __name__ == "__main__":
    unittest.main()

"""Reference checks for synergies/synergy_valuation.py (run: python -m unittest discover -s <this dir>).

Hand-computed reference case: extra revenue of 5% of 300,000,000 = 15,000,000 a year, reached evenly over 4 years.
At a 20% margin it adds 3,000,000 of yearly profit, 2,250,000 after 25% tax. At a 10% discount rate:
    years 1-4   2,250,000 x (0.25/1.1 + 0.50/1.21 + 0.75/1.331 + 1/1.4641)            =  4,245,739.70
    years 5-10  2,250,000 x (1/1.1^5 + ... + 1/1.1^10)                                =  6,693,078.73
    after 10    2,250,000 x 1.02 / (0.10 - 0.02) / 1.1^10                             = 11,060,273.12
    together                                                                           21,999,091.55
The same extra revenue taken as pure profit would be worth five times as much.
"""
import contextlib
import io
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..")))  # scripts/Analytics

from corporateFinance.synergies import synergy_valuation  # noqa: E402
from corporateFinance.synergies.synergy_valuation import SynergyInputError, SynergyValuation, _svc_value  # noqa: E402

BASE = {"revenue_synergy_pct": 0.05, "revenue_synergy_margin": 0.20, "cost_synergy_pct": 0.0, "integration_cost": 0.0,
        "discount_rate": 0.10, "tax_rate": 0.25, "target_revenue": 300e6}


def reply(*argv):
    out, saved, code = io.StringIO(), sys.argv, 0
    sys.argv = ["script"] + [a if isinstance(a, str) else json.dumps(a) for a in argv]
    try:
        with contextlib.redirect_stdout(out):
            synergy_valuation.main()
    except SystemExit as e:
        code = e.code
    finally:
        sys.argv = saved
    return json.loads(out.getvalue()), code


class SynergyValuationTest(unittest.TestCase):
    def test_reference_case(self):
        years = [0.25, 0.50, 0.75] + [1.0] * 7
        explicit = sum(2_250_000 * f / 1.1 ** (i + 1) for i, f in enumerate(years))
        terminal = 2_250_000 * 1.02 / 0.08 / 1.1 ** 10
        r = _svc_value(BASE)
        self.assertAlmostEqual(r["explicit_forecast_pv"], explicit, places=4)
        self.assertAlmostEqual(r["terminal_value_pv"], terminal, places=4)
        self.assertAlmostEqual(r["total_synergy_value"], 21_999_091.55, places=2)
        year4 = r["yearly_projections"][3]
        self.assertAlmostEqual(year4["revenue_synergy"], 15e6, places=6)
        self.assertAlmostEqual(year4["revenue_synergy_profit"], 3e6, places=6)

    def test_value_is_proportional_to_the_margin(self):
        full = _svc_value(dict(BASE, revenue_synergy_margin=1.0))["total_synergy_value"]
        self.assertAlmostEqual(full, 5 * _svc_value(BASE)["total_synergy_value"], places=3)
        self.assertEqual(_svc_value(dict(BASE, revenue_synergy_margin=0.0))["total_synergy_value"], 0.0)

    def test_margin_is_asked_for(self):
        p = {k: v for k, v in BASE.items() if k != "revenue_synergy_margin"}
        with self.assertRaises(SynergyInputError) as cm:
            _svc_value(p)
        self.assertEqual(cm.exception.missing, ["revenue_synergy_margin"])
        answer, code = reply("value", p)
        self.assertEqual((answer["success"], answer["missing_inputs"], code), (False, ["revenue_synergy_margin"], 1))
        # Cost synergies alone need no margin, and none is reported.
        r = _svc_value(dict(p, revenue_synergy_pct=0.0, cost_synergy_pct=0.10))
        self.assertNotIn("revenue_synergy_margin", r["valuation_assumptions"])

    def test_target_revenue_is_asked_for(self):
        p = {k: v for k, v in BASE.items() if k != "target_revenue"}
        with self.assertRaises(SynergyInputError) as cm:
            _svc_value(p)
        self.assertEqual(cm.exception.missing, ["target_revenue"])

    def test_cost_base(self):
        p = dict(BASE, revenue_synergy_pct=0.0, cost_synergy_pct=0.10, target_revenue=300e6)
        r = _svc_value(p)
        self.assertAlmostEqual(r["yearly_projections"][9]["cost_synergy"], 24e6, places=4)  # 10% of 80% of revenue
        self.assertIn("assumed cost base", " ".join(r["assumptions"]))
        r = _svc_value(dict(p, target_ebitda=90e6))
        self.assertAlmostEqual(r["yearly_projections"][9]["cost_synergy"], 21e6, places=4)  # 10% of 300 - 90
        self.assertIn("revenue less EBITDA", " ".join(r["assumptions"]))

    def test_integration_costs_reduce_tax(self):
        p = dict(BASE, revenue_synergy_pct=0.0, cost_synergy_pct=0.0, integration_cost=50e6, tax_rate=0.21)
        r = _svc_value(p)
        self.assertAlmostEqual(r["yearly_projections"][0]["net_cash_flow"], -30e6 * 0.79, places=4)
        self.assertAlmostEqual(r["yearly_projections"][1]["net_cash_flow"], -20e6 * 0.79, places=4)
        self.assertEqual(r["yearly_projections"][2]["net_cash_flow"], 0.0)

    def test_discount_rate_must_beat_the_growth(self):
        for rate in (0.02, 0.01, 0.0):
            with self.assertRaises(ValueError):
                _svc_value(dict(BASE, discount_rate=rate))

    def test_native_form_takes_profit(self):
        answer, code = reply("dcf", "3000000", "0", "0", "0.10")
        self.assertEqual((answer["success"], code), (True, 0))
        years = sum(2_250_000 / 1.1 ** y for y in range(1, 11))
        self.assertAlmostEqual(answer["data"]["explicit_forecast_pv"], years, places=4)

    def test_inputs_are_not_changed(self):
        revenue, cost, integration = [1.0], [2.0], [3.0]
        SynergyValuation().value_synergies_dcf(revenue, cost, integration)
        self.assertEqual((revenue, cost, integration), ([1.0], [2.0], [3.0]))


if __name__ == "__main__":
    unittest.main()

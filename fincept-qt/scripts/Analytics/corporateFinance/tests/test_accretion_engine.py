"""Reference checks for merger_models/accretion_engine.py (run: python -m unittest discover -s <this dir>).

Hand-computed reference case (the M&A tab's default deal, all-debt-funded cash part):
    acquirer NI 150,000,000 / 200,000,000 shares        -> standalone EPS 0.75
    price 500,000,000, 60% cash -> cash 300,000,000 (new debt at 6% -> interest 18,000,000),
                                   stock 200,000,000 at 15.00 -> 13,333,333.33 new shares
    target NI 40,000,000, tax 21%, no synergies
    pro forma NI = 150,000,000 + 40,000,000 - 18,000,000 x 0.79 = 175,780,000
    pro forma EPS = 175,780,000 / 213,333,333.33 = 0.823968750
    accretion = 0.823968750 / 0.75 - 1 = +9.86250%
Breakeven check (synergies phased 100% in year 1): with a 25x P/E price on a 0.75 EPS acquirer the deal dilutes;
the closed-form breakeven synergies must make year-1 EPS change exactly zero.
Pro forma projection at 8% a year, year 3 by hand: (150,000,000 + 40,000,000) x 1.08^2 - 18,000,000 x 0.79
    = 221,616,000 - 14,220,000 = 207,396,000 ; / 213,333,333.33 = 0.972168750
"""
import contextlib
import io
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..")))  # scripts/Analytics

from corporateFinance.merger_models import contribution_analysis, merger_model  # noqa: E402
from corporateFinance.merger_models.accretion_engine import (  # noqa: E402
    AccretionInputError, analyze, normalize, project, _year)

BASE = {
    "acquirer": {"revenue": 1e9, "ebitda": 250e6, "net_income": 150e6, "shares": 200e6, "share_price": 15.0},
    "target": {"revenue": 300e6, "net_income": 40e6},
    "deal_value": 500e6, "premium": 0.30, "cash_pct": 0.60,
    "cost_of_debt": 0.06, "cash_yield": 0.0, "tax_rate": 0.21,
    "synergies": 0.0, "synergy_phase": [1.0, 1.0, 1.0],
}


class AccretionEngineTest(unittest.TestCase):
    def test_reference_case(self):
        r = analyze(BASE)
        ad = r["accretion_dilution"]
        self.assertAlmostEqual(ad["standalone_eps"], 0.75, places=12)
        self.assertAlmostEqual(r["deal_overview"]["new_shares_issued"], 200e6 / 15.0, places=4)
        self.assertAlmostEqual(ad["pro_forma_eps"], 175_780_000 / (200e6 + 200e6 / 15.0), places=12)
        self.assertAlmostEqual(ad["accretion_dilution_pct"], 9.8625, places=6)
        self.assertEqual(ad["status"], "Accretive")

    def test_bridge_reconciles(self):
        p = dict(BASE, synergies=30e6, synergy_phase=[0.5, 1.0, 1.0], integration_costs_y1=12e6,
                 amortization=5e6, cash_from_balance_sheet=100e6, cash_yield=0.04)
        r = analyze(p)
        steps = r["eps_bridge"]
        total = steps[0]["value"] + sum(s["value"] for s in steps[1:-1])
        self.assertAlmostEqual(total, steps[-1]["value"], places=12)
        self.assertAlmostEqual(steps[-1]["value"], r["accretion_dilution"]["pro_forma_eps"], places=12)
        # Hand figures for this case: synergies after tax per standalone share = 15e6 x 0.79 / 200e6
        self.assertAlmostEqual(steps[2]["value"], 15e6 * 0.79 / 200e6, places=12)
        # interest: (300e6 - 100e6) x 6% = 12e6 ; forgone on cash: 100e6 x 4% = 4e6
        self.assertAlmostEqual(steps[5]["value"], -12e6 * 0.79 / 200e6, places=12)
        self.assertAlmostEqual(steps[6]["value"], -4e6 * 0.79 / 200e6, places=12)

    def test_breakeven_is_eps_neutral(self):
        p = dict(BASE, deal_value=25 * 40e6, cash_pct=0.0)  # all stock at 25x target earnings vs 20x acquirer P/E
        r = analyze(p)
        self.assertLess(r["accretion_dilution"]["eps_change"], 0)
        be = r["breakeven_synergies"]
        self.assertIsNotNone(be)
        x = normalize(p)
        y = _year(x, 1, x["price"], x["cash_pct"], be)
        self.assertAlmostEqual(y["eps_change"], 0.0, places=12)

    def test_sensitivity_base_cell_matches_headline(self):
        p = dict(BASE, synergies=20e6)
        r = analyze(p)
        s = r["sensitivity"]
        self.assertAlmostEqual(s["accretion_premium_synergies"][s["base_row"]][s["base_col"]],
                               r["accretion_dilution"]["accretion_dilution_pct"], places=9)
        self.assertAlmostEqual(s["accretion_premium_cash"][s["base_row"]][s["base_col_cash"]],
                               r["accretion_dilution"]["accretion_dilution_pct"], places=9)
        self.assertAlmostEqual(s["row_values"][s["base_row"]], 30.0, places=9)
        # Premium 40% (one row down): price = 500e6 / 1.3 x 1.4
        price = 500e6 / 1.3 * 1.4
        x = normalize(p)
        self.assertAlmostEqual(s["accretion_premium_synergies"][s["base_row"] + 1][s["base_col"]],
                               _year(x, 1, price, 0.6, 20e6)["accretion_dilution_pct"], places=9)

    def test_missing_inputs_named(self):
        p = dict(BASE, acquirer={"net_income": 150e6, "shares": 200e6})  # no share price, 40% stock
        with self.assertRaises(AccretionInputError) as cm:
            analyze(p)
        self.assertEqual(cm.exception.missing, ["acquirer_share_price"])
        # All cash: the share price is not needed.
        r = analyze(dict(p, cash_pct=1.0))
        self.assertEqual(r["deal_overview"]["new_shares_issued"], 0.0)

    def test_three_years_grow(self):
        r = analyze(dict(BASE, earnings_growth=0.10))
        self.assertAlmostEqual(r["years"][2]["acquirer_net_income"], 150e6 * 1.21, places=4)


FULL = dict(BASE, synergies=30e6, synergy_phase=[0.25, 0.75, 1.0], integration_costs_y1=12e6,
            integration_costs_y2=6e6, amortization=5e6, cash_from_balance_sheet=100e6, cash_yield=0.04,
            earnings_growth=0.0)


class ProFormaProjectionTest(unittest.TestCase):
    def test_year_one_is_the_accretion_headline(self):
        for deal in (BASE, FULL):
            eps = analyze(deal)["accretion_dilution"]["pro_forma_eps"]
            for growth in (0.0, 0.08, -0.10):
                r = project(dict(deal, years=3, revenue_growth=growth))
                self.assertAlmostEqual(r["projections"][0]["eps"], eps, places=12)

    def test_same_growth_gives_the_same_three_years(self):
        a = analyze(dict(FULL, earnings_growth=0.08))["years"]
        b = project(dict(FULL, earnings_growth=0.08, years=3, revenue_growth=0.08))
        for y in range(3):
            self.assertAlmostEqual(b["projections"][y]["eps"], a[y]["pro_forma_eps"], places=12)
        self.assertFalse(any("grows earnings" in note for note in b["notes"]))  # only the missing EBITDA is noted

    def test_year_three_by_hand(self):
        r = project(dict(BASE, years=3, revenue_growth=0.08))
        last = r["projections"][2]
        self.assertEqual(r["pro_forma"], last)
        self.assertAlmostEqual(last["net_income"], 207_396_000.0, places=3)
        self.assertAlmostEqual(last["eps"], 0.972168750, places=9)
        self.assertAlmostEqual(last["revenue"], 1.3e9 * 1.08 ** 2, places=3)
        self.assertAlmostEqual(last["net_margin_pct"], 207_396_000.0 / (1.3e9 * 1.08 ** 2) * 100, places=9)

    def test_ebitda_only_when_both_companies_gave_it(self):
        r = project(dict(BASE, years=2, revenue_growth=0.0))
        self.assertEqual(r["missing_inputs"], ["target_ebitda"])
        self.assertNotIn("ebitda", r["projections"][0])
        self.assertIn("target's EBITDA", r["notes"][0])
        r = project(dict(FULL, target=dict(BASE["target"], ebitda=60e6), years=5, revenue_growth=0.0))
        self.assertNotIn("missing_inputs", r)
        # year 1: 250 + 60 + 25% x 30 synergies - 12 integration ; year 2: + 22.5 - 6 ; from year 3: + 30
        self.assertEqual([round(y["ebitda"] / 1e6, 6) for y in r["projections"]], [305.5, 326.5, 340.0, 340.0, 340.0])
        self.assertAlmostEqual(r["standalone_vs_proforma"]["ebitda"]["difference"], -4.5e6, places=4)

    def test_horizon_and_growth_limits(self):
        self.assertEqual(len(project(dict(BASE, years=40, revenue_growth=0.0))["projections"]), 10)
        self.assertEqual(len(project(dict(BASE, years=0, revenue_growth=0.0))["projections"]), 1)
        with self.assertRaises(ValueError):
            project(dict(BASE, years=2, revenue_growth=-1.0))

    def test_different_growth_is_said(self):
        notes = " ".join(project(dict(FULL, years=3, revenue_growth=0.08))["notes"])
        self.assertIn("0.0% a year instead of 8.0%", notes)

    def test_missing_share_price_is_asked_for(self):
        with self.assertRaises(AccretionInputError) as cm:
            project(dict(BASE, acquirer={"net_income": 150e6, "shares": 200e6}, years=3, revenue_growth=0.05))
        self.assertEqual(cm.exception.missing, ["acquirer_share_price"])


def _reply(module, *argv):
    """The JSON answer of a script's main() and its exit code."""
    out, saved, code = io.StringIO(), sys.argv, 0
    sys.argv = ["script"] + [a if isinstance(a, str) else json.dumps(a) for a in argv]
    try:
        with contextlib.redirect_stdout(out):
            module.main()
    except SystemExit as e:
        code = e.code
    finally:
        sys.argv = saved
    return json.loads(out.getvalue()), code


class MergerCommandsTest(unittest.TestCase):
    def test_every_command_has_the_same_year_one(self):
        eps = []
        for command in ("accretion_dilution", "pro_forma", "build"):
            reply, code = _reply(merger_model, command, dict(FULL, years=1))
            self.assertEqual((reply["success"], code), (True, 0))
            data = reply["data"]
            eps.append(data["accretion_dilution"]["pro_forma_eps"] if "accretion_dilution" in data
                       else data["pro_forma"]["eps"])
        self.assertAlmostEqual(eps[0], eps[1], places=12)
        self.assertAlmostEqual(eps[0], eps[2], places=12)

    def test_missing_input_is_named_in_the_reply(self):
        deal = dict(BASE, acquirer={"net_income": 150e6, "shares": 200e6})
        for command in ("accretion_dilution", "pro_forma", "build"):
            reply, code = _reply(merger_model, command, deal)
            self.assertEqual((reply["success"], reply["missing_inputs"], code), (False, ["acquirer_share_price"], 1))


class ContributionTest(unittest.TestCase):
    PARAMS = {"acquirer": {"revenue": 1e9, "ebitda": 250e6, "net_income": 150e6},
              "target": {"revenue": 300e6, "net_income": 40e6}, "ownership_split": 0.3}

    def test_ebitda_is_not_estimated(self):
        data = _reply(contribution_analysis, "analyze", self.PARAMS)[0]["data"]
        self.assertEqual(data["ebitda_contribution"], {"acquirer_pct": None, "target_pct": None})
        self.assertEqual(data["missing_inputs"], ["target_ebitda"])
        self.assertAlmostEqual(data["revenue_contribution"]["target_pct"], 300 / 1300 * 100, places=9)
        self.assertAlmostEqual(data["ownership"]["target_pct"], 30.0, places=9)

    def test_ebitda_given(self):
        params = dict(self.PARAMS, target={"revenue": 300e6, "ebitda": 50e6, "net_income": 40e6})
        data = _reply(contribution_analysis, "analyze", params)[0]["data"]
        self.assertAlmostEqual(data["ebitda_contribution"]["target_pct"], 50 / 300 * 100, places=9)
        self.assertNotIn("missing_inputs", data)

    def test_ownership_is_not_assumed(self):
        params = {k: v for k, v in self.PARAMS.items() if k != "ownership_split"}
        data = _reply(contribution_analysis, "analyze", params)[0]["data"]
        self.assertEqual(data["ownership"], {"acquirer_pct": None, "target_pct": None})
        self.assertIn("ownership_split", data["missing_inputs"])
        params.update(acquirer_market_cap=3e9, target_deal_value=1e9)
        data = _reply(contribution_analysis, "analyze", params)[0]["data"]
        self.assertAlmostEqual(data["ownership"]["target_pct"], 25.0, places=9)

    def test_no_share_of_a_loss(self):
        params = dict(self.PARAMS, acquirer={"revenue": 1e9, "ebitda": 250e6, "net_income": -150e6})
        data = _reply(contribution_analysis, "analyze", params)[0]["data"]
        self.assertEqual(data["net_income_contribution"], {"acquirer_pct": None, "target_pct": None})
        self.assertIn("net income", data["notes"][-1])


if __name__ == "__main__":
    unittest.main()

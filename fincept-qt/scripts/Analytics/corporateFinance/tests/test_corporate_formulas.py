"""Hand-worked checks of the merger, synergy, regression and option calculators
(run: python -m unittest discover -s <this dir>)."""
import contextlib
import io
import json
import os
import sys
import unittest
from datetime import datetime, timedelta

HERE = os.path.dirname(os.path.abspath(__file__))
ANALYTICS = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path[:0] = [ANALYTICS, os.path.join(ANALYTICS, "options")]

import gex_calculator  # noqa: E402
import straddle_simulator  # noqa: E402
from corporateFinance.advanced_analytics import monte_carlo_valuation, regression_analysis  # noqa: E402
from corporateFinance.deal_structure import exchange_ratio  # noqa: E402
from corporateFinance.merger_models.accretion_engine import analyze  # noqa: E402
from corporateFinance.merger_models.merger_model import MergerModel  # noqa: E402
from corporateFinance.synergies import cost_synergies, revenue_synergies  # noqa: E402
from corporateFinance.valuation import dcf_model, precedent_transactions  # noqa: E402


def reply(module, *argv):
    """The JSON a script answers when it is run with these arguments."""
    out, saved = io.StringIO(), sys.argv
    sys.argv = ["script"] + [a if isinstance(a, str) else json.dumps(a) for a in argv]
    try:
        with contextlib.redirect_stdout(out), contextlib.suppress(SystemExit):
            module.main()
    finally:
        sys.argv = saved
    return json.loads(out.getvalue())


class PredictionRange(unittest.TestCase):
    def test_a_line_through_six_points_by_hand(self):
        # x = 0..5, y = 2x + (1, -1, 0, 0, -1, 1): slope 2, intercept 0, residual squares 4 over 4 degrees of
        # freedom = 1. At x = 10: 1 + 1/6 + (10 - 2.5)^2 / 17.5 = 4.380952; t(97.5 %, 4) = 2.776445.
        noise = [1, -1, 0, 0, -1, 1]
        comps = [{"ev": 2.0 * x + e, "revenue": float(x)} for x, e in zip(range(6), noise)]
        analyzer = regression_analysis.MARegression()
        out = analyzer.multiple_regression_valuation(comps, {"revenue": 10.0})
        half = 2.7764451 * 4.3809524 ** 0.5
        self.assertAlmostEqual(out["predicted_value"], 20.0, places=9)
        self.assertAlmostEqual(out["prediction_interval"]["upper"], 20 + half, places=5)
        self.assertAlmostEqual(out["prediction_interval"]["lower"], 20 - half, places=5)


class Premium(unittest.TestCase):
    def test_a_premium_above_100_percent(self):
        for sent in (1.5, 150):  # a fraction from the panel, a percentage from a direct call
            argv = exchange_ratio._service_argv(["x", "calculate", json.dumps(
                {"acquirer_price": 100, "target_price": 50, "premium": sent})])
            self.assertEqual(float(argv[-1]), 125.0)


class CashOnHand(unittest.TestCase):
    def test_a_grid_cell_is_the_deal_it_stands_for(self):
        deal = {"acquirer": {"net_income": 150e6, "shares": 200e6, "share_price": 15.0}, "target": {"net_income": 40e6},
                "deal_value": 500e6, "cash_pct": 0.60, "cash_from_balance_sheet": 500e6, "cost_of_debt": 0.06,
                "cash_yield": 0.04, "tax_rate": 0.21, "synergies": 0.0}
        # All cash, all of it on hand: 190m less 4 % forgone on 500m after tax, on the 200m shares there were.
        eps = (190e6 - 500e6 * 0.04 * 0.79) / 200e6
        typed = analyze(dict(deal, cash_pct=1.0))["accretion_dilution"]
        self.assertAlmostEqual(typed["pro_forma_eps"], eps, places=12)
        found = json.dumps(analyze(deal)["sensitivity"])
        self.assertIn("%.4f" % ((eps / 0.75 - 1) * 100), found.replace("16.133333333333", "16.1333"))


class CompleteModel(unittest.TestCase):
    ACQUIRER = {"revenue": 1e9, "cogs": 5e8, "sg_a": 2e8, "r_d": 5e7, "depreciation": 5e7, "interest_expense": 1e7,
                "net_income": 150e6, "eps": 0.75, "shares_outstanding": 200e6, "total_assets": 2e9,
                "total_liabilities": 8e8, "shareholders_equity": 1.2e9, "cash": 2e8, "debt": 3e8, "ebitda": 2.5e8}
    TARGET = {"revenue": 3e8, "cogs": 1.5e8, "sg_a": 6e7, "r_d": 1e7, "depreciation": 2e7, "interest_expense": 5e6,
              "net_income": 43e6, "eps": 0, "shares_outstanding": 0, "total_assets": 4e8, "total_liabilities": 1.5e8,
              "shareholders_equity": 2.5e8, "cash": 3e7, "debt": 1e8, "ebitda": 8e7}
    TERMS = {"purchase_price": 5e8, "cash_consideration": 4e8, "stock_consideration": 1e8, "acquirer_stock_price": 15.0,
             "tax_rate": 0.21, "synergies": 2e7}

    def build(self, **terms):
        model = MergerModel(self.ACQUIRER, self.TARGET, dict(self.TERMS, **terms))
        return model.build_complete_model()

    def test_the_balance_sheet_balances(self):
        # Assets 2,000 + 400 + goodwill 250 - cash paid 200; liabilities 800 + 150 + new debt 200; equity 1,200 + 100.
        sheet = self.build()["pro_forma_balance_sheet"]
        self.assertAlmostEqual(sheet["total_assets"], 2450e6, places=2)
        self.assertAlmostEqual(sheet["shareholders_equity"], 1300e6, places=2)
        self.assertAlmostEqual(sheet["total_assets"], sheet["total_liabilities"] + sheet["shareholders_equity"], places=2)

    def test_all_synergies_reach_profit(self):
        gain = (self.build()["pro_forma_year1"]["net_income"] - self.build(synergies=0)["pro_forma_year1"]["net_income"])
        self.assertAlmostEqual(gain, 20e6 * 0.25 * 0.79, places=2)  # a quarter of them in year 1, after tax

    def test_break_even_synergies_break_even(self):
        needed = self.build(synergies=1.0, purchase_price=20e8, stock_consideration=16e8)["breakeven_synergies"]
        self.assertGreater(needed, 1e6)
        at = self.build(synergies=needed, purchase_price=20e8, stock_consideration=16e8)
        self.assertAlmostEqual(at["pro_forma_year1"]["eps"], 0.75, places=9)

    def test_a_higher_price_costs_more(self):
        table = self.build()["sensitivity_analysis"]["purchase_price"]["sensitivity_data"]
        for row in (table[0], table[-1]):  # each row is the deal typed in at that price, in the same mix
            ratio = row["purchase_price"] / 5e8
            deal = self.build(purchase_price=5e8 * ratio, cash_consideration=4e8 * ratio, stock_consideration=1e8 * ratio)
            self.assertAlmostEqual(row["pro_forma_eps"], deal["pro_forma_year1"]["eps"], places=12)
        self.assertGreater(table[0]["pro_forma_eps"], table[-1]["pro_forma_eps"])


class Synergies(unittest.TestCase):
    CROSS_SELL = {"synergy_type": "cross_sell", "acquirer_customers": 1000, "target_customers": 500, "acquirer_arpu": 100,
                  "target_arpu": 80, "cross_sell_rate": 0.1, "ramp_years": 1, "discount_rate": 0.10, "tax_rate": 0.25}

    def test_only_the_margin_on_extra_sales_is_profit(self):
        out = reply(revenue_synergies, "calculate", dict(self.CROSS_SELL, revenue_synergy_margin=0.4))["data"]
        sales = 500 * 0.1 * 100 + 1000 * 0.1 * 80
        self.assertAlmostEqual(out["total_pv"], sum(sales * 0.4 * 0.75 / 1.1 ** y for y in range(1, 5)), places=6)

    def test_the_margin_has_to_be_given(self):
        self.assertIn("revenue_synergy_margin", json.dumps(reply(revenue_synergies, "calculate", self.CROSS_SELL)))

    def test_five_percent_is_five_percent(self):
        out = reply(revenue_synergies, "calculate", {"combined_revenue": 1e9, "synergy_pct": 0.05})
        self.assertIn(50e6, [round(v, 3) for v in out["data"].values() if isinstance(v, float)])
        out = reply(cost_synergies, "calculate", {"combined_spend": 1e9, "synergy_pct": 0.05})
        self.assertIn(50e6, [round(v, 3) for v in out["data"].values() if isinstance(v, float)])


class Inputs(unittest.TestCase):
    def test_dcf_uses_the_figures_given(self):
        _, fcf, _, _, sheet, _ = dcf_model._svc_dcf_inputs(
            {"ebitda": 250e6, "depreciation": 50e6, "debt": 800e6, "net_debt": 500e6, "revenue": 1e9})
        self.assertEqual(fcf["ebit"], 200e6)
        self.assertEqual(sheet["cash"], 300e6)

    def test_a_deal_shows_its_own_value(self):
        comp = precedent_transactions._svc_comp_from_deal(
            {"deal_value": 1000e6, "enterprise_value": 1400e6, "revenue": 700e6})
        self.assertEqual((comp.deal_value, comp.ev_revenue), (1000e6, 2.0))

    def test_growth_of_150_percent_is_not_1_5(self):
        def upper(growth):
            out = reply(monte_carlo_valuation, "run", {
                "base_valuation": 1e9, "rev_growth_mean": growth, "rev_growth_std": 0.05, "margin_mean": 0.25,
                "margin_std": 0.05, "discount_rate": 0.10, "simulations": 500})
            self.assertTrue(out["success"], out)
            return json.dumps(out["data"], sort_keys=True)
        self.assertNotEqual(upper(1.5), upper(0.015))


class OptionTools(unittest.TestCase):
    def test_the_expiry_sets_the_time_left(self):
        in_90_days = (datetime.now() + timedelta(days=90)).strftime("%d%b%y").upper()
        self.assertAlmostEqual(gex_calculator._resolve_time_to_expiry({"expiry": in_90_days}) * 365, 90, places=9)
        self.assertAlmostEqual(gex_calculator._resolve_time_to_expiry({"expiry": "?"}) * 365, 7, places=9)

    def test_a_straddle_moves_when_the_price_has_moved_enough(self):
        def candle(t, spot, ce, pe, ce_next, pe_next):
            return {"time": t, "spot": spot, "options": {"100": {"ce": ce, "pe": pe}, "150": {"ce": ce_next, "pe": pe_next}}}
        # The nearest strike changes at 125, but 130 is only 30 away from the entry at 100.
        run = {"candles": [candle(1, 100, 10, 10, 2, 50), candle(2, 130, 30, 1, 9, 22), candle(3, 100, 5, 5, 1, 50)],
               "lot_size": 1, "lots": 1, "adjustment_points": 50}
        summary = straddle_simulator.simulate(run)["summary"]
        self.assertEqual((summary["total_adjustments"], summary["total_pnl"]), (0, 10.0))


if __name__ == "__main__":
    unittest.main()

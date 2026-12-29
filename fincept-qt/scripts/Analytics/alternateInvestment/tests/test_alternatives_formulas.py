"""Hand-worked checks of the calculators behind Alternative Investments (run: python -m pytest tests).

Every expected number is worked out in the test that uses it, not taken from the code.
"""
import os
import sys
from decimal import Decimal

HERE = os.path.dirname(os.path.abspath(__file__))
MODULE = os.path.abspath(os.path.join(HERE, ".."))
sys.path[:0] = [MODULE, os.path.abspath(os.path.join(MODULE, "..", ".."))]

import cli  # noqa: E402
from base_analytics import FinancialMath  # noqa: E402
from real_estate_proforma import proforma  # noqa: E402


def run(command, data, method):
    out = cli.run_command(command, data, method)
    assert out.get("success"), out
    return out["metrics"]


def near(a, b, tol=1e-9):
    return abs(a - b) < tol


def test_roll_yield_is_a_loss_in_contango():
    curve = {"spot_price": 80, "futures_prices": {"1": 82, "2": 84, "3": 87}}
    roll = run("natural-resources", curve, "contango")["roll_yield"]
    assert near(float(roll["roll_yield"]), -2 / 82)  # sell at 82, buy at 84
    curve["futures_prices"] = {"1": 84, "2": 82}
    assert near(float(run("natural-resources", curve, "contango")["roll_yield"]["roll_yield"]), 2 / 84)


def test_i_bond_and_tips_are_compared_without_inflation():
    # Composite 0.4 % + 2 x 1.5 % + 0.4 % x 1.5 % = 3.406 %, but only the 0.4 % is on top of inflation.
    bond = {"fixed_rate": 0.004, "inflation_rate": 0.015, "tips_yield": 0.02}
    m = run("ibonds", bond, "compare_tips")
    assert m["rate_advantage"] == "TIPS" and near(m["rate_difference_vs_tips"], -0.016)
    assert near(m["i_bond_rate"], 0.03406) and near(m["i_bond_real_rate"], 0.004)


def test_i_bond_compounds_twice_a_year():
    bond = {"face_value": 10000, "fixed_rate": 0.004, "inflation_rate": 0.015, "years_held": 10}
    assert near(run("ibonds", bond, "composite_rate")["current_value"], 10000 * 1.01703 ** 20, 1e-6)
    bond["years_held"] = 1  # the last three months are given up: 9 months, one and a half periods, are left
    m = run("ibonds", bond, "penalty")
    assert near(m["net_value"], 10000 * 1.01703 ** 1.5, 1e-6)
    assert near(m["net_value"] + m["penalty_amount"], 10000 * 1.01703 ** 2, 1e-6)


def test_a_distribution_after_the_valuation_counts_once():
    flows = [{"date": "2022-01-15", "type": "call", "amount": 1_000_000},
             {"date": "2023-01-15", "type": "call", "amount": 500_000},
             {"date": "2025-12-31", "type": "nav", "amount": 2_000_000},
             {"date": "2026-03-15", "type": "distribution", "amount": 600_000}]
    m = run("private-capital", {"cash_flows": flows}, "metrics")
    assert near(m["dpi"], 0.6 / 1.5) and near(m["rvpi"], 1.4 / 1.5) and near(m["tvpi"], 2 / 1.5)
    assert m["nav_date"] == "2026-03-15"


def test_irr_of_a_fund_that_lost_money_or_made_none():
    def irr(nav):
        flows = [{"date": "2020-01-01", "type": "call", "amount": 1_000_000},
                 {"date": "2024-12-30", "type": "nav", "amount": nav}]  # 1825 days, five years of 365
        return run("private-capital", {"cash_flows": flows}, "metrics")["irr"]
    assert near(irr(200_000), 0.2 ** 0.2 - 1, 1e-6)  # -27.5 %: this one had no answer at all
    assert near(irr(1_000_000), 0.0, 1e-6)
    assert near(irr(3_000_000), 3 ** 0.2 - 1, 1e-6)


def test_a_leveraged_fund_pays_for_what_it_borrows():
    # The fund day by day on an index that rises evenly: 3 x its move, less two parts borrowed, less the fee.
    days, wealth, step = 252, 1.0, 1.08 ** (1 / 252) - 1
    for _ in range(days):
        wealth *= 1 + 3 * step - 2 * 0.04 / days - 0.0095 / days
    fund = {"leverage_ratio": 3, "index_return": 0.08, "index_volatility": 1e-6, "expense_ratio": 0.0095,
            "risk_free_rate": 0.04, "holding_years": 1}
    path = run("leveraged-funds", fund, "decay")["expected_path"]
    assert near(path["expected_fund_annual_return"], wealth - 1, 1e-3)
    assert near(path["financing_cost_annual"], 0.08)


def test_the_tax_rate_entered_is_the_one_used():
    m = run("asset-location", {"tax_bracket": 0.24, "municipal_yield": 0.03, "taxable_yield": 0.04}, "muni_bond")
    assert near(m["tax_equivalent_yield"], 0.03 / 0.76) and m["recommendation"] == "Taxable"


def test_sheltering_reits_is_worth_the_tax_drag():
    m = run("asset-location", {"asset_class": "reits", "asset_value": 100_000, "years": 5, "tax_bracket": 0.24},
            "value_added")
    # 8 % a year sheltered, 3 % of it lost every year in a taxable account.
    assert near(m["value_added"], 100_000 * (1.08 ** 5 - 1.05 ** 5), 1e-4)


def test_the_advice_and_its_worth_agree():
    for kind in ("reits", "high_yield_bonds", "stocks", "municipal_bonds", "tips", "commodities", "cash"):
        data = {"asset_class": kind, "asset_value": 100_000, "years": 5, "tax_bracket": 0.24}
        advice = run("asset-location", data, "optimal")["optimal_account"]
        assert (run("asset-location", data, "value_added")["value_added"] > 0) == (advice == "tax_deferred"), kind


def test_every_asset_class_of_the_form_has_an_entry():
    assert run("asset-location", {"asset_class": "stocks"}, "optimal")["optimal_account"] == "taxable"
    assert run("asset-location", {"asset_class": "tips"}, "optimal")["optimal_account"] == "tax_deferred"


def test_no_performance_fee_while_the_investor_is_under_water():
    fund = {"gross_return": 0.02, "years": 10, "management_fee": 0.02, "performance_fee": 0.20, "hurdle_rate": 0}
    results = run("managed-futures", fund, "fee_impact")["results"]
    assert near(results["net_wealth_final"], 100 * (0.98 * 1.02) ** 10, 1e-6)  # 99.6, never above the first 100


def test_money_added_later_is_part_of_the_equity():
    # Interest-only at 10 % on 80 against rent of 5: 3 short every year, for two years. Sold at 5 / 5 % = 100.
    out = proforma({"price": 100, "closing_costs": 0, "gross_rent": 5, "rent_growth": 0, "vacancy": 0, "opex_growth": 0,
                    "interest_rate": 0.10, "ltv": 0.80, "io_years": 5, "hold_years": 2, "exit_cap": 0.05,
                    "selling_costs": 0})
    assert [round(x, 9) for x in out["levered_flows"]] == [-20, -3, 17]
    assert near(out["summary"]["equity_multiple"], 17 / 23)


def test_value_at_risk_counts_the_tail_and_keeps_its_sign():
    ladder = [Decimal(i) for i in range(1, 101)]
    assert FinancialMath.var_historical([x - 50 for x in ladder]) == 45  # -49 ... -45: the 5th worst of 100
    assert FinancialMath.var_historical(ladder) == -5  # even the bad periods gained

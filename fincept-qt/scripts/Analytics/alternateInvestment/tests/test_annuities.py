"""Fixed, inflation-indexed, variable and equity-indexed annuities, called as the screen calls them.

Every expected value can be checked by hand: the comment beside it shows the sum.

Run:  python -m pytest -q scripts/Analytics/alternateInvestment/tests/test_annuities.py
"""
import json
import math
import os
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ALT = os.path.dirname(HERE)
sys.path.insert(0, ALT)

import cli  # noqa: E402


def run(command, method, **inputs):
    result = cli.run_command(command, inputs, method)
    assert result["success"], result.get("error")
    json.dumps(result, default=cli.decimal_default if hasattr(cli, "decimal_default") else float, allow_nan=False)
    return result["metrics"]


def near(value, expected, tolerance=1e-6):
    return abs(float(value) - expected) <= tolerance


# ── A fixed annuity against money you manage yourself ────────────────────────

FIXED = {"premium": 100000, "annual_payout_rate": 0.05, "payout_years": 20}


def test_self_managed_money_stops_paying_when_it_is_gone():
    m = run("annuities", "self_insurance", **FIXED, alternative_return=0.0, withdrawal_rate=0.08)
    own = m["self_insurance_option"]
    # 100,000 without interest pays 8,000 twelve times, 4,000 in year 13 and nothing afterwards.
    assert own["runs_out_in_year"] == 13
    assert own["years_of_full_income"] == 12
    assert near(own["total_income"], 100000)
    assert own["bequest_value"] == 0
    assert near(m["annuity_option"]["total_income"], 100000)  # 20 x 5,000
    assert m["winner_by_metric"]["annual_income"] == "Self-Insurance"
    assert m["winner_by_metric"]["total_income"] == "Equal"
    assert "runs out in year 13" in m["analysis_recommendation"]


def test_self_managed_money_that_lasts():
    m = run("annuities", "self_insurance", **FIXED, alternative_return=0.04, withdrawal_rate=0.04)
    own = m["self_insurance_option"]
    assert own["runs_out_in_year"] is None
    assert own["years_of_full_income"] == 20
    assert near(own["total_income"], 80000)
    assert near(own["bequest_value"], 100000)  # only the interest is spent
    assert m["analysis_recommendation"].startswith("Self-Insurance preferred")


def test_money_used_up_exactly_at_the_end_did_not_run_out():
    m = run("annuities", "self_insurance", **FIXED, alternative_return=0.0, withdrawal_rate=0.05)
    own = m["self_insurance_option"]
    assert own["runs_out_in_year"] is None
    assert near(own["total_income"], 100000)
    assert near(own["bequest_value"], 0)
    assert m["winner_by_metric"]["annual_income"] == "Equal"


def test_a_premium_that_never_comes_back():
    m = run("annuities", "payouts", premium=100000, annual_payout_rate=0.04, payout_years=20)
    assert "80%" in m["interpretation"] and "not recovered" in m["interpretation"]
    m = run("annuities", "payouts", premium=100000, annual_payout_rate=0.08, payout_years=20)
    assert m["interpretation"] == "Must live 12.5 years to recover premium"


# ── An indexed annuity against a fixed one ───────────────────────────────────

INDEXED = {"acquisition_price": 100000, "real_payout_rate": 0.04, "age": 65, "inflation_rate": 0.03,
           "fixed_payout_rate": 0.055}


def test_the_year_the_indexed_payment_overtakes():
    m = run("inflation-annuity", "compare_fixed", **INDEXED, payout_years=20)
    # 4,000 x 1.03^10 = 5,375.67 and 4,000 x 1.03^11 = 5,536.94: year 12 is the first above 5,500.
    assert m["crossover_year"] == 12
    assert m["crossover_age"] == 77
    assert "from year 12, at age 77" in m["analysis_note"]


def test_no_crossover_is_no_year():
    m = run("inflation-annuity", "compare_fixed", **INDEXED, payout_years=10)
    assert m["crossover_year"] is None and m["crossover_age"] is None
    assert "does not overtake within 10 years" in m["analysis_note"] and "until year 12" in m["analysis_note"]
    flat = dict(INDEXED, inflation_rate=0.0)
    m = run("inflation-annuity", "compare_fixed", **flat, payout_years=20)
    assert m["crossover_year"] is None
    assert "does not overtake at 0.0% inflation" in m["analysis_note"]


def test_an_indexed_annuity_that_pays_more_at_once():
    m = run("inflation-annuity", "compare_fixed", **dict(INDEXED, real_payout_rate=0.06), payout_years=20)
    assert m["crossover_year"] == 1
    assert "pays more from the first year (6,000 against 5,500 a year)" in m["analysis_note"]
    m = run("inflation-annuity", "compare_fixed", **dict(INDEXED, real_payout_rate=0.055), payout_years=20)
    assert m["crossover_year"] == 2
    assert "starts level" in m["analysis_note"]


# ── An indexed annuity against a TIPS ladder ─────────────────────────────────

def test_the_ladder_pays_back_its_principal_too():
    m = run("inflation-annuity", "compare_tips", acquisition_price=100000, real_payout_rate=0.04, payout_years=20,
            tips_real_yield=0.02)
    # 100,000 x 0.02 / (1 - 1.02^-20) = 6,115.67 a year: 20 of them use up premium and interest.
    level = 100000 * 0.02 / (1 - 1.02 ** -20)
    assert near(m["tips_ladder_income"], level)
    left = 100000.0
    for _ in range(20):
        left = left * 1.02 - m["tips_ladder_income"]
    assert near(left, 0, 1e-4)
    assert near(m["annuity_advantage"], 4000 - level)
    assert near(m["mortality_credit"], (4000 - level) / 100000, 1e-12)
    assert "TIPS ladder pays at least as much" in m["analysis_verdict"]


def test_the_annuity_wins_over_a_long_life():
    m = run("inflation-annuity", "compare_tips", acquisition_price=100000, real_payout_rate=0.04, payout_years=40,
            tips_real_yield=0.02)
    level = 100000 * 0.02 / (1 - 1.02 ** -40)  # 3,655.57
    assert near(m["annuity_advantage"], 4000 - level)
    assert m["annuity_advantage"] > 0
    assert "the annuity pays more" in m["analysis_verdict"]


def test_how_long_the_ladder_could_pay_the_annuity():
    m = run("inflation-annuity", "longevity", acquisition_price=100000, real_payout_rate=0.04, age=65,
            tips_real_yield=0.02)
    # ln 2 / ln 1.02 = 35.0028 years of 4,000 at 2 %: to age 100.
    assert near(m["break_even_years"], math.log(2) / math.log(1.02), 1e-9)
    assert m["break_even_age"] == 100.0
    assert m["payback_years"] == 25.0
    left, years = 100000.0, 0
    while left * 1.02 >= 4000:
        left = left * 1.02 - 4000
        years += 1
    assert years == 35
    assert "35.0 years, to age 100" in m["analysis_recommendation"]


def test_a_ladder_that_never_runs_out():
    m = run("inflation-annuity", "longevity", acquisition_price=100000, real_payout_rate=0.02, age=65,
            tips_real_yield=0.02)
    assert m["break_even_years"] is None and m["break_even_age"] is None
    assert "never gets ahead" in m["analysis_recommendation"]


def test_break_even_without_interest():
    m = run("inflation-annuity", "longevity", acquisition_price=100000, real_payout_rate=0.05, age=70, tips_real_yield=0)
    assert m["break_even_years"] == 20.0
    assert m["break_even_age"] == 90.0


# ── A variable annuity against an index fund ─────────────────────────────────

def test_both_sides_are_taxed():
    m = run("variable-annuities", "tax", premium=100000, me_fee=0.01, investment_fee=0.01, admin_fee=0.0, years=1,
            gross_return=0.10, ordinary_tax_rate=0.5, ltcg_rate=0.2, dividend_yield=0.05)
    # Annuity: 108,000, half of the 8,000 gain is tax.
    assert near(m["variable_annuity"]["final_value"], 104000)
    # Fund: a 10,000 gain, all of it taxed once at 20 %: 1,000 on 5,000 dividends, 1,000 on the 5,000 left.
    fund = m["index_fund_taxable"]
    assert near(fund["ending_value_before_tax"], 109000)
    assert near(fund["tax_on_gains"], 1000)
    assert near(fund["final_value"], 108000)
    assert m["winner"] == "Index Fund"
    assert near(m["outperformance"], 4000)


def test_the_conclusion_follows_the_result():
    m = run("variable-annuities", "tax", premium=100000, me_fee=0.0, investment_fee=0.0, admin_fee=0.0, years=1,
            gross_return=0.10, ordinary_tax_rate=0.0, ltcg_rate=0.2, dividend_yield=0.05)
    assert near(m["variable_annuity"]["final_value"], 110000)
    assert m["winner"] == "Variable Annuity"
    assert near(m["outperformance"], 2000)
    assert "the annuity ends 2,000 ahead" in m["analysis_conclusion"]


def test_a_loss_is_not_taxed():
    m = run("variable-annuities", "tax", premium=100000, me_fee=0.0, investment_fee=0.0, admin_fee=0.0, years=1,
            gross_return=-0.10, ordinary_tax_rate=0.37, ltcg_rate=0.2, dividend_yield=0.0)
    assert m["variable_annuity"]["tax_on_gains"] == 0
    assert m["index_fund_taxable"]["tax_on_gains"] == 0
    assert near(m["variable_annuity"]["final_value"], 90000)
    assert m["winner"] == "Equal"


def test_the_defaults_over_twenty_years():
    m = run("variable-annuities", "tax", premium=100000, years=20, gross_return=0.08)
    # 1.0585^20 = 3.117..., less 37 % of the gain.
    va = 100000 * (1.0585 ** 20 - 0.37 * (1.0585 ** 20 - 1))
    assert near(m["variable_annuity"]["final_value"], va, 1e-4)
    # The fund grows by 8 % less 20 % tax on 2 % dividends; 1.6 % of its value a year is taxed already.
    grown = 1.076 ** 20
    cost = 1 + 0.016 * (grown - 1) / 0.076
    assert near(m["index_fund_taxable"]["final_value"], 100000 * (grown - 0.2 * (grown - cost)), 1e-4)


def test_riders_cost_what_they_cost():
    base = dict(premium=100000, me_fee=0.0125, investment_fee=0.0075, admin_fee=0.0015, years=10, gross_return=0.08)
    plain = run("variable-annuities", "tax", **base)
    rider = run("variable-annuities", "tax", **base, guaranteed_withdrawal_benefit=0.01)
    assert near(rider["variable_annuity"]["annual_fees"], 0.0315, 1e-12)
    assert rider["variable_annuity"]["final_value"] < plain["variable_annuity"]["final_value"]


def test_the_first_year_is_charged_in_full():
    m = run("variable-annuities", "surrender", premium=100000, surrender_period=7, initial_surrender_charge=0.07)
    rows = m["schedule"]
    assert [r["year"] for r in rows] == [1, 2, 3, 4, 5, 6, 7, 8]
    assert [round(r["surrender_charge_pct"], 12) for r in rows] == [0.07, 0.06, 0.05, 0.04, 0.03, 0.02, 0.01, 0.0]
    assert near(rows[0]["net_value_if_surrendered"], 93000)
    assert near(rows[-1]["net_value_if_surrendered"], 100000)


# ── An equity-indexed annuity ────────────────────────────────────────────────

@pytest.mark.parametrize("index, participation, cap, floor, credited, outcome", [
    (0.05, 0.80, 0.06, 0.0, 0.04, "Partial"),
    (0.10, 0.80, 0.06, 0.0, 0.06, "Capped"),
    (0.05, 1.00, 0.06, 0.0, 0.05, "Full"),
    (0.05, 0.80, 0.06, 0.045, 0.045, "Floor"),          # 4 % earned, 4.5 % guaranteed
    (-0.20, 0.80, 0.06, 0.0, 0.0, "Floor"),
    (-0.05, 0.80, 0.06, -0.10, -0.05, "Loss passed on"),  # participation softens gains, not losses
    (-0.20, 0.80, 0.06, -0.10, -0.10, "Floor"),
    (0.0, 0.80, 0.06, 0.0, 0.0, "Flat"),
])
def test_credited_return(index, participation, cap, floor, credited, outcome):
    m = run("eia", "crediting", index_return=index, participation_rate=participation, cap_rate=cap, floor_rate=floor)
    assert near(m["credited_return"], credited, 1e-12)
    assert m["outcome"] == outcome
    assert near(m["upside_given_up"], max(0.0, index - credited) if index > 0 else 0, 1e-12)
    assert near(m["loss_avoided"], credited - index if index < 0 else 0, 1e-12)


def test_a_spread_comes_off_the_gain():
    m = run("eia", "crediting", index_return=0.10, participation_rate=1.0, cap_rate=0.12, floor_rate=0.0, spread=0.02)
    assert near(m["credited_return"], 0.08, 1e-12)
    m = run("eia", "crediting", index_return=0.01, participation_rate=1.0, cap_rate=0.12, floor_rate=0.0, spread=0.02)
    assert m["credited_return"] == 0


def test_down_years_have_no_upside():
    m = run("eia", "upside_limitation", participation_rate=0.8, cap_rate=0.06, floor_rate=0.0)
    down = [r for r in m["scenarios"] if r["index_return"] < 0]
    assert down
    for r in down:
        assert r["upside_captured"] is None and r["upside_lost"] == 0
        assert near(r["loss_avoided"], -r["index_return"], 1e-12)
        assert r["outcome"] == "Floor"


def test_the_growth_behind_the_charges_is_stated():
    m = run("eia", "surrender_charges", premium=100000, surrender_period=2, initial_surrender_charge=0.10)
    assert m["assumed_growth_rate"] == 0.04
    rows = m["schedule"]
    assert near(rows[0]["charge_dollar"], 10000)
    assert near(rows[1]["charge_dollar"], 100000 * 1.04 * 0.05)
    assert rows[2]["charge_dollar"] == 0

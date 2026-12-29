"""LBO model and debt schedule: hand-checked cases, and every figure the returns rest on is stated."""
import json
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
CORPORATE = os.path.abspath(os.path.join(HERE, ".."))
SCRIPTS = os.path.abspath(os.path.join(CORPORATE, "..", ".."))
for path in (SCRIPTS, os.path.join(SCRIPTS, "Analytics")):
    if path not in sys.path:
        sys.path.insert(0, path)

from corporateFinance.lbo.capital_structure import DebtTranche  # noqa: E402
from corporateFinance.lbo.debt_schedule import DebtSchedule  # noqa: E402

MODEL = os.path.join(CORPORATE, "lbo", "lbo_model.py")
SCHEDULE = os.path.join(CORPORATE, "lbo", "debt_schedule.py")

# Revenue 400 without growth; EBITDA 100 bought at 8x with 400 of debt at 10 %; depreciation 20, capex 20, tax 25 %.
CASE = {"ebitda": 100.0, "ebitda_margin": 0.25, "revenue_growth": 0.0, "entry_multiple": 8.0, "exit_multiple": 7.0,
        "holding_period": 2, "senior_debt": 300.0, "senior_rate": 0.10, "sub_debt": 100.0, "sub_rate": 0.10,
        "da_pct_revenue": 0.05, "capex_pct_revenue": 0.05, "nwc_pct_revenue": 0.10, "tax_rate": 0.25,
        "hurdle_irr": 0.15}


def run(script, command, params):
    env = dict(os.environ, PYTHONPATH=SCRIPTS, PYTHONDONTWRITEBYTECODE="1")
    out = subprocess.run([sys.executable, "-B", script, command, json.dumps(params)], capture_output=True, text=True,
                         env=env, timeout=120)
    return json.loads(out.stdout)


def data(script, command, params):
    reply = run(script, command, params)
    assert reply["success"], reply
    return reply["data"]


def test_model_by_hand():
    d = data(MODEL, "build", CASE)
    # Year 1: interest 40, tax 25 % of 100 - 20 - 40 = 10, cash 100 - 10 - 20 - 40 = 30 repays the senior loan.
    # Year 2: interest 37, tax 25 % of 43 = 10.75, cash 32.25.
    y1, y2 = d["financial_projections"]["1"], d["financial_projections"]["2"]
    assert (y1["interest_expense"], y1["taxes"], y1["free_cash_flow"]) == pytest.approx((40.0, 10.0, 30.0))
    assert (y2["interest_expense"], y2["taxes"], y2["free_cash_flow"]) == pytest.approx((37.0, 10.75, 32.25))
    assert d["debt_schedule"]["2"]["total_debt_ending"] == pytest.approx(337.75)
    # Exit 700 - 337.75 = 362.25 for 400 of equity.
    assert d["returns"]["exit_equity"] == pytest.approx(362.25)
    assert d["returns"]["moic"] == pytest.approx(362.25 / 400)
    assert d["returns"]["irr_pct"] == pytest.approx(((362.25 / 400) ** 0.5 - 1) * 100)


def test_depreciation_is_an_input():
    # Depreciation of 40 instead of 20 lowers the tax of year 1 from 10 to 5.
    d = data(MODEL, "build", dict(CASE, da_pct_revenue=0.10))
    assert d["financial_projections"]["1"]["taxes"] == pytest.approx(5.0)
    assert d["financial_projections"]["1"]["free_cash_flow"] == pytest.approx(35.0)


def test_every_figure_the_returns_rest_on_is_stated():
    d = data(MODEL, "build", CASE)
    assert d["assumptions"] == pytest.approx({
        "revenue_growth_pct": 0.0, "ebitda_margin_pct": 25.0, "depreciation_pct_of_revenue": 5.0,
        "capex_pct_of_revenue": 5.0, "working_capital_pct_of_revenue_change": 10.0, "tax_rate_pct": 25.0,
        "target_irr_pct": 15.0})
    text = " ".join(d["notes"])
    assert "Senior debt: 100% of the cash" in text
    assert "Subordinated debt: nothing is repaid before the exit" in text
    assert "fees are not included" in text
    # Left out by a caller, the model's own values are stated all the same.
    short = {k: v for k, v in CASE.items() if k not in ("da_pct_revenue", "capex_pct_revenue", "nwc_pct_revenue",
                                                        "tax_rate", "hurdle_irr")}
    stated = data(MODEL, "build", short)["assumptions"]
    assert stated["depreciation_pct_of_revenue"] == pytest.approx(3.0)
    assert stated["capex_pct_of_revenue"] == pytest.approx(3.0)
    assert stated["working_capital_pct_of_revenue_change"] == pytest.approx(5.0)
    assert stated["tax_rate_pct"] == pytest.approx(21.0)


def test_exit_grid_is_built_around_the_chosen_multiple():
    d = data(MODEL, "build", CASE)
    grid = d["sensitivity_analysis"]["irr_sensitivity"]
    assert grid["multiple_variations"] == [4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0]
    assert grid["ebitda_variations"][2] == pytest.approx(100.0)
    assert grid["matrix"][2][3] == pytest.approx(d["returns"]["irr_pct"])  # the centre is the model's own result
    assert d["sensitivity_analysis"]["moic_sensitivity"]["matrix"][2][3] == pytest.approx(d["returns"]["moic"])
    # An exit multiple cannot be zero or negative.
    low = data(MODEL, "build", dict(CASE, exit_multiple=2.0))["sensitivity_analysis"]["irr_sensitivity"]
    assert low["multiple_variations"] == [1.0, 2.0, 3.0, 4.0, 5.0]


def test_debt_entered_as_zero_is_a_purchase_without_debt():
    d = data(MODEL, "build", dict(CASE, senior_debt=0.0, sub_debt=0.0))
    assert d["capital_structure"]["leverage_metrics"]["total_debt"] == 0
    assert d["returns"]["entry_equity"] == pytest.approx(800.0)
    # Two years of 100 - 20 (tax on 80) - 20 capex = 60 stay in the company: (700 + 120) / 800.
    assert d["returns"]["moic"] == pytest.approx(820.0 / 800.0)
    # A stated leverage still builds the template structure, and says so.
    t = data(MODEL, "build", dict(CASE, senior_debt=0.0, sub_debt=0.0, debt_multiple=3.0))
    assert t["capital_structure"]["leverage_metrics"]["total_debt"] == pytest.approx(300.0)
    assert "template structure of 3.0x EBITDA" in t["notes"][0]


def test_missing_figures_are_an_error_not_an_assumption():
    reply = run(MODEL, "build", {k: v for k, v in CASE.items() if k != "ebitda"})
    assert reply["success"] is False
    assert "EBITDA" in reply["error"]
    assert run(MODEL, "build", dict(CASE, ebitda_margin=0.0))["success"] is False
    assert run(MODEL, "sensitivity", dict(CASE, ebitda=0.0))["success"] is False
    # EBITDA from revenue and margin is a figure the user gave.
    by_revenue = {k: v for k, v in CASE.items() if k != "ebitda"}
    assert data(MODEL, "build", dict(by_revenue, revenue=400.0))["returns"] == pytest.approx(
        data(MODEL, "build", CASE)["returns"])


def test_debt_the_company_cannot_carry_is_said():
    d = data(MODEL, "build", dict(CASE, senior_debt=600.0, senior_rate=0.20))
    first = d["debt_schedule"]["1"]
    assert first["cash_ending"] == pytest.approx(100.0 - 20.0 - 130.0)  # interest 130, no tax on a loss
    assert any("runs out of cash in year 1 (short by 50)" in n for n in d["notes"])
    assert any("pays no tax" in n for n in d["notes"])


def test_sensitivity_uses_the_models_assumptions():
    d = data(MODEL, "sensitivity", dict(CASE, entry_base=8.0, exit_base=7.0, range=2.0, steps=5))
    assert d["entry_multiple_range"][2] == 8.0 and d["exit_multiple_range"][2] == 7.0
    assert d["irr_pct_matrix"][2][2] == pytest.approx(data(MODEL, "build", CASE)["returns"]["irr_pct"])
    assert d["assumptions"]["depreciation_pct_of_revenue"] == pytest.approx(5.0)
    assert any("fees are not included" in n for n in d["notes"])
    # A price the debt does not fit under has no return, and the reader is told why the cell is empty.
    tight = data(MODEL, "sensitivity", dict(CASE, entry_base=5.0, exit_base=7.0, range=2.0, steps=5))
    assert tight["irr_pct_matrix"][0] == [None] * 5
    assert any("Empty cells" in n for n in tight["notes"])


def test_debt_schedule_by_hand():
    d = data(SCHEDULE, "analyze", {
        "ebitda": 100.0, "capex": 20.0, "tax_rate": 0.25, "holding_period": 2, "sweep_pct": 0.5,
        "senior_debt": 200.0, "senior_rate": 0.10, "sub_debt": 100.0, "sub_rate": 0.10, "senior_amortization": 0.05})
    # Year 1: interest 30, tax 25 % of 100 - 20 - 30 = 12.5, cash 37.5; 10 scheduled, half of the other 27.5 swept.
    y1, y2 = d["schedule"]
    assert (y1["interest"], y1["taxes"], y1["cash_flow_after_interest"]) == pytest.approx((30.0, 12.5, 37.5))
    assert (y1["opening"], y1["paydown"], y1["closing"], y1["cash"]) == pytest.approx((300.0, 23.75, 276.25, 13.75))
    # Year 2: interest on 276.25, tax 25 % of 52.375, cash 39.28125.
    assert (y2["interest"], y2["taxes"]) == pytest.approx((27.625, 13.09375))
    assert y2["paydown"] == pytest.approx(10.0 + 0.5 * 29.28125)
    assert d["summary"]["total_interest"] == pytest.approx(57.625)
    assert d["summary"]["exit_net_debt"] == pytest.approx(d["summary"]["exit_debt"] - d["summary"]["exit_cash"])
    assert d["assumptions"] == pytest.approx({"ebitda_growth_pct": 0.0, "tax_rate_pct": 25.0,
                                              "senior_scheduled_repayment_pct": 5.0, "senior_cash_sweep_pct": 50.0})


def test_debt_schedule_accounts_for_all_cash():
    p = {"ebitda": 200.0, "ebitda_growth": 0.05, "capex": 30.0, "tax_rate": 0.21, "holding_period": 10, "sweep_pct": 0.75,
         "senior_debt": 300.0, "senior_rate": 0.06, "sub_debt": 100.0, "sub_rate": 0.10, "revolver": 50.0,
         "revolver_rate": 0.055}
    d = data(SCHEDULE, "analyze", p)
    cash = 0.0
    for i, row in enumerate(d["schedule"]):
        assert row["ebitda"] == pytest.approx(200.0 * 1.05 ** i)
        assert row["closing"] == pytest.approx(row["opening"] - row["paydown"])
        cash += row["cash_flow_after_interest"] - row["paydown"]
        assert row["cash"] == pytest.approx(cash)
    assert d["schedule"][-1]["closing"] == pytest.approx(150.0)  # the subordinated debt and the revolver
    assert d["schedule"][-1]["paydown"] == 0  # a repaid loan has no further repayments
    assert sum(r["paydown"] for r in d["schedule"]) == pytest.approx(300.0)


def test_debt_schedule_says_when_the_cash_is_short():
    p = {"ebitda": 40.0, "capex": 30.0, "holding_period": 2, "senior_debt": 300.0, "senior_rate": 0.06,
         "sub_debt": 100.0, "sub_rate": 0.10, "revolver": 50.0, "revolver_rate": 0.055}
    d = data(SCHEDULE, "analyze", p)
    assert d["schedule"][0]["taxes"] == 0
    assert d["schedule"][0]["cash"] == pytest.approx(40.0 - 30.0 - 30.75 - 3.0)
    assert any("does not cover" in n for n in d["notes"])
    assert run(SCHEDULE, "analyze", {"senior_debt": 300.0})["success"] is False  # no EBITDA


def test_given_cash_flows_repay_each_amount_once():
    # Two tranches that both sweep share the cash: 100 of cash cannot repay 200 of debt.
    tranches = [DebtTranche("A", 80.0, 0.0, 7, "Term Loan A", sweep_percentage=1.0),
                DebtTranche("B", 80.0, 0.0, 7, "Term Loan B", sweep_percentage=1.0)]
    rows = DebtSchedule(tranches).calculate_annual_schedule([100.0], years=1)
    assert rows[1]["A_sweep"] == pytest.approx(80.0)
    assert rows[1]["B_sweep"] == pytest.approx(20.0)
    # The last scheduled repayment is what is left, not more.
    last = DebtSchedule([DebtTranche("A", 100.0, 0.0, 7, "Term Loan A", mandatory_amortization=0.6)])
    rows = last.calculate_annual_schedule([100.0, 100.0], years=2)
    assert rows[2]["total_debt_paydown"] == pytest.approx(40.0)
    assert rows[2]["total_debt_ending"] == 0

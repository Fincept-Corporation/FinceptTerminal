"""Tests for private_markets.py with cited / hand-computed references.

Run:  python -m pytest -q scripts/Analytics/alternateInvestment/tests/test_private_markets.py
"""
import json
import math
import os
import subprocess
import sys
from datetime import date

HERE = os.path.dirname(os.path.abspath(__file__))
ALT = os.path.dirname(HERE)
sys.path.insert(0, ALT)

import private_markets as pm  # noqa: E402


def _flows(rows):
    flows, ignored = pm.parse_flows(rows)
    assert ignored == 0
    return flows


# Microsoft Excel XIRR documentation example (support.microsoft.com, "XIRR function"):
# -10000 on 1 Jan 2008, 2750 on 1 Mar 2008, 4250 on 30 Oct 2008, 3250 on 15 Feb 2009, 2750 on 1 Apr 2009
# -> 0.373362535 (37.34 %).
def test_xirr_excel_reference():
    dates = [date(2008, 1, 1), date(2008, 3, 1), date(2008, 10, 30), date(2009, 2, 15), date(2009, 4, 1)]
    amounts = [-10000, 2750, 4250, 3250, 2750]
    rate, note = pm.xirr(dates, amounts)
    assert abs(rate - 0.373362535) < 1e-8
    assert note == ""


def test_xirr_no_sign_change():
    rate, note = pm.xirr([date(2020, 1, 1), date(2021, 1, 1)], [-100, -50])
    assert rate is None and "money going in and money coming back" in note


def test_xirr_same_day():
    rate, note = pm.xirr([date(2020, 1, 1), date(2020, 1, 1)], [-100, 110])
    assert rate is None and "same day" in note


def test_xirr_same_day_flows_are_netted_in_npv():
    # Two flows on one day plus a later one: -100 and -100 on day 0, +242 one year (365 days) later -> 10 %.
    rate, _ = pm.xirr([date(2021, 1, 1), date(2021, 1, 1), date(2022, 1, 1)], [-100, -100, 220])
    assert abs(rate - 0.10) < 1e-10


def test_periodic_irr_multiple_roots():
    # -100, +230, -132: NPV = 0 at 10 % and 20 % (classic two-root example; (1+r)^2*100 - 230(1+r) + 132 = 0).
    rate, note = pm.periodic_irr([-100, 230, -132])
    assert abs(rate - 0.10) < 1e-10
    assert "More than one rate" in note


def test_private_capital_default_example_matches_analyzer():
    # The Alt Investments "private-capital" analyzer's default example (AltInvestmentsScreen_Forms.cpp).
    # The 2026-11-16 assessment recorded IRR 5.57 %, TVPI 1.33 — the analyzer then valued the NAV "today"
    # (2026-11-16, 365.25-day year: 5.5670 %). Valued on that day here (actual/365) it is 5.563 %; the
    # difference is the day count only:
    flows_then = _flows([
        {"date": "2020-03-31", "kind": "call", "amount": 1000000},
        {"date": "2021-06-30", "kind": "call", "amount": 500000},
        {"date": "2023-12-31", "kind": "distribution", "amount": 600000},
        {"date": "2026-11-16", "kind": "nav", "amount": 1400000},
    ])
    m_then = pm.fund_metrics(flows_then, 2000000)
    assert abs(m_then["irr"] - 0.055669746672335256) < 1e-4
    assert round(m_then["irr"] * 100, 1) == 5.6
    assert round(m_then["tvpi"], 2) == 1.33
    # Today the analyzer values the NAV on its own statement date (2026-06-30). cli.py gives 5.8568 % with a
    # 365.25-day year (base_analytics.py); this module uses Excel's actual/365 (5.8527 %): within 0.01 pp.
    flows = _flows([
        {"date": "2020-03-31", "kind": "call", "amount": 1000000},
        {"date": "2021-06-30", "kind": "call", "amount": 500000},
        {"date": "2023-12-31", "kind": "distribution", "amount": 600000},
        {"date": "2026-06-30", "kind": "nav", "amount": 1400000},
    ])
    m = pm.fund_metrics(flows, 2000000)
    assert abs(m["irr"] - 0.05856840323094921) < 1e-4
    assert round(m["tvpi"], 2) == 1.33
    assert abs(m["dpi"] - 0.4) < 1e-12
    assert abs(m["rvpi"] - 1400000 / 1500000) < 1e-12
    assert m["unfunded"] == 500000 and abs(m["paid_in_pct"] - 0.75) < 1e-12
    assert m["valuation_date"] == "2026-06-30"


def test_private_capital_matches_cli_py():
    # Same example through the existing cli.py analyzer (run as the terminal runs it).
    data = {"cash_flows": [
        {"date": "2020-03-31", "type": "call", "amount": 1000000},
        {"date": "2021-06-30", "type": "call", "amount": 500000},
        {"date": "2023-12-31", "type": "distribution", "amount": 600000},
        {"date": "2026-06-30", "type": "nav", "amount": 1400000}]}
    out = subprocess.run([sys.executable, os.path.join(ALT, "cli.py"), "private-capital", "--data", json.dumps(data),
                          "--method", "metrics"], capture_output=True, text=True, cwd=ALT, timeout=120)
    res = json.loads(out.stdout[out.stdout.find("{"):])
    metrics = res["metrics"]
    flows = _flows([{"date": r["date"], "kind": r["type"], "amount": r["amount"]} for r in data["cash_flows"]])
    mine = pm.fund_metrics(flows)
    assert abs(metrics["irr"] - mine["irr"]) < 1e-4  # 365.25 vs 365-day year only
    for k in ("tvpi", "dpi", "rvpi"):
        assert abs(metrics[k] - mine[k]) < 1e-12


def test_nav_roll_forward():
    flows = _flows([
        {"date": "2020-01-01", "kind": "call", "amount": 100},
        {"date": "2021-12-31", "kind": "nav", "amount": 120},
        {"date": "2022-03-31", "kind": "call", "amount": 50},
        {"date": "2022-06-30", "kind": "distribution", "amount": 30},
    ])
    m = pm.fund_metrics(flows)
    assert m["nav"] == 140  # 120 + 50 - 30
    assert m["valuation_date"] == "2022-06-30"
    assert any("rolled forward for 2" in n for n in m["notes"])


# The same ledger as tst_alt_allocation_math.cpp::fund_ledger_rules: both tabs must show one unfunded figure.
def test_fee_uses_commitment_but_is_no_asset():
    rows = [
        {"date": "2024-01-10", "kind": "call", "amount": 40},
        {"date": "2024-01-10", "kind": "fee", "amount": 2},
        {"date": "2024-06-30", "kind": "nav", "amount": 55},  # contains that day's call
        {"date": "2024-06-30", "kind": "call", "amount": 10},
        {"date": "2024-09-01", "kind": "call", "amount": 20},
        {"date": "2024-09-01", "kind": "fee", "amount": 1},
        {"date": "2024-12-01", "kind": "distribution", "amount": 5},
    ]
    m = pm.fund_metrics(_flows(rows), 100)
    assert (m["called"], m["fees"], m["paid_in"], m["distributed"]) == (70, 3, 73, 5)
    assert m["nav"] == 70  # 55 + 20 - 5: the fee of 1 bought nothing
    assert m["unfunded"] == 27
    assert any("rolled forward for 2 later" in n for n in m["notes"])
    rows += [{"date": "2025-01-01", "kind": "distribution", "amount": 90}]
    assert pm.fund_metrics(_flows(rows), 100)["nav"] == 0
    rows += [{"date": "2025-02-01", "kind": "call", "amount": 40}]
    m = pm.fund_metrics(_flows(rows), 100)
    assert m["nav"] == 40 and m["unfunded"] == 0


def test_kind_synonyms_and_bad_rows():
    flows, ignored = pm.parse_flows([
        {"date": "2020-01-01", "kind": "Capital Call", "amount": "-100"},
        {"date": "2020-13-01", "kind": "call", "amount": 1},
        {"date": "2020-02-01", "kind": "bonus", "amount": 1},
        {"date": "2021-01-01", "kind": "Fair value", "amount": 110},
    ])
    assert ignored == 2
    assert flows[0] == (date(2020, 1, 1), "call", 100.0)
    assert flows[1][1] == "nav"


# Hand-computed 3-flow PME case: index 100 / 120 / 150 on 2020-01-01 / 2021-01-01 / 2022-01-01;
# call 100, distribution 60, NAV 80.
#   KS-PME = (60*150/120 + 80) / (100*150/100) = (75 + 80) / 150 = 1.033333...
#   Long-Nickels index NAV = 150 - 75 = 75; LN flows -100, +60, +75.
#   PME+ lambda = (150 - 80) / 75 = 0.93333...; flows -100, +56, +80.
#   Direct Alpha flows -150, +75, +80 (compounded to T).
PME_FLOWS = [
    {"date": "2020-01-01", "kind": "call", "amount": 100},
    {"date": "2021-01-01", "kind": "distribution", "amount": 60},
    {"date": "2022-01-01", "kind": "nav", "amount": 80},
]
PME_PRICES = [{"date": "2020-01-01", "close": 100}, {"date": "2021-01-01", "close": 120},
              {"date": "2022-01-01", "close": 150}]


def test_ks_pme_hand_case():
    out = pm.pme(_flows(PME_FLOWS), "TEST", PME_PRICES)
    assert abs(out["ks_pme"] - 155.0 / 150.0) < 1e-12
    assert abs(out["ln_index_nav"] - 75.0) < 1e-12
    assert abs(out["pme_plus_lambda"] - 70.0 / 75.0) < 1e-12
    t1, t2 = 366 / 365.0, 731 / 365.0
    # Each IRR solves its own NPV equation.
    r = out["ln_pme_irr"]
    assert abs(-100 + 60 / (1 + r) ** t1 + 75 / (1 + r) ** t2) < 1e-8
    a = out["direct_alpha"]
    assert abs(-150 + 75 / (1 + a) ** t1 + 80 / (1 + a) ** t2) < 1e-8
    p = out["pme_plus_irr"]
    assert abs(-100 + 56 / (1 + p) ** t1 + 80 / (1 + p) ** t2) < 1e-8
    # The fund's own IRR and the spread over the Long-Nickels PME IRR.
    f = out["fund_irr"]
    assert abs(-100 + 60 / (1 + f) ** t1 + 80 / (1 + f) ** t2) < 1e-8
    assert abs(out["irr_spread_ln"] - (f - r)) < 1e-12
    assert out["series"] and out["series"][-1]["index_equivalent"] == 75.0


def test_fund_and_index_lines_count_the_same_distributions():
    out = pm.pme(_flows(PME_FLOWS), "TEST", PME_PRICES)
    last = out["series"][-1]
    assert abs(last["fund_total"] - 140.0) < 1e-12  # NAV 80 + 60 paid out
    assert abs(last["index_total"] - 135.0) < 1e-12  # index position 75 + the same 60
    # The gap is the NAV less the index position, with the sign of KS-PME - 1.
    assert abs((last["fund_total"] - last["index_total"]) - (80.0 - out["ln_index_nav"])) < 1e-12
    assert (last["fund_total"] > last["index_total"]) == (out["ks_pme"] > 1)
    # A fund that did exactly as well as the index: one line on top of the other from the first statement on.
    same = [{"date": "2020-01-01", "kind": "call", "amount": 100}, {"date": "2020-01-01", "kind": "nav", "amount": 100},
            {"date": "2021-01-01", "kind": "distribution", "amount": 60}, {"date": "2021-01-01", "kind": "nav", "amount": 60},
            {"date": "2022-01-01", "kind": "nav", "amount": 75}]
    out = pm.pme(_flows(same), "TEST", PME_PRICES)
    assert abs(out["ks_pme"] - 1.0) < 1e-12
    by_date = {r["date"]: r for r in out["series"]}
    for day in ("2020-01-01", "2021-01-01", "2022-01-01"):
        assert abs(by_date[day]["fund_total"] - by_date[day]["index_total"]) < 1e-9


def test_pme_index_starts_too_late():
    prices = [{"date": "2021-06-01", "close": 100}, {"date": "2022-01-01", "close": 110}]
    try:
        pm.pme(_flows(PME_FLOWS), "TEST", prices)
        assert False, "expected an InputError"
    except pm.InputError as e:
        assert "starts on" in str(e)


# pypme's documented example (pypme 0.6.2 package description): verbose_xpme(dates=[2015-01-01, 2015-06-12,
# 2016-02-15], cashflows=[-10000, 7500], prices=[100, 120, 100], pme_prices=[100, 150, 100])
# -> 0.5525698793027238 (PME IRR) and 0.19495150355969598 (asset IRR).
def test_pypme_documented_example():
    pme_irr, asset_irr = pm.mpme_pypme([date(2015, 1, 1), date(2015, 6, 12), date(2016, 2, 15)], [-10000, 7500],
                                      [100, 120, 100], [100, 150, 100])
    assert abs(pme_irr - 0.5525698793027238) < 1e-9
    assert abs(asset_irr - 0.19495150355969598) < 1e-9


def test_pacing_takahashi_alexander_by_hand():
    out = pm.pacing({"commitment": 100.0, "life_years": 10, "call_rates": [0.25, 0.5], "bow": 2.0,
                     "growth": 0.10, "yield": 0.0})
    y = out["yearly"]
    # Year 1: C = 0.25 * 100 = 25, D = 0, NAV = 25.
    assert abs(y[0]["calls"] - 25) < 1e-12 and y[0]["distributions"] == 0 and abs(y[0]["nav"] - 25) < 1e-12
    # Year 2: C = 0.5 * 75 = 37.5; RD = (2/10)^2 = 0.04; D = 0.04 * 25 * 1.1 = 1.1; NAV = 27.5 + 37.5 - 1.1 = 63.9.
    assert abs(y[1]["calls"] - 37.5) < 1e-12
    assert abs(y[1]["distributions"] - 1.1) < 1e-12
    assert abs(y[1]["nav"] - 63.9) < 1e-12
    # Year L: RD = 1 -> all grown NAV distributed; NAV = that year's call only.
    last = y[9]
    assert abs(last["nav"] - last["calls"]) < 1e-9
    assert abs(y[0]["unfunded"] - 75) < 1e-12
    assert out["peak_net_outflow"] > 0 and out["peak_year"] is not None


def test_pacing_vintages_add_up():
    one = pm.pacing({"commitment": 100.0, "life_years": 8, "vintages": 1, "years": 10})
    two = pm.pacing({"commitment": 100.0, "life_years": 8, "vintages": 2, "years": 10})
    # Year 2 of a two-vintage programme = fund year 2 + fund year 1.
    assert abs(two["yearly"][1]["calls"] - (one["yearly"][1]["calls"] + one["yearly"][0]["calls"])) < 1e-9


def test_book_pools_and_groups():
    f1 = {"id": "a", "name": "A", "strategy": "buyout", "vintage": 2020, "commitment": 2000000, "currency": "USD",
          "flows": [{"date": "2020-03-31", "kind": "call", "amount": 1000000},
                    {"date": "2026-06-30", "kind": "nav", "amount": 1400000}]}
    f2 = {"id": "b", "name": "B", "strategy": "venture", "vintage": 2021, "commitment": 1000000, "currency": "USD",
          "flows": [{"date": "2021-01-31", "kind": "call", "amount": 500000},
                    {"date": "2025-01-31", "kind": "distribution", "amount": 700000},
                    {"date": "2025-01-31", "kind": "nav", "amount": 0}]}  # wound up
    out = pm.book([f1, f2])
    p = out["pooled"][0]
    assert p["funds"] == p["measured"] == p["with_nav"] == 2 and out["notes"] == []
    assert abs(p["tvpi"] - (1400000 + 700000) / 1500000) < 1e-12
    assert abs(p["dpi"] - 700000 / 1500000) < 1e-12 and abs(p["tvpi"] - p["dpi"] - p["rvpi"]) < 1e-12
    assert p["commitment"] == 3000000 and p["unfunded"] == 1000000 + 500000
    assert {r["strategy"] for r in out["by_strategy"]} == {"buyout", "venture"}
    assert p["irr"] is not None


def _fund(name, flows, strategy="buyout", vintage=2020, currency="USD", commitment=1000000):
    return {"id": name.lower(), "name": name, "strategy": strategy, "vintage": vintage, "commitment": commitment,
            "currency": currency, "flows": [{"date": d, "kind": k, "amount": a} for d, k, a in flows]}


GROWN = _fund("Grown", [("2020-01-01", "call", 1000000), ("2024-12-31", "nav", 1500000)])
YOUNG = [("2024-03-01", "call", 400000), ("2024-06-01", "fee", 20000), ("2024-09-01", "distribution", 42000)]


def test_book_leaves_a_fund_without_a_nav_out_of_the_ratios():
    young = _fund("Young", YOUNG, strategy="venture", vintage=2024)
    out = pm.book([GROWN, young])
    p, alone = out["pooled"][0], pm.book([GROWN])["pooled"][0]
    # Counted as worth nothing, Young would make it 1.542 / 1.42 = 1.09x instead of 1.5x.
    assert (p["funds"], p["with_nav"], p["measured"]) == (2, 1, 1)
    assert p["tvpi"] == p["rvpi"] == 1.5 and p["dpi"] == 0
    assert p["irr"] == alone["irr"] and abs(p["irr"] - (1.5 ** (365 / 1826) - 1)) < 1e-9  # 1826 days
    # Its money is in the amounts all the same.
    assert p["paid_in"] == 1420000 and p["distributed"] == 42000 and p["nav"] == 1500000
    assert p["commitment"] == 2000000 and p["unfunded"] == 580000
    assert len(out["notes"]) == 1 and out["notes"][0].startswith("1 fund without a NAV statement is left out")
    assert ": Young." in out["notes"][0]
    row = out["funds"][1]
    assert row["nav"] is None and row["nav_date"] is None and row["tvpi"] is None and row["irr"] is None
    assert abs(row["dpi"] - 0.1) < 1e-12
    by = {r["strategy"]: r for r in out["by_strategy"]}
    assert by["buyout"]["tvpi"] == 1.5
    assert by["venture"]["tvpi"] is None and by["venture"]["nav"] is None and by["venture"]["paid_in"] == 420000
    assert {r["vintage"]: r["tvpi"] for r in out["by_vintage"]} == {"2020": 1.5, "2024": None}


def test_book_counts_a_wound_up_fund_with_a_nav_of_zero():
    p = pm.book([GROWN, _fund("Closed", YOUNG + [("2024-12-31", "nav", 0)])])["pooled"][0]
    assert p["measured"] == 2 and abs(p["tvpi"] - 1542000 / 1420000) < 1e-12
    assert abs(p["dpi"] - 42000 / 1420000) < 1e-12 and abs(p["rvpi"] - 1500000 / 1420000) < 1e-12


def test_book_rolls_the_last_nav_forward_and_names_its_date():
    f = _fund("Rolled", [("2020-01-01", "call", 1000000), ("2023-12-31", "nav", 1300000),
                         ("2024-06-30", "call", 100000), ("2024-12-31", "distribution", 250000)])
    out = pm.book([f])
    assert out["funds"][0]["nav_date"] == "2023-12-31" and out["funds"][0]["nav"] == 1150000
    assert abs(out["pooled"][0]["tvpi"] - 1400000 / 1100000) < 1e-12


def test_book_without_any_nav_has_no_ratios():
    out = pm.book([_fund("One", YOUNG), _fund("Two", YOUNG), _fund("Uncalled", [])])
    p = out["pooled"][0]
    assert (p["funds"], p["with_nav"], p["measured"]) == (3, 0, 0)
    assert all(p[k] is None for k in ("irr", "tvpi", "dpi", "rvpi", "nav"))
    assert p["paid_in"] == 840000 and p["unfunded"] == 2 * 580000 + 1000000
    # Nothing is missing from a fund that has not called anything yet.
    assert out["notes"] == ["2 funds without a NAV statement are left out of the pooled IRR and multiples, because "
                            "their value is not known: One, Two. For a fund that is wound up, enter a NAV of 0."]


def test_book_leaves_out_a_value_nobody_paid_for():
    out = pm.book([GROWN, _fund("Bare", [("2024-12-31", "nav", 900000)])])
    p = out["pooled"][0]
    assert p["tvpi"] == 1.5 and (p["with_nav"], p["measured"]) == (2, 1) and p["nav"] == 2400000
    assert out["notes"] == ["1 fund is left out of the pooled IRR and multiples, because no capital call is entered: "
                            "Bare."]


def test_book_pools_each_currency_alone():
    out = pm.book([GROWN, _fund("Euro", YOUNG, currency="EUR")])
    assert [(p["currency"], p["funds"], p["measured"], p["tvpi"]) for p in out["pooled"]] == [
        ("EUR", 1, 0, None), ("USD", 1, 1, 1.5)]
    assert len(out["notes"]) == 2


def test_timeline_year_end_rows():
    flows = _flows(PME_FLOWS)
    t = pm.timeline(flows)
    years = [r["year"] for r in t["year_end"]]
    assert years == [2020, 2021, 2022]
    assert t["year_end"][0]["nav"] is None  # no statement yet in 2020
    assert abs(t["year_end"][-1]["tvpi"] - 1.4) < 1e-12
    assert t["series"][0]["net_cash"] == -100


def test_cli_stdin_roundtrip():
    inp = json.dumps({"flows": PME_FLOWS, "commitment": 200})
    out = subprocess.run([sys.executable, os.path.join(ALT, "private_markets.py"), "metrics", "--stdin"], input=inp,
                         capture_output=True, text=True, timeout=60)
    res = json.loads(out.stdout)
    assert res["success"] is True and abs(res["data"]["tvpi"] - 1.4) < 1e-12
    bad = subprocess.run([sys.executable, os.path.join(ALT, "private_markets.py"), "metrics", "--stdin"],
                         input=json.dumps({"flows": []}), capture_output=True, text=True, timeout=60)
    res = json.loads(bad.stdout)
    assert res["success"] is False and "Add the fund" in res["error"]

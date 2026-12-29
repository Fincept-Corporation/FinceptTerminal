"""Deal comparison and deal statistics: a figure a deal does not state is unknown, never zero."""
import json
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
CORPORATE = os.path.abspath(os.path.join(HERE, ".."))
SCRIPTS = os.path.abspath(os.path.join(CORPORATE, "..", ".."))
for path in (SCRIPTS, os.path.join(SCRIPTS, "Analytics"), os.path.join(CORPORATE, "deal_comparison")):
    if path not in sys.path:
        sys.path.insert(0, path)

from corporateFinance.deal_database.deal_tracker import MADealTracker  # noqa: E402

SCRIPT = os.path.join(CORPORATE, "deal_comparison", "deal_comparator.py")

# A 30 % premium in cash, a deal that states only its value, a take-under at -5 % in shares.
DEALS = [
    {"acquirer": "A1", "target": "T1", "deal_value": 100, "premium": 30, "cash_pct": 100, "stock_pct": 0,
     "ev_revenue": 2, "industry": "Tech"},
    {"acquirer": "A2", "target": "T2", "deal_value": 200, "industry": "Tech"},
    {"acquirer": "A3", "target": "T3", "deal_value": 300, "premium": -5, "cash_pct": 0, "stock_pct": 100,
     "ev_revenue": 6, "industry": "Energy"},
]


def run(command, params):
    env = dict(os.environ, PYTHONPATH=SCRIPTS, PYTHONDONTWRITEBYTECODE="1")
    out = subprocess.run([sys.executable, "-B", SCRIPT, command, json.dumps(params)], capture_output=True, text=True,
                         env=env, timeout=120)
    return json.loads(out.stdout)


def data(command, params):
    reply = run(command, params)
    assert reply["success"], reply
    return reply["data"]


def test_blank_premium_is_left_out_of_the_average():
    d = data("compare", {"deals": DEALS})
    assert d["comparison"]["premium_1day"] == [30.0, None, -5.0]
    assert d["comparison"]["payment_cash_pct"] == [100.0, None, 0.0]
    assert d["comparison"]["names"] == ["T1 (A1)", "T2 (A2)", "T3 (A3)"]
    s = d["summary"]
    assert s["avg_premium"] == pytest.approx(12.5)  # (30 - 5) / 2, not / 3
    assert s["median_premium"] == pytest.approx(12.5)
    assert s["premium_count"] == 2
    assert s["avg_deal_value"] == pytest.approx(200)
    assert s["avg_ev_revenue"] == pytest.approx(4)
    assert "2 of 3" in d["notes"][0]


def test_a_stated_zero_premium_counts():
    deals = [dict(DEALS[0], premium=10), dict(DEALS[1], premium=0)]
    d = data("compare", {"deals": deals})
    assert d["summary"]["avg_premium"] == pytest.approx(5)
    assert d["summary"]["premium_count"] == 2
    assert "notes" not in d


def test_no_premium_at_all_has_no_average():
    d = data("compare", {"deals": [DEALS[1], dict(DEALS[1], target="T4")]})
    assert d["summary"]["avg_premium"] is None
    assert d["summary"]["median_premium"] is None


def test_ranking_puts_unknown_last_and_unranked():
    rows = data("rank", {"deals": DEALS, "criteria": "premium"})["rankings"]
    assert [(r["rank"], r["target_name"]) for r in rows] == [(1, "T1"), (2, "T3"), (None, "T2")]


@pytest.mark.parametrize("criteria,figure,order", [
    ("premium", "premium_1day", ["T1", "T3", "T2"]),
    ("deal_value", "deal_value", ["T3", "T2", "T1"]),
    ("ev_revenue", "ev_revenue", ["T3", "T1", "T2"]),
])
def test_ranking_names_the_figure_it_orders_by(criteria, figure, order):
    d = data("rank", {"deals": DEALS, "criteria": criteria})
    assert d["ranking_figure"] == figure
    assert [r["target_name"] for r in d["rankings"]] == order


def test_ranking_by_a_figure_nobody_states():
    d = data("rank", {"deals": DEALS, "criteria": "synergies"})
    assert [r["rank"] for r in d["rankings"]] == [None, None, None]
    assert "nothing is ranked" in d["notes"][0]
    assert not run("rank", {"deals": DEALS, "criteria": "size"})["success"]


def test_benchmark_uses_only_stated_premiums():
    comps = [dict(DEALS[0], premium=p) for p in (20, 30, 40, 50)] + [DEALS[1]] * 4
    d = data("benchmark", {"target_premium": 0.36, "comparables": comps})
    c = d["premium_comparison"]
    assert c["median"] == pytest.approx(35)
    assert c["p25"] == pytest.approx(27.5)
    assert c["p75"] == pytest.approx(42.5)
    assert c["percentile"] == pytest.approx(50)
    assert d["target_position"] == "between 50th and 75th percentile"
    assert d["num_comparables"] == 4


def test_benchmark_without_a_premium_is_an_error():
    assert "nothing to compare" in run("benchmark", {"target_premium": 0.3, "comparables": [DEALS[1]]})["error"]
    assert "Enter the premium" in run("benchmark", {"comparables": DEALS})["error"]


def test_payment_types_leave_out_deals_that_state_none():
    d = data("payment_structures", {"deals": DEALS + [dict(DEALS[0], cash_pct=60, stock_pct=40, premium=20)]})
    assert d["distribution"] == {"all_cash": 1, "all_stock": 1, "mixed": 1, "not_stated": 1}
    assert d["average_cash_pct"] == pytest.approx((100 + 0 + 60) / 3)
    assert d["stats_by_type"]["mixed"] == {"count": 1, "avg_premium": 20.0, "premium_count": 1, "avg_value": 100.0}


def test_industry_averages_leave_out_unknown_premiums():
    d = data("industry", {"deals": DEALS})["by_industry"]
    assert d["Tech"]["avg_premium"] == pytest.approx(30)
    assert d["Tech"]["premium_count"] == 1
    assert d["Tech"]["count"] == 2
    assert d["Tech"]["total_value"] == pytest.approx(300)


def test_text_that_is_no_number_is_named():
    error = run("compare", {"deals": [DEALS[0], dict(DEALS[1], premium="n/a")]})["error"]
    assert "T2" in error and "premium" in error


def tracker():
    return MADealTracker.__new__(MADealTracker)  # the statistics need no database


def test_deal_statistics_use_true_medians():
    deals = [{"deal_value": v, "premium_1day": p, "premium_4week": None}
             for v, p in ((100, 10), (200, None), (300, 0), (400, 50))]
    s = tracker().calculate_deal_statistics(deals)
    assert s["median_value"] == pytest.approx(250)  # the mean of the two middle values
    assert s["avg_premium_1day"] == pytest.approx(20)  # 10, 0 and 50
    assert s["median_premium_1day"] == pytest.approx(10)
    assert s["premium_1day_count"] == 3
    assert s["avg_premium_4week"] is None
    assert s["median_premium_4week"] is None

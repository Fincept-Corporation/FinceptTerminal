"""Bond yields, durations, default rates and TIPS scenarios of the alternative investment analyzers.

Every expected value can be checked by hand: the comment beside it shows the sum.

Run:  python -m pytest -q scripts/Analytics/alternateInvestment/tests/test_bond_yields.py
"""
import os
import sys
from datetime import date, timedelta

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ALT = os.path.dirname(HERE)
sys.path.insert(0, ALT)

import cli  # noqa: E402
from base_analytics import FinancialMath  # noqa: E402


def near(value, expected, tolerance=1e-9):
    return abs(float(value) - expected) <= tolerance


@pytest.mark.parametrize("price, coupon, redemption, years, expected", [
    (10 / 1.2 + 110 / 1.44, 10, 100, 2, 0.20),
    (8 / 1.5 + 8 / 2.25 + 108 / 3.375, 8, 100, 3, 0.50),   # 40.89: deep discount
    (64, 0, 100, 2, 0.25),                                 # 100 / 1.25^2, no coupon
    (125, 0, 100, 1, -0.20),                               # pays back less than it costs
    (1000, 50, 1000, 10, 0.05),                            # at par the yield is the coupon
    (1, 0, 100, 1, 99.0),                                  # close to worthless
    # 1.5 years at 21 %: 10 / 1.1 + 110 / 1.331 = 91.7355, half a coupon of it is accrued
    (10 / 1.1 + 110 / 1.331 - 5, 10, 100, 1.5, 0.21),
    # half a year left: the last coupon and the principal, half the coupon accrued
    (110 / 1.1 - 5, 10, 100, 0.5, 0.21),
])
def test_yield_by_hand(price, coupon, redemption, years, expected):
    assert near(FinancialMath.redemption_yield(price, coupon, redemption, years), expected)


def test_yield_does_not_jump_around_a_whole_number_of_years():
    yields = [float(FinancialMath.redemption_yield(24.5, 1.375, 25, t)) for t in (2.999, 3.0, 3.001)]
    assert max(yields) - min(yields) < 1e-4


@pytest.mark.parametrize("args", [
    (0, 10, 100, 5), (-5, 10, 100, 5), (100, 10, 100, 0), (100, 0, 0, 5), (100, -1, 100, 5),
    (float("nan"), 10, 100, 5),
])
def test_yield_refuses_what_has_no_answer(args):
    with pytest.raises(ValueError):
        FinancialMath.redemption_yield(*args)


def test_duration_by_hand():
    # 10 % for two years at 10 %: 9.0909 after a year, 90.9091 after two
    duration, convexity = FinancialMath.bond_duration(10, 100, 2, 0.10)
    assert near(duration, (9.0909090909 + 2 * 90.9090909091) / 100)
    assert near(convexity, (2 * 9.0909090909 + 6 * 90.9090909091) / 100 / 1.21)
    # one payment: the duration is its date, also between two years
    assert near(FinancialMath.bond_duration(0, 100, 7.5, 0.03)[0], 7.5)


def metrics(command, method, **data):
    result = cli.run_command(command, data, method)
    assert result["success"], result
    return result["metrics"]


def error(command, method, **data):
    result = cli.run_command(command, data, method)
    assert not result["success"], result
    return result["error"]


DISCOUNT = 8 / 1.5 + 8 / 2.25 + 108 / 3.375  # 8 % for three years, yielding 50 %


def test_every_analyzer_uses_the_solved_yield():
    hy = metrics("high-yield", "credit_analysis", par_value=100, price=DISCOUNT, coupon_rate=0.08, maturity_years=3,
                 treasury_yield=0.04, credit_rating="CCC+")
    assert near(hy["yield_to_maturity"], 0.50, 1e-8) and near(hy["spread_basis_points"], 4600, 1e-4)
    assert hy["typical_spread_range_bps"] and hy["spread_assessment"] == "Wide"

    em = metrics("em-bonds", "yield_spread", face_value=100, current_market_value=DISCOUNT, coupon_rate=0.08,
                 maturity_years=3, treasury_yield=0.04)
    assert near(em["yield_to_maturity"], 0.50, 1e-8)

    tips = metrics("tips", "real_yield", face_value=100, current_market_value=DISCOUNT, coupon_rate=0.08,
                   maturity_years=3)
    assert near(tips["yield_to_maturity"], 0.50, 1e-8)


def test_spread_is_not_judged_without_a_range_for_the_rating():
    m = metrics("high-yield", "credit_analysis", par_value=100, price=95, coupon_rate=0.05, maturity_years=5,
                treasury_yield=0.04, credit_rating="AA")
    assert "spread_assessment" not in m and "typical_spread_range_bps" not in m


def test_corporate_default_rates():
    bb = metrics("high-yield", "default_prob", credit_rating="BB-", recovery_rate=0.25)
    assert bb["credit_rating"] == "BB" and near(bb["default_probability_5yr"], 0.0643)
    assert near(bb["expected_loss_rate"], 0.0643 * 0.75) and bb["horizon_years"] == 5
    assert "S&P" in bb["default_rate_source"]
    by_grade = [metrics("high-yield", "default_prob", credit_rating=r)["default_probability_5yr"]
                for r in ("A", "BBB", "BB", "B", "CCC")]
    assert by_grade == sorted(by_grade)
    assert "BA1" in error("high-yield", "default_prob", credit_rating="Ba1")
    assert "already in default" in error("high-yield", "default_prob", credit_rating="D")
    assert "credit rating" in error("high-yield", "default_prob")


def test_sovereign_default_rates():
    m = metrics("em-bonds", "default_risk", sovereign_rating="B+", maturity_years=5, credit_spread=0.05,
                recovery_rate=0.3)
    # spread over five years and put together again it is the study's five-year rate
    assert near(m["cumulative_default_probability"], 0.167, 1e-12)
    assert near(1 - (1 - m["annual_default_probability"]) ** 5, 0.167)
    assert "speculative" in m["risk_assessment"] and "Sovereign" in m["default_rate_source"]
    own = metrics("em-bonds", "default_risk", historical_default_rate=0.02, sovereign_rating="BBB", maturity_years=1,
                  credit_spread=0.05)
    assert near(own["annual_default_probability"], 0.02) and "default_rate_source" not in own
    assert "sovereign rating" in error("em-bonds", "default_risk", maturity_years=5, credit_spread=0.05)


def test_tips_scenarios():
    m = metrics("tips", "inflation_scenarios", face_value=100, current_market_value=100, coupon_rate=0.10,
                maturity_years=2, inflation_scenarios=[0.10, 0.0])
    ten, flat = m["scenarios"]
    # coupons 11 and 12.1 on the grown principal, then 121 back
    assert near(ten["total_value"], 144.1) and near(ten["adjusted_principal"], 121)
    assert near(ten["real_return"], 0.10, 1e-8) and near(ten["nominal_return"], 0.21, 1e-8)
    assert near(flat["total_value"], 120) and near(flat["nominal_return"], 0.10, 1e-8)

    # Prices fall by 20 %: the face value is still repaid, worth 100 / 0.8 in today's money.
    fall = metrics("tips", "inflation_scenarios", face_value=100, current_market_value=100, coupon_rate=0,
                   maturity_years=1, inflation_scenarios=[-0.20])["scenarios"][0]
    assert near(fall["adjusted_principal"], 100) and near(fall["nominal_return"], 0.0, 1e-8)
    assert near(fall["real_return"], 0.25, 1e-8)


def test_tips_price_defaults_to_the_face_value():
    assert near(metrics("tips", "real_yield", face_value=10000, coupon_rate=0.025, maturity_years=7)
                ["yield_to_maturity"], 0.025, 1e-8)
    m = metrics("tips", "metrics", face_value=100, current_price=100, coupon_rate=0.10, maturity_years=2)
    assert near(m["duration_metrics"]["macaulay_duration"], 1.9090909091, 1e-8)


def test_tips_tax_follows_the_inflation_entered():
    low = metrics("tips", "tax_efficiency", face_value=100, coupon_rate=0.02, tax_rate_ordinary=0.5, inflation_rate=0.0)
    high = metrics("tips", "tax_efficiency", face_value=100, coupon_rate=0.02, tax_rate_ordinary=0.5,
                   inflation_rate=0.04)
    assert near(low["after_tax_real_yield"], 0.01) and near(high["after_tax_real_yield"], -0.01)
    assert high["assumed_inflation"] == 0.04
    zero = metrics("tips", "tax_efficiency", face_value=100, coupon_rate=0, tax_rate_ordinary=0.5)
    assert zero["tax_efficiency_ratio"] is None


def test_preferred_yield_to_call():
    # Bought at the call price, held to the call: the dividend yield
    at_call = metrics("preferred-stocks", "yield_analysis", par_value=25, current_price=25, dividend_rate=0.06,
                      call_price=25, years_to_call=4)
    assert near(at_call["yield_to_call"]["yield_to_call"], 0.06, 1e-4)
    # 26 with a call at 25 loses 1; the par value is not what counts
    risk = metrics("preferred-stocks", "call_risk", par_value=20, current_price=26, dividend_rate=0.06, call_price=25,
                   years_to_call=2)
    assert near(risk["trading_premium"], 1) and risk["call_risk_level"] == "High"
    past = metrics("preferred-stocks", "call_risk", par_value=25, current_price=26, dividend_rate=0.06, call_price=25,
                   call_date=(date.today() - timedelta(days=30)).isoformat())
    assert past["callable"] and "yield_to_call" not in past and past["call_risk_level"] == "High"
    assert "does not match format" in error("preferred-stocks", "call_risk", par_value=25, current_price=26,
                                            dividend_rate=0.06, call_price=25, call_date="soon")


def test_preferred_price_fall_is_exact():
    m = metrics("preferred-stocks", "metrics", par_value=100, current_price=100, dividend_rate=0.05)
    shocks = m["maturity_risk_analysis"]["rate_shock_analysis"]
    assert "(16.7%)" in shocks["if_rates_rise_1_percent"]  # 5 / 0.06 = 83.33
    assert "(28.6%)" in shocks["if_rates_rise_2_percent"]  # 5 / 0.07 = 71.43
    assert "default_probability" not in m["credit_risk_analysis"]
    rated = metrics("preferred-stocks", "metrics", par_value=100, current_price=100, dividend_rate=0.05,
                    credit_rating="BBB-")
    assert near(rated["credit_risk_analysis"]["default_probability"], 0.0154)


def test_convertible_floor_is_quoted_like_the_bond():
    # The straight bond of the yield test above: 1.5 years, 10 %, at 21 %
    m = metrics("convertible-bonds", "bond_floor", par_value=100, current_price=100, stock_price=1, conversion_ratio=1,
                coupon_rate=0.10, maturity_years=1.5, treasury_yield=0.20, credit_spread=0.01)
    assert near(m["straight_bond_value"], 10 / 1.1 + 110 / 1.331 - 5, 1e-9)


def test_equity_beta():
    equity = [0.10, -0.05, 0.02]
    prices, level = [{"timestamp": "2024-01-01", "price": 100}], 100.0
    for i, r in enumerate(equity):
        level *= 1 + r / 2
        prices.append({"timestamp": f"2024-0{i + 2}-01", "price": level})
    analyzer = cli.HighYieldBondAnalyzer(cli.AssetParameters(asset_class=cli.AssetClass.FIXED_INCOME))
    analyzer.add_market_data([cli.MarketData(timestamp=p["timestamp"], price=cli.Decimal(str(p["price"])))
                              for p in prices])
    # the bond moves exactly half as much as the shares
    assert near(analyzer.equity_risk_analysis([cli.Decimal(str(r)) for r in equity])["equity_beta"], 0.5)

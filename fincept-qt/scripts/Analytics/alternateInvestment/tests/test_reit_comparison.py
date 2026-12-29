"""Tests for the listed-REIT comparison of real_estate_proforma.py (made-up Yahoo answers, no network).

Run:  python -m pytest -q scripts/Analytics/alternateInvestment/tests/test_reit_comparison.py

By hand (amounts in billions):
    USR    $50, dividend 2.50 a year -> 5.0%; debt 6 / common equity 4 = 1.5x; (6 - 0.5) / EBITDA 1.1 = 5.0x;
           FFO 4.00 entered -> 12.5x
    LON.L  800 pence = 8 pounds, dividend 0.48 pounds a year -> 6.0%, 0.36 paid in the past year -> 4.5%;
           debt 3 / equity 7.5 = 0.4x; FFO 50 pence entered -> 16.0x
    BRZ    $10, accounts in reais (1 BRL = 0.20 USD) with a balance sheet in dollars: debt 1 BRL = 0.2 USD / equity
           0.5 USD = 0.4x; market cap 1 / 0.5 = 2.0x book; (1 - 0.1) / 0.3 = 3.0x, both in reais
"""
import os
import sys

import pandas as pd
import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..", "..")))

import fincept_yahoo as fy  # noqa: E402
import real_estate_proforma as re_pf  # noqa: E402
from private_markets import InputError  # noqa: E402

BN = 1e9
PROFILES = {
    "USR": {"symbol": "USR", "shortName": "Plain REIT", "currency": "USD", "financialCurrency": "USD",
            "country": "United States", "quoteType": "EQUITY", "currentPrice": 50.0, "marketCap": 10 * BN,
            "impliedSharesOutstanding": 0.2 * BN, "sharesOutstanding": 0.15 * BN, "bookValue": 20.0,
            "priceToBook": 2.5, "dividendRate": 2.5, "dividendYield": 5.0, "trailingAnnualDividendRate": 2.4,
            "totalDebt": 6 * BN, "totalCash": 0.5 * BN, "ebitda": 1.1 * BN, "totalRevenue": 2 * BN,
            "revenuePerShare": 10.0},
    "LON.L": {"symbol": "LON.L", "shortName": "Pence REIT", "currency": "GBp", "financialCurrency": "GBP",
              "country": "United Kingdom", "quoteType": "EQUITY", "currentPrice": 800.0, "marketCap": 6 * BN,
              "impliedSharesOutstanding": 0.75 * BN, "bookValue": 10.0, "priceToBook": 0.8, "dividendRate": 0.48,
              "dividendYield": 6.0, "trailingAnnualDividendRate": 0.36, "totalDebt": 3 * BN, "totalCash": 0.1 * BN,
              "ebitda": 0.5 * BN, "totalRevenue": 0.9 * BN, "revenuePerShare": 1.2},
    "BRZ": {"symbol": "BRZ", "shortName": "Reais REIT", "currency": "USD", "financialCurrency": "BRL",
            "country": "Brazil", "quoteType": "EQUITY", "currentPrice": 10.0, "marketCap": 1 * BN,
            "impliedSharesOutstanding": 0.1 * BN, "bookValue": 25.0, "priceToBook": 0.4, "dividendRate": 0.5,
            "dividendYield": 5.0, "trailingAnnualDividendRate": 2.6, "totalDebt": 1 * BN, "totalCash": 0.1 * BN,
            "ebitda": 0.3 * BN, "totalRevenue": 0.8 * BN, "revenuePerShare": 8.0},
}
BALANCES = {"USR": (4 * BN, "USD"), "LON.L": (7.5 * BN, "GBP"), "BRZ": (0.5 * BN, "USD")}


@pytest.fixture(autouse=True)
def yahoo(monkeypatch):
    rates = {"BRLUSD=X": 0.2}
    monkeypatch.setattr(fy, "info", lambda symbol, max_age=None: dict(PROFILES.get(symbol, {})))
    monkeypatch.setattr(fy, "quotes", lambda symbols, refresh=False:
                        {s: {"regularMarketPrice": rates[s]} for s in symbols if s in rates})
    monkeypatch.setattr(fy, "balance_totals", lambda symbol: {
        "common": BALANCES[symbol][0], "minority": 0.0, "preferred": 0.0, "currency": BALANCES[symbol][1],
        "period": "2026-09-30"} if symbol in BALANCES else {})
    monkeypatch.setattr(fy, "ticker_history", lambda symbol, **kw: pd.DataFrame(
        {"Close": [40.0 + 4.0 * i / 249 for i in range(250)]}))
    return rates


def compare(tickers, ffo=None):
    out = re_pf.reit_compare({"tickers": tickers, "ffo_per_share": ffo or {}})
    return {r["ticker"]: r for r in out["rows"]}, " ".join(out["notes"])


def test_plain_listing():
    rows, notes = compare(["USR"], {"USR": 4.0})
    r = rows["USR"]
    assert (r["currency"], r["amount_currency"], r["price"]) == ("USD", "USD", 50.0)
    assert r["dividend_yield"] == pytest.approx(0.05)
    assert r["debt_to_equity"] == pytest.approx(1.5)  # all shareholders' equity, not one share class of it
    assert r["price_to_book"] == pytest.approx(2.5)
    assert r["net_debt_to_ebitda"] == pytest.approx(5.0)
    assert r["total_return_1y"] == pytest.approx(0.10)
    assert r["p_ffo"] == pytest.approx(12.5)
    assert "USR" not in notes


def test_price_in_pence():
    rows, notes = compare(["LON.L"], {"LON.L": 50.0})
    r = rows["LON.L"]
    assert (r["currency"], r["amount_currency"], r["price"]) == ("GBp", "GBP", 800.0)
    assert r["market_cap"] == 6 * BN
    assert r["dividend_yield"] == pytest.approx(0.06)
    assert r["paid_1y_yield"] == pytest.approx(0.045)
    assert r["price_to_book"] == pytest.approx(0.8)
    assert r["debt_to_equity"] == pytest.approx(0.4)
    assert r["p_ffo"] == pytest.approx(16.0)
    assert "LON.L: price and FFO per share are in GBp, the market cap is in GBP." in notes
    assert "paid 0.36 per share over the past 12 months, a yield of 4.5%" in notes


def test_accounts_in_another_currency(yahoo):
    r = compare(["BRZ"])[0]["BRZ"]
    assert r["total_debt"] == pytest.approx(0.2 * BN)
    assert r["debt_to_equity"] == pytest.approx(0.4)
    assert r["price_to_book"] == pytest.approx(2.0)
    assert r["net_debt_to_ebitda"] == pytest.approx(3.0)
    assert r["dividend_yield"] == pytest.approx(0.05)
    assert r["paid_1y"] is None  # in reais per ordinary share
    yahoo.clear()  # no exchange rate: left out, not mixed
    r = compare(["BRZ"])[0]["BRZ"]
    assert r["debt_to_equity"] is None and r["total_debt"] is None
    assert "debt_to_equity" in r["not_derivable"]
    assert r["net_debt_to_ebitda"] == pytest.approx(3.0)


def test_dividend_rate_in_another_unit_than_the_price(monkeypatch):
    monkeypatch.setitem(PROFILES, "USR", dict(PROFILES["USR"], dividendRate=250.0))  # cents
    assert compare(["USR"])[0]["USR"]["dividend_yield"] == pytest.approx(0.05)


def test_unknown_tickers():
    rows, _ = compare(["USR", "NOPE"])
    assert "no price for NOPE" in rows["NOPE"]["error"]
    with pytest.raises(InputError):
        compare(["NOPE"])

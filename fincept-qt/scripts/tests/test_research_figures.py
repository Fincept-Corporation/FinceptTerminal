"""Reference checks for the research figures built on Yahoo's profile (run: python -m unittest
discover -s <this dir>): share counts, multiples across currencies and share classes, peers,
earnings rows, price history.

No network and no cache: every Yahoo answer is a small made-up one, and every expected number is
worked out by hand in the test that uses it.
"""
import os
import re
import sys
import unittest
from datetime import date, datetime, timezone
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, ".."))
sys.path.insert(0, SCRIPTS)
sys.path.insert(0, os.path.join(SCRIPTS, "strategies"))

import equity_research_data as erd  # noqa: E402
import fincept_yahoo as fy  # noqa: E402
import screener_data  # noqa: E402
import yfinance_data as yd  # noqa: E402
from fincept_engine import universe_data  # noqa: E402

BN = 1e9


def rates(**pairs):
    """fy.quotes() of exchange rates: rates(USDGBP=0.8)."""
    rows = {f"{pair}=X": {"regularMarketPrice": rate} for pair, rate in pairs.items()}
    return mock.patch.object(fy, "quotes", lambda symbols, refresh=False: {s: rows[s] for s in symbols if s in rows})


def balance(common, minority=0.0, preferred=0.0, currency="USD"):
    totals = {} if common is None else {"common": common, "minority": minority, "preferred": preferred,
                                        "period": "2026-09-30", "currency": currency}
    return mock.patch.object(fy, "balance_totals", lambda symbol: dict(totals))


def uncached():
    """fy.cached() that always fetches."""
    def cached(kind, key, fetch, max_age=None, stale_on_error=True):
        value = fetch()
        return value.value if isinstance(value, fy.Partial) else value
    return mock.patch.object(fy, "cached", cached)


class HttpError(Exception):
    def __init__(self, status):
        super().__init__(f"HTTP Error {status}")
        self.response = mock.Mock(status_code=status)


# One receipt is five ordinary shares: 10 bn ordinary, 2 bn receipts at $50 = $100 bn. Yahoo's
# per-share figures are per ordinary share ($80 bn equity / 10 bn = 8, so a "P/B" of 50 / 8).
RECEIPT = {"symbol": "ADR", "longName": "Receipt plc", "currency": "USD", "financialCurrency": "USD",
           "country": "United Kingdom", "regularMarketPrice": 50.0, "currentPrice": 50.0, "marketCap": 100 * BN,
           "sharesOutstanding": 2 * BN, "impliedSharesOutstanding": 2 * BN, "bookValue": 8.0, "priceToBook": 6.25,
           "totalCash": 20 * BN, "totalCashPerShare": 2.0, "totalDebt": 30 * BN, "totalRevenue": 40 * BN,
           "revenuePerShare": 4.0, "ebitda": 11 * BN, "enterpriseValue": 510 * BN, "enterpriseToEbitda": 46.4,
           "enterpriseToRevenue": 12.75, "priceToSalesTrailing12Months": 2.5}
# An ordinary US listing with nothing to correct: 1 bn shares at $100, equity $25 bn.
PLAIN = {"symbol": "PLN", "longName": "Plain Inc.", "currency": "USD", "financialCurrency": "USD",
         "country": "United States", "regularMarketPrice": 100.0, "currentPrice": 100.0, "marketCap": 100 * BN,
         "sharesOutstanding": BN, "impliedSharesOutstanding": BN, "bookValue": 25.0, "priceToBook": 4.0,
         "totalCash": 10 * BN, "totalCashPerShare": 10.0, "totalDebt": 30 * BN, "totalRevenue": 50 * BN,
         "revenuePerShare": 50.0, "ebitda": 10 * BN, "enterpriseValue": 120 * BN, "enterpriseToEbitda": 12.0,
         "enterpriseToRevenue": 2.4, "priceToSalesTrailing12Months": 2.0, "trailingPE": 20.0, "forwardPE": 16.0,
         "regularMarketTime": 1000}


class MinorUnits(unittest.TestCase):
    def test_codes_match_the_terminals_own_table(self):
        path = os.path.join(SCRIPTS, "..", "src", "core", "market", "InstrumentCurrency.cpp")
        if not os.path.isfile(path):
            self.skipTest("the C++ sources are not next to the scripts")
        with open(path, encoding="utf-8") as f:
            source = f.read()
        body = source[source.index("double minor_unit_divisor("):]
        body = body[:body.index("\n}")]
        found = {}
        for condition, divisor in re.findall(r"if \((.*?)\)\s*return ([\d.]+);", body, re.S):
            for code in re.findall(r'QLatin1String\("(\w+)"\)', condition):
                found[code] = float(divisor)
        self.assertEqual({code: units for code, (_iso, units) in fy.MINOR_UNITS.items()}, found)

    def test_case_decides_between_pounds_and_pence(self):
        self.assertEqual(fy.major_currency("GBp"), ("GBP", 100.0))
        self.assertEqual(fy.major_currency("GBP"), ("GBP", 1.0))
        self.assertEqual(fy.major_currency("ZAc"), ("ZAR", 100.0))
        self.assertEqual(fy.major_currency("ILA"), ("ILS", 100.0))
        self.assertEqual(fy.major_currency("KWF"), ("KWD", 1000.0))
        self.assertEqual(fy.major_currency(" eur "), ("EUR", 1.0))
        self.assertEqual(fy.major_currency(None), ("", 1.0))

    def test_exchange_rate_of_a_minor_unit_is_its_currencys(self):
        with rates(USDZAR=18.0, ZARUSD=0.055):
            self.assertEqual(fy.fx_rate("USD", "ZAc"), 18.0)
            self.assertEqual(fy.fx_rate("ZAc", "USD"), 0.055)
            self.assertEqual(fy.fx_rate("ZAc", "ZAR"), 1.0)
            self.assertIsNone(fy.fx_rate("USD", "ILA"))  # no quote: never 1.0
            self.assertIsNone(fy.fx_rate("USD", None))

    def test_screener_market_cap_is_in_the_major_unit(self):
        self.assertEqual(screener_data._row_from_quote({"symbol": "A.L", "currency": "GBp"})["market_cap_currency"], "GBP")
        self.assertEqual(screener_data._row_from_quote({"symbol": "A", "currency": "USD"})["market_cap_currency"], "USD")
        self.assertIsNone(screener_data._row_from_quote({"symbol": "A"})["market_cap_currency"])


class QuotedShares(unittest.TestCase):
    def test_every_class_of_a_multi_class_company(self):
        # 12 bn shares in three classes at $300 = $3,600 bn; the quoted class has 5.9 bn.
        info = {"currency": "USD", "regularMarketPrice": 300.0, "marketCap": 3600 * BN, "sharesOutstanding": 5.9 * BN}
        self.assertAlmostEqual(fy.quoted_shares(info), 12 * BN)
        self.assertEqual(fy.quoted_shares({**info, "impliedSharesOutstanding": 12_000_000_123}), 12_000_000_123)

    def test_a_price_in_pence(self):
        self.assertAlmostEqual(fy.quoted_shares({"currency": "GBp", "regularMarketPrice": 4000.0, "marketCap": 200 * BN}), 5 * BN)

    def test_a_count_from_before_a_split_is_not_used(self):
        info = {"currency": "USD", "regularMarketPrice": 25.0, "marketCap": 100 * BN, "impliedSharesOutstanding": BN}
        self.assertAlmostEqual(fy.quoted_shares(info), 4 * BN)

    def test_unknown_is_none_never_the_one_class_count(self):
        self.assertIsNone(fy.quoted_shares({"currency": "USD", "sharesOutstanding": 5.9 * BN}))
        self.assertIsNone(fy.quoted_shares({"currency": "USD", "marketCap": 0, "regularMarketPrice": 5.0}))
        self.assertEqual(fy.quoted_shares({"currency": "USD", "impliedSharesOutstanding": 7.0}), 7.0)


class LiveQuoteOverTheDaysProfile(unittest.TestCase):
    def test_price_and_everything_that_moves_with_it(self):
        row = {"symbol": "PLN", "regularMarketTime": 2000, "regularMarketPrice": 120.0, "marketCap": 120 * BN,
               "priceToBook": 4.8, "currency": "USD"}
        out = fy.with_quote(PLAIN, row)
        self.assertEqual(out["currentPrice"], 120.0)
        self.assertEqual(out["marketCap"], 120 * BN)
        self.assertEqual(out["priceToBook"], 4.8)                       # the row's own
        self.assertAlmostEqual(out["priceToSalesTrailing12Months"], 2.4)  # 120 / 50
        self.assertAlmostEqual(out["trailingPE"], 24.0)                 # 20 x 1.2
        self.assertAlmostEqual(out["enterpriseValue"], 140 * BN)        # 120 + 30 - 10
        self.assertAlmostEqual(out["enterpriseToEbitda"], 14.0)
        self.assertAlmostEqual(out["enterpriseToRevenue"], 2.8)
        self.assertEqual(PLAIN["currentPrice"], 100.0)                  # the cached profile is untouched

    def test_an_older_or_missing_row_changes_nothing(self):
        self.assertEqual(fy.with_quote(PLAIN, None), PLAIN)
        old = {"regularMarketTime": 999, "regularMarketPrice": 90.0, "marketCap": 90 * BN}
        self.assertEqual(fy.with_quote(PLAIN, old), PLAIN)
        self.assertEqual(fy.with_quote({}, old), {})


class Multiples(unittest.TestCase):
    def test_nothing_to_correct_costs_no_request(self):
        with mock.patch.object(fy, "balance_totals", side_effect=AssertionError("asked for a balance sheet")):
            self.assertEqual(fy.company_multiples("PLN", PLAIN), {})
            # Pence over pounds in one company: Yahoo gets that right.
            london = {**PLAIN, "symbol": "PLN.L", "currency": "GBp", "financialCurrency": "GBP",
                      "regularMarketPrice": 10000.0, "currentPrice": 10000.0}
            self.assertEqual(fy.company_multiples("PLN.L", london), {})
            self.assertEqual(fy.company_multiples("^IDX", {"currency": "USD", "regularMarketPrice": 5000.0}), {})

    def test_receipt_for_several_ordinary_shares(self):
        with balance(80 * BN, minority=3 * BN, preferred=2 * BN), rates():
            out = fy.company_multiples("ADR", RECEIPT)
        self.assertAlmostEqual(out["priceToBook"], 1.25)            # 100 / 80, not 50 / 8
        self.assertAlmostEqual(out["bookValue"], 40.0)              # 80 / 2 bn receipts
        self.assertAlmostEqual(out["enterpriseValue"], 115 * BN)    # 100 + 30 - 20 + 3 + 2
        self.assertAlmostEqual(out["enterpriseToEbitda"], 115 / 11)
        self.assertAlmostEqual(out["enterpriseToRevenue"], 2.875)
        self.assertAlmostEqual(out["revenuePerShare"], 20.0)        # 40 / 2
        self.assertNotIn("fx_rate_statement_to_price", out)         # one currency

    def test_share_class_worth_a_fraction_of_the_one_the_book_value_is_for(self):
        # 1 bn A-share equivalents... of which one B share is 1/1000: 1,000 bn B shares at $1.
        info = {**RECEIPT, "country": "United States", "regularMarketPrice": 1.0, "currentPrice": 1.0,
                "marketCap": 1000 * BN, "impliedSharesOutstanding": 1000 * BN, "bookValue": 500.0,
                "priceToBook": 0.002, "totalCash": 200 * BN, "totalCashPerShare": 200.0}
        with balance(500 * BN), rates():
            out = fy.company_multiples("B", info)
        self.assertAlmostEqual(out["priceToBook"], 2.0)
        self.assertAlmostEqual(out["bookValue"], 0.5)

    def test_cents_against_statements_in_dollars(self):
        # Johannesburg: 72,000 cents = R720 x 1 bn shares = R720 bn; a dollar is R18.
        info = {**PLAIN, "symbol": "MIN.JO", "currency": "ZAc", "financialCurrency": "USD", "regularMarketPrice": 72000.0,
                "currentPrice": 72000.0, "marketCap": 720 * BN, "impliedSharesOutstanding": BN, "bookValue": 16.0,
                "priceToBook": 45.0, "totalRevenue": 20 * BN, "ebitda": 8 * BN, "totalDebt": 14 * BN, "totalCash": 4 * BN}
        with balance(16 * BN, minority=5 * BN), rates(USDZAR=18.0):
            out = fy.company_multiples("MIN.JO", info)
        self.assertAlmostEqual(out["priceToBook"], 2.5)                    # 720 / (16 x 18)
        self.assertAlmostEqual(out["bookValue"], 288.0)                    # rand per share, not cents
        self.assertAlmostEqual(out["priceToSalesTrailing12Months"], 2.0)   # 720 / 360
        self.assertAlmostEqual(out["enterpriseValue"], 990 * BN)           # 720 + (14 - 4 + 5) x 18
        self.assertAlmostEqual(out["enterpriseToEbitda"], 6.875)           # 990 / 144
        self.assertEqual(out["fx_rate_statement_to_price"], 18.0)

    def test_statements_in_another_currency_than_the_profile_says(self):
        # The profile's totals are in reais, the balance sheet in dollars like the quote.
        info = {**RECEIPT, "financialCurrency": "BRL", "country": "Brazil", "marketCap": 40 * BN, "regularMarketPrice": 10.0,
                "currentPrice": 10.0, "impliedSharesOutstanding": 4 * BN, "totalRevenue": 200 * BN, "ebitda": 80 * BN,
                "totalDebt": 100 * BN, "totalCash": 50 * BN}
        with balance(32 * BN, minority=1 * BN, currency="USD"), rates(BRLUSD=0.2):
            out = fy.company_multiples("ORE", info)
        self.assertAlmostEqual(out["priceToBook"], 1.25)                  # 40 / 32, nothing to convert
        self.assertAlmostEqual(out["bookValue"], 8.0)
        self.assertAlmostEqual(out["priceToSalesTrailing12Months"], 1.0)  # 40 / (200 x 0.2)
        self.assertAlmostEqual(out["enterpriseValue"], 51 * BN)           # 40 + 50 x 0.2 + 1
        self.assertAlmostEqual(out["enterpriseToEbitda"], 3.1875)         # 51 / 16

    def test_what_cannot_be_computed_is_none_not_yahoos_figure(self):
        foreign = {**RECEIPT, "financialCurrency": "TWD"}
        with balance(80 * BN, currency="TWD"), rates():                   # no exchange rate
            out = fy.company_multiples("ADR", foreign)
        for key in ("priceToBook", "bookValue", "priceToSalesTrailing12Months", "enterpriseToEbitda", "enterpriseValue"):
            self.assertIn(key, out)
            self.assertIsNone(out[key], key)
        with balance(None), rates(TWDUSD=0.03):                           # no balance sheet
            out = fy.company_multiples("ADR", foreign)
        self.assertIsNone(out["priceToBook"])
        self.assertIsNone(out["enterpriseValue"])
        self.assertAlmostEqual(out["priceToSalesTrailing12Months"], 100 / 1.2)  # 40 x 0.03
        with balance(-5 * BN), rates():                                   # negative equity has no P/B
            out = fy.company_multiples("ADR", RECEIPT)
        self.assertIsNone(out["priceToBook"])
        self.assertAlmostEqual(out["bookValue"], -2.5)

    def test_rates_are_asked_for_once_per_batch(self):
        asked = []

        def quotes(symbols, refresh=False):
            asked.extend(symbols)
            return {}
        memo = {}
        with mock.patch.object(fy, "quotes", quotes), balance(80 * BN, currency="TWD"):
            fy.company_multiples("A", {**RECEIPT, "financialCurrency": "TWD"}, memo)
            fy.company_multiples("B", {**RECEIPT, "financialCurrency": "TWD"}, memo)
        self.assertEqual(asked, ["TWDUSD=X"])


class BalanceSheetTotals(unittest.TestCase):
    @staticmethod
    def series(name, *points):
        return {"meta": {"type": [name]}, name: [
            {"asOfDate": day, "currencyCode": currency, "reportedValue": {"raw": value}} for day, value, currency in points]}

    def fetch(self, *series):
        with uncached(), mock.patch.object(fy, "get_json", lambda url, params: {"timeseries": {"result": list(series)}}):
            return fy.balance_totals("X")

    def test_common_equity_of_the_newest_period_and_its_currency(self):
        got = self.fetch(
            self.series("quarterlyStockholdersEquity", ("2026-06-30", 70.0, "BRL"), ("2026-09-30", 80.0, "USD")),
            self.series("quarterlyCommonStockEquity", ("2026-06-30", 60.0, "BRL"), ("2026-09-30", 68.0, "USD")),
            self.series("quarterlyMinorityInterest", ("2026-09-30", 4.0, "USD")),
            self.series("quarterlyPreferredStock", ("2026-09-30", 12.0, "USD")),
            self.series("annualCommonStockEquity", ("2025-12-31", 50.0, "BRL")))
        self.assertEqual(got, {"common": 68.0, "minority": 4.0, "preferred": 12.0, "period": "2026-09-30", "currency": "USD"})

    def test_preferred_stock_is_taken_out_when_only_the_total_is_given(self):
        got = self.fetch(self.series("annualStockholdersEquity", ("2025-12-31", 80.0, "USD")),
                         self.series("annualPreferredStockEquity", ("2025-12-31", 12.0, "USD")))
        self.assertEqual((got["common"], got["period"]), (68.0, "2025-12-31"))
        got = self.fetch(self.series("annualTotalEquityGrossMinorityInterest", ("2025-12-31", 90.0, "USD")),
                         self.series("annualMinorityInterest", ("2025-12-31", 10.0, "USD")))
        self.assertEqual(got["common"], 80.0)

    def test_a_newer_annual_report_beats_an_old_quarterly_one(self):
        got = self.fetch(self.series("quarterlyCommonStockEquity", ("2024-06-30", 40.0, "USD")),
                         self.series("annualCommonStockEquity", ("2025-12-31", 50.0, "USD")))
        self.assertEqual((got["common"], got["period"]), (50.0, "2025-12-31"))

    def test_no_answer_and_no_such_series_are_empty(self):
        self.assertEqual(self.fetch(), {})
        for error in (HttpError(404), ConnectionError("no route")):
            with uncached(), mock.patch.object(fy, "get_json", side_effect=error), mock.patch.object(fy, "_diag"):
                self.assertEqual(fy.balance_totals("X"), {})


class PeerRows(unittest.TestCase):
    def test_peers_are_compared_on_corrected_multiples_and_live_prices(self):
        yen = {**PLAIN, "symbol": "7000.T", "currency": "JPY", "financialCurrency": "JPY", "marketCap": 3000 * BN}
        profiles = {"ADR": RECEIPT, "PLN": PLAIN, "7000.T": yen}
        live = {"ADR": {"currency": "USD", "financialCurrency": "USD", "regularMarketPrice": 60.0, "marketCap": 120 * BN,
                        "impliedSharesOutstanding": 2 * BN, "regularMarketChangePercent": 20.0},
                "JPYUSD=X": {"regularMarketPrice": 0.0064}}
        with mock.patch.object(fy, "info", lambda s: profiles.get(s, {})), balance(80 * BN), \
                mock.patch.object(fy, "quotes", lambda syms, refresh=False: {s: live[s] for s in syms if s in live}):
            got = erd.get_peers_compare(["ADR", "PLN", "7000.T", "NONE"])
        rows = {r["symbol"]: r for r in got["peers"]}
        self.assertEqual(got["missing"], ["NONE"])
        self.assertEqual((rows["ADR"]["price"], rows["ADR"]["change_pct"]), (60.0, 20.0))
        self.assertAlmostEqual(rows["ADR"]["pb"], 1.5)               # 120 / 80
        self.assertAlmostEqual(rows["ADR"]["ev_ebitda"], 130 / 11)   # 120 + 30 - 20
        self.assertEqual((rows["PLN"]["pb"], rows["PLN"]["ev_ebitda"]), (4.0, 12.0))  # Yahoo's own
        self.assertAlmostEqual(rows["7000.T"]["market_cap_usd"], 19.2 * BN)

    def test_a_missing_dollar_rate_is_not_one(self):
        with mock.patch.object(fy, "info", lambda s: {**PLAIN, "currency": "JPY", "financialCurrency": "JPY"}), rates():
            row = erd._peer_row("7000.T")
        self.assertIsNone(row["market_cap_usd"])


class EarningsRows(unittest.TestCase):
    REPORTED = [{"report_date": "2026-10-28", "eps_estimate": 1.40, "eps_actual": 1.54, "surprise_pct": 10.0},
                {"report_date": "2026-07-29", "eps_estimate": 1.30, "eps_actual": 1.43, "surprise_pct": 10.0},
                {"report_date": "2023-10-25", "eps_estimate": 1.00, "eps_actual": 0.90, "surprise_pct": -10.0},
                {"report_date": "2027-01-27", "eps_estimate": 1.60, "eps_actual": None, "surprise_pct": None}]

    def merge(self, history=(), statements=()):
        return erd._merge_earnings(list(history), list(statements), self.REPORTED, date(2026, 12, 28))

    def test_the_accounts_eps_never_meets_an_estimate(self):
        # GAAP 1.20 under an estimate of 1.40 was shown with the calendar's +10 % beat.
        row = self.merge(statements=[{"period": "2026-09-30", "eps_diluted": 1.20}])["2026-09-30"]
        self.assertEqual((row["eps_estimate"], row["eps_actual"], row["surprise_pct"]), (1.40, 1.54, 10.0))
        self.assertEqual((row["eps_reported"], row["report_date"], row["date_source"]), (1.20, "2026-10-28", "reported"))

    def test_a_quarter_nobody_estimated_keeps_only_the_accounts_eps(self):
        row = self.merge(statements=[{"period": "2025-03-31", "eps_diluted": 0.80}])["2025-03-31"]
        self.assertIsNone(row["eps_actual"])
        self.assertIsNone(row["surprise_pct"])
        self.assertEqual(row["eps_reported"], 0.80)

    def test_history_older_reports_and_future_dates(self):
        rows = self.merge(history=[{"quarter": "2026-06-30", "eps_estimate": 1.30, "eps_actual": 1.43, "surprise": 0.1,
                                    "currency": "USD"}])
        self.assertAlmostEqual(rows["2026-06-30"]["surprise_pct"], 10.0)
        self.assertEqual(rows["2026-06-30"]["report_date"], "2026-07-29")
        self.assertEqual(rows["~2023-10-25"]["eps_actual"], 0.90)
        self.assertNotIn("~2027-01-27", rows)                      # not reported yet

    def test_estimate_history_keeps_its_own_currency(self):
        answer = {"quoteSummary": {"result": [{"earningsHistory": {"history": [
            {"quarter": {"raw": 1790726400, "fmt": "2026-09-30"}, "epsActual": {"raw": 4.6}, "epsEstimate": {"raw": 4.5},
             "surprisePercent": {"raw": 0.0222}, "currency": "USD"},
            {"quarter": {"raw": 1782777600, "fmt": "2026-06-30"}, "epsActual": {}, "epsEstimate": {"raw": 3.9},
             "surprisePercent": {}, "currency": "USD"}]}}]}}
        with uncached(), mock.patch.object(fy, "get_json", lambda url, params: answer):
            rows = erd._earnings_history("TSM")
        self.assertEqual([r["quarter"] for r in rows], ["2026-06-30", "2026-09-30"])
        self.assertEqual((rows[1]["eps_actual"], rows[1]["currency"]), (4.6, "USD"))
        self.assertIsNone(rows[0]["eps_actual"])
        with uncached(), mock.patch.object(fy, "get_json", side_effect=HttpError(404)):
            self.assertEqual(erd._earnings_history("FUND"), [])


class ProfileCommands(unittest.TestCase):
    def run_with(self, info, command, symbol="X"):
        live = {symbol: {"regularMarketTime": 5000, "regularMarketPrice": info["regularMarketPrice"] * 1.2,
                         "marketCap": info["marketCap"] * 1.2}}
        with mock.patch.object(fy, "info", lambda s: dict(info)), balance(80 * BN), \
                mock.patch.object(fy, "quotes", lambda syms, refresh=False: {s: live[s] for s in syms if s in live}), \
                mock.patch.object(fy, "fetched_at", lambda kind, key: 4242.0):
            return command(symbol)

    def test_profile_carries_live_price_whole_company_shares_and_its_age(self):
        got = self.run_with({**RECEIPT, "regularMarketTime": 1000, "sharesOutstanding": 0.7 * BN}, yd.get_info)
        self.assertNotIn("error", got)
        self.assertEqual((got["current_price"], got["price_time"], got["timestamp"]), (60.0, 5000, 4242))
        self.assertAlmostEqual(got["shares_outstanding"], 2 * BN)       # 120 bn / 60, not the 0.7 bn of one class
        self.assertAlmostEqual(got["price_to_book"], 1.5)
        self.assertAlmostEqual(got["book_value"] * got["shares_outstanding"], got["book_value_total"])
        self.assertAlmostEqual(got["book_value_total"], 80 * BN)

    def test_free_cash_flow_is_per_quoted_share_or_unknown(self):
        got = self.run_with({**RECEIPT, "freeCashflow": 6 * BN}, yd.get_financial_ratios)
        self.assertAlmostEqual(got["data"]["freeCashFlowPerShare"] if "data" in got else got["freeCashFlowPerShare"], 3.0)
        got = self.run_with(RECEIPT, yd.get_financial_ratios)
        self.assertIsNone(got["data"]["freeCashFlowPerShare"] if "data" in got else got["freeCashFlowPerShare"])

    def test_backtest_universe_reads_the_corrected_multiples(self):
        with mock.patch.object(universe_data, "_fy", lambda: fy), mock.patch.object(fy, "info", lambda s: dict(RECEIPT)), \
                balance(80 * BN), rates():
            info = universe_data.default_fetch_info("ADR")
        self.assertAlmostEqual(info["priceToBook"], 1.25)
        got = universe_data.map_fundamentals(info, 25.0, "ADR")         # a close at half the price of today
        self.assertAlmostEqual(got["valuation_ratios"]["pb_ratio"], 0.625)


class PriceHistory(unittest.TestCase):
    def test_a_bar_carries_the_close_that_traded(self):
        # Two sessions; a dividend of 2 paid on the second takes 2 % off the first one's close.
        index = pd.DatetimeIndex(["2026-12-22", "2026-12-23"])
        adjusted = pd.DataFrame({"Open": [97.02, 99.0], "High": [99.0, 101.0], "Low": [96.04, 98.0], "Close": [98.0, 100.0],
                                 "Volume": [10, 20]}, index=index.tz_localize("America/New_York"))
        traded = pd.DataFrame({"Close": [100.0, 100.0]}, index=index)
        with mock.patch.object(yd, "_cached_history", lambda *a, **k: (adjusted, {}, {})), \
                mock.patch.object(yd, "_repair_from_cached_60m", lambda symbol, hist, *a: hist), \
                mock.patch.object(fy, "frame", lambda *a, **k: (traded, {"exchangeTz": "America/New_York"})):
            bars = yd.get_historical_period("X", "5d", "1d")
        self.assertEqual([b["close"] for b in bars], [98.0, 100.0])
        self.assertEqual(bars[0]["price_close"], 100.0)
        self.assertNotIn("price_close", bars[1])                        # nothing taken out: the same price

    def test_a_session_already_dated_tomorrow_is_on_the_chart(self):
        # Monday 10:30 in Sydney is still Sunday in UTC.
        class Clock(datetime):
            @classmethod
            def now(cls, tz=None):
                return datetime(2026, 12, 20, 23, 30, tzinfo=timezone.utc).astimezone(tz)

        sessions = pd.DataFrame({"Close": [10.0, 11.0]}, index=pd.DatetimeIndex(["2026-12-18", "2026-12-21"]))

        def bars(symbols, start, end, **_):
            asked = sessions[(sessions.index >= pd.Timestamp(start)) & (sessions.index <= pd.Timestamp(end))]
            return mock.Mock(errors={}, frames={"BHP.AX": asked}, provenance={"BHP.AX": {}})

        def closes(**span):
            return fy.frame("BHP.AX", **span)[0]["Close"].tolist()

        with mock.patch.object(fy, "datetime", Clock), mock.patch.object(fy, "bars", bars):
            self.assertEqual(closes(period="1mo"), [10.0, 11.0])
            self.assertEqual(closes(period="1d"), [11.0])
            self.assertEqual(closes(start="2026-12-01"), [10.0, 11.0])
            self.assertEqual(closes(start="2026-12-01", end="2026-12-18"), [10.0])  # a chosen end stays the end


if __name__ == "__main__":
    unittest.main()

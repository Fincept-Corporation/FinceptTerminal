"""Reference checks for valuation/trading_comps.py (run: python -m unittest discover -s <this dir>).

No network: every Yahoo answer is a small made-up one. The figures by hand, in billions (enterprise value = market
cap + debt + preferred stock + minority interest - cash; rates: 1 TWD = 0.03 USD, 1 GBP = 1.25 USD):

    AAA  dollars          cap 100, debt 30, cash 10                         EV 120    / revenue 50 = 2.40x
                          EBITDA 10 -> 12.00x; EBIT 16% x 50 = 8 -> 15.00x; net income 5; P/E 20
    BBB  dollar receipt,  cap 90; debt 100, cash 300, minority 10 TWD       EV 84.3   / revenue 30 = 2.81x
         Taiwan books     = 3, 9 and 0.3 USD; revenue 1,000 TWD = 30;
                          EBITDA 500 TWD = 15 -> 5.62x; EBIT 40% x 30 = 12 -> 7.025x; equity 800 TWD = 24 -> P/B 3.75
    CCC  pence            cap 10 GBP, debt 4, cash 1                        EV 13 GBP / revenue 8 = 1.625x
                          (a loss: no EV/EBITDA, EV/EBIT or P/E); in dollars: cap 12,500m, EV 16,250m
    TGT  the target       cap 40, debt 12, cash 2 -> EV 50, so 10 of net debt; revenue 20, EBITDA 4, EBIT 3, NI 2

    medians: EV/Revenue 2.40x, EV/EBITDA (12 + 5.62) / 2 = 8.81x, EV/EBIT (15 + 7.025) / 2 = 11.0125x,
             P/E (20 + 12) / 2 = 16x, revenue growth of -5%, 30% and 10%: 10%
    value of TGT: 48, 35.24, 33.0375 and, from the P/E, 32 of shares + 10 of net debt = 42
             blended = the median of the four = (35.24 + 42) / 2 = 38.62; their mean 39.569375
"""
import contextlib
import io
import json
import os
import sys
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..")))  # scripts/Analytics

from corporateFinance.valuation import trading_comps  # noqa: E402

fy = trading_comps.fy
BN = 1e9

AAA = {"symbol": "AAA", "longName": "Plain Inc.", "currency": "USD", "financialCurrency": "USD",
       "country": "United States", "currentPrice": 100.0, "marketCap": 100 * BN, "impliedSharesOutstanding": BN,
       "sharesOutstanding": 0.4 * BN, "bookValue": 25.0, "priceToBook": 4.0, "totalRevenue": 50 * BN,
       "revenuePerShare": 50.0, "ebitda": 10 * BN, "totalDebt": 30 * BN, "totalCash": 10 * BN,
       "enterpriseValue": 111 * BN, "operatingMargins": 0.16, "netIncomeToCommon": 5 * BN, "trailingPE": 20.0,
       "revenueGrowth": -0.05, "returnOnEquity": 0.2, "returnOnAssets": 0.1}
BBB = {"symbol": "BBB", "longName": "Receipt Ltd", "currency": "USD", "financialCurrency": "TWD", "country": "Taiwan",
       "currentPrice": 300.0, "marketCap": 90 * BN, "impliedSharesOutstanding": 0.3 * BN, "bookValue": 5.0,
       "priceToBook": 60.0, "totalRevenue": 1000 * BN, "revenuePerShare": 190.0, "ebitda": 500 * BN,
       "totalDebt": 100 * BN, "totalCash": 300 * BN, "enterpriseValue": -110 * BN, "operatingMargins": 0.4,
       "netIncomeToCommon": 250 * BN, "trailingPE": 12.0, "revenueGrowth": 0.3, "returnOnEquity": 0.3}
CCC = {"symbol": "CCC.L", "longName": "Pence plc", "currency": "GBp", "financialCurrency": "GBP",
       "country": "United Kingdom", "currentPrice": 500.0, "marketCap": 10 * BN, "impliedSharesOutstanding": 2 * BN,
       "bookValue": 2.5, "priceToBook": 2.0, "totalRevenue": 8 * BN, "revenuePerShare": 4.0, "ebitda": -0.5 * BN,
       "totalDebt": 4 * BN, "totalCash": BN, "enterpriseValue": 13 * BN, "operatingMargins": -0.1,
       "netIncomeToCommon": -BN, "revenueGrowth": 0.1, "returnOnEquity": -0.2}
TGT = {"symbol": "TGT", "longName": "Target Corp", "currency": "USD", "financialCurrency": "USD",
       "country": "United States", "currentPrice": 40.0, "marketCap": 40 * BN, "impliedSharesOutstanding": BN,
       "bookValue": 10.0, "priceToBook": 4.0, "totalRevenue": 20 * BN, "revenuePerShare": 20.0, "ebitda": 4 * BN,
       "totalDebt": 12 * BN, "totalCash": 2 * BN, "enterpriseValue": 50 * BN, "operatingMargins": 0.15,
       "netIncomeToCommon": 2 * BN, "trailingPE": 20.0, "revenueGrowth": 0.08}
# Yahoo has a price and a market value for it, no statements.
BARE = {"symbol": "BARE", "longName": "Bare SA", "currency": "USD", "financialCurrency": "USD",
        "country": "United States", "currentPrice": 10.0, "marketCap": BN}
BALANCES = {"BBB": {"common": 800 * BN, "minority": 10 * BN, "preferred": 0.0, "currency": "TWD",
                    "period": "2026-09-30"}}
RATES = {"TWDUSD=X": 0.03, "GBPUSD=X": 1.25}


class YahooDown(Exception):
    pass


class TradingCompsCase(unittest.TestCase):
    def setUp(self):
        self.profiles = {p["symbol"]: p for p in (AAA, BBB, CCC, TGT, BARE)}
        self.rates = dict(RATES)

        def info(symbol, max_age=None):
            profile = self.profiles.get(symbol, {})
            if isinstance(profile, Exception):
                raise profile
            return dict(profile)

        def quotes(symbols, refresh=False):
            return {s: {"regularMarketPrice": self.rates[s]} for s in symbols if s in self.rates}

        for name, fake in (("info", info), ("quotes", quotes),
                           ("balance_totals", lambda symbol: dict(BALANCES.get(symbol, {})))):
            patcher = mock.patch.object(fy, name, fake)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.analyzer = trading_comps.TradingCompsAnalyzer()

    def comps(self, *tickers):
        with contextlib.redirect_stderr(io.StringIO()):
            return [c for c in (self.analyzer.fetch_comp_data(t) for t in tickers) if c]

    def run_cli(self, *argv):
        """(exit code, the reply) of the script; standard output must hold nothing but the reply."""
        out, code = io.StringIO(), 0
        with mock.patch.object(sys, "argv", ["trading_comps.py", *argv]), contextlib.redirect_stdout(out), \
                contextlib.redirect_stderr(io.StringIO()):
            try:
                trading_comps.main()
            except SystemExit as e:
                code = e.code
        return code, json.loads(out.getvalue(), parse_constant=lambda name: self.fail(f"{name} in the reply"))


class OneCompany(TradingCompsCase):
    def test_plain_listing(self):
        c, = self.comps("AAA")
        self.assertEqual(c.currency, "USD")
        self.assertEqual(c.shares_outstanding, BN)  # every class, not the 0.4 bn of one
        self.assertAlmostEqual(c.enterprise_value, 120 * BN)  # at today's market cap, not Yahoo's older 111
        for got, by_hand in ((c.ev_revenue, 2.4), (c.ev_ebitda, 12.0), (c.ev_ebit, 15.0), (c.price_earnings, 20.0),
                             (c.price_book, 4.0), (c.price_sales, 2.0), (c.revenue_growth, -5.0),
                             (c.ebitda_margin, 20.0), (c.net_margin, 10.0), (c.roe, 20.0), (c.roa, 10.0)):
            self.assertAlmostEqual(got, by_hand)

    def test_statements_in_another_currency(self):
        c, = self.comps("BBB")
        self.assertEqual(c.currency, "USD")
        self.assertAlmostEqual(c.revenue_ltm, 30 * BN)
        self.assertAlmostEqual(c.total_debt, 3 * BN)
        self.assertAlmostEqual(c.enterprise_value, 84.3 * BN)
        for got, by_hand in ((c.ev_revenue, 2.81), (c.ev_ebitda, 5.62), (c.ev_ebit, 7.025), (c.price_book, 3.75),
                             (c.price_sales, 3.0), (c.ebitda_margin, 50.0), (c.net_margin, 25.0)):
            self.assertAlmostEqual(got, by_hand)

    def test_price_in_pence_and_a_loss(self):
        c, = self.comps("CCC.L")
        self.assertEqual(c.currency, "GBP")
        self.assertAlmostEqual(c.stock_price, 5.0)
        self.assertAlmostEqual(c.enterprise_value, 13 * BN)
        self.assertAlmostEqual(c.ev_revenue, 1.625)
        self.assertIsNone(c.ev_ebitda)
        self.assertIsNone(c.ev_ebit)
        self.assertIsNone(c.price_earnings)
        self.assertAlmostEqual(c.ebitda_margin, -6.25)

    def test_what_yahoo_does_not_have_is_unknown_not_zero(self):
        c, = self.comps("BARE")
        self.assertEqual(c.market_cap, BN)
        for field in ("enterprise_value", "revenue_ltm", "ebitda_ltm", "ebit_ltm", "net_income_ltm", "total_debt",
                      "cash", "ev_revenue", "ev_ebitda", "ev_ebit", "price_earnings", "price_book", "price_sales",
                      "revenue_growth", "ebitda_margin", "net_margin", "roe", "roa"):
            self.assertIsNone(getattr(c, field), field)

    def test_ebit_is_never_ebitda_under_another_name(self):
        self.profiles["AAA"] = {k: v for k, v in AAA.items() if k != "operatingMargins"}
        c, = self.comps("AAA")
        self.assertAlmostEqual(c.ev_ebitda, 12.0)
        self.assertIsNone(c.ev_ebit)

    def test_no_exchange_rate_leaves_the_figures_out(self):
        del self.rates["TWDUSD=X"]
        c, = self.comps("BBB")
        self.assertEqual(c.market_cap, 90 * BN)
        self.assertIsNone(c.enterprise_value)
        self.assertIsNone(c.ev_ebitda)
        self.assertEqual(c.price_earnings, 12.0)
        self.assertEqual(self.analyzer.missing_rates(), ["TWD-USD"])


class Statistics(TradingCompsCase):
    def test_multiples_of_a_loss_are_left_out_growth_is_not(self):
        s = self.analyzer.calculate_statistics(self.comps("AAA", "BBB", "CCC.L"))
        self.assertAlmostEqual(s["ev_revenue"]["ev_revenue_median"], 2.4)
        self.assertAlmostEqual(s["ev_ebitda"]["ev_ebitda_median"], 8.81)
        self.assertEqual(s["ev_ebitda"]["ev_ebitda_count"], 2)
        self.assertAlmostEqual(s["revenue_growth"]["rev_growth_median"], 10.0)  # 20 without the shrinking one
        self.assertAlmostEqual(s["ebitda_margin"]["ebitda_margin_min"], -6.25)
        self.assertEqual(s["roe"]["roe_count"], 3)

    def test_nothing_known_is_none(self):
        s = self.analyzer.calculate_statistics(self.comps("BARE"))
        self.assertIsNone(s["ev_ebitda"]["ev_ebitda_median"])
        self.assertEqual(s["ev_ebitda"]["ev_ebitda_count"], 0)
        self.assertEqual(self.analyzer.apply_trading_multiples({"ebitda": 4 * BN}, self.comps("BARE"))["valuations"], {})


class ServiceCall(TradingCompsCase):
    def calculate(self, **params):
        return self.run_cli("calculate", json.dumps(params))

    def test_value_of_the_target(self):
        code, reply = self.calculate(target_ticker="tgt", comp_tickers="AAA, BBB CCC.L")
        self.assertEqual(code, 0)
        data = reply["data"]
        self.assertEqual(data["currency"], "USD")
        v = data["target_valuation"]["valuations"]
        for key, by_hand in (("ev_revenue_median", 48), ("ev_ebitda_median", 35.24), ("ev_ebit_median", 33.0375),
                             ("pe_median", 32), ("pe_plus_net_debt_median", 42), ("blended_median", 38.62),
                             ("blended_mean", 39.569375)):
            self.assertAlmostEqual(v[key] / BN, by_hand, places=9, msg=key)
        rows = {r["Ticker"]: r for r in data["comparables"]}
        self.assertAlmostEqual(rows["CCC.L"]["Market Cap ($M)"], 12_500)
        self.assertAlmostEqual(rows["CCC.L"]["EV ($M)"], 16_250)
        self.assertIsNone(rows["CCC.L"]["EV/EBITDA"])
        self.assertAlmostEqual(data["summary_statistics"]["median"]["Market Cap ($M)"], 90_000)
        self.assertIn("US dollars", " ".join(data["notes"]))

    def test_the_targets_values_are_in_its_own_currency_or_the_one_asked_for(self):
        for wanted, currency, by_hand in ((None, "GBP", 19.2),   # 8 x 2.4
                                          ("GBP", "GBP", 19.2),
                                          ("USD", "USD", 24.0),  # x 1.25
                                          ("INR", "GBP", 19.2)):  # no rate: its own currency, and a note
            _, reply = self.calculate(target_ticker="CCC.L", comp_tickers=["AAA"], currency=wanted)
            self.assertEqual(reply["data"]["currency"], currency)
            v = reply["data"]["target_valuation"]["valuations"]
            self.assertAlmostEqual(v["ev_revenue_median"] / BN, by_hand)
            self.assertNotIn("ev_ebitda_median", v)  # a loss has no value under a multiple
            notes = " ".join(reply["data"]["notes"])
            self.assertIn(f"enterprise values in {currency}", notes)
            self.assertEqual("No exchange rate today for GBP-INR" in notes, wanted == "INR")

    def test_companies_that_could_not_be_read_are_named(self):
        self.profiles["BBB"] = YahooDown("Yahoo Finance did not answer")
        code, reply = self.calculate(target_ticker="TGT", comp_tickers="AAA,BBB,NOPE")
        self.assertEqual(code, 0)
        self.assertEqual(reply["data"]["comp_count"], 1)
        notes = " ".join(reply["data"]["notes"])
        self.assertIn("BBB (Yahoo Finance did not answer)", notes)
        self.assertIn("NOPE (not found on Yahoo Finance)", notes)

    def test_an_unknown_target_keeps_the_table_and_says_why(self):
        _, reply = self.calculate(target_ticker="NOPE", comp_tickers="AAA")
        self.assertNotIn("target_valuation", reply["data"])
        self.assertNotIn("currency", reply["data"])
        self.assertIn("No value for NOPE: not found on Yahoo Finance", reply["data"]["notes"][0])
        _, reply = self.calculate(target_ticker="BARE", comp_tickers="AAA")  # known, without statements
        self.assertNotIn("currency", reply["data"])
        self.assertIn("No value for BARE: it has no positive revenue", reply["data"]["notes"][0])

    def test_no_comparable_at_all_is_an_error(self):
        code, reply = self.calculate(target_ticker="TGT", comp_tickers="NOPE")
        self.assertEqual((code, reply["success"]), (1, False))
        self.assertIn("NOPE: not found on Yahoo Finance", reply["error"])
        code, reply = self.calculate(target_ticker="TGT", comp_tickers="")
        self.assertEqual((code, reply["success"]), (1, False))
        self.assertIn("at least one", reply["error"])

    def test_find_comps_answers_with_plain_objects(self):
        with mock.patch.object(trading_comps.TradingCompsAnalyzer, "find_comparables",
                               lambda analyzer, industry, custom_tickers=None: [analyzer.fetch_comp_data("AAA")]):
            code, reply = self.run_cli("find_comps", "Technology")
        self.assertEqual((code, reply["count"]), (0, 1))
        self.assertEqual(reply["data"][0]["ticker"], "AAA")


if __name__ == "__main__":
    unittest.main()

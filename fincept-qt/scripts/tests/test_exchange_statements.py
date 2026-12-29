"""yfinance_data.py get_financials for a symbol Yahoo is not asked for: the statements of
exchange_filings.py in yfinance's shape, without a network."""
import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import exchange_filings  # noqa: E402
import yfinance_data as yd  # noqa: E402


def line(key, *values, label=None):
    return {"key": key, "label": label or key, "label_local": "", "values": list(values)}


def answer(period, periods, **parts):
    return {"ok": True, "symbol": "600519.SS", "currency": "CNY", "unit": 1, "period": period, "source": "Sina Finance",
            "periods": periods, "income": [], "balance": [], "cashflow": [], "missing": [], "notes": [], **parts}


# Kweichow Moutai, cut to a few lines.
ANNUAL = answer(
    "annual", ["2025-12-31", "2024-12-31"],
    income=[line("total_revenue", 172054171890.91, 174144069958.25),
            line("INTEINCO", 3216069376.12, None, label="利息收入"),
            line("INTEINCOOPCOST", 842988240.6, 1476991223.18, label="利息收入"),
            line("net_income_including_noncontrolling_interests", 85310324833.67, 89334728025.9),
            line("net_income", 82320067101.68, 86228146421.62),
            line("minority_interests", -2990257731.99, -3106581604.28),
            line("basic_eps", 65.66, 68.64)],
    balance=[line("net_ppe", 22488122304.35, 21871446747.14),
             line("capitalized_development_costs", 117009982.85, 98522878.42),
             line("total_liabilities", 49875590112.37, 56933264798.1),
             line("minority_interest", 9321442876.89, 8905330721.13)],
    cashflow=[line("operating_cash_flow", 61522204989.35, 92463692168.43),
              line("dividends_paid", -67241733345.45, -70951027702.94, label="Dividends, profit and interest paid"),
              line("end_cash_position", 126425609447.72, 169970089257.83)])
QUARTER = answer("quarter", ["2026-09-30", "2026-06-30"],
                 income=[line("total_revenue", 41005580425.74, 37575159697.98), line("basic_eps", None, 21.76)],
                 cashflow=[line("operating_cash_flow", 13368229713.23, None)])


def refused(status, message="It did not answer."):
    return {"ok": False, "status": status, "symbol": "600519.SS", "message": message, "link": ""}


class Statements(unittest.TestCase):
    def ask(self, annual, quarter=None, symbol="600519.SS"):
        def main(argv):
            self.assertEqual(argv[:3], ["statements", symbol, "--period"])
            return {"annual": annual, "quarter": quarter}[argv[3]]
        with mock.patch.object(yd.fy, "not_from_yahoo", return_value="Tencent"), \
                mock.patch.object(exchange_filings, "main", main), \
                mock.patch.object(yd.yf, "Ticker", side_effect=AssertionError("Yahoo was asked")):
            return yd._get_financials_uncached(symbol)

    def test_the_shape_of_yahoo(self):
        out = self.ask(ANNUAL, QUARTER)
        self.assertEqual(set(out), {"symbol", "income_statement", "balance_sheet", "cash_flow", "row_order", "timestamp",
                                    "currency", "quarterly", "ttm", "source"})
        self.assertEqual((out["currency"], out["source"]), ("CNY", "Sina Finance"))
        self.assertEqual(list(out["income_statement"]), ["2025-12-31 00:00:00", "2024-12-31 00:00:00"])
        year = out["income_statement"]["2025-12-31 00:00:00"]
        self.assertEqual(year["Total Revenue"], 172054171890.91)
        self.assertEqual(year["Basic EPS"], 65.66)
        self.assertEqual(year["Minority Interests"], -2990257731.99)
        self.assertEqual(out["quarterly"]["income_statement"]["2026-06-30 00:00:00"]["Basic EPS"], 21.76)
        self.assertNotIn("Basic EPS", out["quarterly"]["income_statement"]["2026-09-30 00:00:00"])
        self.assertEqual(out["ttm"], {"income_statement": {}, "cash_flow": {}})
        self.assertEqual(set(out["row_order"]), {"income_statement", "balance_sheet", "cash_flow",
                                                 "quarterly_income_statement", "quarterly_balance_sheet",
                                                 "quarterly_cash_flow"})
        self.assertEqual(out["row_order"]["balance_sheet"][-1], "Net PPE")  # bottom-up, as yfinance

    def test_names(self):
        out = self.ask(ANNUAL, QUARTER)
        self.assertEqual(out["row_order"]["balance_sheet"][::-1],
                         ["Net PPE", "Capitalized Development Costs", "Total Liabilities Net Minority Interest",
                          "Minority Interest"])
        income = out["income_statement"]["2025-12-31 00:00:00"]
        self.assertEqual(income["利息收入"], 3216069376.12)  # two lines of the source share a label
        self.assertEqual(income["利息收入 (INTEINCOOPCOST)"], 842988240.6)
        self.assertNotIn("利息收入", out["income_statement"]["2024-12-31 00:00:00"])
        cash = out["cash_flow"]["2025-12-31 00:00:00"]
        self.assertIn("Dividends, profit and interest paid", cash)  # not Yahoo's Cash Dividends Paid
        self.assertEqual(cash["End Cash Position"], 126425609447.72)
        self.assertEqual(out["quarterly"]["cash_flow"],
                         {"2026-09-30 00:00:00": {"Operating Cash Flow": 13368229713.23}})

    def test_unit(self):
        out = self.ask({**ANNUAL, "unit": 1000}, refused("no_data"))
        year = out["income_statement"]["2025-12-31 00:00:00"]
        self.assertEqual(year["Total Revenue"], 172054171890910.0)
        self.assertEqual(year["Basic EPS"], 65.66)

    def test_without_quarters(self):
        out = self.ask(ANNUAL, refused("source_unavailable"))
        self.assertEqual(out["quarterly"], {"income_statement": {}, "balance_sheet": {}, "cash_flow": {}})
        self.assertIn("quarterly_income_stmt", out["_missing"])  # asked again within the hour
        self.assertNotIn("_missing", self.ask(ANNUAL, refused("no_data")))

    def test_failures(self):
        for status, code in (("not_available", "no_data"), ("unknown_symbol", "no_data"), ("no_data", "no_data"),
                             ("source_unavailable", "network"), ("source_changed", "unknown")):
            out = self.ask(refused(status))
            self.assertEqual((out["code"], out["symbol"]), (code, "600519.SS"), status)
            self.assertTrue(out["error"].startswith("No financial statements available for 600519.SS"), out["error"])
        self.assertEqual(self.ask(answer("annual", []), refused("no_data"))["code"], "no_data")

    def test_a_year_to_date_is_not_a_year(self):
        out = self.ask({**ANNUAL, "period": "year_to_date"})
        self.assertEqual(out["code"], "no_data")


if __name__ == "__main__":
    unittest.main()

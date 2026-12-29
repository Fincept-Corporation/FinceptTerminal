"""Offline checks for the macro / central-bank connectors (run: python -m unittest discover -s <this dir>).

No network: every HTTP answer is a small extract of what the official source sent, and the
expected figures are the ones that source published.
"""
import contextlib
import io
import json
import os
import sys
import unittest
import zipfile
from datetime import date
from unittest import mock

import requests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import bcb_data  # noqa: E402
import bea_data  # noqa: E402
import bis_bulk  # noqa: E402
import bis_data  # noqa: E402
import bis_stats_data  # noqa: E402
import boc_data  # noqa: E402
import boe_data  # noqa: E402
import ecb_sdmx_data  # noqa: E402
import eia_data  # noqa: E402
import eia_electricity_data  # noqa: E402
import eia_natural_gas_data  # noqa: E402
import eia_petroleum_data  # noqa: E402
import eia_steo_data  # noqa: E402
import eia_v2  # noqa: E402
import eurostat_data  # noqa: E402
import eurostat_extra_data  # noqa: E402
import federal_reserve_data as fed  # noqa: E402
import fred_data  # noqa: E402
import fred_economic_data  # noqa: E402
import statcan_data  # noqa: E402
import un_comtrade_data  # noqa: E402
import worldbank_data  # noqa: E402


class FakeResponse:
    """The parts of requests.Response the connectors use."""

    def __init__(self, body="", status=200, content_type="application/json", url="https://example.test/"):
        if isinstance(body, bytes):
            self.text, self.content = "", body
        else:
            self.text = body if isinstance(body, str) else json.dumps(body)
            self.content = self.text.encode("utf-8")
        self.status_code = status
        self.headers = requests.structures.CaseInsensitiveDict({"Content-Type": content_type})
        self.encoding = "utf-8"
        self.url = url
        self.ok = status < 400

    def json(self):
        return json.loads(self.text)

    def raise_for_status(self):
        if self.status_code >= 400:
            raise requests.exceptions.HTTPError(f"HTTP {self.status_code}", response=self)


def run_main(module, args):
    """(exit code, printed JSON) of module.main(args)."""
    out, code = io.StringIO(), 0
    with contextlib.redirect_stdout(out):
        try:
            module.main(args)
        except SystemExit as exc:
            code = exc.code or 0
    return code, json.loads(out.getvalue())


class BeaTest(unittest.TestCase):
    """Units and tables of the NIPA indicators."""

    def fetch(self, indicator, rows):
        body = {"BEAAPI": {"Results": {"Data": rows}}}
        with mock.patch.dict(os.environ, {"BEA_API_KEY": "test"}), \
                mock.patch.object(requests.Session, "get", return_value=FakeResponse(body)) as get:
            code, out = run_main(bea_data, ["fetch", indicator, "2024-01-01", "2025-12-31"])
        return code, out, get.call_args[0][0]

    def test_inflation_reads_the_price_table(self):
        rows = [{"LineNumber": "1", "TimePeriod": "2025", "DataValue": "2.6", "UNIT_MULT": "0"},
                {"LineNumber": "25", "TimePeriod": "2025", "DataValue": "2.8", "UNIT_MULT": "0"}]
        for indicator, value in (("pce_inflation", 2.6), ("core_pce_inflation", 2.8)):
            code, out, url = self.fetch(indicator, rows)
            self.assertEqual(code, 0)
            self.assertIn("TableName=T20307", url)  # 2.3.1 is real spending, not prices
            self.assertEqual(out["data"], [{"date": "2025", "value": value}])
            self.assertEqual(out["metadata"]["unit"], "%")

    def test_dollar_levels_are_billions(self):
        # GDP in current dollars, 2025: BEA sends 30,861,292 with UNIT_MULT 6 (millions).
        rows = [{"LineNumber": "1", "TimePeriod": "2025", "DataValue": "30,861,292", "UNIT_MULT": "6"},
                {"LineNumber": "1", "TimePeriod": "2024", "DataValue": "(NA)", "UNIT_MULT": "6"}]
        _, out, _ = self.fetch("nominal_gdp", rows)
        self.assertEqual(out["metadata"]["unit"], "Billions $")
        self.assertEqual([r["date"] for r in out["data"]], ["2025"])
        self.assertAlmostEqual(out["data"][0]["value"], 30861.292)

    def test_values_without_a_scale_are_kept(self):
        self.assertEqual(bea_data.indicator_value({"DataValue": "90,252", "UNIT_MULT": "0"}, "$ per person"), 90252.0)
        self.assertEqual(bea_data.indicator_value({"DataValue": "-1.5", "UNIT_MULT": "0"}, "%"), -1.5)
        self.assertIsNone(bea_data.indicator_value({"DataValue": "---"}, "%"))
        self.assertAlmostEqual(bea_data.indicator_value({"DataValue": "3", "UNIT_MULT": "9"}, "Billions $"), 3.0)
        with self.assertRaises(ValueError):  # an amount whose unit BEA did not state is not guessed
            bea_data.indicator_value({"DataValue": "3"}, "Billions $")

    def test_every_indicator_has_a_known_unit(self):
        self.assertEqual(bea_data.indicator_unit("GDP per Capita (Current $)"), "$ per person")
        self.assertEqual(bea_data.indicator_unit("Real GDP (Chained 2017 $, Billions)"), "Billions $")
        self.assertEqual(bea_data.indicator_unit("GDP Price Index"), "Index")

    def test_default_years_are_not_the_current_one_alone(self):
        with mock.patch.dict(os.environ, {"BEA_API_KEY": "test"}), \
                mock.patch.object(requests.Session, "get",
                                  return_value=FakeResponse({"BEAAPI": {"Results": {"Data": []}}})) as get:
            wrapper = bea_data.BEAWrapper()
            this_year = date.today().year
            wrapper.get_gdp_by_industry("1")
            self.assertIn(f"Year={this_year - 4}", get.call_args[0][0])
            self.assertNotIn("Year=None", get.call_args[0][0])
            wrapper.get_nipa_data("T10101", "Q")
            self.assertNotIn("Q1", get.call_args[0][0])  # Year is a list of years for every frequency
            wrapper.get_regional_snapshot("USA")
            self.assertIn("GeoFIPS=00000", get.call_args[0][0])
            self.assertIn("TableName=SAGDP9&LineCode=1", get.call_args[0][0])


class BcbTest(unittest.TestCase):
    """Series ids, signs and partial answers of the Brazilian central bank connector."""

    def test_ids_match_the_official_catalogue(self):
        ids = {k: v["id"] for k, v in bcb_data.SERIES.items()}
        for key, sgs in {"m2": 27810, "m3": 27813, "trade_balance": 22707, "current_account": 22701,
                         "primary_surplus": 4649, "net_public_debt": 4513, "tjlp": 256, "cdb_1d": 4389}.items():
            self.assertEqual(ids[key], sgs, key)
        self.assertEqual(len(set(ids.values())), len(ids))  # no two labels on one series

    def test_a_primary_surplus_is_positive(self):
        # October 2026: the borrowing requirement is -49,057.06, that is a surplus.
        rows = [{"data": "01/09/2026", "valor": "5496.60"}, {"data": "01/10/2026", "valor": "-49057.06"}]
        with mock.patch.object(requests.Session, "get", return_value=FakeResponse(rows)):
            out = bcb_data.BCBWrapper().get_series("primary_surplus")
        self.assertEqual(out["data"], [{"date": "2026-09-01", "primary_surplus": -5496.6},
                                       {"date": "2026-10-01", "primary_surplus": 49057.06}])

    def test_a_missing_part_is_named(self):
        def get(_session, url, **_kwargs):
            if ".27810/" in url:
                return FakeResponse("", 500)
            return FakeResponse([{"data": "01/10/2026", "valor": "650687929"}])

        with mock.patch.object(requests.Session, "get", get):
            out = bcb_data.BCBWrapper().get_monetary_aggregates()
        self.assertTrue(out["success"])
        self.assertEqual(list(out["errors"]), ["m2"])
        self.assertEqual(sorted(out["data"][0]), ["date", "m1", "m3"])
        with mock.patch.object(requests.Session, "get", return_value=FakeResponse("", 500)):
            self.assertFalse(bcb_data.BCBWrapper().get_monetary_aggregates()["success"])

    def test_an_empty_not_modified_answer_is_asked_again(self):
        asked = []

        def get(_session, url, **_kwargs):
            asked.append(url)
            if url.endswith("/ultimos/3"):
                return FakeResponse("", 304)
            return FakeResponse([{"data": f"01/{m:02d}/2026", "valor": "0.1"} for m in range(8, 12)])

        with mock.patch.object(requests.Session, "get", get):
            out = bcb_data.BCBWrapper().get_series("ipca", last_n=3)
        self.assertEqual([r["date"] for r in out["data"]], ["2026-09-01", "2026-10-01", "2026-11-01"])
        self.assertEqual(len(asked), 2)


def release_zip(code, series):
    """A Fed release file: {series name: [(period, status, value)]}."""
    xml = ['<m:MessageGroup xmlns:m="urn:m" xmlns:kf="urn:kf" xmlns:frb="urn:frb"><frb:DataSet>']
    for name, rows in series.items():
        xml.append(f'<kf:Series SERIES_NAME="{name}" UNIT_MULT="1">')
        xml.extend(f'<frb:Obs OBS_STATUS="{s}" OBS_VALUE="{v}" TIME_PERIOD="{p}" />' for p, s, v in rows)
        xml.append("</kf:Series>")
    xml.append("</frb:DataSet></m:MessageGroup>")
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr(f"{code}_data.xml", "".join(xml))
    return buf.getvalue()


class FederalReserveTest(unittest.TestCase):
    """Par yields, money supply and reference rates: which source answers, and with what."""

    TREASURY = ('Date,"1 Mo","1.5 Month","2 Mo","3 Mo","6 Mo","1 Yr","10 Yr","30 Yr"\n'
                '12/24/2026,4.35,4.44,4.48,4.46,4.66,4.77,5.04,5.43\n'
                '12/23/2026,0.00,4.42,4.46,4.46,4.66,4.75,5.03,\n')
    H15 = {"RIFLGFCY10_N.B": [("2026-12-22", "A", "5.02"), ("2026-12-25", "ND", "-9999")],
           "RIFLGFCY10_N.WF": [("2026-12-22", "A", "1.11")], "RIFLGFCM01_N.B": [("2001-07-31", "A", "3.67")]}

    def wrapper(self, answers):
        """A wrapper whose requests are answered by the first entry of `answers` found in the URL."""
        def get(url, params=None, timeout=None):
            self.asked.append((url, params))
            for part, response in answers.items():
                if part in url:
                    return response
            return FakeResponse("", 503)
        self.asked = []
        w = fed.FederalReserveWrapper()
        w.session.get = get
        return w

    def treasury(self, body=None, status=200):
        return FakeResponse(self.TREASURY if body is None else body, status, "text/csv")

    def h15(self):
        return FakeResponse(release_zip("H15", self.H15), 200, "application/x-zip-compressed")

    def test_the_curve_comes_from_treasury_gov(self):
        out = self.wrapper({"treasury.gov": self.treasury()}).get_yield_curve("2026-12-27")
        self.assertEqual(out["source"], fed.TREASURY_GOV_SOURCE)
        self.assertEqual({r["date"] for r in out["data"]}, {"2026-12-24"})  # the last business day before
        rates = {r["maturity"]: r["rate"] for r in out["data"]}
        self.assertEqual(sorted(rates), sorted(fed.TREASURY_MATURITIES))
        self.assertAlmostEqual(rates["year_10"], 0.0504)
        self.assertIsNone(rates["year_20"])  # not in the file

    def test_zero_is_a_yield_and_a_blank_is_not(self):
        out = self.wrapper({"treasury.gov": self.treasury()}).get_treasury_rates("2026-12-01", "2026-12-23")
        self.assertEqual([r["date"] for r in out["data"]], ["2026-12-23"])
        self.assertEqual(out["data"][0]["month_1"], 0.0)
        self.assertIsNone(out["data"][0]["year_30"])

    def test_h15_stands_in_and_older_dates_use_it(self):
        w = self.wrapper({"treasury.gov": FakeResponse("<html>", 503, "text/html"), "releases/h15": self.h15()})
        out = w.get_yield_curve("2026-12-26")
        self.assertEqual(out["source"], fed.H15_SOURCE)
        # The ND day is no observation, and the weekly series is not ours.
        self.assertEqual({r["date"]: round(r["rate"], 6) for r in out["data"] if r["maturity"] == "year_10"},
                         {"2026-12-22": 0.0502})
        w = self.wrapper({"releases/h15": self.h15()})
        out = w.get_treasury_rates("2001-07-01", "2001-07-31")
        self.assertAlmostEqual(out["data"][0]["month_1"], 0.0367)
        self.assertFalse(any("treasury.gov" in url for url, _ in self.asked))

    def test_an_error_page_is_not_a_curve(self):
        w = self.wrapper({"treasury.gov": FakeResponse("<html>maintenance</html>", 200, "text/html")})
        out = w.get_yield_curve("2026-12-24")
        self.assertFalse(out["success"])
        self.assertIn("Treasury.gov", out["error"])
        self.assertIn("H.15", out["error"])

    def test_a_new_year_without_a_file_uses_the_year_before(self):
        with mock.patch.object(fed, "date") as today:
            today.today.return_value = date(2027, 1, 2)
            w = self.wrapper({".csv/2027/": FakeResponse("", 404, "text/html"), ".csv/2026/": self.treasury()})
            curves, source = w._ust_yields([2027, 2026])
        self.assertEqual(max(curves), "2026-12-24")
        self.assertEqual(source, fed.TREASURY_GOV_SOURCE)

    def test_bad_dates_are_refused(self):
        out = self.wrapper({"treasury.gov": self.treasury()}).get_yield_curve("2026-12-24,yesterday")
        self.assertFalse(out["success"])
        self.assertIn("yesterday", out["error"])

    def test_money_supply_adjustment(self):
        series = {}
        for i, m in enumerate(fed.MONEY_MEASURES):
            series[f"{m}.M"] = [("2026-11-30", "A", 100 + i)]
            series[f"{m}_N.M"] = [("2026-11-30", "A", 200 + i)]
        answers = {"releases/h6": FakeResponse(release_zip("H6", series), 200, "application/x-zip-compressed")}
        out = self.wrapper(answers).get_money_measures("2026-01-01", "2026-12-31")
        self.assertEqual(out["data"], [{"month": "2026-11-01", "M1": 100.0, "M2": 101.0, "currency": 102.0,
                                        "demand_deposits": 103.0, "retail_money_market_funds": 104.0,
                                        "other_liquid_deposits": 105.0, "small_denomination_time_deposits": 106.0}])
        self.assertIs(out["seasonally_adjusted"], True)
        out = self.wrapper(answers).get_money_measures("2026-01-01", "2026-12-31", adjusted=False)
        self.assertEqual(out["data"][0]["M2"], 201.0)
        self.assertIs(out["seasonally_adjusted"], False)

    def test_money_supply_from_the_closing_download_program(self):
        names = [f"{m}{s}.M" for m in fed.MONEY_MEASURES for s in ("", "_N")]
        package = "\n".join(['"Series Description"' + ',"x"' * len(names), '"Time Period",' + ",".join(f'"{n}"' for n in names),
                             "2026-11," + ",".join(str(i) for i in range(len(names)))])
        out = self.wrapper({"datadownload": FakeResponse(package, 200, "text/csv")}).get_money_measures("2026-01-01")
        self.assertEqual(out["data"][0]["M2"], 2.0)
        self.assertEqual(out["data"][0]["month"], "2026-11-01")
        out = self.wrapper({"datadownload": FakeResponse("<html>closed</html>", 200, "text/html")}).get_money_measures()
        self.assertFalse(out["success"])
        self.assertIn("H.6", out["error"])

    def test_reference_rates_keep_zero(self):
        body = {"refRates": [{"effectiveDate": "2020-04-02", "percentRate": 0.05, "targetRateFrom": 0.0,
                              "targetRateTo": 0.25, "volumeInBillions": 90, "revisionIndicator": ""}]}
        out = self.wrapper({"effr": FakeResponse(body)}).get_federal_funds_rate("2020-04-02", "2020-04-02")
        self.assertEqual(out["data"][0]["target_range_lower"], 0.0)
        self.assertIsNone(out["data"][0]["percentile_1"])
        out = self.wrapper({"obfr": FakeResponse(body)}).get_overnight_bank_funding_rate("2020-04-02", "2020-04-02")
        self.assertAlmostEqual(out["data"][0]["rate"], 0.0005)


class EcbTest(unittest.TestCase):
    """The keys sent to the ECB."""

    def ask(self, func, *args, status=200):
        body = {"dataSets": [{"series": {"0:0": {"observations": {"0": [3.7]}}}}],
                "structure": {"dimensions": {"series": [], "observation": [{"id": "TIME_PERIOD", "values": [{"id": "2026-11"}]}]}}}
        with mock.patch.object(ecb_sdmx_data.session, "get", return_value=FakeResponse(body, status)) as get:
            out = func(*args)
        return out, (get.call_args[0][0].split("/data/")[-1] if get.called else None)

    def test_inflation_uses_the_current_dataset(self):
        out, key = self.ask(ecb_sdmx_data.get_hicp_inflation, "de")
        self.assertEqual(key, "HICP/M.DE.N.000000.4D0.ANR")
        self.assertEqual(out["data"][0]["value"], 3.7)
        _, key = self.ask(ecb_sdmx_data.get_hicp_inflation, "U2", "A")
        self.assertEqual(key, "HICP/A.U2.N.000000.4D0.AVR")  # annual averages have their own measure
        out, key = self.ask(ecb_sdmx_data.get_hicp_inflation, "U2", "Q")
        self.assertIsNone(key)
        self.assertEqual(out["code"], "bad_args")
        out, _ = self.ask(ecb_sdmx_data.get_hicp_inflation, "UK", status=404)
        self.assertIn("'UK'", out["error"])

    def test_policy_rates(self):
        _, key = self.ask(ecb_sdmx_data.get_interest_rates, "dfr")
        self.assertEqual(key, "FM/B.U2.EUR.4F.KR.DFR.LEV")
        out, key = self.ask(ecb_sdmx_data.get_interest_rates, "XYZ")
        self.assertIsNone(key)  # an unknown rate is not answered with another one
        self.assertEqual(out["code"], "bad_args")


class BoeTest(unittest.TestCase):
    """Codes, quotation direction and answers of the Bank of England connector."""

    CSV = ("SERIES,DESCRIPTION\nIUDBEDR,Official Bank Rate\nXYZABC,Some title, with a comma\n\n"
           "DATE,IUDBEDR,XYZABC\n22 Dec 2026,4,\n23 Dec 2026,4,..\n")

    def ask(self, body, content_type="application/csv", codes="IUDBEDR,XYZABC", **kwargs):
        with mock.patch.object(boe_data._session, "get", return_value=FakeResponse(body, 200, content_type)):
            return boe_data.BankOfEnglandWrapper().get_series(codes, **kwargs)

    def test_a_web_page_is_not_data(self):
        out = self.ask("<html><table><tr><td>Invalid series code</td></tr></table></html>", "text/html", "XUMABRD")
        self.assertFalse(out["success"])
        self.assertIn("XUMABRD", out["error"])
        self.assertFalse(self.ask("oops,no table\n1,2\n")["success"])

    def test_rows_and_titles(self):
        out = self.ask(self.CSV)
        self.assertEqual(out["data"], [{"date": "2026-12-22", "IUDBEDR": 4.0, "XYZABC": None},
                                       {"date": "2026-12-23", "IUDBEDR": 4.0, "XYZABC": None}])
        self.assertEqual(out["series_metadata"]["XYZABC"]["name"], "Some title, with a comma")
        self.assertEqual(out["series_metadata"]["IUDBEDR"]["official_title"], "Official Bank Rate")
        columnar = "SERIES,DESCRIPTION\nIUDBEDR,Official Bank Rate\n\nDATE,SERIES,VALUE\n21 Dec 2026,IUDBEDR,4\n"
        self.assertEqual(self.ask(columnar, csvf="CT")["data"], [{"series_code": "IUDBEDR", "date": "2026-12-21", "value": 4.0}])

    def test_catalogue(self):
        cat = boe_data.SERIES_CATALOGUE
        for name, codes in boe_data.SERIES_GROUPS.items():
            for code in codes:
                self.assertIn(code, cat, name)
                self.assertNotIn("ended", cat[code] if name != "forward_rates" else {}, code)
        for code in ("XUDLUSS", "XUDLERS", "XUDLJYS", "XUDLBK97", "XUDLBK93", "XUDLZRS", "XUDLBK83"):
            ccy = cat[code]["name"][4:7]  # "GBP/INR Spot Rate"
            self.assertEqual(cat[code]["unit"], f"{ccy} per 1 GBP")
        self.assertNotIn("OIS", " ".join(m["name"] for m in cat.values()))

    def test_curves(self):
        w = boe_data.BankOfEnglandWrapper()
        for out in (w.get_yield_curves("ois"), w.get_series_group("ois_yields")):
            self.assertFalse(out["success"])
            self.assertEqual(out["code"], "not_supported")
            self.assertIn("https://www.bankofengland.co.uk/statistics/yield-curves", out["error"])
        with mock.patch.object(boe_data._session, "get", return_value=FakeResponse(self.CSV, 200, "application/csv")) as get:
            w.get_yield_curves("gilt_nominal")
        self.assertEqual(get.call_args[1]["params"]["SeriesCodes"], "IUDSNPY,IUDMNPY,IUDLNPY")  # no inflation series


class BisTest(unittest.TestCase):
    """Series of one dataset are never mixed, and the bulk files stand in for an API that is down."""

    CREDIT_GAP = """FREQ,Frequency,BORROWERS_CTY,Borrowers' country,CG_DTYPE,Credit gap data type,TITLE_TS,Series,2025-Q4,2026-Q1,2026-Q2
Q,Quarterly,US,United States,A,Credit-to-GDP ratios (actual data),"a, b",Q:US:A,143.5,143.0,142.5
Q,Quarterly,US,United States,C,Credit-to-GDP gaps (actual-trend),,Q:US:C,-9.7,-9.6,-9.4
Q,Quarterly,GB,United Kingdom,A,Credit-to-GDP ratios (actual data),,Q:GB:A,NaN,,140.1
"""

    def content(self):
        out = io.BytesIO()
        with zipfile.ZipFile(out, "w") as z:
            z.writestr("WS_CREDIT_GAP_csv_col.csv", "\ufeff" + self.CREDIT_GAP)
        return out.getvalue()

    def rows(self, *query):
        return bis_data._bis_flatten_series({"data": bis_bulk.parse(self.content(), *query)})

    def test_every_series_keeps_its_own_rows(self):
        rows = self.rows("Q.US")
        self.assertEqual([(r["date"], r["value"], r["name"]) for r in rows if r["date"] == "2026-Q2"],
                         [("2026-Q2", 142.5, "Credit-to-GDP ratios (actual data)"),
                          ("2026-Q2", -9.4, "Credit-to-GDP gaps (actual-trend)")])  # not their average, 66.55
        self.assertEqual({r["series"] for r in rows}, {"A", "C"})

    def test_a_single_series_needs_no_label(self):
        self.assertEqual(self.rows("Q.GB"), [{"date": "2026-Q2", "value": 140.1, "series": "", "name": ""}])

    def test_keys_and_periods(self):
        self.assertEqual(len(self.rows("Q.US+GB.A")), 4)
        self.assertEqual(len(self.rows("Q..A")), 4)
        self.assertEqual(len(self.rows("all")), 7)
        self.assertEqual([r["date"] for r in self.rows("Q.US.C", "2026")], ["2026-Q1", "2026-Q2"])
        self.assertEqual([r["date"] for r in self.rows("Q.US.C", None, "2025")], ["2025-Q4"])
        self.assertEqual([r["date"] for r in self.rows("Q.US.C", None, None, 1)], ["2026-Q2"])
        self.assertEqual(self.rows("Q.ZZ"), [])

    def test_the_api_is_down(self):
        with mock.patch.object(bis_stats_data.session, "get", return_value=FakeResponse("<html>", 503, "text/html")), \
                mock.patch.object(bis_bulk.session, "get", return_value=FakeResponse(self.content())) as bulk:
            out = bis_stats_data._fetch("WS_CREDIT_GAP", "Q.US", 2, "gaps")
            self.assertEqual(out["count"], 2)
            self.assertIn("bulk files", out["note"])
            self.assertTrue(bulk.call_args[0][0].endswith("/WS_CREDIT_GAP_csv_col.zip"))
            out = bis_stats_data._fetch("WS_LBS_D_PUB", "Q.S", 2, "banking")  # too large a file to stand in
            self.assertEqual(out["code"], "upstream_down")
            self.assertIn("https://data.bis.org", out["error"])
            self.assertEqual(bulk.call_count, 1)

    def test_a_missing_value_is_not_the_word_nan(self):
        self.assertIsNone(bis_stats_data.flatten({"data": {
            "dataSets": [{"series": {"0": {"observations": {"0": ["NaN"]}}}}],
            "structure": {"dimensions": {"series": [{"id": "A", "values": [{"id": "X"}]}],
                                         "observation": [{"id": "TIME_PERIOD", "values": [{"id": "2026"}]}]}}}})
            [0]["observations"][0]["value"])


class BocTest(unittest.TestCase):
    """Bank of Canada ids and the policy rate in force."""

    def test_treasury_bill_tenors(self):
        with mock.patch.object(boc_data.BoCWrapper, "_obs", return_value={"success": True}) as obs:
            boc_data.BoCWrapper().get_tbill_yields()
        self.assertEqual(obs.call_args[0][0].split(","), ["V80691342", "V80691344", "V80691345", "V80691346"])
        self.assertNotIn("V80691348", boc_data.SERIES)  # not a series of the bank
        self.assertIn("6 month", boc_data.SERIES["V80691345"]["label"])

    def policy(self, monthly, daily, **query):
        answers = {"STATIC_ATABLE_V39079": monthly, "V39079": daily}

        def obs(wrapper, ids, *args, **kwargs):
            return {"success": True, "data": [{"date": d, ids: v} for d, v in answers[ids]], "count": len(answers[ids])}
        with mock.patch.object(boc_data.BoCWrapper, "_obs", obs):
            out = boc_data.BoCWrapper().get_policy_rate(**query)
        return [(r["date"], r["STATIC_ATABLE_V39079"]) for r in out["data"]], out["count"]

    def test_a_decision_after_the_last_full_month_counts(self):
        # Raised to 2.75 % on 10 December 2026; the end-of-month series still ends with November's 2.50 %.
        rows, count = self.policy([("2026-11-01", 2.5), ("2026-10-01", 2.5)], [("2026-12-23", 2.75), ("2026-12-09", 2.5)])
        self.assertEqual((rows[0], count), (("2026-12-23", 2.75), 3))  # newest first, as the bank sends it
        rows, _ = self.policy([("2026-10-01", 2.5), ("2026-11-01", 2.5)], [("2026-12-23", 2.75)], start_date="2026-10-01")
        self.assertEqual(rows[-1], ("2026-12-23", 2.75))
        rows, _ = self.policy([("2026-12-01", 2.75), ("2026-11-01", 2.5)], [("2026-12-23", 2.75)])
        self.assertEqual(len(rows), 2)  # December is already there
        rows, _ = self.policy([("2026-11-01", 2.5)], [("2026-12-23", 2.75)], end_date="2026-11-30")
        self.assertEqual(rows, [("2026-11-01", 2.5)])  # a bounded question is not extended


class FredTest(unittest.TestCase):
    """What FRED's error answers mean, and what the indicator series are."""

    @staticmethod
    def answer(message):
        return FakeResponse({"error_code": 400, "error_message": f"Bad Request.  {message}  Read https://x.y for more."}, 400)

    def ask(self, response):
        with mock.patch.object(fred_data, "FRED_API_KEY", "a" * 32), \
                mock.patch.object(fred_data.session, "get", return_value=response):
            return fred_data.make_fred_request("series", {"series_id": "GDP"})

    def test_an_unknown_key_is_not_a_bad_request(self):
        for message in ("The value for variable api_key is not registered.",
                        "The value for variable api_key is not a 32 character alpha-numeric lower-case string."):
            out = self.ask(self.answer(message))
            self.assertEqual(out["error_code"], "INVALID_API_KEY")
            self.assertIn("FRED_API_KEY", out["error"])
        out = self.ask(self.answer("The series does not exist."))
        self.assertEqual((out["error_code"], out["error"]), ("BAD_ARGS", "FRED: The series does not exist."))

    def test_a_group_without_any_series_is_a_failure(self):
        with mock.patch.object(fred_economic_data, "API_KEY", "a" * 32), \
                mock.patch.object(fred_data, "make_fred_request", return_value={"error": "no", "error_code": "INVALID_API_KEY"}):
            _, out = run_main(fred_economic_data, ["pce"])
        self.assertEqual(out, {"error": "no", "error_code": "INVALID_API_KEY"})

    def test_values_are_numbers_with_their_unit(self):
        def request(endpoint, params):
            if endpoint == "series":
                return {"seriess": [{"title": "PCE", "units": "Billions of Dollars", "frequency": "Monthly"}]}
            return {"units": "lin", "observations": [{"date": "2026-10-01", "value": "."}, {"date": "2026-11-01", "value": "22632.8"}]}
        with mock.patch.object(fred_economic_data, "API_KEY", "a" * 32), \
                mock.patch.object(fred_data, "make_fred_request", request):
            _, out = run_main(fred_economic_data, ["pce"])
        self.assertEqual(out["pce"]["pce"]["observations"], [{"date": "2026-11-01", "value": 22632.8}])
        self.assertEqual(out["pce"]["pce"]["units"], "Billions of Dollars")  # not "lin"

    def test_series_ids(self):
        self.assertEqual(fred_economic_data.CREDIT_CONDITION_SERIES["commercial_credit"], "TOTCI")
        self.assertEqual(fred_economic_data.PCE_SERIES["pce_energy"], "DNRGRG3M086SBEA")
        self.assertEqual(fred_economic_data.PCE_SERIES["pce_food"], "DFXARG3M086SBEA")
        self.assertNotIn("conference_board", fred_economic_data.CONSUMER_SENTIMENT_SERIES)


class EurostatTest(unittest.TestCase):
    """Dimensions each dataset has, and the euro area under its current name."""

    def test_unemployment_filters_fit_the_table(self):
        for freq, dataset, age, adjusted in (("M", "une_rt_m", "TOTAL", True), ("Q", "une_rt_q", "Y15-74", True),
                                             ("A", "une_rt_a", "Y15-74", False)):
            with mock.patch.object(eurostat_data, "_make_request", return_value={"error": "x"}) as ask:
                eurostat_data.get_unemployment("DE", freq)
            params = ask.call_args[1]["params"]
            self.assertEqual((ask.call_args[0][0], params["age"], "s_adj" in params), (dataset, age, adjusted))

    @staticmethod
    def doc(rows):
        return {"label": "x", "data": rows}

    def test_the_euro_area_is_looked_up(self):
        with mock.patch.object(eurostat_extra_data, "_make_request",
                               side_effect=[self.doc([]), self.doc([{"period": "2026-10", "value": 1}])]) as ask:
            out = eurostat_extra_data.get_industrial_production("EA")
        self.assertEqual([c[0][1]["geo"] for c in ask.call_args_list], ["EA21", "EA"])
        self.assertEqual(out["data"][0]["value"], 1)
        with mock.patch.object(eurostat_extra_data, "_make_request", return_value=self.doc([])) as ask:
            out = eurostat_extra_data.get_energy_balance("EA")
        self.assertEqual(out["code"], "no_data")
        self.assertIn("euro area", out["error"])
        self.assertEqual(ask.call_args[0][1]["nrg_bal"][5], "GAE")  # a balance, not primary production alone

    def test_one_series_where_the_title_names_one(self):
        with mock.patch.object(eurostat_extra_data, "_make_request", return_value=self.doc([{"value": 1}])) as ask:
            eurostat_extra_data.get_construction_output("DE")
            self.assertEqual(ask.call_args[0][1]["nace_r2"], "F")
            eurostat_extra_data.get_tourism_stats("DE")
            self.assertEqual(ask.call_args[0][1]["nace_r2"], "I551-I553")


class StatCanTest(unittest.TestCase):
    """Statistics Canada sends some series in thousands or millions."""

    def series(self, command, points):
        body = [{"status": "SUCCESS", "object": {"vectorDataPoint": points}}]
        with mock.patch.object(statcan_data.session, "post", return_value=FakeResponse(body)):
            _, out = run_main(statcan_data, [command])
        return out["data"]

    def test_scales(self):
        self.assertEqual(self.series("housing", [{"refPer": "2026-11-01", "value": 258.438, "scalarFactorCode": 3}]),
                         [{"date": "2026-11", "value": 258438.0}])  # houses, not 258 of them
        self.assertEqual(self.series("gdp", [{"refPer": "2026-10-01", "value": 2390916.0, "scalarFactorCode": 6}]),
                         [{"date": "2026-10", "value": 2390916.0}])  # CAD millions, as the unit says
        self.assertEqual(self.series("population", [{"refPer": "2026-01-01", "value": 41798407.0, "scalarFactorCode": 0}]),
                         [{"date": "2026-07-01", "value": 41798407.0}])  # estimated for 1 July
        self.assertEqual(self.series("unemployment", [{"refPer": "2026-11-01", "value": None, "scalarFactorCode": 0}]), [])

    def test_a_breakdown_it_does_not_have_is_refused(self):
        with mock.patch.object(statcan_data.session, "post") as post:
            _, out = run_main(statcan_data, ["cpi", "All-items", "Ontario"])
        post.assert_not_called()
        self.assertEqual(out["code"], "not_supported")


class TradeAndSnapshotTest(unittest.TestCase):
    """UN Comtrade reporters and the World Bank snapshot."""

    def test_reporter_codes(self):
        codes = un_comtrade_data.COUNTRY_CODES
        self.assertEqual((codes["IND"], codes["ITA"], codes["NOR"]), (699, 380, 579))

    def test_the_world_is_not_a_reporter(self):
        with mock.patch.object(sys, "argv", ["x", "trade_data", "0", "2024"]), \
                contextlib.redirect_stdout(io.StringIO()) as out, self.assertRaises(SystemExit):
            un_comtrade_data.main()
        self.assertEqual(json.loads(out.getvalue())["code"], "bad_args")

    def test_a_cut_answer_says_so(self):
        rows = [{"primaryValue": i} for i in range(3)]
        with mock.patch.object(requests.Session, "get", return_value=FakeResponse({"data": rows, "count": 3})):
            wrapper = un_comtrade_data.UNComtradeWrapper()
            self.assertTrue(wrapper.get_trade_data(842, "2024", max_records=3)["truncated"])
            self.assertNotIn("truncated", wrapper.get_trade_data(842, "2024", max_records=4))

    def test_the_snapshot_takes_the_last_published_year(self):
        rows = [{"date": "2026", "value": None, "indicator_name": "GDP growth"}, {"date": "2025", "value": 7.8, "indicator_name": "GDP growth"},
                {"date": "2024", "value": 6.5, "indicator_name": "GDP growth"}]
        with mock.patch.object(worldbank_data, "get_indicators", return_value={"error": None, "data": rows}):
            out = worldbank_data.get_economic_snapshot("IND")
        self.assertEqual({(v["date"], v["value"]) for v in out["data"].values()}, {("2025", 7.8)})


class EiaWeeklyReportTest(unittest.TestCase):
    """The weekly petroleum tables: where they come from, which series is which, which weeks are shown."""

    @staticmethod
    def workbook(dates, *columns, title="Data 1: Weekly Supply"):
        """An EIA history workbook: title row, source keys, series names, one row per date."""
        import pandas as pd

        rows = [["Back to Contents", title], ["Sourcekey", *(c[0] for c in columns)], ["Date", *(c[1] for c in columns)]]
        rows += [[pd.Timestamp(d), *(c[2][i] for c in columns)] for i, d in enumerate(dates)]
        out = io.BytesIO()
        with pd.ExcelWriter(out, engine="openpyxl") as xls:
            pd.DataFrame(rows).to_excel(xls, sheet_name="Data 1", header=False, index=False)
        return out.getvalue()

    @staticmethod
    def archive(member, content):
        out = io.BytesIO()
        with zipfile.ZipFile(out, "w") as z:
            z.writestr(member, content)
        return out.getvalue()

    def fetch(self, answers, *args):
        """(answer, addresses asked for); an answer that is an int is an HTTP status."""
        def get(session, url, timeout=None):
            asked.append(url)
            a = answers.pop(0)
            return FakeResponse("no", a, "text/html") if isinstance(a, int) else FakeResponse(a, 200, "application/zip")
        asked = []
        with mock.patch.object(requests.Session, "get", get):
            _, out = run_main(eia_data, ["get_petroleum", *args])
        return out, asked

    def production(self):
        # U.S. field production of crude oil: the week and its 4-week average share one source key.
        return self.workbook(["2026-12-11", "2026-12-18"],
                             ("WCRFPUS2", "Weekly U.S. Field Production of Crude Oil  (Thousand Barrels per Day)", [14181, 14194]),
                             ("WCRFPUS2", "4-Week Avg U.S. Field Production of Crude Oil  (Thousand Barrels per Day)", [14160, 14175]))

    def test_a_week_and_its_average_are_two_series(self):
        out, asked = self.fetch([self.archive("psw01.xls", self.production())], "balance_sheet", "", "2026-01-01")
        self.assertEqual(asked, ["https://ir.eia.gov/wpsr/wpsr_legacy.zip"])
        last = {r["symbol"]: r["value"] for r in out["data"] if r["date"] == "2026-12-18"}
        self.assertEqual(last, {"WCRFPUS2": 14194.0, "WCRFPUS2.4": 14175.0})
        self.assertEqual({r["units"] for r in out["data"]}, {"Thousand Barrels per Day"})
        self.assertEqual(out["frequency"], "Weekly")

    def test_the_new_workbook_stands_in_for_the_archive(self):
        for first in (403, self.archive("other.xls", b"x"), b"not a zip file"):
            out, asked = self.fetch([first, self.production()], "balance_sheet", "", "2026-01-01")
            self.assertEqual(asked[1], "https://ir.eia.gov/wpsr/psw01.2.xlsx")
            self.assertEqual(len(out["data"]), 4)
        out, _ = self.fetch([403, 403], "balance_sheet")
        self.assertFalse(out["success"])
        self.assertIn("psw01.2.xlsx", out["error"])  # both addresses are named

    def test_the_shared_workbook_is_cut_to_the_category(self):
        book = self.workbook(["2026-12-18"],
                             ("WCESTUS1", "Weekly U.S. Ending Stocks excluding SPR of Crude Oil  (Thousand Barrels)", [423309]),
                             ("WGTSTUS1", "Weekly Midwest Ending Stocks of Total Gasoline  (Thousand Barrels)", [1]),
                             title="Data 9: Stocks")
        out, _ = self.fetch([403, book], "crude_petroleum_stocks", "", "2026-01-01")
        self.assertEqual([r["symbol"] for r in out["data"]], ["WCESTUS1"])
        out, _ = self.fetch([403, book], "imports", "", "2026-01-01")
        self.assertEqual(out["data"], [])  # not an imports sheet

    def test_the_latest_weeks_are_calendar_weeks(self):
        days = ["2026-12-01", "2026-12-15", "2026-12-16", "2026-12-21", "2026-12-22"]
        book = self.workbook(days, ("RWTC", "Cushing, OK WTI Spot Price FOB (Dollars per Barrel)", [1, 2, 3, 4, 5]))
        out, _ = self.fetch([book], "spot_prices_crude_gas_heating", "", "2026-01-01", "", "", "1")
        self.assertEqual([r["date"] for r in out["data"]], days[2:])  # 7 days up to the 22nd, not one quote
        self.assertEqual(out["frequency"], "Daily")

    def test_the_outlook_table(self):
        rows = [{"period": "2026-12", "seriesId": "WTIPUUS", "seriesDescription": "WTI", "value": "88.1", "unit": "$/barrel"},
                {"period": "2026-11", "seriesId": "WTIPUUS", "seriesDescription": "WTI", "value": "89.37", "unit": "$/barrel"}]
        with mock.patch.dict(os.environ, {"EIA_API_KEY": "SECRET"}), \
                mock.patch.object(eia_v2, "steo_first_forecast", return_value="2026-12"), \
                mock.patch.object(eia_v2.session, "get",
                                  return_value=FakeResponse({"response": {"total": "2", "data": rows}})) as get:
            _, out = run_main(eia_data, ["get_steo", "02", "WTIPUUS", "month", "2026-11-15", "2026-12-15"])
        sent = get.call_args[1]["params"]
        self.assertEqual((sent["frequency"], sent["start"], sent["end"]), ("monthly", "2026-11", "2026-12"))
        self.assertEqual([(r["date"], r["value"], r["units"], r["forecast"]) for r in out["data"]],
                         [("2026-11", 89.37, "$/barrel", False), ("2026-12", 88.1, "$/barrel", True)])
        self.assertEqual(out["first_forecast"], "2026-12")

    def test_outlook_failures_carry_their_code(self):
        with mock.patch.dict(os.environ, {"EIA_API_KEY": ""}):
            code, out = run_main(eia_data, ["get_steo", "01"])
        self.assertEqual((code, out["code"], out["env_key"]), (1, "missing_key", "EIA_API_KEY"))
        with mock.patch.dict(os.environ, {"EIA_API_KEY": "SECRET"}), \
                mock.patch.object(eia_v2.session, "get", return_value=FakeResponse({"error": "x"}, 403)):
            _, out = run_main(eia_data, ["get_steo", "01"])
        self.assertEqual(out["code"], "auth_failed")
        self.assertNotIn("SECRET", json.dumps(out))


class EiaV2Test(unittest.TestCase):
    """What the EIA connectors ask for, and how they read the answer."""

    def ask(self, module, args, *pages):
        """(answer, parameters of the last request, number of requests) with a key and canned answers."""
        answers = [FakeResponse({"response": p, "request": {"params": {"api_key": "SECRET"}}}) for p in pages]
        with mock.patch.object(module, "API_KEY", "SECRET"), \
                mock.patch.object(eia_v2.session, "get", side_effect=answers) as get:
            _, out = run_main(module, args)
        self.assertNotIn("SECRET", json.dumps(out))  # EIA repeats the key in every answer
        self.route = get.call_args[0][0] if get.called else None
        return out, (get.call_args[1]["params"] if get.called else {}), get.call_count

    def test_a_number_is_asked_for_and_read(self):
        # Crude stocks excluding the reserve, East Coast; EIA sends numbers as text.
        page = {"total": "2", "data": [{"period": "2026-12-18", "series": "WCESTP11", "value": "7615", "units": "MBBL"},
                                       {"period": "2026-12-11", "series": "WCESTP11", "value": None, "units": "MBBL"}]}
        out, sent, _ = self.ask(eia_petroleum_data, ["stocks", "1"], page)
        self.assertEqual(sent["data[0]"], "value")
        self.assertEqual(sent["facets[series][]"], "WCESTP11")
        self.assertEqual((sent["frequency"], sent["sort[0][direction]"]), ("weekly", "desc"))
        self.assertEqual(sent["start"], eia_v2.fc.ago(years=1))  # the last year, not a fixed one
        self.assertNotIn("end", sent)
        self.assertEqual([r["value"] for r in out["response"]["data"]], [7615, None])

    def test_series_of_each_command(self):
        for module, args, route, facets in (
                (eia_petroleum_data, ["stocks", "US"], "petroleum/stoc/wstk", {"series": "WCESTUS1"}),
                (eia_petroleum_data, ["refinery", "3"], "petroleum/pnp/wiup", {"series": ["WCRRIP32", "W_NA_YUP_R30_PER"]}),
                (eia_petroleum_data, ["gasoline"], "petroleum/pri/gnd", {"series": "EMM_EPMR_PTE_NUS_DPG"}),
                (eia_petroleum_data, ["gasoline", "diesel", "ca"], "petroleum/pri/gnd", {"series": "EMD_EPD2D_PTE_SCA_DPG"}),
                (eia_natural_gas_data, ["henry_hub"], "natural-gas/pri/fut", {"series": "RNGWHHD"}),
                (eia_natural_gas_data, ["storage", "south central"], "natural-gas/stor/wkly", {"series": "NW2_EPG0_SWO_R33_BCF"}),
                (eia_natural_gas_data, ["production", "tx"], "natural-gas/prod/sum", {"series": "N9050TX2"}),
                (eia_natural_gas_data, ["consumption", "Electric Power"], "natural-gas/cons/sum", {"series": "N3045US2"}),
                (eia_natural_gas_data, ["lng", "all"], "natural-gas/move/expc", {"series": "N9133US2"}),
                (eia_electricity_data, ["prices", "commercial", "tx"], "electricity/retail-sales", {"sectorid": "COM", "stateid": "TX"}),
                (eia_electricity_data, ["generation"], "electricity/electric-power-operational-data",
                 {"fueltypeid": "SUN", "location": "CA", "sectorid": "99"}),
                (eia_steo_data, ["oil", "crude_production"], "steo", {"seriesId": "COPRPUS"})):
            _, sent, _ = self.ask(module, args, {"total": "1", "data": [{"period": "2026-09", "value": "1"}]})
            self.assertEqual(self.route, f"https://api.eia.gov/v2/{route}/data/", args)
            self.assertEqual({k[7:-3]: v for k, v in sent.items() if k.startswith("facets[")}, facets, args)

    def test_without_a_key_nothing_is_sent(self):
        with mock.patch.object(eia_v2.session, "get") as get:
            for module, command in ((eia_petroleum_data, "stocks"), (eia_steo_data, "coal"),
                                    (eia_natural_gas_data, "storage"), (eia_electricity_data, "capacity")):
                with mock.patch.object(module, "API_KEY", ""):
                    _, out = run_main(module, [command])
                self.assertEqual((out["code"], out["env_key"]), ("missing_key", "EIA_API_KEY"))
        get.assert_not_called()

    def test_unknown_choices_are_named(self):
        for module, args, word in ((eia_petroleum_data, ["stocks", "9"], "Gulf Coast"),
                                   (eia_natural_gas_data, ["lng", "Narnia"], "Sabine Pass"),
                                   (eia_electricity_data, ["prices", "farms"], "residential"),
                                   (eia_steo_data, ["oil", "crude_imports"], "crude_net_imports"),
                                   (eia_petroleum_data, ["stocks", "1", "last week"], "YYYY-MM-DD")):
            out, _, calls = self.ask(module, args)
            self.assertEqual((out["code"], calls), ("bad_args", 0))
            self.assertIn(word, out["error"])

    def test_periods(self):
        p = eia_v2.period
        self.assertEqual(p("2026-12-28", "monthly"), "2026-12")
        self.assertEqual(p("2026", "monthly"), "2026-01")
        self.assertEqual(p("2026", "monthly", last=True), "2026-12")
        self.assertEqual(p("2024-02", "weekly", last=True), "2024-02-29")
        self.assertEqual(p("2026-Q3", "daily"), "2026-07-01")
        self.assertEqual(p("2026-Q3", "daily", last=True), "2026-09-30")
        self.assertEqual(p("2026-08-15", "quarterly"), "2026-Q3")
        self.assertEqual(p("2026-08-15", "annual"), "2026")
        self.assertEqual(p("2026-08-15", "hourly"), "2026-08-15T00")
        self.assertEqual(p("2026-08-15T07", "hourly", last=True), "2026-08-15T07")
        for bad in ("yesterday", "2026-13", "2026-02-30", "26-01-01", ""):
            with self.assertRaises(ValueError):
                p(bad, "daily")

    def test_long_answers_are_read_in_pages(self):
        row = {"period": "2026-01-01", "value": "1"}
        out, sent, calls = self.ask(eia_natural_gas_data, ["henry_hub", "1997"],
                                    {"total": "5002", "data": [dict(row) for _ in range(5000)]},
                                    {"total": "5002", "data": [dict(row), dict(row)]})
        self.assertEqual((calls, sent["offset"], sent["start"]), (2, 5000, "1997-01-01"))
        self.assertEqual(out["response"]["total"], 5002)
        self.assertNotIn("note", out)
        with mock.patch.object(eia_v2, "MAX_PAGES", 1):
            out, _, _ = self.ask(eia_natural_gas_data, ["henry_hub", "1997"],
                                 {"total": "5002", "data": [dict(row) for _ in range(5000)]})
        self.assertIn("5000 of 5002", out["note"])  # a cut answer says so

    def test_no_rows_is_not_a_success(self):
        out, _, _ = self.ask(eia_petroleum_data, ["stocks", "1", "2030-01-01"], {"total": "0", "data": []})
        self.assertEqual(out["code"], "no_data")

    def test_a_country_is_found_by_its_name(self):
        def rows():
            return [{"period": "2026-09", "series-description": f"U.S. Imports from {c} of Crude Oil (Thousand Barrels per Day)",
                     "value": v} for c, v in (("Canada", "3954"), ("Federated States of Micronesia", "1"))]
        out, sent, _ = self.ask(eia_petroleum_data, ["imports", "canada"], {"total": "2", "data": rows()})
        self.assertEqual([r["value"] for r in out["response"]["data"]], [3954])
        self.assertEqual((sent["facets[product][]"], sent["frequency"]), ("EPC0", "monthly"))
        out, _, _ = self.ask(eia_petroleum_data, ["imports", "Atlantis"], {"total": "2", "data": rows()})
        self.assertEqual(out["code"], "no_data")
        self.assertIn("Canada, Federated States of Micronesia", out["error"])

    def test_one_series_by_id(self):
        page = {"data": [{"period": "2026-12-11", "value": "2"}, {"period": "2026-12-18", "value": "3"},
                         {"period": "2001-01-05", "value": "1"}]}
        out, _, _ = self.ask(eia_petroleum_data, ["series", "PET.WCRSTUS1.W", "2026"], page)
        self.assertEqual(self.route, "https://api.eia.gov/v2/seriesid/PET.WCRSTUS1.W")
        self.assertEqual([r["value"] for r in out["response"]["data"]], [3, 2])
        out, _, calls = self.ask(eia_petroleum_data, ["series", "WCRSTUS1"])
        self.assertEqual((out["code"], calls), ("bad_args", 0))

    def test_capacity_adds_up_the_generators_of_one_month(self):
        generators = [{"period": "2026-10", "nameplate-capacity-mw": "100.5", "net-summer-capacity-mw": "99"},
                      {"period": "2026-10", "nameplate-capacity-mw": "50", "net-summer-capacity-mw": None}]
        out, sent, _ = self.ask(eia_electricity_data, ["capacity"], {"endPeriod": "2026-10"},
                                {"total": "2", "data": generators})
        self.assertEqual((sent["start"], sent["end"]), ("2026-10", "2026-10"))
        self.assertEqual(out["response"]["data"], [{"period": "2026-10", "stateid": "CA", "energy_source_code": "SUN",
                                                    "generators": 2, "nameplate-capacity-mw": 150.5,
                                                    "net-summer-capacity-mw": 99}])
        _, sent, _ = self.ask(eia_electricity_data, ["capacity", "NG", "TX", "2023"], {"endPeriod": "2026-10"},
                              {"total": "1", "data": [dict(generators[0])]})
        self.assertEqual(sent["end"], "2023-12")
        out, _, calls = self.ask(eia_electricity_data, ["capacity", "NG", "TX", "2030"], {"endPeriod": "2026-10"})
        self.assertEqual((out["code"], calls), ("no_data", 1))

    def test_the_outlook_marks_its_forecasts(self):
        page = {"total": "3", "data": [{"period": "2027-01", "seriesId": "NGHHUUS", "value": "3.1"},
                                       {"period": "2026-12", "seriesId": "NGHHUUS", "value": "3.0"},
                                       {"period": "2026-11", "seriesId": "NGPRPUS", "value": "116.53"}]}
        with mock.patch.object(eia_v2, "steo_first_forecast", return_value="2026-12"):
            out, _, calls = self.ask(eia_steo_data, ["natural_gas"], page)
        self.assertEqual(calls, 1)  # one request for the five series
        price = out["series"]["price_henry_hub"]
        self.assertEqual([r["forecast"] for r in price["data"]["response"]["data"]], [True, True])
        self.assertEqual([r["forecast"] for r in out["series"]["production"]["data"]["response"]["data"]], [False])
        self.assertEqual(out["first_forecast"], "2026-12")

    def test_first_forecast_month_follows_the_release_calendar(self):
        # Release days EIA announced; 7 July and 8 September 2027 follow a Monday holiday.
        for released in ("2026-12-08", "2027-01-12", "2027-02-09", "2027-03-09", "2027-04-06", "2027-05-11",
                         "2027-06-08", "2027-07-07", "2027-08-10", "2027-09-08", "2027-10-13", "2027-11-09"):
            day = date.fromisoformat(released)
            before = date.fromordinal(day.toordinal() - 1)
            self.assertLess(eia_v2.steo_first_forecast(before), released[:7])  # the month is still ahead
            self.assertEqual(eia_v2.steo_first_forecast(date.fromordinal(day.toordinal() + 2)), released[:7])


if __name__ == "__main__":
    unittest.main()

"""country_macro.py: every parser on a few rows of the real answers of 28 December 2026, how the pieces are put
together, and what is said when a source fails (no network).

Run from the scripts folder: python -B -m unittest tests.test_country_macro
"""
import io
import json
import os
import sys
import tempfile
import unittest
import zipfile
from datetime import date, datetime, timedelta, timezone
from unittest import mock

import requests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import source_terms  # noqa: E402

source_terms.FORBIDDEN.clear()  # the readers are tested whether or not a source may be asked today
import country_macro as cm  # noqa: E402

TODAY = date(2026, 12, 28)


def table(*rows):
    return "<table>" + "".join("<tr>" + "".join(f"<td> {c} </td>" for c in r) + "</tr>" for r in rows) + "</table>"


class Case(unittest.TestCase):
    def setUp(self):
        for target, value in ((cm, {"_today": lambda: TODAY, "_start": lambda years=10: "2016-12-28"}),):
            for name, new in value.items():
                patch = mock.patch.object(target, name, new)
                patch.start()
                self.addCleanup(patch.stop)


class Parsers(Case):
    def test_period_ends(self):
        for text, want in {"2026": "2026-12-31", "2026-11": "2026-11-30", "2026-M02": "2026-02-28", "2026M9": "2026-09-30",
                           "2026-Q3": "2026-09-30", "2026Q4": "2026-12-31", "2026-12-05": "2026-12-05"}.items():
            self.assertEqual(cm.period_end(text), want)
        for text in ("2025-00", "2025-13", "Nov 2026"):
            with self.assertRaises(ValueError):
                cm.period_end(text)

    def test_bis(self):
        head = "FREQ,Frequency,REF_AREA,Reference area,TITLE,Series,2026-12-10,2026-12-15,2026-12-16,2026-12-21\n"
        rows = "D,Daily,ID,Indonesia,x,D:ID,6,6,6.25,6.25\nD,Daily,CH,Switzerland,x,D:CH,0,0,0,0\nM,Monthly,ID,Indonesia,x,M:ID,,,,\n"
        packed = io.BytesIO()
        with zipfile.ZipFile(packed, "w") as z:
            z.writestr("WS_CBPOL_csv_col.csv", head + rows)
        self.assertEqual(cm.parse_bis(packed.getvalue()),
                         {"ID": [["2026-12-10", 6.0], ["2026-12-16", 6.25], ["2026-12-21", 6.25]]})

    def test_oecd(self):
        text = ("REF_AREA,FREQ,EXPENDITURE,TIME_PERIOD,OBS_VALUE\nTUR,M,_T,2026-11,30.0816\nTUR,M,_T,2026-10,29.76875\n"
                "TUR,M,_TXCP01_NRG,2026-11,27.70293\nTUR,M,CP01,2026-11,99\n")
        self.assertEqual(cm.parse_oecd(text, "EXPENDITURE", {"_T": "cpi", "_TXCP01_NRG": "core"}),
                         {"TUR.cpi": [["2026-10-31", 29.76875], ["2026-11-30", 30.0816]],
                          "TUR.core": [["2026-11-30", 27.70293]]})
        with self.assertRaises(ValueError):
            cm.parse_oecd("REF_AREA,EXPENDITURE\n", "EXPENDITURE", {})

    def test_oecd_key_indicators_keep_one_frequency(self):
        text = ("REF_AREA,FREQ,MEASURE,TIME_PERIOD,OBS_VALUE\nKOR,Q,CA_GDP,2026-Q3,24.2\nKOR,M,IRLT,2026-11,3.902\n"
                "KOR,Q,IRLT,2026-Q3,4.4\n")
        with mock.patch.object(cm, "_oecd", return_value=text):
            self.assertEqual(cm.oecd_kei(), {"KOR.ca": [["2026-09-30", 24.2]], "KOR.10": [["2026-11-30", 3.902]]})

    def test_imf(self):
        xml = ('<m:Data xmlns:m="urn:m"><Series COUNTRY="VNM" INDICATOR="LUR"><Obs TIME_PERIOD="2026-M11" OBS_VALUE="3.1418"/>'
               '<Obs TIME_PERIOD="2026-M10" OBS_VALUE="5.0826"/></Series><Series COUNTRY="TWN" INDICATOR="LUR"/></m:Data>')
        self.assertEqual(cm.parse_imf(xml.encode(), ("COUNTRY", "INDICATOR")),
                         {"VNM.LUR": [["2026-10-31", 5.0826], ["2026-11-30", 3.1418]]})
        with self.assertRaises(ValueError):
            cm.parse_imf(b"<a/>", ("COUNTRY",))

    def test_outlook_has_no_future_years(self):
        with mock.patch.object(cm, "_imf", return_value={"IDN.LUR": [["2025-12-31", 4.85], ["2026-12-31", 4.8]]}):
            self.assertEqual(cm.imf_outlook(), {"IDN.LUR": [["2025-12-31", 4.85]]})

    def test_eurostat(self):
        answer = {"id": ["freq", "int_rt", "geo", "time"], "size": [1, 1, 2, 2], "value": {"0": 3.416, "1": 3.293, "3": 4.497},
                  "dimension": {"geo": {"category": {"index": {"DE": 0, "IT": 1}}},
                                "time": {"category": {"index": {"2026-10": 0, "2026-11": 1}}}}}
        self.assertEqual(cm.parse_eurostat(answer), {"DE": [["2026-10-31", 3.416], ["2026-11-30", 3.293]],
                                                     "IT": [["2026-11-30", 4.497]]})

    def test_bank_of_spain(self):
        text = ('"CÓDIGO DE LA SERIE",D_X,D_DNBCEB72\n"FRECUENCIA","",""\n"22 DIC 2026",2.650,2.500\n"23 DIC 2026",2.900,2.750\n'
                '"24 DIC 2026","_","_"\n"04 ENE 1999",3,2.75\n"FUENTE","",""\n')
        self.assertEqual(cm.parse_bde(text.encode("latin-1"), {"D_DNBCEB72": "rate"}),
                         {"rate": [["2026-12-22", 2.5], ["2026-12-23", 2.75]]})

    def test_french_index(self):
        page = "<div>TEC 10 index on Monday 28 December 2027: 4.71%</div><div>Date</div><div>23 December 2026</div><div>Value" \
               "</div><div>4.66%</div><div>Date</div><div>28 December 2026</div><div>Value</div><div>4.71%</div>"
        self.assertEqual(cm.parse_aft(page), {"10": [["2026-12-23", 4.66], ["2026-12-28", 4.71]]})
        with self.assertRaises(ValueError):
            cm.parse_aft("<p>maintenance</p>")

    def test_canada(self):
        text = "Date, ZC025YR, ZC125YR, ZC1000YR, \n2026-12-01, 0.0280462, 0.03, na, \n2026-12-02, 0.0281916, 0.03, 0.0384228, \n"
        out = cm.parse_boc_curve(text)
        self.assertEqual(sorted(out), ["0.25", "10"])
        self.assertEqual([p[0] for p in out["10"]], ["2026-12-02"])
        self.assertAlmostEqual(out["10"][0][1], 3.84228)

    def test_australia(self):
        rows = [["F2 CAPITAL MARKET YIELDS"], ["Title", "Australian Government 2 year bond", "Australian Government 10 year bond",
                                              "Australian Government Indexed Bond"],
                ["Series ID", "A", "B", "C"], ["15-Dec-2026", "4.461", "4.668", "2.561"], ["16-Dec-2026", "4.465", "", "2.5"]]
        self.assertEqual(cm.parse_rba(rows), {"2": [["2026-12-15", 4.461], ["2026-12-16", 4.465]], "10": [["2026-12-15", 4.668]]})

    def test_japan(self):
        text = ("Interest Rate,,(Unit : %)\nDate,1Y,10Y\n1974/9/24,10.3,-\n2026/12/24,1.776,2.774\n2026/12/25,1.779,2.765\n,,\n"
                '"* If you cannot download",,\n')
        self.assertEqual(cm.parse_mof(text), {"1": [["2026-12-24", 1.776], ["2026-12-25", 1.779]],
                                              "10": [["2026-12-24", 2.774], ["2026-12-25", 2.765]]})

    def test_united_states(self):
        row = {"date": "2026-12-24", **{name: None for name in cm.UST_TERMS}, "year_10": 0.0504, "month_1": 0.0435}
        out = cm.parse_us({"success": True, "data": [row]})
        self.assertAlmostEqual(out["10"][0][1], 5.04)
        self.assertAlmostEqual(out["0.08333"][0][1], 4.35)
        self.assertEqual(out["2"], [])
        with self.assertRaises(ValueError):
            cm.parse_us({"success": False, "error": "down"})

    def test_china(self):
        answer = {"records": [{"dateString": "28 Dec 2026", "oneRate": "1.0632", "tenRate": "1.5440"},
                              {"dateString": "25 Dec 2026", "oneRate": "1.0675", "tenRate": "1.5438"}]}
        self.assertEqual(cm.parse_chinamoney(answer)["10"], [["2026-12-25", 1.5438], ["2026-12-28", 1.544]])
        with self.assertRaises(ValueError):
            cm.parse_chinamoney({"records": [], "data": None})

    def test_hong_kong_economy_skips_yearly_totals(self):
        def row(month, nominal=None, real=None, balance=None, jobless=None):
            return {"end_of_month": month, "nominal_gdp": nominal, "real_gdp": real, "curr_acc_bal": balance,
                    "unemploy_rate": jobless}

        out = cm.parse_hkma_economy([
            row("2026-10", jobless=3.8), row("2026-09", 934335, 876267, None, 3.9), row("2026-06", 842505, 823366, 95564),
            row("2026-03", 846523, 854226, 38461), row("2025-12", 884525, 871000, 95001), row("2025-09", 855625, 833316, 95100),
            row("2025-00", 3329843, 3301474, 407920, 3.7), row("2024-00", 3186526, 3186526, 418597, 3)])
        self.assertEqual([d for d, _ in out["gdp"]], ["2026-09-30"])
        self.assertAlmostEqual(out["gdp"][0][1], 5.154, 3)  # the census office says 5.2 %
        self.assertEqual(out["une"], [["2026-09-30", 3.9], ["2026-10-31", 3.8]])
        self.assertEqual(out["ca"][0][0], "2026-06-30")
        self.assertAlmostEqual(out["ca"][0][1], 9.452, 3)

    def test_hong_kong_bonds(self):
        rows = [["", "", "Benchmark"], ["", "", datetime(2026, 11, 30), 3.607, 3.597, 3.715, 3.85, 4.09, 4.438, "", 3.607],
                ["1. Figures powered by Bloomberg.", "", ""]]
        out = cm.parse_hk_bonds(rows)
        self.assertEqual((out["3"], out["10"]), ([["2026-11-30", 3.607]], [["2026-11-30", 3.85]]))

    def test_singapore(self):
        record = {"end_of_period": "2026-12-28", **{c: None for c in cm.MAS_COLUMNS}, "bid_10y_bond_yield": 2.27}
        out = cm.parse_mas({"result": {"records": [record]}})
        self.assertEqual((out["10"], out["2"]), ([["2026-12-28", 2.27]], []))

    def test_malaysia(self):
        rows = {"gdp_qtr_real": [("2026-07", 5.5), ("2026-04", 6.0)], "lfs_month_sa": [("2026-10", 3.0)]}
        with mock.patch.object(cm, "_data_gov_my", lambda dataset, column, **_: rows[dataset]):
            self.assertEqual(cm.malaysia_activity(), {"gdp": [["2026-06-30", 6.0], ["2026-09-30", 5.5]],
                                                      "une": [["2026-10-31", 3.0]]})

    def test_russia(self):
        self.assertEqual(cm.parse_cbr_rate(table(["Date", "Rate"], ["28.12.2026", "14.00"], ["25.12.2026", "14.00"])),
                         {"rate": [["2026-12-25", 14.0], ["2026-12-28", 14.0]]})
        terms = ["0,25", "0.5", "0.75", "1", "2", "3", "5", "7", "10", "15", "20", "30"]
        page = table(["Date", "Remaining maturity"], terms, ["25.12.2026"] + ["13.81"] * 8 + ["17.29", "17.36", "17.42", "—"])
        out = cm.parse_cbr_curve(page)
        self.assertEqual((out["0.25"], out["10"], out["30"]), ([["2026-12-25", 13.81]], [["2026-12-25", 17.29]], []))
        with self.assertRaises(ValueError):
            cm.parse_cbr_curve("<table></table>")

    def test_india(self):
        page = ("<th>Policy Repo Rate</th><td> : 6.00%</td><p>(As at 1.00pm of December 28, 2026)</p>6.53% GS 2031 : 7.1417% # "
                "6.94% GS 2036 : 7.2689% # * cut-off at the last auction # as on December 24, 2026")
        self.assertEqual(cm.parse_rbi(page), {"rate": [["2026-12-28", 6.0]], "10": [["2026-12-24", 7.2689]]})
        with self.assertRaises(ValueError):
            cm.parse_rbi("You are not authorized to view this page")

    def test_taiwan(self):
        page = ("Foreign Exchange Reserves 2026-11-30(US$ Billion) 589.64 Interbank Overnight Call-loan Rate 2026-12-28 0.937% "
                "Discount Rate 2026-12-18 2.125%")
        self.assertEqual(cm.parse_cbc_home(page), {"rate": [["2026-12-18", 2.125], ["2026-12-28", 2.125]],
                                                   "fx": [["2026-11-30", 589.64e9]]})
        with self.assertRaises(ValueError):
            cm.parse_cbc_home("closed")
        self.assertEqual(cm.parse_cbc({"data": {"dataSets": [["20240322", "2.000"]]}}, 1), [["2024-03-22", 2.0]])
        self.assertEqual(cm.parse_cbc({"data": {"dataSets": [["2026M09", "-"], ["2026M10", "596437"]]}}, 1, 1e6),
                         [["2026-10-31", 596437e6]])
        answer = {"data": {"dataSets": [{"series": {"0:0": {"observations": {"0": [3.35], "1": [3.31], "2": [0]}}}}],
                           "structure": {"dimensions": {"series": [{"values": [{"id": "12"}]}], "observation": [
                               {"values": [{"id": "2026-M10"}, {"id": "2026-M11"}, {"id": "2026-M12"}]}]}}}}
        self.assertEqual(cm.parse_dgbas(answer), {"12": [["2026-10-31", 3.35], ["2026-11-30", 3.31]]})

    def test_vietnam(self):
        page = "Lãi suất tái cấp vốn 4,500% 1123/QĐ-NHNN ngày 16/06/2023 19/03/2023 Lãi suất thị trường Ngày áp dụng: 25/12/2026"
        self.assertEqual(cm.parse_sbv(page), {"rate": [["2026-12-25", 4.5]]})
        with self.assertRaises(ValueError):
            cm.parse_sbv("bảo trì")
        curve = cm.parse_hnx(table(["6 tháng", "3,7679", "3,8398"], ["10 năm", "4,4268", "4,4875", "4,5263"], ["3 tháng", "1", ""]))
        self.assertEqual(curve, {"0.5": 3.8398, "10": 4.4875})
        self.assertEqual(cm.parse_hnx("Không tìm thấy dữ liệu"), {})


class Calculations(Case):
    def test_yearly_change_and_ratio(self):
        self.assertEqual([[d, round(v, 4)] for d, v in cm._yoy([["2025-11-30", 110.16], ["2026-11-30", 112.95]])],
                         [["2026-11-30", 2.5327]])
        quarters = ["2025-12-31", "2026-03-31", "2026-06-30", "2026-09-30"]
        self.assertEqual(cm._ratio4([[d, 10] for d in quarters], [[d, 40] for d in quarters]), [["2026-09-30", 25.0]])
        self.assertEqual(cm._ratio4([[d, 10] for d in quarters[:3]], [[d, 40] for d in quarters]), [])

    def test_splice(self):
        old, new = [["2026-10-31", 1], ["2026-11-30", 2]], [["2026-11-15", 5], ["2026-12-24", 6]]
        self.assertEqual(cm.splice(old, new), ([["2026-10-31", 1]] + new, True))
        self.assertEqual(cm.splice(new, old), (new, False))  # the other source reaches further
        self.assertEqual(cm.splice([], new), (new, True))

    def test_thin(self):
        days = [[(date(2018, 1, 1) + timedelta(days=i)).isoformat(), i] for i in range(3000)]
        out = cm.thin(days)
        self.assertLessEqual(len(out), 200)
        self.assertEqual(out[-1], days[-1])
        self.assertEqual(cm.thin([["2010-01-01", 1], ["2026-01-01", 2]]), [["2026-01-01", 2]])
        steps = [["2026-01-01", 5], ["2026-01-02", 5], ["2026-01-03", 6], ["2026-01-04", 6], ["2026-01-05", 6]]
        self.assertEqual(cm.thin(steps, True), [steps[0], steps[2], steps[4]])


def answer(data, **more):
    return {"at": "2026-12-28T12:00:00+00:00", "data": data, **more}


class Indicators(Case):
    def get(self, country, indicator, **answers):
        return cm.indicator_of(country, indicator, answers)

    def test_policy_rate(self):
        found, _ = self.get("ID", "policy_rate", bis=answer({"ID": [["2026-11-18", 6.0], ["2026-12-16", 6.25],
                                                                    ["2026-12-21", 6.25]]}))
        self.assertEqual((found["name"], found["value"], found["period"], found["previous"], found["previous_period"]),
                         ("BI-Rate", 6.25, "2026-12-21", 6.0, "2026-12-16"))

    def test_a_page_without_the_day_of_the_change(self):
        # The BIS stood at 5.5 % in October; the Reserve Bank raised the rate on 4 December.
        found, _ = self.get("IN", "policy_rate", bis=answer({"IN": [["2026-10-07", 5.5], ["2026-10-19", 5.5]]}),
                            rbi=answer({"rate": [["2026-12-28", 6.0]]}))
        self.assertEqual((found["value"], found["previous"], found["previous_period"]), (6.0, 5.5, None))
        self.assertIn("day of the last change", found["note"])

    def test_an_old_policy_rate_is_not_shown(self):
        found, reason = self.get("IN", "policy_rate", bis=answer({"IN": [["2026-10-07", 5.5], ["2026-10-19", 5.5]]}),
                                 rbi=cm.SourceError("Reserve Bank of India did not answer in time"))
        self.assertIsNone(found)
        self.assertIn("2026-10-19", reason)

    def test_daily_values_on_monthly_history(self):
        found, _ = self.get("FR", "gov10y", eurostat=answer({"FR": [["2026-10-31", 4.89], ["2026-11-30", 4.81]]}),
                            aft=answer({"10": [["2026-12-23", 4.66], ["2026-12-28", 4.71]]}))
        self.assertEqual((found["value"], found["frequency"], found["source"]), (4.71, "D", "Agence France Trésor"))
        self.assertIn("Monthly averages before 2026-12-23", found["note"])
        self.assertEqual(len(found["history"]), 4)

    def test_fallback_and_saved_answer(self):
        found, _ = self.get("FR", "gov10y", eurostat=answer({"FR": [["2026-10-31", 4.89], ["2026-11-30", 4.81]]}, saved=True),
                            aft=cm.SourceError("down"))
        self.assertEqual((found["value"], found["frequency"], found["source"]), (4.81, "M", "Eurostat"))
        self.assertIn("Saved on 2026-12-28", found["note"])

    def test_reasons(self):
        self.assertIn("exchange rate", self.get("SG", "policy_rate")[1])
        self.assertIn("refuse", self.get("GB", "gov2y")[1])
        self.assertEqual(self.get("IT", "gov10y", eurostat=cm.SourceError("Eurostat is down"))[1], "Eurostat is down")
        self.assertIn("too old", self.get("IT", "gov10y", eurostat=answer({"IT": [["2025-06-30", 3.5]]}))[1])
        self.assertIn("no value", self.get("IT", "gov10y", eurostat=answer({"DE": [["2026-11-30", 3.3]]}))[1])


class Loading(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        env = mock.patch.dict(os.environ, {"FINCEPT_DATA_DIR": folder.name})
        env.start()
        self.addCleanup(env.stop)

    def source(self, fetch):
        return mock.patch.dict(cm.FETCHERS, {"mof": (fetch, "Ministry of Finance Japan", "https://example.test/")})

    def age(self, hours):
        path = cm.fincept_paths.cache_file("country_macro", "mof.json")
        saved = json.loads(path.read_text(encoding="utf-8"))
        saved["at"] = (datetime.now(timezone.utc) - timedelta(hours=hours)).isoformat()
        path.write_text(json.dumps(saved), encoding="utf-8")

    def test_saved_for_half_a_day_and_used_when_the_source_is_down(self):
        good = mock.Mock(return_value={"10": [["2026-12-25", 2.765]], "2": []})
        with self.source(good):
            self.assertEqual(cm.load("mof")["data"], {"10": [["2026-12-25", 2.765]]})
            cm.load("mof")
            self.assertEqual(good.call_count, 1)
        with self.source(mock.Mock(side_effect=requests.exceptions.ReadTimeout())):
            self.age(13)
            self.assertTrue(cm.load("mof")["saved"])
            self.age(24 * 8)
            with self.assertRaisesRegex(cm.SourceError, "did not answer in time"):
                cm.load("mof")

    def test_refused_empty_or_unreadable(self):
        refused = requests.Response()
        refused.status_code = 403
        for failure, words in ((requests.exceptions.HTTPError(response=refused), "HTTP 403"), (KeyError("x"), "could not be read"),
                               (StopIteration(), "could not be read")):
            with self.source(mock.Mock(side_effect=failure)), self.assertRaisesRegex(cm.SourceError, words):
                cm.load("mof")
        with self.source(lambda: {"10": []}), self.assertRaises(cm.SourceError):
            cm.load("mof")

    def test_a_slow_source_does_not_hold_the_others(self):
        import threading
        gate = threading.Event()
        self.addCleanup(gate.set)
        with self.source(lambda: gate.wait(20)), mock.patch.object(cm, "DEADLINE_S", 0.3), \
                mock.patch.dict(cm.FETCHERS, {"aft": (lambda: {"10": [["2026-12-28", 4.71]]}, "AFT", "")}):
            out = cm.load_all(["mof", "aft"])
        self.assertIn("in time", str(out["mof"]))
        self.assertEqual(out["aft"]["data"]["10"][0][1], 4.71)


class Commands(Case):
    def test_snapshot(self):
        def load_all(names):
            out = {n: cm.SourceError(f"{n} is down") for n in names}
            out["bis"] = answer({"GB": [["2026-11-05", 4.0], ["2026-12-18", 4.0]]})
            return out

        with mock.patch.object(cm, "load_all", load_all):
            out = cm.main(["snapshot", "gb"])
        self.assertEqual((out["ok"], out["country"], out["currency"], out["fetched_at"]), (True, "GB", "GBP", "2026-12-28T12:00:00Z"))
        self.assertEqual([i["id"] for i in out["indicators"]], ["policy_rate"])
        self.assertEqual([m["id"] for m in out["missing"]], list(cm.IDS[1:]))

    def test_nothing_answers(self):
        with mock.patch.object(cm, "load_all", lambda names: {n: cm.SourceError("no network") for n in names}):
            for command in ("snapshot", "curve"):
                out = cm.main([command, "JP"])
                self.assertEqual((out["ok"], out["status"]), (False, "unavailable"))
                self.assertIn("no network", out["message"])

    def test_curve(self):
        days = {"2025-12-23": 0, "2025-12-24": 0, "2026-11-27": 1, "2026-12-28": 2}
        data = {k: [[d, float(k) / 10 + v] for d, v in days.items() if d != "2025-12-24" or k == "1"] for k in ("10", "1", "2")}
        with mock.patch.object(cm, "load_all", lambda names: {"buba": answer(data)}):
            out = cm.main(["curve", "DE"])
        self.assertEqual((out["kind"], out["date"], out["month_ago"]["date"], out["year_ago"]["date"]),
                         ("zero", "2026-12-28", "2026-11-27", "2025-12-23"))  # one point alone is no curve
        self.assertEqual(out["points"], [{"years": 1.0, "rate": 2.1}, {"years": 2.0, "rate": 2.2}, {"years": 10.0, "rate": 3.0}])

    def test_no_curve(self):
        self.assertEqual(cm.main(["curve", "GB"])["status"], "not_available")
        old = {k: [["2024-01-02", 3.0]] for k in ("1", "2", "10")}
        with mock.patch.object(cm, "load_all", lambda names: {"buba": answer(old)}):
            self.assertEqual(cm.main(["curve", "DE"])["status"], "not_available")

    def test_bad_arguments(self):
        for args in ([], ["snapshot"], ["snapshot", "XX"], ["curve", "XX"], ["other"]):
            out = cm.main(args)
            self.assertEqual((out["ok"], out["status"]), (False, "bad_args"))
            self.assertNotIn("error", out)

    def test_sources_cover_every_country_and_indicator(self):
        out = cm.main(["sources"])
        self.assertEqual(len(out["indicators"]), 21 * 10)
        self.assertTrue(all(r["sources"] or r["reason"] for r in out["indicators"]))
        used = {spec[0] for by in cm.TABLE.values() for specs in by.values() for spec in specs}
        self.assertEqual(used | {n for _, names, _ in cm.CURVES.values() for n in names}, set(cm.FETCHERS))
        self.assertFalse(any(k[1] in cm.TABLE[k[0]] for k in cm.NO_SOURCE))


if __name__ == "__main__":
    unittest.main()

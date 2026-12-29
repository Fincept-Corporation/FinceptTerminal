"""exchange_listings.py: every list format, cut to a few real rows of 28 December 2026 (no network)."""
import io
import json
import os
import sys
import tempfile
import unittest
import zipfile
from datetime import date
from unittest import mock

import requests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import source_terms  # noqa: E402

source_terms.FORBIDDEN.clear()  # the readers are tested whether or not a source may be asked today
import exchange_listings as el  # noqa: E402


def packed(files):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, content in files.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 12, 28, 7, 35, 2)), content)
    return out.getvalue()


def workbook(rows, prefix="", inline=False):
    """A sheet as Hong Kong ("x:" names, t="str") or Shenzhen (inline text) writes it."""
    body = ""
    for n, row in enumerate(rows, 1):
        body += f'<{prefix}row r="{n}">'
        for i, value in enumerate(row):
            at = f'<{prefix}c r="{chr(65 + i)}{n}" s="1"'
            if value == "":
                body += at + " />"
            elif inline:
                body += at + f' t="inlineStr"><is><t>{value}</t></is></c>'
            else:
                body += at + f' t="str"><{prefix}v>{value}</{prefix}v></{prefix}c>'
        body += f"</{prefix}row>"
    return packed({"xl/worksheets/sheet1.xml": f"<{prefix}sheetData>{body}</{prefix}sheetData>",
                   "docProps/core.xml": '<dcterms:created xsi:type="dcterms:W3CDTF">2026-12-28T17:20:02Z</dcterms:created>'})


HK_HEAD = ["Stock Code", "Name of Securities", "Category", "Sub-Category", "Board Lot", "ISIN", "Subject to Stamp Duty",
           "Shortsell Eligible", "Trading Currency"]
HK_EN = workbook([["List of Securities"], ["Updated as at 28/12/2026"], HK_HEAD,
                  ["00003", "HK &amp; CHINA GAS", "Equity", "Equity Securities (Main Board)", "1,000", "HK0003000038", "Y", "Y", "HKD"],
                  ["02800", "TRACKER FUND", "Exchange Traded Products", "Exchange Traded Funds", "500", "HK2800008867", " ", "Y", "HKD"],
                  ["89988", "BABA-WR", "Equity", "Equity Securities (Main Board)", "100", "KYG017191142", "Y", "Y", "RMB"],
                  ["10001", "A WARRANT", "Derivative Warrants", "", "10,000", "", " ", " ", "HKD"],
                  ["", "A footnote"]], "x:")
HK_ZH = workbook([["證券名單"], ["截 至 28/12/2026"], ["股份代號", "股份名稱"], ["00003", "香港中華煤氣"], ["89988", "阿里巴巴－ＷＲ"]], "x:")

SZ_HEAD = ["板块", "英文名称", "A股代码", "A股简称", "B股代码", "B股 简 称", "所属行业"]
SZ_A = workbook([SZ_HEAD, ["主板", "CHINA VANKE CO., LTD.", "000002", "万  科Ａ", "", "", "K 房地产"]], inline=True)
SZ_B = workbook([SZ_HEAD, ["主板", "CSG HOLDING CO.,LTD.", "000012", "南  玻Ａ", "200012", "南  玻Ｂ", "C 制造业"]], inline=True)
SZ_FUNDS = workbook([["基金代码", "基金简称", "基金类别"], ["158001", "价值ETF嘉实", "ETF"]], inline=True)

SSE_SHARES = json.dumps({"date": 20261228, "list": [["600519", "贵州茅台", "ASH", "贵州茅台"], ["900901", "云赛Ｂ股", "BSH", "云赛B股"]]})
SSE_FUNDS = json.dumps({"date": 20261228, "list": [["508000", "张江REIT", "RET", "华安张江产业园REIT"], ["510010", "治理ETF", "EBS", "180治理ETF交银"],
                                                   ["1", "x", "???", "x"]]})
CONNECT = 'List of SSE Securities\nNo.\tSSE Stock Code\tCCASS Stock Code\tName\n1\t600519\t90519\tKWEICHOW MOUTAI\n'

TW_PAGE = ("<tr align=center> <td>No.</td> <td>ISIN Code</td> <td>Security Code</td></tr>"
           "<tr> <td align=center> 1 </td> <td>{0}</td> <td align=center>{1}</td> <td>{2}</td> <td>TWSE LISTED</td>"
           " <td>Stocks</td> <td>{3}</td> <td>1994/09/05</td> <td>ESVUFR</td> <td></td> </tr>")
TW_QUOTES = json.dumps([{"Date": "1151224", "Code": "2330", "Name": "台積電"}, {"Date": "1151224", "Code": "00636K", "Name": "國泰中國A50+U"}])


def kr_line(market, code, isin, name, group, lot, preferred="0"):
    _, tail, lot_at, preferred_at = el._KR_MARKETS[market]
    fixed = list(group.ljust(tail, "0"))
    fixed[lot_at:lot_at + 5] = lot
    fixed[preferred_at] = preferred
    return f"{code:9}{isin}{name:40}" + "".join(fixed) + "\n"


KOSPI = packed({"kospi_code.mst": (kr_line("kospi", "005930", "KR7005930003", "삼성전자", "ST", "00001")
                                   + kr_line("kospi", "005935", "KR7005931001", "삼성전자우", "ST", "00001", "1")
                                   + kr_line("kospi", "069500", "KR7069500007", "KODEX 200", "EF", "00001")
                                   + kr_line("kospi", "500001", "KR7500001000", "A NOTE", "EN", "00001")).encode("cp949")})
KOSDAQ = packed({"kosdaq_code.mst": kr_line("kosdaq", "950160", "KR8840090006", "코오롱티슈진", "DR", "00010").encode("cp949")})
KIND = "<table>" + "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in (
    ["삼성전자", " 유가 ", "005930", "통신 및 방송 장비 제조업", "", "", "", "", "", ""],
    ["어느회사", " 코넥스 ", "111111", "기타", "", "", "", "", "", ""])) + "</table>"

BIST = ("TARIH;ISLEM  KODU;BULTEN ADI;ENSTRUMAN GRUBU\nTRADE DATE;INSTRUMENT SERIES CODE;INSTRUMENT NAME;INSTRUMENT GROUP\n"
        "2026-12-25;THYAO.AOF;TURK HAVA YOLLARI AOF;AOF\n2026-12-25;THYAO.E;TURK HAVA YOLLARI;EQT\n"
        "2026-12-25;APBDL.F;AK PORTFOY BYF;ETF\n2026-12-25;TBIQX.V;THYAOP311226;EPW\n")
ASX = ('ASX listed companies as at Tue Dec 29 00:00:00 AEDT 2026\n\nCompany name,ASX code,GICS industry group\n'
       '"BHP GROUP LIMITED","BHP","Materials"\n"360 CAPITAL REIT","TOT","Equity Real Estate Investment Trusts (REITs)"\n'
       '"ISHARES S&P 500 ETF","IVV","Not Applic"\n"AMCIL LIMITED","AMH","Not Applic"\n')
EURONEXT = ('\ufeffName;ISIN;Symbol;Market;Currency;"Open Price"\n"European Equities"\n"28 Dec 2026"\n"All datapoints"\n'
            'LVMH;FR0000121014;MC;"Euronext Paris";EUR;1\nNONE;FR0000000000;-;"Euronext Paris";EUR;1\n')
XETRA = ("Market:;XETR\nDate Last Update:;28.12.2026\n"
         "Instrument Status;Instrument;ISIN;Mnemonic;Instrument Type;Minimum Order Quantity;Currency\n"
         "Active;SAP SE O.N.;DE0007164600;SAP;CS;1;EUR\nActive;ISHS CORE DAX;DE0005933931;EXS1;ETF;1;EUR\n"
         "Active;A NOTE;CH0445689208;21XH;ETN;1;EUR\nPendingDeletion;GONE;DE0000000000;GON;CS;1;EUR\n")
SGX = json.dumps({"data": {"prices": [{"nc": None, "n": None, "type": "listedcertificates", "trading_time": "20261228_091600"},
                                      {"nc": "D05", "n": "DBS", "type": "stocks", "trading_time": "20261228_091600"}]}})
MOEX = {"securities": {"columns": ["SECID", "SHORTNAME", "LATNAME", "LOTSIZE", "MINSTEP", "ISIN", "CURRENCYID", "SECTYPE"],
                       "data": [["SBER", "Сбербанк", "Sberbank", 1, 0.01, "RU0009029540", "SUR", "1"],
                                ["SBMX", "SBMX ETF", "SBMX ETF", 1, 0.001, "RU000A0ZZH92", "SUR", "J"]]}}


def status(code):
    response = requests.Response()
    response.status_code = code
    return requests.exceptions.HTTPError(str(code), response=response)


class Listings(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        patches = [mock.patch.dict(os.environ, FINCEPT_DATA_DIR=folder.name),
                   mock.patch.dict(el.VENUES, {v: (e[0], 1) + e[2:] for v, e in el.VENUES.items()})]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)

    def ask(self, venue, pages):
        """The answer when each address that contains a key of `pages` gives its body (or raises it)."""
        def fetch(url):
            body = next(body for part, body in pages.items() if part in url)
            if isinstance(body, Exception):
                raise body
            return body if isinstance(body, bytes) else body.encode("utf-8")

        with mock.patch.object(el, "_fetch", fetch):
            answer = el.main(["exchange_listings.py", "list", venue])
        self.rows = {r[0]: dict(zip(el.COLUMNS, r)) for r in answer.get("rows", [])}
        return answer

    def test_hong_kong(self):
        answer = self.ask("hkex", {"/eng/": HK_EN, "/chi/": HK_ZH})
        self.assertEqual((answer["ok"], answer["as_of"], answer["count"]), (True, "2026-12-28", 3))
        gas = self.rows["0003.HK"]
        self.assertEqual((gas["code"], gas["name"], gas["name_local"], gas["lot"], gas["stamp"], gas["short"], gas["step"]),
                         ("3", "HK & CHINA GAS", "香港中華煤氣", 1000, 1, 1, None))
        self.assertEqual((self.rows["2800.HK"]["kind"], self.rows["2800.HK"]["stamp"]), ("fund", 0))
        self.assertEqual((self.rows["89988.HK"]["currency"], self.rows["89988.HK"]["name_local"]), ("CNY", "阿里巴巴-WR"))
        self.assertIn("1 Derivative Warrants", answer["notes"][0])

    def test_hong_kong_without_the_chinese_file(self):
        answer = self.ask("HKEX", {"/eng/": HK_EN, "/chi/": status(500)})
        self.assertEqual((answer["count"], self.rows["0003.HK"]["name_local"]), (3, ""))
        self.assertIn("Chinese names could not be read", answer["notes"][0])

    def test_shenzhen(self):
        answer = self.ask("SZSE", {"tab2": SZ_B, "1110": SZ_A, "1000_lf": SZ_FUNDS})
        self.assertEqual(answer["as_of"], "2026-12-29")  # 17:20 UTC is past midnight in Shenzhen
        self.assertEqual((self.rows["000002.SZ"]["name_local"], self.rows["000002.SZ"]["sector"]), ("万科A", "房地产"))
        self.assertEqual((self.rows["200012.SZ"]["name_local"], self.rows["200012.SZ"]["currency"]), ("南玻B", "HKD"))
        self.assertEqual(self.rows["158001.SZ"]["kind"], "fund")

    def test_shanghai(self):
        pages = {"equity": SSE_SHARES, "fwr": SSE_FUNDS, "SSE_Securities": CONNECT.encode("utf-16")}
        answer = self.ask("SSE", pages)
        self.assertEqual((answer["as_of"], answer["count"]), ("2026-12-28", 4))
        self.assertEqual((self.rows["600519.SS"]["name"], self.rows["600519.SS"]["name_local"]), ("KWEICHOW MOUTAI", "贵州茅台"))
        self.assertEqual((self.rows["508000.SS"]["kind"], self.rows["510010.SS"]["name_local"]), ("reit", "180治理ETF交银"))
        self.assertEqual(self.rows["900901.SS"]["currency"], "USD")

    def test_shanghai_without_hong_kong(self):
        answer = self.ask("SSE", {"equity": SSE_SHARES, "fwr": SSE_FUNDS, "SSE_Securities": requests.exceptions.ConnectionError()})
        self.assertEqual((answer["ok"], self.rows["600519.SS"]["name"]), (True, ""))

    def test_taiwan(self):
        page = TW_PAGE.format("TW0002330008", "2330", "TSMC", "Semiconductor Industry")
        fund = TW_PAGE.format("TW00000636K0", "00636K", "CATHAY A50 USD", "")
        answer = self.ask("TWSE", {"STOCK_DAY_ALL": TW_QUOTES, "issuetype=1&": page, "issuetype=I&": fund, "issuetype": "<html></html>"})
        self.assertEqual((answer["as_of"], answer["count"]), ("2026-12-24", 2))
        tsmc = self.rows["2330.TW"]
        self.assertEqual((tsmc["name"], tsmc["name_local"], tsmc["isin"], tsmc["sector"], tsmc["currency"]),
                         ("TSMC", "台積電", "TW0002330008", "Semiconductor Industry", "TWD"))
        self.assertEqual((self.rows["00636K.TW"]["kind"], self.rows["00636K.TW"]["currency"]), ("fund", ""))

    def test_korea(self):
        answer = self.ask("KRX", {"kospi": KOSPI, "kosdaq": KOSDAQ, "corpList": KIND.encode("cp949")})
        self.assertEqual((answer["as_of"], answer["count"]), ("2026-12-28", 4))
        samsung = self.rows["005930.KS"]
        self.assertEqual((samsung["name_local"], samsung["lot"], samsung["isin"], samsung["sector"]),
                         ("삼성전자", 1, "KR7005930003", "통신 및 방송 장비 제조업"))
        self.assertEqual([self.rows[s]["kind"] for s in ("005935.KS", "069500.KS", "950160.KQ")], ["preferred", "fund", "receipt"])
        self.assertEqual(self.rows["950160.KQ"]["lot"], 10)
        self.assertIn("Left out: 1 KONEX companies.", answer["notes"])
        self.assertIn("Left out: 1 exchange-traded notes.", answer["notes"])

    def test_moscow(self):
        import local_prices

        with mock.patch.object(local_prices, "moex_get", return_value=MOEX):
            answer = self.ask("MOEX", {})
        sber = self.rows["SBER.ME"]
        self.assertEqual((sber["name"], sber["name_local"], sber["lot"], sber["step"], sber["currency"], sber["kind"]),
                         ("Sberbank", "Сбербанк", 1, 0.01, "RUB", "share"))
        self.assertEqual((self.rows["SBMX.ME"]["kind"], answer["count"]), ("fund", 2))

    def test_istanbul_takes_the_last_trading_day(self):
        with mock.patch.object(el, "_today", return_value=date(2026, 12, 28)):
            answer = self.ask("ISTANBUL", {"thb202612281": status(404), "thb202612251": packed({"thb.csv": BIST})})
        self.assertEqual((answer["as_of"], sorted(self.rows)), ("2026-12-25", ["APBDL.IS", "THYAO.IS"]))
        self.assertEqual(self.rows["THYAO.IS"]["name"], "TURK HAVA YOLLARI")

    def test_the_csv_and_json_lists(self):
        self.assertEqual(self.ask("ASX", {"ASXListed": ASX})["as_of"], "2026-12-29")
        self.assertEqual([self.rows[c + ".AX"]["kind"] for c in ("BHP", "TOT", "IVV", "AMH")], ["share", "reit", "fund", "other"])
        self.assertEqual(self.ask("PARIS", {"XPAR": EURONEXT})["as_of"], "2026-12-28")
        self.assertEqual((list(self.rows), self.rows["MC.PA"]["isin"]), (["MC.PA"], "FR0000121014"))
        self.assertEqual(self.ask("XETRA", {"t7-xetr": XETRA})["as_of"], "2026-12-28")
        self.assertEqual({s: r["kind"] for s, r in self.rows.items()}, {"SAP.DE": "share", "EXS1.DE": "fund"})
        self.assertEqual(self.ask("SGX", {"api.sgx": SGX})["as_of"], "2026-12-28")
        self.assertEqual(list(self.rows), ["D05.SI"])

    def test_cache_and_stale_answer(self):
        first = self.ask("SGX", {"api.sgx": SGX})
        self.assertEqual(self.ask("SGX", {"api.sgx": status(500)}), first)  # from the cache
        with mock.patch.object(el, "_KEEP_S", 0):
            old = self.ask("SGX", {"api.sgx": status(500)})
        self.assertEqual((old["ok"], old["stale"], old["as_of"], old["rows"]), (True, True, "2026-12-28", first["rows"]))

    def test_failures(self):
        for venue, body, word in (("SGX", status(403), "source_down"), ("SGX", requests.exceptions.ReadTimeout(), "source_down"),
                                  ("SGX", "<html>", "unreadable"), ("ASX", "a\n\nb\n", "unreadable"), ("XETRA", "", "unreadable"),
                                  ("HKEX", b"no workbook", "unreadable"), ("IDX", "", "not_available"), ("NOWHERE", "", "unknown_venue")):
            answer = self.ask(venue, {"": body})
            self.assertEqual((answer["ok"], answer["status"]), (False, word), venue)
            self.assertTrue(answer["message"])
            self.assertNotIn("error", answer)

    def test_a_list_that_lost_most_rows_is_refused(self):
        with mock.patch.dict(el.VENUES, SGX=(el._sgx, 600) + el.VENUES["SGX"][2:]):
            self.assertEqual(self.ask("SGX", {"api.sgx": SGX})["status"], "unreadable")

    def test_venues_and_bad_commands(self):
        listed = {v["venue"]: v for v in el.main(["x", "venues"])["venues"]}
        self.assertIn("stamp", listed["HKEX"]["columns"])
        self.assertEqual(listed["B3"]["status"], "not_available")
        self.assertEqual(el.main(["x"])["status"], "bad_command")


if __name__ == "__main__":
    unittest.main()

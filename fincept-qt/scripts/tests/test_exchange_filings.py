"""exchange_filings.py: the parsers on real answers cut to a few rows, and the failure paths (no network)."""
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
from datetime import date
from types import SimpleNamespace
from unittest import mock

import requests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))

import source_terms  # noqa: E402

source_terms.FORBIDDEN.clear()  # the readers are tested whether or not a source may be asked today
import exchange_filings as ef  # noqa: E402

TODAY = date(2026, 12, 28)


def query(symbol, **options):
    args = {"symbol": symbol, "limit": 40, "days": 365, "isin": "", "name": "", "period": "annual", **options}
    return ef.Query(SimpleNamespace(**args), TODAY)


def reply(body):
    text = body if isinstance(body, str) else json.dumps(body)
    return mock.Mock(text=text, content=text.encode("utf-8"), json=lambda: json.loads(text))


def values(lines):
    return {line["key"]: line["values"] for line in lines}


class Offline(unittest.TestCase):
    """Every test has an empty cache folder and no network."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        for patch in (mock.patch.dict(os.environ, {"FINCEPT_DATA_DIR": folder.name}),
                      mock.patch.object(ef, "request", side_effect=AssertionError("network"))):
            patch.start()
            self.addCleanup(patch.stop)


class Rows(unittest.TestCase):
    def test_china(self):
        rows = ef.parse_cn([
            {"announcementTitle": "贵州茅台2026年中期<em>权益分派</em>实施公告", "announcementTime": 1797004800000,
             "adjunctUrl": "finalpage/2026-12-12/1225720858.PDF", "announcementTypeName": None},
            {"announcementTitle": "关于选举2026年A股第二期员工持股计划管理委员会委员的公告",
             "announcementTime": 1797851050000, "adjunctUrl": "finalpage/2026-12-21/1225737189.PDF"}])
        self.assertEqual([r["date"] for r in rows], ["2026-12-12", "2026-12-21T19:04:10+08:00"])
        self.assertEqual([r["type"] for r in rows], ["dividend", "other"])
        self.assertEqual(rows[0]["title"], "贵州茅台2026年中期 权益分派 实施公告")
        self.assertEqual(rows[0]["url"], "https://static.cninfo.com.cn/finalpage/2026-12-12/1225720858.PDF")

    def test_hong_kong(self):
        rows = ef.parse_hk({"result": json.dumps([{
            "TITLE": "ANNOUNCEMENT OF THE RESULTS FOR THE THREE MONTHS ENDED 30 SEPTEMBER 2026",
            "DATE_TIME": "18/11/2026 16:30", "LONG_TEXT": "Announcements and Notices - [Quarterly Results]",
            "FILE_LINK": "/listedco/listconews/sehk/2026/1118/2026111800448.pdf"}])})
        self.assertEqual((rows[0]["date"], rows[0]["type"]), ("2026-11-18T16:30:00+08:00", "results"))
        self.assertEqual(rows[0]["url"],
                         "https://www1.hkexnews.hk/listedco/listconews/sehk/2026/1118/2026111800448.pdf")
        self.assertEqual(ef.parse_hk({"result": "null"}), [])

    def test_taiwan(self):
        items = [{"出表日期": "1151228", "發言日期": "1151227", "發言時間": "111936", "公司代號": "6873",
                  "公司名稱": "泓德能源", "主旨 ": "公告本公司法人董事改派代表人", "符合條款": "第6款"},
                 {"Date": "1151228", "發言日期": "1151227", "發言時間": "70002", "SecuritiesCompanyCode": "3489",
                  "CompanyName": "長耀地產", "主旨": "公告", "符合條款": "第53款"}]
        name, rows = ef.parse_tw(items, "6873")
        self.assertEqual((name, len(rows), rows[0]["date"]), ("泓德能源", 1, "2026-12-27T11:19:36+08:00"))
        name, rows = ef.parse_tw(items, "3489")
        self.assertEqual((name, rows[0]["date"]), ("長耀地產", "2026-12-27T07:00:02+08:00"))

    def test_brazil_keeps_only_the_company(self):
        rows = ef.parse_br([
            {"NwsMsg": {"dateTime": "2026-12-22 18:29:39", "id": 3596909,
                        "headline": "PETROBRAS (PETR-N2) - Fato Relevante - 22/12/26"}},
            {"NwsMsg": {"dateTime": "2026-12-22 18:29:39", "id": 1,
                        "headline": "PETRORECSA (RECV-NM) - Fato Relevante - 22/12/26"}}], "PETR")
        self.assertEqual([(r["form"], r["date"]) for r in rows], [("Fato Relevante", "2026-12-22T18:29:39-03:00")])

    def test_korea(self):
        name, rows = ef.parse_kr("""<tr class=""><td class="first txc">57</td><td class="txc">2026.10.29 17:21</td>
            <td><a href="#" onclick="companysummary_open('00593')">SAMSUNG ELEC</a></td>
            <td><a href="javascript:openDisclsViewer('20261029000253', '', '070')">
              Decision on Disposal of Treasury Stock </a></td></tr><tr><td>no document</td></tr>""")
        self.assertEqual((name, len(rows)), ("SAMSUNG ELEC", 1))
        self.assertEqual((rows[0]["date"], rows[0]["type"]), ("2026-10-29T17:21:00+09:00", "buyback"))
        self.assertIn("acptNo=20261029000253", rows[0]["url"])

    def test_turkey(self):
        rows = ef.parse_tr([{"publishDate": "28.12.2026 09:02:14", "disclosureIndex": 1717539,
                             "subject": "Shares Transaction Notification ", "summary": "Pay Alım Satım Bildirimi"}])
        self.assertEqual((rows[0]["date"], rows[0]["type"]), ("2026-12-28T09:02:14+03:00", "insider"))
        self.assertEqual(rows[0]["url"], "https://www.kap.org.tr/en/Bildirim/1717539")
        page = (r'{\"mkkMemberOid\":\"4028e4a1\",\"kapMemberTitle\":\"TÜRK HAVA YOLLARI A.O.\",'
                r'\"relatedMemberTitle\":\"PwC\",\"stockCode\":\"THYAO\"}')
        self.assertEqual(ef.parse_kap_companies(page), {"THYAO": ["4028e4a1", "TÜRK HAVA YOLLARI A.O."]})

    def test_vietnam(self):
        rows = ef.parse_vn([{"id": 2515225, "postedDate": 1795098143, "catName": None,
                             "title": "FPT: Record date for the 1st interim cash dividend payment in 2026"}], "en")
        self.assertEqual((rows[0]["date"], rows[0]["type"]), ("2026-11-19T14:22:23+07:00", "dividend"))

    def test_australia(self):
        name, rows = ef.parse_au("""<h2>Search results: Company announcements for <br> BHP GROUP LIMITED (BHP)</h2>
            <tr><td>03/12/2026<br><span class="dates-time">1:27 pm</span></td><td></td><td>
            <a target="_blank" href="/asx/v2/statistics/displayAnnouncement.do?display=pdf&amp;idsId=03174616">
              BHP approves Vicuna Stage 1<br><img></a></td></tr>""")
        self.assertEqual((name, rows[0]["title"]), ("BHP GROUP LIMITED", "BHP approves Vicuna Stage 1"))
        self.assertTrue(rows[0]["date"].startswith("2026-12-03T13:27:00"))
        self.assertTrue(rows[0]["url"].endswith("displayAnnouncement.do?display=pdf&idsId=03174616"))

    def test_germany(self):
        item = """<a
            href="https://www.eqs-news.com/news/x/{0}_en" data-wio="news-feed-list-item"
            data-news-category='Directors' Dealings'><span class="news__time">{1}</span>
            <span class="news__type">Directors&#8217; Dealings</span><h4 class="news__company">SAP SE</h4>
            <p class="news__heading">SAP SE: Eva Klein, disposal</p></a>"""
        name, rows = ef.parse_de('<p class="news__date news__date--transparent">14 December 2026</p>'
                                 + item.format("a", "19:28") + item.format("b", "19:24")
                                 + '<p class="news__date">11 December 2026</p>' + item.format("c", "17:05"))
        self.assertEqual((name, [r["date"][:16] for r in rows]),
                         ("SAP SE", ["2026-12-14T19:28", "2026-12-14T19:24", "2026-12-11T17:05"]))
        self.assertEqual({(r["type"], r["language"]) for r in rows}, {("insider", "en")})
        listed = ef.parse_xetra("Market:;XETR\nProduct Status;ISIN;Mnemonic;Instrument Type\n"
                                "Active;DE0007164600;SAP;CS\nActive;DE000A0F5UF5;EXXT;ETF\n")
        self.assertEqual(listed, {"SAP": "DE0007164600"})

    def test_italy(self):
        rows = ef.parse_it([{"dataDiffusione": 1798028552, "categoria": "3.1", "pdf": "117_174963_2026_oneinfo",
                             "filetype": "comunicati", "oggetto": "Eni: report the purchase of treasury shares"}])
        self.assertEqual((rows[0]["date"], rows[0]["type"]), ("2026-12-23T12:22:32", "buyback"))
        self.assertTrue(rows[0]["url"].endswith("year=2026&file=117_174963_2026_oneinfo.pdf"))

    def test_britain_and_spain(self):
        rows = ef.parse_gb([{"publication_date": "2026-06-24T14:45:00.000Z", "type": "Annual Financial Report",
                             "headline": "Annual Report", "download_link": "NSM/a.zip", "html_link": "NSM/a.html"}])
        self.assertEqual((rows[0]["date"], rows[0]["type"], rows[0]["url"]), (
            "2026-06-24T14:45:00+00:00", "annual_report", "https://data.fca.org.uk/artefacts/NSM/a.html"))
        rows = ef.parse_es("""<li id="x_elementoPrimerNivel"><li class="fecha-con-hora"> 28/10/2026 </li>
            <li class="time"> 20:03 </li><span id="x_descripcionSubtituloCabecera" lang="en">Share buy-back</span>
            <a id="x_subtituloRegistroEnlace" href="https://www.cnmv.es/ver?t=1&amp;u=2" target="_blank"><span>Completion
            of buy-back programme.</span></a>""")
        self.assertEqual((rows[0]["title"], rows[0]["type"], rows[0]["url"]), (
            "Completion of buy-back programme.", "buyback", "https://www.cnmv.es/ver?t=1&u=2"))
        self.assertTrue(rows[0]["date"].startswith("2026-10-28T20:03:00"))


def sina(reports):
    return {"report_list": {day: {"rCurrency": "CNY", "data": [
        {"item_field": f, "item_title": t, "item_value": v} for f, t, v in lines]} for day, lines in reports.items()}}


class Statements(Offline):
    def china(self, period="annual", **parts):
        answers = {"lrb": sina({}), "fzb": sina({}), "llb": sina({}), **parts}
        with mock.patch.object(ef, "request", lambda method, url, params: reply(
                {"result": {"data": answers[params["source"]]}})):
            return ef.statements(query("600519.SS", period=period))

    def test_one_line_name_has_its_own_meaning_in_each_statement(self):
        result = self.china(
            lrb=sina({"20251231": [("DEVEEXPE", "研发费用", "10"), ("MINYSHARRIGH", "少数股东损益", "2990")]}),
            fzb=sina({"20251231": [("DEVEEXPE", "开发支出", "134"), ("MINYSHARRIGH", "少数股东权益", "8800")]}))
        self.assertEqual(values(result["income"]), {"research_and_development": [10.0], "minority_interests": [-2990.0]})
        self.assertEqual(values(result["balance"]), {"capitalized_development_costs": [134.0],
                                                     "minority_interest": [8800.0]})
        self.assertEqual({line["label"] for line in result["balance"]},
                         {"Capitalised development costs", "Minority share of equity"})

    def test_minority_interests_have_the_sign_of_yfinance(self):
        lines = [{"key": "minority_interests", "values": [2990.0, None, -5.0]}, {"key": "net_income", "values": [1.0]}]
        self.assertEqual(values(ef.deduct_minorities(lines)),
                         {"minority_interests": [-2990.0, None, 5.0], "net_income": [1.0]})

    def test_cash_positions_are_not_subtracted(self):
        periods = ["2026-09-30", "2026-06-30", "2026-03-31", "2025-12-31"]
        lines = [{"key": k, "values": v} for k, v in {
            "operating_cash_flow": [84.0, 50.0, 20.0, 90.0], "beginning_cash_position": [126.0, 126.0, 126.0, 100.0],
            "end_cash_position": [195.0, 160.0, 140.0, 126.0], "beginning_cash": [9.0, 9.0, 9.0, 7.0],
            "end_cash": [12.0, 11.0, 10.0, 9.0], "beginning_cash_equivalents": [3.0, 3.0, 3.0, 2.0],
            "end_cash_equivalents": [6.0, 5.0, 4.0, 3.0]}.items()]
        got = values(ef.single_quarters(periods, lines))
        self.assertEqual(got["operating_cash_flow"], [34.0, 30.0, 20.0, None])
        self.assertEqual(got["end_cash_position"], [195.0, 160.0, 140.0, 126.0])
        self.assertEqual(got["beginning_cash_position"], [160.0, 140.0, 126.0, None])
        self.assertEqual((got["end_cash"], got["beginning_cash"]), ([12.0, 11.0, 10.0, 9.0], [11.0, 10.0, 9.0, None]))
        self.assertEqual((got["end_cash_equivalents"], got["beginning_cash_equivalents"]),
                         ([6.0, 5.0, 4.0, 3.0], [5.0, 4.0, 3.0, None]))

    def test_quarters_of_china_use_the_cash_lines_of_sina(self):
        def report(flow, end):
            return [("MANANETR", "经营", flow), ("INICASHBALA", "期初", "126"), ("FINALCASHBALA", "期末", end),
                    ("CASHOPENBALA", "期初", "9"), ("CASHFINALBALA", "期末", end), ("EQUOPENBALA", "期初", "3"),
                    ("EQUFINALBALA", "期末", end)]
        result = self.china("quarter", llb=sina({"20260630": report("50", "160"), "20260331": report("20", "140")}))
        got = values(result["cashflow"])
        self.assertEqual(got["operating_cash_flow"], [30.0, 20.0])
        for opening, closing, first in (("beginning_cash_position", "end_cash_position", 126.0),
                                        ("beginning_cash", "end_cash", 9.0),
                                        ("beginning_cash_equivalents", "end_cash_equivalents", 3.0)):
            self.assertEqual((got[opening], got[closing]), ([140.0, first], [160.0, 140.0]))

    def test_a_bank(self):
        result = self.china(
            lrb=sina({"20251231": [
                ("NETINTEINCO", "净利息收入", "635126"), ("INTEINCO", "利息收入", "1331831"), ("INTEEXPE", "利息支出", "696705"),
                ("OPERPROFIT", "营业利润", "424111"), ("INCOTAX", "减:所得税", "53669"),
                ("NETPARECOMPPROF", "归属于母公司的净利润", "368562"), ("EARLYUNDIPROF", "加:年初未分配利润", "2014086"),
                ("AVAIDISTPROF", "可供分配的利润", "2382648"), ("AVAIDISTSHAREPROF", "可供股东分配的利润", "2299756"),
                ("UNDIPROF", "未分配利润", "2180152")]}),
            fzb=sina({"20251231": [
                ("FIXEDASSETOT", "固定资产合计", "292047"), ("CLIEDEPO", "客户存款", "37311778"),
                ("PARECOMPSHARRIGHT", "归属于母公司股东的权益", "4244259"), ("TOTSHAREQUI", "股东权益", "4272024")]}))
        self.assertEqual(values(result["income"]), {
            "net_interest_income": [635126.0], "interest_income": [1331831.0], "interest_expense": [696705.0],
            "operating_income": [424111.0], "tax_provision": [53669.0], "net_income": [368562.0]})
        self.assertEqual(values(result["balance"]), {
            "net_ppe": [292047.0], "total_deposits": [37311778.0], "stockholders_equity": [4244259.0],
            "total_equity_gross_minority_interest": [4272024.0]})

    def test_interest_of_an_industrial_group_keeps_its_own_name(self):
        result = self.china(lrb=sina({"20251231": [("INTEINCO", "利息收入", "2312"), ("INTEEXPE", "利息支出", "131"),
                                                   ("NETINTEINCO", "净利息收入", None)]}))
        self.assertEqual(values(result["income"]), {"INTEINCO": [2312.0], "INTEEXPE": [131.0]})

    def test_cash_of_a_bank_and_an_insurer_in_single_quarters(self):
        def report(change, end, equivalents):
            return [("CASHEQUINETINCR", "净增加额", change), ("CASHEQUIOPENBALA", "期初", "479"), ("CASHEQUFINBALA", "期末", end),
                    (opening, "期初", "97"), (closing, "期末", equivalents)]
        for opening, closing in (("CASHEQUIBEGI", "CASHEQUIENDBALA"), ("EQAOPENBALA", "EQUFINALBALA")):
            got = values(self.china("quarter", llb=sina({"20260630": report("71", "550", "150"),
                                                         "20260331": report("21", "500", "120")}))["cashflow"])
            self.assertEqual(got, {
                "changes_in_cash": [50.0, 21.0], "beginning_cash_position": [500.0, 479.0],
                "end_cash_position": [550.0, 500.0], "beginning_cash_equivalents": [120.0, 97.0],
                "end_cash_equivalents": [150.0, 120.0]})
            for file in ef.fincept_paths.cache_dir("exchange_filings").iterdir():
                file.unlink()

    def test_two_names_of_one_line_become_one_line(self):
        lines = ef.table_lines([{"A": ("甲", 1.0)}, {"B": ("乙", 2.0)}], {"A": ("net_income", "x"), "B": ("net_income", "x")})
        self.assertEqual(values(lines), {"net_income": [1.0, 2.0]})

    def test_free_cash_flow_and_per_share_values(self):
        got = values(ef.complete([{"key": "operating_cash_flow", "values": [84.0, None]},
                                  {"key": "capital_expenditure", "values": [14.0, 5.0]}]))
        self.assertEqual((got["capital_expenditure"], got["free_cash_flow"]), ([-14.0, -5.0], [70.0, None]))
        got = ef.single_quarters(["2026-06-30", "2026-03-31"], [{"key": "diluted_eps", "values": [40.0, 21.0]}])
        self.assertEqual(got[0]["values"], [None, 21.0])

    def test_taiwan(self):
        names, figures = ("報表類別", "會計科目", "營業收入合計", "非控制權益（淨利∕損）"), ("合併", "2330", "3,898,726", "7")
        page = "".join(f"<table>{''.join(f'<tr><td>{c}</td></tr>' for c in side)}</table>" for side in (names, figures))
        self.assertEqual(ef.parse_mopsfin(page)["營業收入合計"], ("營業收入合計", 3898726.0))
        self.assertEqual(ef.parse_mopsfin("<table></table>"), {})
        self.assertEqual(ef.tw_periods(TODAY, False, 3), [(2026, 3), (2026, 2), (2026, 1)])
        self.assertEqual(ef.tw_periods(date(2026, 3, 30), True, 2), [(2024, 4), (2023, 4)])
        with mock.patch.object(ef, "request", lambda *a, **k: reply(
                page if k["data"]["compareItem"] == "IncomeStatement" else "")):
            result = ef.statements(query("2330.TW", limit=1))
        self.assertEqual((result["periods"], result["unit"]), (["2025-12-31"], 1000))
        self.assertEqual(values(result["income"]), {"total_revenue": [3898726.0], "minority_interests": [-7.0]})
        self.assertEqual([m["what"] for m in result["missing"]], ["balance", "cashflow"])

    def test_brazil(self):
        dates, unit, income, balance, cashflow = ef.parse_b3({
            "titleInitial": "Financial Data - BRL - thousand", "consolidated": [
                {"title": "Balance Sheet of Assets - Consolidated", "dateInicial": "30/09/2026",
                 "dateFinal": "31/12/2025", "results": [
                     {"describle": "Total Assets", "value": "1,326,467,000", "value2": "1,223,389,000"}]},
                {"title": "Income Statement - Consolidated", "dateInicial": "01/01/2026 a 30/09/2026",
                 "dateFinal": "01/01/2025 a 30/09/2025", "results": [
                     {"describle": "Financial Earnings", "value": "(3,000)", "value2": "17,000"}]}]})
        self.assertEqual((dates, unit), (["2026-09-30", "2025-12-31", "2025-09-30"], 1000))
        self.assertEqual(values(balance), {"total_assets": [1326467000.0, 1223389000.0, None]})
        self.assertEqual(values(income), {"financial_earnings": [-3000.0, None, 17000.0]})
        self.assertEqual(cashflow, [])
        self.assertIsNone(ef.parse_b3({}))


class Failures(Offline):
    def test_countries_without_a_source_name_a_page(self):
        for symbol, link in (("1155.KL", "company=1155"), ("BBCA.JK", "BBCA"), ("MC.PA", "info-financiere"),
                             ("SHOP.TO", "sedarplus"), ("D05.SI", "sgx.com"), ("SBER.ME", "e-disclosure")):
            result = ef.latest(query(symbol))
            self.assertEqual((result["ok"], result["status"]), (False, "not_available"))
            self.assertIn(link, result["link"])
            self.assertNotIn("error", result)
        self.assertIn("OpenDART", ef.statements(query("005930.KS"))["message"])

    def test_unknown_symbols(self):
        self.assertEqual(ef.latest(query("AAPL"))["status"], "unknown_symbol")
        self.assertEqual(ef.latest(query("VOD.L"))["status"], "needs_name")
        with mock.patch.object(ef, "request", return_value=reply([{"c": "00700", "i": 7609, "n": "TENCENT"}])):
            self.assertEqual(ef.latest(query("9999.HK"))["status"], "unknown_symbol")

    def test_a_name_must_match_exactly_one_company(self):
        def entity(lei, name):
            return {"id": lei, "attributes": {"entity": {"legalName": {"name": name}}}}
        with mock.patch.object(ef, "request", return_value=reply(
                {"data": [entity("A", "TESCO PLC"), entity("B", "TESCO PLC PENSION")]})):
            self.assertEqual(ef.legal_entity(query("TSCO.L", name="Tesco plc"), ""), ("A", "TESCO PLC"))
            with self.assertRaises(ef.Unavailable):
                ef.legal_entity(query("TSCO.L", name="Tesco"), "")

    def test_a_dead_or_changed_site(self):
        for failure, status in ((requests.exceptions.ConnectTimeout("x"), "source_unavailable"),
                                (KeyError("stockList"), "source_changed")):
            with mock.patch.object(ef, "request", side_effect=failure), contextlib.redirect_stderr(io.StringIO()):
                result = ef.latest(query("600519.SS"))
            self.assertEqual((result["ok"], result["status"]), (False, status))
            self.assertTrue(result["link"].startswith("https://"))

    def test_rows_are_sorted_and_limited(self):
        rows = [ef.row(d, "t", "", "u", "en") for d in ("2026-01-05", "2026-12-01", "2020-01-01", "2026-06-01")]
        found = {"company": "", "source": "", "source_url": "", "language": "en", "rows": rows}
        with mock.patch.dict(ef.LATEST, {"HK": lambda q: found}):
            result = ef.latest(query("0700.HK", limit=2))
        self.assertEqual(([r["date"] for r in result["rows"]], result["count"]), (["2026-12-01", "2026-06-01"], 2))

    def test_sources_needs_no_network(self):
        countries = {c["country"]: c for c in ef.main(["sources"])["countries"]}
        self.assertEqual(len(countries), 18)
        self.assertTrue(countries["CN"]["statements"] and all(c["link"] for c in countries.values()))


if __name__ == "__main__":
    unittest.main()

"""Options and futures of the exchanges outside the US and India: every parser on a few rows of a real answer
(24 to 28 December 2026), the shape of the chain, and the failure words. No network.

Run with: python -B -m unittest tests.test_exchange_options   (from scripts/)
"""
import json
import os
import sys
import tempfile
import unittest
from datetime import date
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "derivatives"))
sys.path.insert(0, os.path.join(HERE, ".."))
import exchange_options as x  # noqa: E402


def taifex(contract, month, strike, side, bid, ask, close, settle, volume, interest, session="一般"):
    return {"Date": "20261224", "Contract": contract, "ContractMonth(Week)": month, "StrikePrice": strike,
            "CallPut": side, "BestBid": bid, "BestAsk": ask, "Close": close, "SettlementPrice": settle,
            "Volume": volume, "OpenInterest": interest, "TradingSession": session}


TAIFEX_OPTIONS = [
    taifex("TXO", "202701", "38000", "買權", "1150", "1160", "1160", "1160", "1201", "2503"),
    taifex("TXO", "202701", "38000", "賣權", "870", "880", "-", "880", "0", "1804"),
    taifex("TXO", "202701", "38000", "買權", "1000", "1100", "1090", "NULL", "10", "-", "盤後"),
    taifex("TXO", "202612F4", "38000", "買權", "250", "255", "254", "255", "900", "700"),
    taifex("CDO", "202701", "2120", "買權", "-", "-", "-", "70.5", "0", "12"),
]
TAIFEX_STOCKS = [{"Contract": "CDO", "StockCode": "2330", "StockName": "台積電", "Type": "上市普通股標的證券"},
                 {"Contract": "NYO", "StockCode": "0050", "StockName": "元大台灣50", "Type": "上市ETF標的證券"}]
TWSE_HOLIDAYS = [{"Name": "中華民國開國紀念日", "Date": "1160101"}, {"Name": "國曆新年開始交易日", "Date": "1160104"},
                 {"Name": "行憲紀念日", "Date": "1151225"}]
TWSE_INDEX = [{"日期": "1151224", "指數": "發行量加權股價指數", "收盤指數": "38040.02"}]
TWSE_SHARES = [{"Date": "1151224", "Code": "2330", "ClosingPrice": "2120.00"}]
TAIFEX_FUTURES = [
    {"Date": "20261224", "Contract": "TX", "ContractMonth(Week)": "202701", "Last": "38306", "Change": "942",
     "Volume": "46609", "SettlementPrice": "38287", "OpenInterest": "119912", "TradingSession": "一般"},
    {"Date": "20261224", "Contract": "TX", "ContractMonth(Week)": "202701", "Last": "38162", "Change": "798",
     "Volume": "36025", "SettlementPrice": "NULL", "OpenInterest": "-", "TradingSession": "盤後"},
    {"Date": "20261224", "Contract": "TX", "ContractMonth(Week)": "202701/202702", "Last": "130", "Change": "-",
     "Volume": "20", "SettlementPrice": "NULL", "OpenInterest": "-", "TradingSession": "一般"}]
CFFEX = """合约代码,今开盘,最高价,最低价,成交量,成交金额,持仓量,持仓变化,今收盘,今结算,前结算,涨跌1,涨跌2,Delta
IO2701-C-3900,60,66.2,55.4,3288,957.194,2991,-103,58.4,58.6,60.2,-1.8,-1.6,0.4790
IO2701-P-3900,null,null,null,0,0,17,0,99.8,74.2,75.8,24,-1.6,-0.5210
IF2701,3890,3899,3870,22379,2609034,60947,-102,3883.4,3886,3892.8,-9.4,-6.8,--
小计,,,,1,1,1,1,,,,,,
"""
SSE = {"date": 20261228, "time": 162900, "list": [["510300C2701M03900", 0.1040, 3.9000, 15439, 17675],
                                                  ["510300P2701A03852", 0.0427, 3.8520, 900, 10]]}
SSE_SPOT = {"date": 20261228, "time": 162900, "list": [[3.9710, 3.9780, -0.0070, -0.18]]}
SHFE = [{"PRODUCTID": "cu_f", "DELIVERYMONTH": "2701", "CLOSEPRICE": 96430, "SETTLEMENTPRICE": 96670, "ZD2_CHG": 1750,
         "VOLUME": 47622, "OPENINTEREST": 94617},
        {"PRODUCTID": "cu_f", "DELIVERYMONTH": "小计", "CLOSEPRICE": "", "SETTLEMENTPRICE": "", "ZD2_CHG": "",
         "VOLUME": 1, "OPENINTEREST": 1}]


def block(columns, *rows):
    return {"columns": columns.split(), "data": [list(r) for r in rows]}


ISS_ASSETS = {"asset_volumes": block(
    "asset shortname asset_type asset_last_price asset_last_to_prev_price openposition updatetime option_secid "
    "margin_style option_on_spot",
    ["SBER", "Sberbank", "S", 273.15, -1.22, 6408690, "2026-12-28 16:28:59", "SR270CL6E", "P", 1],
    ["RTS", None, "F", 84310, -2.1, 61390, "2026-12-28 16:28:58", "RI85000BL6E", "M", 0])}
ISS_DATES = {"expirations": block("series_type expiration_date", ["W", "2026-12-30"], ["M", "2027-01-20"])}
ISS_BOARD = {"call": block("SECID STRIKE THEORPRICE VOLAT LAST BID OFFER VOLTODAY OPENPOSITION",
                           ["SR270CL6E", 270.0, 4.52, 25.48455, 3.7, 3.51, 3.7, 2222, 54932]),
             "put": block("SECID STRIKE THEORPRICE VOLAT LAST BID OFFER VOLTODAY OPENPOSITION",
                          ["SR270CX6E", 270.0, 1.3, 25.48455, 0, 0, 1.5, 0, 60768])}
ISS_ONE = {"securities": block("SECID STEPPRICE MINSTEP", ["SR270CL6E", 0.01, 0.01])}
ISS_FORTS = {"securities": block("SECID ASSETCODE LASTTRADEDATE LOTVOLUME", ["SiH7", "Si", "2027-03-18", 1000],
                                 ["92F7", "AI92", "2027-01-28", 1]),
             "marketdata": block("SECID LAST SETTLEPRICE SETTLETOPREVSETTLE VOLTODAY OPENPOSITION TRADEDATE",
                                 ["SiH7", 83110, 83102, 303, 669621, 7990656, "2026-12-28"])}

EUREX_PRODUCTS = [
    {"PRODUCT_ID": pid, "PRODUCT_NAME": name, "PRODUCT_GROUP": group, "PRODUCT_ISIN": isin, "CURRENCY": "EUR",
     "CONTRACT_SIZE": 100.0, "OPEN_INTEREST": interest, "EXERCISE_STYLE": style, "BLOOMBERG_UL_CODE": bloomberg}
    for pid, name, group, isin, interest, style, bloomberg in (
        ("SAP", "SAP", "SINGLE STOCK OPTIONS", "DE0007164600", 336957, "A", "SAP GY"),
        ("SAPE", "SAP (european)", "SINGLE STOCK OPTIONS", "DE000A0000", 12, "E", "SAP GY"),
        ("SAPF", "SAP", "SINGLE STOCK FUTURES", "DE000A0001", 900000, "", "SAP GY"),
        ("NESN", "Nestle", "SINGLE STOCK OPTIONS", "CH0038863350", 5, "A", "NESN SE"))]


def eurex_overview(price, volume, days=("24-12-2026 12:00", "23-12-2026 12:00")):
    return {"header": {"underlyingClosingPrice": price, "volume": volume, "tradingDates": list(days)},
            "dataRows": [{"date": d, "callOpenInterest": oi, "putOpenInterest": oi, "contractType": "M"}
                         for d, oi in (("20270115", 10.0), ("20261223", 0.0), ("20270319", 90.0))]}


def eurex_row(strike, last, settle, version=0.0):
    return {"strike": strike, "versionNumber": version, "volume": 3.0, "openInterest": 4.0, "last": last,
            "dSettle": settle}


EUREX_DETAIL = {"dataRowsCall": [eurex_row(190.0, 0.0, 4.9662), eurex_row(192.0, 4.42, 4.0113),
                                 eurex_row(191.3, 0.0, 9.0, version=1.0)],
                "dataRowsPut": [eurex_row(190.0, 5.05, 4.8987)]}
VIOP_HEAD = ("TARIH;SOZLESME KODU;SOZLESME ADI;PAZAR;PAZAR SEGMENTI;SOZLESME TIPI;SOZLESME SINIFI;DAYANAK VARLIK;"
             "VADE TARIHI;UZLASMA FIYATI;ONCEKI UZLASMA FIYATI;UZLASMA FIYATI DEGISIMI (%);ACILIS FIYATI;EN DUSUK FIYAT;"
             "EN YUKSEK FIYAT;KAPANIS FIYATI; AGIRLIKLI ORTALAMA FIYAT;ISLEM HACMI;PRIM HACMI;ISLEM MIKTARI;ISLEM SAYISI;"
             "ACIK POZISYON;ACIK POZISYON DEGISIMI")
VIOP = "\r\n".join([
    VIOP_HEAD, VIOP_HEAD,
    "2026-12-25;O_GARANE0127C130.00;G;D_EQ;SSO;D_EQ_ECP;DE_GARAN_ECP;GARAN.E;2027-01-29;16.37;17.37;-5.76;0;0;0;0;0;0;0;0;0;0;0",
    "2026-12-25;O_GARANE0127P105.00;G;D_EQ;SSO;D_EQ_EPP;DE_GARAN_EPP;GARAN.E;2027-01-29;0.37;0.36;2.78;0;0;0;0.4;0;0;0;5;0;7;0",
    "2026-12-25;F_USDTRY0127;U;D_CR;CRF;D_CR_FUT;DE_USDTRY_FUT;D_USDTRY;2027-01-29;52.98;52.97;0.02;52.95;52.95;53;52.989;52.97;"
    "2937270620;0;55451;900;1988051;52571",
    "2026-12-25;F_USDTRYW0127;U;D_CR;CRF;D_CR_FUT;DE_USDTRY_FUT;D_USDTRY;2027-01-08;52.07;52.07;0;0;0;0;52.074;0;0;0;4;1;32;0"])
HNX = ('<input type="text" id="txtNgayGiaoDichHDTL" value="28/12/2026" class="x" /><table><tr><th>ISIN</th></tr><tr>'
       + "".join(f"<td> {c} </td>" for c in (
           "VN41I1H10008|VN30|F|2701|1.687,8|1.646,1|1.668|1.646,7|1.789|1.555|1.106|184.480.800.000|244.616|40.850.680.110.000"
           "|6.495|1.069.531.650.000|910|151.981.360.000|253.127|42.256.673.920.000|36.852|1.646,7|-25,3 / -1,51").split("|"))
       + "</tr></table>")


class Offline(unittest.TestCase):
    """A fresh cache folder, a fixed day, and answers by the end of the address; anything else is refused."""

    today = date(2026, 12, 28)

    def setUp(self):
        self.answers, self.asked = {}, []
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        for patch in (mock.patch.dict(os.environ, {"FINCEPT_DATA_DIR": folder.name}), mock.patch.object(x, "GAP_S", 0),
                      mock.patch.object(x, "local_today", lambda _: self.today), mock.patch.object(x, "get", self.get),
                      mock.patch.object(x, "iss", self.iss), mock.patch.object(x, "yahoo_close", lambda *_: ({}, []))):
            patch.start()
            self.addCleanup(patch.stop)

    def get(self, url, source, missing_ok=False, **params):
        self.asked.append((url, params))
        for part, answer in self.answers.items():
            if part in url:
                answer = answer(params) if callable(answer) else answer
                body = answer if isinstance(answer, str) else json.dumps(answer, ensure_ascii=False)
                raw = body.encode("gbk" if "cffex" in url else "utf-8")
                return mock.Mock(content=raw, text=body, json=lambda: answer)
        if missing_ok:
            return None
        raise x.Unavailable(f"{source} did not answer in time.")

    def iss(self, path, **params):
        return self.get(path, "The Moscow Exchange", **params).json()

    def chain(self, *args):
        out = x.cmd_chain(list(args))
        json.dumps(out, allow_nan=False)
        self.assertTrue(out["ok"], out)
        self.assertEqual(out["columns"], x.CHAIN_COLUMNS)
        self.assertEqual(len(out["rows"]), out["count"])
        self.assertEqual(len(out["rows"]), len(out["settle"]))
        self.assertTrue(all(len(r) == len(x.CHAIN_COLUMNS) for r in out["rows"]))
        for key in ("kind", "symbol", "source", "source_label", "fetched_at", "delay", "multiplier", "style", "notes"):
            self.assertIn(key, out)
        return out

    def rows(self, command, country):
        out = x.cmd_list(command, [country])
        self.assertTrue(out["ok"], out)
        return out["rows"]


class Taiwan(Offline):
    def setUp(self):
        super().setUp()
        self.answers = {"DailyMarketReportOpt": TAIFEX_OPTIONS, "SSOLists": TAIFEX_STOCKS, "holidaySchedule": TWSE_HOLIDAYS,
                        "MI_INDEX": TWSE_INDEX, "STOCK_DAY_ALL": TWSE_SHARES, "DailyMarketReportFut": TAIFEX_FUTURES}

    def test_index_chain(self):
        out = self.chain("^TWII")
        # The Friday contract of 25 December, a holiday, expires on the next session.
        self.assertEqual(out["expirations"], ["2026-12-28", "2027-01-20"])
        call, put = out["rows"][2], out["rows"][1]
        self.assertEqual(call[:8], [1, 38000.0, 1, 1150.0, 1160.0, 1160.0, 1201, 2503])
        self.assertEqual(put[:8], [1, 38000.0, 0, 870.0, 880.0, 880.0, 0, 1804])
        self.assertIn(x.SETTLE_NOTE, out["notes"])
        self.assertEqual((out["underlying"]["price"], out["multiplier"], out["delay"]),
                         (38040.02, 50, "end of day of 2026-12-24"))
        self.assertEqual(out["underlying"]["quote_time"], "2026-12-24T13:45:00")

    def test_share_root_and_expiry(self):
        self.assertEqual(self.chain("2330.TW")["underlying"]["price"], 2120.0)
        self.assertEqual(self.chain("TXO", "--expiry", "2027-01-20")["count"], 2)
        self.assertEqual(x.cmd_chain(["TXO", "--expiry", "2027-02-17"])["status"], "no_options")
        self.assertEqual(x.cmd_chain(["1234.TW"])["status"], "no_options")

    def test_expiry_rules(self):
        closed = {"2027-01-01"}
        self.assertEqual(x.tw_expiry("202701", closed), "2027-01-20")
        self.assertEqual(x.tw_expiry("202701F1", closed), "2027-01-04")
        self.assertEqual(x.tw_expiry("202612W5", closed), "2026-12-30")
        self.assertIsNone(x.tw_expiry("202701/202702", closed))

    def test_lists(self):
        self.assertEqual([r["symbol"] for r in self.rows("underlyings", "TW")], ["^TWII", "2330.TW"])
        rows = self.rows("futures", "TW")
        self.assertEqual(len(rows), 1)  # neither the night session nor the calendar spread
        self.assertEqual((rows[0]["settle"], rows[0]["expiry"], rows[0]["multiplier"]), (38287.0, "2027-01-20", 200))


class China(Offline):
    def setUp(self):
        super().setUp()
        self.answers = {"20261228_1.csv": CFFEX, "sho/list/exchange/510300": SSE, "sh1/list/self": SSE_SPOT,
                        "shfe.com.cn": {"o_curinstrument": SHFE}}

    def test_index_chain(self):
        out = self.chain("000300.SS")
        put, call = out["rows"]
        self.assertEqual(out["expirations"], ["2027-01-15"])
        self.assertEqual((call[5], call[9]), (58.4, 0.479))
        self.assertEqual(put[5], 74.2)  # no trade: the settlement price, not the older close in the file
        self.assertEqual(out["settle"], [74.2, 58.6])
        self.assertEqual(self.chain("IO")["root"], "IO")

    def test_the_file_of_the_last_session(self):
        self.answers = {"20261225_1.csv": CFFEX, "_1.csv": "<html>404</html>"}
        self.assertEqual(self.chain("000300.SS")["as_of"], "2026-12-25")

    def test_etf_chain(self):
        out = self.chain("510300.SS")
        self.assertEqual(out["expirations"], ["2027-01-27"])  # fourth Wednesday
        self.assertEqual(out["rows"][1][1:8], [3.9, 1, None, None, 0.104, 17675, 15439])
        self.assertIn("1 contracts were adjusted", out["notes"][0])
        self.assertEqual(out["underlying"]["quote_time"], "2026-12-28T16:29:00")
        self.assertEqual(x.cmd_chain(["600519.SS"])["status"], "no_options")

    def test_futures_without_one_exchange(self):
        out = x.cmd_list("futures", ["CN"])
        self.assertEqual([(r["root"], r["contract"], r["change"]) for r in out["rows"]],
                         [("IF", "2027-01", -6.8), ("cu", "2027-01", 1750)])
        self.assertTrue(any(m.startswith("INE futures") for m in out["missing"]))


class Russia(Offline):
    def setUp(self):
        super().setUp()
        self.answers = {"/optionboard.json": ISS_BOARD, "/assets/SBER.json": ISS_DATES, "/assets.json": ISS_ASSETS,
                        "/options/securities/": ISS_ONE, "/forts/securities.json": ISS_FORTS}

    def test_chain(self):
        out = self.chain("SBER.ME", "--max-expiries", "1")
        put, call = out["rows"]
        self.assertEqual(call[:9], [0, 270.0, 1, 3.51, 3.7, 3.7, 2222, 54932, 0.254845])
        self.assertEqual((put[3], put[4], put[5]), (None, 1.5, None))
        self.assertEqual(out["partial"], {"loaded": 1, "total": 2})
        self.assertEqual((out["multiplier"], out["delay"]), (1, "15 min"))

    def test_lists(self):
        self.assertEqual([r["symbol"] for r in self.rows("underlyings", "RU")], ["SBER.ME"])
        self.assertEqual(x.cmd_chain(["XXXX.ME"])["status"], "no_options")
        rows = self.rows("futures", "RU")
        self.assertEqual([(r["root"], r["expiry"], r["last"], r["change"]) for r in rows],
                         [("Si", "2027-03-18", 83110.0, 303.0)])


class Eurex(Offline):
    def setUp(self):
        super().setUp()

        def statistics(params):
            if params["filtertype"] == "detail":
                return EUREX_DETAIL
            self.assertEqual(params["busdate"], "20261223")
            return eurex_overview(189.72, 4296.0)
        self.answers = {"dynSearch": {"items": EUREX_PRODUCTS}, "product!DE0007164600": '<script data-product="54496">',
                        "overallstatistics/54496": statistics, "overallstatistics/34652": self.busiest(0.0)}

    @staticmethod
    def busiest(volume):
        return {"header": {"tradingDates": ["24-12-2026 12:00", "23-12-2026 12:00"]},
                "dataRows": [{"date": "20270319", "volume": volume, "last": 0.0, "dSettle": 6275.0, "openInt": 1.0}]}

    def test_chain_skips_the_holiday(self):
        out = self.chain("SAP.DE")
        self.assertEqual((out["as_of"], out["root"], out["style"]), ("2026-12-23", "SAP", "american"))
        self.assertEqual(out["expirations"], ["2027-01-15", "2027-03-19"])
        self.assertEqual([r[5] for r in out["rows"][:3]], [5.05, 4.9662, 4.42])  # adjusted version left out
        self.assertEqual(out["settle"][:3], [4.8987, 4.9662, 4.0113])
        self.assertEqual(out["underlying"]["price"], 189.72)

    def test_symbols(self):
        for bloomberg, yahoo in (("BP/ LN", "BP.L"), ("BT/A LN", "BT-A.L"), ("MC FP Equity", "MC.PA"), ("SAN SQ", "SAN.MC"),
                                 ("NESN SE", None), ("", None)):
            self.assertEqual(x.eurex_symbol(bloomberg), yahoo)
        self.assertEqual([r["symbol"] for r in self.rows("underlyings", "DE")], ["^GDAXI", "^STOXX50E", "SAP.DE"])

    def test_the_expiries_that_are_loaded(self):
        rows = [{"date": str(d), "callOpenInterest": oi, "putOpenInterest": 0} for d, oi in ((1, 0), (2, 5), (3, 9), (4, 7))]
        self.assertEqual([r["date"] for r in x.eurex_pick(rows, 2)], ["1", "3"])

    def test_futures(self):
        self.answers["overallstatistics/34652"] = self.busiest(492300.0)
        out = x.cmd_list("futures", ["FR"])
        self.assertEqual([(r["root"], r["expiry"], r["settle"], r["last"], r["as_of"]) for r in out["rows"]],
                         [("FESX", "2027-03-19", 6275.0, None, "2026-12-24")])
        self.assertTrue(any(m.startswith("FOAT") for m in out["missing"]))  # one dead product does not break the rest


class TurkeyAndVietnam(Offline):
    def setUp(self):
        super().setUp()
        self.answers = {"viop_20261225": VIOP, "hnx.vn": HNX}

    def test_istanbul(self):
        out = self.chain("GARAN.IS")
        self.assertEqual([r[:6] for r in out["rows"]], [[0, 105.0, 0, None, None, 0.4], [0, 130.0, 1, None, None, 16.37]])
        self.assertEqual((out["as_of"], out["multiplier"]), ("2026-12-25", 100))
        self.assertTrue(any(m.startswith("price of the underlying") for m in out["missing"]))
        self.assertEqual([r["symbol"] for r in self.rows("underlyings", "TR")], ["GARAN.IS"])
        self.assertEqual([(r["root"], r["expiry"]) for r in self.rows("futures", "TR")], [("USDTRY", "2027-01-29")])

    def test_hanoi(self):
        row, = self.rows("futures", "VN")
        self.assertEqual((row["contract"], row["expiry"], row["last"], row["settle"], row["change"], row["volume"],
                          row["open_interest"], row["as_of"]),
                         ("2027-01", "2027-01-21", 1646.7, 1646.7, -25.3, 253127, 36852, "2026-12-28"))
        self.assertEqual(x.cmd_list("underlyings", ["VN"])["status"], "not_available")
        with self.assertRaises(x.Unavailable):
            x.hnx_futures("<html></html>")


class Failures(Offline):
    def test_not_available(self):
        for symbol in ("0700.HK", "^HSI", "PETR4.SA", "BHP.AX", "RY.TO", "005930.KS", "D05.SI", "1155.KL", "BBCA.JK",
                       "^FCHI", "FTSEMIB.MI", "^IBEX"):
            out = x.cmd_chain([symbol])
            self.assertEqual(out["status"], "not_available", symbol)
            self.assertTrue(out["message"].endswith("."))
        for country in x.NOT_AVAILABLE:
            self.assertEqual(x.cmd_list("futures", [country])["status"], "not_available")
        self.assertEqual(self.asked, [])

    def test_words(self):
        self.assertEqual(x.cmd_chain(["AAPL"])["status"], "bad_symbol")
        self.assertEqual(x.cmd_chain([])["status"], "bad_request")
        self.assertEqual(x.cmd_chain(["^TWII", "--expiry", "soon"])["status"], "bad_request")
        self.assertEqual(x.cmd_list("futures", ["XX"])["status"], "bad_request")
        for out in (x.cmd_chain(["^TWII"]), x.cmd_chain(["SBER.ME"]), x.cmd_chain(["^GDAXI"]), x.cmd_chain(["GARAN.IS"]),
                    x.cmd_list("futures", ["VN"])):
            self.assertEqual((out["ok"], out["status"]), (False, "feed_unavailable"))
            self.assertNotIn("error", out)

    def test_sources(self):
        listed = [r["country"] for r in x.cmd_sources()["rows"]]
        self.assertEqual(sorted(listed), sorted("CN ID BR GB HK CA DE FR IT ES KR TR TW VN AU SG MY RU".split()))


if __name__ == "__main__":
    unittest.main()

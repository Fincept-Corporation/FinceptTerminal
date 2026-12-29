"""local_prices.py: reading Tencent's and the Moscow Exchange's answers, without a network."""
import os
import sys
import unittest
from datetime import datetime
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import local_prices as lp  # noqa: E402

NOW = datetime(2026, 12, 28, 16, 20, tzinfo=lp._CN).timestamp()


def fields(n, **at):
    f = [""] * n
    for k, v in at.items():
        f[int(k[1:])] = v
    return "~".join(f)


MOUTAI = 'v_sh600519="' + fields(88, _1="贵州茅台", _2="600519", _3="1528.00", _4="1531.49", _5="1531.03",
                                 _30="20261228161448", _33="1548.58", _34="1519.00", _36="27727", _39="23.25",
                                 _45="19101.25", _46="7.99", _61="GP-A", _67="1558.73", _68="1125.41", _82="CNY") + '";'
SMIC = 'v_sh688981="' + fields(88, _1="中芯国际", _3="109.55", _4="115.50", _30="20261228161452", _36="36941817",
                               _61="GP-A-KCB", _82="CNY") + '";'
TENCENT = 'v_hk00700="' + fields(78, _1="腾讯控股", _3="351.800", _4="359.000", _30="2026/12/28 16:08:10",
                                 _36="15691431.0", _46="TENCENT", _58="2.27", _63="GP", _75="HKD") + '";'
YEN = 'v_whCNYJPY="310~x~CNYJPY~24.3280~0~20261228161816~24.2344~24.2322~24.3752~24.2205~~~~~~~~~~25~20~2026-12-28";'
COPPER = 'v_hf_HG="547.74,-0.65,548.05,548.15,559.25,544.15,16:16:57,551.35,558.00,0,2,2,2026-12-28,x";'


def bar(day, close, event=None, high=None, low=None):
    r = [day, str(close), str(close), str(high or close + 2), str(low or close - 1), "100"]
    return r + [event] if event else r


class Symbols(unittest.TestCase):
    def test_codes(self):
        for symbol, code in (("600519.SS", "sh600519"), ("000001.SZ", "sz000001"), ("0700.HK", "hk00700"),
                             ("^GSPC", "us.INX"), ("BRK-B", "usBRK.B"), ("CNY=X", "whUSDCNY"),
                             ("JPYCNY=X", "-whCNYJPY"), ("HG=F", "hf_HG"), ("7203.T", None), ("RELIANCE.NS", None)):
            self.assertEqual(lp.tencent_code(symbol), code, symbol)

    def test_who_is_asked(self):
        with mock.patch.dict(os.environ, {"FINCEPT_HOME_COUNTRY": "CN"}):
            self.assertEqual(lp.first("600519.SS"), lp.TENCENT)
            self.assertEqual(lp.first("AAPL"), lp.TENCENT)
            self.assertIsNone(lp.first("7203.T"))
        for home in ("IN", "US", ""):
            with mock.patch.dict(os.environ, {"FINCEPT_HOME_COUNTRY": home}):
                self.assertIsNone(lp.first("600519.SS"))
                self.assertIsNone(lp.first("AAPL"))
                self.assertIsNone(lp.stand_in("AAPL"))
                self.assertEqual(lp.stand_in("0700.HK"), lp.TENCENT)
                self.assertEqual(lp.first("SBER.ME"), lp.MOEX)
                self.assertEqual(lp.first("920799.BJ"), lp.TENCENT)


class TencentQuotes(unittest.TestCase):
    def read(self, text, **wanted):
        return lp.parse_tencent(text, {k: [v] for k, v in wanted.items()}, NOW)

    def test_shares(self):
        with mock.patch.dict(os.environ, {"FINCEPT_HOME_COUNTRY": "CN", "FINCEPT_UI_LANGUAGE": "zh_CN"}), \
                mock.patch.object(lp.time, "time", return_value=NOW):
            q = self.read(MOUTAI + SMIC + TENCENT, sh600519="600519.SS", sh688981="688981.SS", hk00700="0700.HK")
        m = q["600519.SS"]
        self.assertEqual((m["regularMarketPrice"], m["regularMarketVolume"], m["marketState"]), (1528.0, 2772700, "CLOSED"))
        self.assertEqual((m["trailingPE"], m["marketCap"], m["longName"]), (23.25, 19101.25e8, "贵州茅台"))
        self.assertEqual(q["688981.SS"]["regularMarketVolume"], 36941817)  # the STAR market counts shares, not lots
        self.assertEqual((q["0700.HK"]["longName"], q["0700.HK"]["currency"]), ("腾讯控股", "HKD"))

    def test_the_other_way_round(self):
        with mock.patch.object(lp.time, "time", return_value=NOW):
            q = self.read(YEN + COPPER, whCNYJPY="JPYCNY=X", hf_HG="HG=F")
        self.assertAlmostEqual(q["JPYCNY=X"]["regularMarketPrice"], 1 / 24.3280)
        self.assertGreater(q["JPYCNY=X"]["regularMarketDayHigh"], q["JPYCNY=X"]["regularMarketDayLow"])
        self.assertAlmostEqual(q["HG=F"]["regularMarketPrice"], 5.4774)  # dollars, not cents

    def test_no_old_or_broken_prices(self):
        old = MOUTAI.replace("20261228", "20261127")
        with mock.patch.object(lp.time, "time", return_value=NOW):
            self.assertEqual(self.read(old, sh600519="600519.SS"), {})
            self.assertEqual(self.read('v_sh600519="1~x~600519~15";', sh600519="600519.SS"), {})


class CorporateActions(unittest.TestCase):
    def test_texts(self):
        self.assertAlmostEqual(lp.split_ratio({"FHcontent": "10派39.74元送8股转12股"}), 3.0)
        self.assertAlmostEqual(lp.split_ratio({"FHcontent": "末期息3.974人民币;红股：每10股送8股；转增：每10股转增12股；"}), 3.0)
        self.assertAlmostEqual(lp.split_ratio({"hgcgContent": "每1股拆分成5股"}), 5.0)
        self.assertAlmostEqual(lp.split_ratio({"hgcgContent": "每10股合并成1股"}), 0.1)
        self.assertEqual(lp.split_ratio({"FHcontent": "10派256元"}), 1.0)

    def test_dividend_and_split(self):
        raw = [bar("2026-01-05", 100.0), bar("2026-01-06", 104.0), bar("2026-01-07", 50.0, {"FHcontent": "10派40元转10股"}),
               bar("2026-01-08", 51.0)]
        line = {r[0]: r for r in raw[2:]}
        for r in raw[:2]:  # (price - 4) / 2
            line[r[0]] = [r[0]] + [(float(x) - 4) / 2 for x in r[1:5]]
        splits, cash, factors = lp.corporate_actions(raw, line)
        self.assertEqual((splits[2], round(cash[2], 6)), (2.0, 4.0))
        self.assertAlmostEqual(factors[1], (104 - 4) / 2 / 104)
        self.assertEqual(factors[3], 1.0)

    def test_rights_issue_is_no_dividend(self):
        # 15 new shares at 14.43 for 100 old ones
        raw = [bar("2022-01-%02d" % d, 24 + d / 10) for d in range(3, 15)] + [bar("2022-01-27", 23.0, {"FHcontent": ""})]
        line = {raw[-1][0]: raw[-1]}
        for r in raw[:-1]:
            line[r[0]] = [r[0]] + [round((float(x) + 0.15 * 14.43) / 1.15, 3) for x in r[1:5]]
        splits, cash, factors = lp.corporate_actions(raw, line)
        self.assertEqual((splits[-1], cash[-1]), (1.0, 0.0))
        self.assertAlmostEqual(factors[-2], (25.4 + 0.15 * 14.43) / 1.15 / 25.4, places=3)

    def test_unknown_pattern(self):
        raw = [bar("2026-01-05", 100.0), bar("2026-01-06", 104.0), bar("2026-01-07", 101.0, {"FHcontent": "末期息1港元"})]
        line = {r[0]: [r[0]] + [float(x) * 0.99 for x in r[1:5]] for r in raw[:2]}
        line[raw[2][0]] = raw[2]
        self.assertIsNone(lp.corporate_actions(raw, line))
        self.assertEqual(lp._actions_in_texts(raw)[1], [0.0, 0.0, 1.0])

    def test_frame(self):
        f = lp._yahoo_frame(["2026-01-06", "2026-01-07"], [(100, 104, 99, 104, 10), (50, 52, 49, 50, 30)], [1.0, 2.0],
                            [0.0, 4.0], [100 / 208, 1.0], lp._CN)
        self.assertEqual(list(f["Close"]), [52.0, 50.0])
        self.assertEqual(list(f["Volume"]), [20.0, 30.0])
        self.assertEqual(list(f["Stock Splits"]), [0.0, 2.0])
        self.assertAlmostEqual(f["Adj Close"].iloc[0], 50.0)


class Moscow(unittest.TestCase):
    SHARES = {"securities": {"columns": ["SECID", "SHORTNAME", "LATNAME", "PREVPRICE", "PREVDATE", "CURRENCYID", "SECTYPE"],
                             "data": [["SBER", "Сбербанк", "Sberbank", 276.51, "2026-12-25", "SUR", "1"],
                                      ["GAZP", "ГАЗПРОМ ао", "Gazprom", 92.35, "2026-12-25", "SUR", "1"]]},
              "marketdata": {"columns": ["SECID", "LAST", "OPEN", "HIGH", "LOW", "VOLTODAY", "TIME", "SYSTIME",
                                         "TRADINGSTATUS"],
                             "data": [["SBER", 272.77, 277, 277.68, 272, 18999733, "11:05:04", "2026-12-28 11:20:05", "T"],
                                      ["GAZP", None, None, None, None, 0, None, "2026-12-28 11:20:05", "T"]]}}

    def test_quotes(self):
        with mock.patch.object(lp.time, "time", return_value=NOW):
            q = lp.parse_moex(self.SHARES, "shares", {"SBER": "SBER.ME", "GAZP": "GAZP.ME"}, NOW)
        s = q["SBER.ME"]
        self.assertEqual((s["regularMarketPrice"], s["regularMarketPreviousClose"], s["currency"]), (272.77, 276.51, "RUB"))
        self.assertEqual((s["exchangeDataDelayedBy"], s["marketState"], s["longName"]), (15, "REGULAR", "Sberbank"))
        g = q["GAZP.ME"]  # no trade yet: the last close, and its day
        self.assertEqual((g["regularMarketPrice"], g["marketState"]), (92.35, "CLOSED"))
        self.assertEqual(datetime.fromtimestamp(g["regularMarketTime"], lp._MSK).date().isoformat(), "2026-12-25")

    def test_candles(self):
        def c(day, close, volume):
            return {"open": close, "high": close, "low": close, "close": close, "volume": volume, "begin": day + " 00:00:00"}
        f = lp.moex_frame([c("2024-04-01", 150.0, 60), c("2024-04-06", 149.0, 1), c("2024-04-08", 153.0, 7000)], "1d",
                          {"2024-04-08": 100.0})
        self.assertEqual(list(f["Close"]), [150.0, 153.0])  # adjusted by the exchange; the Saturday is left out
        self.assertEqual(list(f["Volume"]), [6000.0, 7000.0])
        self.assertEqual(list(f["Stock Splits"]), [0.0, 100.0])


class Search(unittest.TestCase):
    def test_hits(self):
        text = ('v_hint="sh~600519~\\u8d35\\u5dde\\u8305\\u53f0~gzmt~GP-A^hk~00700~\\u817e\\u8baf~tx~GP'
                '^us~aapl.oq~\\u82f9\\u679c~pg~GP^jj~012345~x~x~KJ"')
        self.assertEqual([(h["symbol"], h["name"], h["exchange"]) for h in lp.parse_search(text)],
                         [("600519.SS", "贵州茅台", "SSE"), ("0700.HK", "腾讯", "HKEX"), ("AAPL", "苹果", "NASDAQ")])
        self.assertEqual(lp.parse_search('v_hint="N"'), [])


if __name__ == "__main__":
    unittest.main()

"""The symbol search of yfinance_data.py in the user's own country. No network."""

import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import yfinance_data as y  # noqa: E402

TENCENT = {"symbol": "0700.HK", "name": "腾讯控股", "exchange": "HKEX", "type": "EQUITY"}
MOUTAI = {"symbol": "600519.SS", "name": "贵州茅台", "exchange": "SSE", "type": "EQUITY"}
YAHOO = [{"symbol": "0700.HK", "name": "Tencent Holdings Limited"}, {"symbol": "TCEHY", "name": "Tencent"}]
REFUSED = Exception("HTTP Error 400: ")


class SearchHits(unittest.TestCase):
    def ask(self, country, query, local=(), yahoo=()):
        env = {"FINCEPT_HOME_COUNTRY": country, "FINCEPT_HOME_REGION": country,
               "FINCEPT_HOME_SUFFIXES": {"CN": ".SS,.SZ", "HK": ".HK", "KR": ".KS,.KQ"}.get(country, "")}
        with mock.patch.dict(os.environ, env), \
                mock.patch.object(y.fy.local_prices, "search", side_effect=[local]) as self.local, \
                mock.patch.object(y, "_yahoo_search_api", side_effect=[yahoo]) as self.yahoo:
            return [hit["symbol"] for hit in y._search_hits(query)]

    def test_mainland_china_never_asks_yahoo(self):
        self.assertEqual(self.ask("CN", "茅台", local=[MOUTAI]), ["600519.SS"])
        self.yahoo.assert_not_called()
        self.assertEqual(self.ask("CN", "600519.ss", local=[TENCENT, MOUTAI]), ["600519.SS"])
        self.local.assert_called_once_with("600519")
        with self.assertRaises(OSError):
            self.ask("CN", "茅台", local=OSError("down"))

    def test_hong_kong_asks_both(self):
        self.assertEqual(self.ask("HK", "700", [TENCENT, MOUTAI], YAHOO), ["0700.HK", "600519.SS", "TCEHY"])
        self.assertEqual(self.ask("HK", "tencent", [MOUTAI], YAHOO), ["0700.HK", "TCEHY", "600519.SS"])
        self.assertEqual(self.ask("HK", "腾讯", [TENCENT], REFUSED), ["0700.HK"])
        self.assertEqual(self.ask("HK", "tencent", OSError("down"), YAHOO), ["0700.HK", "TCEHY"])

    def test_text_yahoo_refuses_is_nothing_found(self):
        self.assertEqual(self.ask("KR", "삼성전자", yahoo=REFUSED), [])
        with self.assertRaises(Exception):
            self.ask("KR", "samsung", yahoo=OSError("down"))

    def test_us_and_india_as_before(self):
        for country in ("US", "IN"):
            self.assertEqual(self.ask(country, "tencent", yahoo=YAHOO), ["0700.HK", "TCEHY"])
            self.local.assert_not_called()
            with self.assertRaises(Exception):
                self.ask(country, "腾讯", yahoo=REFUSED)


if __name__ == "__main__":
    unittest.main()

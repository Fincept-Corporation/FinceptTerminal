"""wmshare_data.py: symbols, unknown values, links and failures (run: python -m unittest discover -s <this dir>).

No network and no wmshare package: the SDK is a fake that answers as the real one did on 2026-12-29.
"""
import contextlib
import io
import json
import os
import sys
import types
import unittest
from unittest import mock

import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..")))  # scripts/

import wmshare_data as wm  # noqa: E402

SNAPSHOT = {"close": 1532, "percent": 0.0026, "volume": 2310200.0, "amount": 3541094681, "mv": 1915125012732, "mv_free": 0,
            "ma20": 1500.7, "ma60": 0, "ma120": 0, "ma60_up": False, "vol_ratio_5": 0, "name": "贵州茅台",
            "kline_date": "2026-12-29", "chg_5d": 0, "is_st": False, "is_suspend": False}
UNKNOWN = {k: ("" if isinstance(v, str) else type(v)(0)) for k, v in SNAPSHOT.items()}  # what an unknown symbol gets
LINK = "aHR0cHM6Ly9kYXRhLmVhc3Rtb25leS5jb20vbm90aWNlcy9kZXRhaWwvNjAwNTE5L0FOMjAyNjEyMTExODMyNjI4ODU4Lmh0bWw"


class AuthError(RuntimeError):
    code = "INVALID_CLIENT"


class QuotaError(RuntimeError):
    code = "EC_BALANCE_EXHAUSTED"


class FakeCatalog:
    known = {"$ROE_TTM_LAST": "最新ROE(TTM)", "$ROE_TTM": "ROE(TTM)", "$PE_LAST": "PE"}

    def metric(self, code):
        return {"code": code, "cn": self.known[code]} if code in self.known else None

    def search(self, text, kind, limit):
        return [{"code": c, "cn": n} for c, n in self.known.items() if text.upper() in c][:limit]


class FakeClient:
    auth_mode = "public_pool"
    catalog = FakeCatalog()
    raises = None
    made_with = None

    def __init__(self):
        self.kline = self.statements = self.indicator = self.notice = self.screener = self

    @classmethod
    def from_env(cls, env, **_):
        cls.made_with = env
        return cls()

    def snapshot(self, symbol):
        if self.raises:
            raise self.raises
        print("a hint of the SDK on stdout")
        return UNKNOWN if symbol == "699999" else SNAPSHOT

    def bars(self, symbol, n, adj):
        rows = [{"date": f"2026-12-{d}", "open": 1, "high": 2, "low": 1, "close": 2, "volume": 5, "amount": 9, "percent": float("nan")}
                for d in (24, 28)]
        return pd.DataFrame(rows[-n:] if symbol != "ZZZZQ" else [])

    def income(self, symbol, years):
        return pd.DataFrame([{"k": "revenue", "cn": "营业总收入", "vals": {"2024": 1.0, "2025": 2.0}},
                             {"k": "other", "cn": "其他", "vals": {"2025": 3.0}}])

    def get(self, symbol, code, with_asof):
        return {"value": 0.31, "as_of": "2026-09-30", "period": "2026-Q3"}

    def list(self, symbol, window, limit):
        return pd.DataFrame([{"date": "2026-11-28", "title": "a", "type": "t", "name": "n", "url": "/v1/out?u=" + LINK,
                              "pdf_url": "http://www.sse.com.cn/a.pdf"},
                             {"date": "2026-12-12", "title": "b", "type": "t", "name": "n", "url": "/v1/out?u=%%%", "pdf_url": None}])

    def query(self, where, limit):
        return {"ok": True, "as_of": "2026-12-29", "data": {"count": 627, "rows": pd.DataFrame([{"symbol": "000056", "$ROE_TTM_LAST": 0.27}])}}


def run(*args, env=None, raises=None):
    """(exit code, the one JSON document on stdout, stderr)"""
    sdk = types.SimpleNamespace(Client=FakeClient, __version__="0")
    out, err = io.StringIO(), io.StringIO()
    keep = {k: v for k, v in os.environ.items() if not k.startswith("WMSHARE")}
    with mock.patch.dict(sys.modules, {"wmshare": sdk}), mock.patch.dict(os.environ, {**keep, **(env or {})}, clear=True), \
            mock.patch.object(sys, "argv", ["wmshare_data.py", *args]), mock.patch.object(FakeClient, "raises", raises), \
            contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = wm.main()
    return code, json.loads(out.getvalue()), err.getvalue()


class Symbols(unittest.TestCase):
    def test_as_the_terminal_writes_them(self):
        for text, expected in {"600519": ("600519", "cn"), "600519.SS": ("600519", "cn"), "sz000001": ("000001", "cn"),
                               "430047.BJ": ("430047", "cn"), "0700.HK": ("00700", "hk"), "00700": ("00700", "hk"),
                               "aapl": ("AAPL", "us"), "BRK-B": ("BRK_B", "us"), "BRK.B": ("BRK_B", "us")}.items():
            self.assertEqual(wm.symbol_of(text), expected, text)

    def test_other_exchanges_and_code_are_refused(self):
        for text in ("7203.T", "VOD.L", "RELIANCE.NS", "BTC-USD", "", '600519");X("', "^GSPC"):
            with self.assertRaises(wm.Refused, msg=text) as e:
                wm.symbol_of(text)
            self.assertEqual(e.exception.payload["code"], "bad_args")


class Answers(unittest.TestCase):
    def test_a_zero_that_means_unknown_is_not_a_figure(self):
        code, answer, _ = run("quote", "600519.SS")
        row = answer["data"][0]
        self.assertEqual((code, row["close"], row["currency"], row["ma20"]), (0, 1532, "CNY", 1500.7))
        for name in ("ma60", "ma120", "ma60_up", "free_float_value", "volume_ratio_5d"):
            self.assertIsNone(row[name], name)
        self.assertEqual(row["chg_5d"], 0)  # a change can be zero

    def test_an_unknown_symbol_is_no_data_not_a_price_of_zero(self):
        code, answer, _ = run("quote", "699999")
        self.assertEqual((code, answer["success"], answer["code"]), (1, False, "no_data"))
        self.assertEqual(run("kline", "zzzzq")[1]["code"], "no_data")

    def test_bars(self):
        answer = run("kline", "0700.HK", "1", "qfq")[1]
        self.assertEqual((answer["currency"], answer["adjust"], len(answer["data"])), ("HKD", "qfq", 1))
        self.assertIsNone(answer["data"][0]["change_ratio"])  # NaN is no JSON
        self.assertEqual(run("kline", "AAPL", "ten")[1]["code"], "bad_args")
        self.assertEqual(run("kline", "AAPL", "5", "split")[1]["code"], "bad_args")

    def test_statement_has_one_column_for_each_period(self):
        rows = run("financials", "AAPL", "2")[1]["data"]
        self.assertEqual(rows[0], {"item": "revenue", "name_cn": "营业总收入", "2025": 2.0, "2024": 1.0})
        self.assertIsNone(rows[1]["2024"])

    def test_indicator_codes_as_people_write_them(self):
        rows = run("indicators", "600519", "roe_ttm_last,$PE")[1]["data"]
        self.assertEqual([r["code"] for r in rows], ["$ROE_TTM_LAST", "$PE_LAST"])
        self.assertIn("NOPE", run("indicators", "600519", "NOPE")[1]["error"])
        self.assertEqual(run("codes", "roe")[1]["data"][0]["code"], "$ROE_TTM_LAST")

    def test_announcements_newest_first_with_the_real_address(self):
        rows = run("announcements", "600519")[1]["data"]
        self.assertEqual([r["date"] for r in rows], ["2026-12-12", "2026-11-28"])
        self.assertTrue(rows[1]["url"].startswith("https://data.eastmoney.com/notices/"))
        self.assertIsNone(rows[0]["url"])
        self.assertEqual(run("announcements", "AAPL")[1]["code"], "not_supported")

    def test_screen_tells_how_many_there_are(self):
        answer = run("screen", "$ROE_TTM_LAST > 0.15", "1")[1]
        self.assertEqual((answer["total"], answer["data"][0]["ROE_TTM_LAST"]), (627, 0.27))


class Keys(unittest.TestCase):
    PAIR = {"WMSHARE_CLIENT_ID": "abcdefgh", "WMSHARE_CLIENT_SECRET": "topsecret"}

    def test_guest_without_and_account_with_keys(self):
        run("quote", "AAPL")
        self.assertEqual(FakeClient.made_with, {})
        run("quote", "AAPL", env={**self.PAIR, "WMSHARE_BASE_URL": "https://elsewhere.example"})
        self.assertEqual(FakeClient.made_with, self.PAIR)  # no other host for the secret

    def test_half_a_pair(self):
        answer = run("quote", "AAPL", env={"WMSHARE_CLIENT_ID": "abcdefgh"})[1]
        self.assertEqual((answer["code"], answer["env_key"]), ("missing_key", "WMSHARE_CLIENT_SECRET"))

    def test_failures_are_plain_and_keep_the_secret(self):
        code, answer, log = run("quote", "AAPL", env=self.PAIR, raises=AuthError("凭证 topsecret 无效"))
        self.assertEqual((code, answer["code"]), (1, "auth_failed"))
        self.assertNotIn("topsecret", json.dumps(answer) + log)
        answer = run("quote", "AAPL", raises=QuotaError("额度"))[1]
        self.assertEqual(answer["code"], "rate_limited")
        self.assertTrue(answer["error"].isascii())

    def test_wrong_calls(self):
        for args in ((), ("nope",), ("quote",), ("indicators", "600519"), ("screen", " ")):
            code, answer, _ = run(*args)
            self.assertEqual((code, answer["success"], answer["code"]), (1, False, "bad_args"), args)


if __name__ == "__main__":
    unittest.main()

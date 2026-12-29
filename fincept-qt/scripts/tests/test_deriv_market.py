"""The free delayed option chain: Cboe first, Yahoo Finance when Cboe has nothing or refuses programs.

Run with: python -B -m pytest -p no:cacheprovider -q tests/test_deriv_market.py (from scripts/)
"""
import json
import os
import sys
from datetime import date, timedelta

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "derivatives"))
sys.path.insert(0, os.path.join(HERE, ".."))
import deriv_market as dm  # noqa: E402

EXPIRY = date.today() + timedelta(days=30)


class Answer:
    def __init__(self, status, body=None):
        self.status_code = status
        self.body = body

    def json(self):
        if self.body is None:
            raise ValueError("not JSON")
        return self.body

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


def cboe_body(root="AAPL"):
    occ = f"{root}{EXPIRY:%y%m%d}C00200000"
    return {"data": {"last_trade_time": f"{date.today():%Y-%m-%d}T10:00:00", "current_price": 201.0,
                     "options": [{"option": occ, "bid": 5, "ask": 5.2, "iv": 0.25, "open_interest": 10, "volume": 3}]}}


@pytest.fixture
def net(monkeypatch, tmp_path):
    """`net.cboe[name]` = the answer for that file (403 without one); every request is in `net.asked`."""
    import requests

    class Net:
        cboe = {}
        asked = []
        yahoo = {"ok": True, "source": "yahoo", "source_label": "Yahoo Finance (delayed)"}
        yahoo_asked = 0

    def get(url, **_):
        name = url.rsplit("/", 1)[1][:-len(".json")]
        Net.asked.append(name)
        return Net.cboe.get(name, Answer(403))

    def yahoo(symbol, _max):
        Net.yahoo_asked += 1
        return dict(Net.yahoo)

    Net.cboe, Net.asked, Net.yahoo_asked = {}, [], 0
    monkeypatch.setattr(requests, "get", get)
    monkeypatch.setattr(dm, "yahoo_chain", yahoo)
    monkeypatch.setenv("FINCEPT_DATA_DIR", str(tmp_path))
    return Net


def test_cboe_first_while_it_answers(net):
    net.cboe = {"AAPL": Answer(200, cboe_body())}
    out = dm.cmd_chain(["AAPL"])
    assert out["ok"] and out["source"] == "cboe" and out["count"] == 1
    assert net.asked == ["AAPL"] and net.yahoo_asked == 0


def test_a_closed_feed_is_not_a_symbol_without_options(net):
    out = dm.cmd_chain(["AAPL"])
    assert out["ok"] and out["source"] == "yahoo"
    assert "refuses programs" in out["fallback_reason"] and "403" in out["fallback_reason"]
    assert "lists no options" not in json.dumps(out)
    assert net.asked == ["AAPL", "_AAPL", "SPY"]
    # The next loads do not ask Cboe again, for any symbol.
    assert dm.cmd_chain(["MSFT"])["source"] == "yahoo"
    assert net.asked == ["AAPL", "_AAPL", "SPY"] and net.yahoo_asked == 2
    # The user may, and is told what to do about it.
    out = dm.cmd_chain(["MSFT", "--source", "cboe"])
    assert out["status"] == "feed_unavailable" and "Choose Yahoo Finance" in out["message"]
    assert net.asked[3:] == ["MSFT", "_MSFT", "SPY"]


def test_cboe_is_asked_again_later(net):
    dm.cmd_chain(["AAPL"])
    marker = dm.cboe_pause_file()
    old = os.path.getmtime(marker) - dm.CBOE_PAUSE_S - 1
    os.utime(marker, (old, old))
    net.cboe = {"AAPL": Answer(200, cboe_body())}
    assert dm.cmd_chain(["AAPL"])["source"] == "cboe"
    marker.write_text("not JSON", encoding="utf-8")
    assert dm.cboe_paused() is None


def test_a_symbol_without_options_at_an_open_feed(net):
    net.cboe = {"SPY": Answer(200, cboe_body("SPY"))}
    net.yahoo = {"ok": False, "status": "no_options", "message": "x"}
    out = dm.cmd_chain(["ZZZQ"])
    assert out["status"] == "no_options" and "Cboe could not be asked" not in out["message"]
    assert dm.cboe_paused() is None  # the feed is fine
    net.yahoo = {"ok": True, "source": "yahoo"}
    assert "lists no options for ZZZQ" in dm.cmd_chain(["ZZZQ"])["fallback_reason"]


def test_yahoo_decides_when_cboe_refuses(net):
    net.yahoo = {"ok": False, "status": "no_options", "message": "x"}
    out = dm.cmd_chain(["ZZZQ"])
    assert out["status"] == "no_options" and "Yahoo Finance" in out["message"]
    net.yahoo = {"ok": False, "status": "feed_unavailable", "message": "Yahoo Finance could not be reached (Timeout)."}
    out = dm.cmd_chain(["AAPL"])
    assert out["status"] == "feed_unavailable"
    assert "refuses programs" in out["message"] and "Timeout" in out["message"]


def test_no_network_is_not_a_refusal(net, monkeypatch):
    import requests

    def down(*_, **__):
        raise requests.exceptions.ConnectionError("down")

    monkeypatch.setattr(requests, "get", down)
    assert "could not be reached" in dm.cmd_chain(["AAPL"])["fallback_reason"]
    assert dm.cboe_paused() is None and dm.cboe_refuses_all() is None


def test_the_date_of_the_exchange():
    assert abs((dm.new_york_today() - date.today()).days) <= 1


def test_the_cboe_wrapper_says_why(monkeypatch):
    import requests

    import cboe_data

    class Refused:
        status_code = 403

        def raise_for_status(self):
            raise requests.exceptions.HTTPError("403 Client Error", response=self)

    api = cboe_data.CBOEDataAPI()
    monkeypatch.setattr(api.session, "get", lambda *_, **__: Refused())
    for out in (api.get_equity_quote("AAPL"), api.get_options_chains("AAPL")):
        assert out["error"] is True and out["status_code"] == 403
        assert "refuses programs" in out["message"] and "Yahoo Finance" in out["message"]

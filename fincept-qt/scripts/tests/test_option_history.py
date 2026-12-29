"""scripts/derivatives/option_history.py on small made-up files: no network."""

import io
import os
import sys
import zipfile
from datetime import date

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "derivatives"))
import option_history as H  # noqa: E402

COLUMNS = ["TradDt", "TckrSymb", "XpryDt", "StrkPric", "OptnTp", "ClsPric", "UndrlygPric", "OpnIntrst", "TtlTradgVol",
           "NewBrdLotQty"]
DAY = "2026-12-24"


def day_text(*rows):
    lines = [",".join(COLUMNS)]
    lines += [",".join(str(v) for v in (DAY, *row)) for row in rows]
    return "\n".join(lines) + "\n"


NIFTY = day_text(
    ("NIFTY", "2026-12-24", 25300, "CE", 5.0, 25280.4, 650, 10, 65),       # expires that day
    ("NIFTY", "2026-12-29", 25250, "CE", 140.0, 25280.4, 1300, 0, 65),     # not traded: an old price
    ("NIFTY", "2026-12-29", 25250, "PE", 90.0, 25280.4, 650, 3, 65),
    ("NIFTY", "2026-12-29", 25300, "CE", 114.15, 25280.4, 130, 4, 65),
    ("NIFTY", "2026-12-29", 25300, "PE", 108.9, 25280.4, 195, 2, 65),
    ("NIFTY", "2026-12-29", 25350, "CE", 90.0, 25280.4, 65, 1, 65),
    ("NIFTY", "2026-12-29", 25350, "PE", 130.0, 25280.4, 65, 1, 65),
    ("NIFTY", "2027-01-25", 30000, "CE", 2.0, 25280.4, 65, 1, 65),         # far from the index
    ("NIFTY", "2027-01-25", 30000, "PE", 4600.0, 25280.4, 65, 1, 65),
    ("NIFTY", "2027-06-29", 25300, "CE", 1316.4, 25280.4, 65, 1, 65),      # half a year away
    ("NIFTY", "2027-06-29", 25300, "PE", 655.0, 25280.4, 65, 1, 65),
    ("NIFTY", "2026-12-29", 0, "", 25390.0, 25280.4, 99, 99, 65),          # its future
)


def test_a_session_of_nse():
    reply = H.sessions("nse", [DAY], lambda day: NIFTY)
    assert reply["ok"] and reply["exchange"] == "NSE" and reply["message"] == ""
    (day,) = reply["days"]
    (name, spot, call_volume, put_volume, call_oi, put_oi, expiries), = day["names"]
    assert (day["date"], name, spot) == (DAY, "NIFTY", 25280.4)
    # NSE's volume is in contracts, its open interest in shares: both in shares here.
    assert call_volume == (10 + 0 + 4 + 1 + 1 + 1) * 65 and put_volume == (3 + 2 + 1 + 1 + 1) * 65
    assert call_oi == 650 + 1300 + 130 + 65 + 65 + 65 and put_oi == 650 + 195 + 65 + 65 + 65
    # The nearest strike at which both traded; none for the expiry of the day, a far strike or a far expiry.
    assert expiries == [["2026-12-29", 25300.0, 114.15, 108.9]]


def test_bse_counts_shares():
    reply = H.sessions("BSE", [DAY], lambda day: NIFTY)
    assert reply["days"][0]["names"][0][2] == 17


def test_a_day_without_a_session_and_a_failure():
    def get_file(day):
        if day == date(2026, 12, 23):
            raise OSError("timed out")
        return "" if day == date(2026, 12, 25) else NIFTY
    reply = H.sessions("NSE", ["2026-12-25", DAY, "2026-12-23", "2026-12-22"], get_file, 0)
    assert [(d["date"], len(d["names"])) for d in reply["days"]] == [("2026-12-25", 0), (DAY, 1)]
    assert "2026-12-23" in reply["message"] and "timed out" in reply["message"]
    first = H.sessions("NSE", ["2026-12-23"], get_file, 0)
    assert first["ok"] is False and first["status"] == "feed_unavailable"


@pytest.mark.parametrize("args", [("LSE", [DAY]), ("NSE", ["24-12-2026"])])
def test_bad_requests(args):
    assert H.sessions(*args, lambda day: NIFTY)["status"] == "bad_request"


class Answer:
    def __init__(self, status, content):
        self.status_code, self.content = status, content

    def raise_for_status(self):
        if self.status_code >= 400:
            raise OSError("HTTP %d" % self.status_code)


class Session:
    def __init__(self, answer):
        self.answer, self.urls = answer, []

    def get(self, url, timeout):
        self.urls.append(url)
        return self.answer


def test_the_files_themselves():
    packed = io.BytesIO()
    with zipfile.ZipFile(packed, "w") as z:
        z.writestr("day.csv", NIFTY)
    s = Session(Answer(200, packed.getvalue()))
    assert H.day_file(s, "NSE", date(2026, 12, 24)) == NIFTY
    assert s.urls == ["https://nsearchives.nseindia.com/content/fo/BhavCopy_NSE_FO_0_0_0_20261224_F_0000.csv.zip"]
    assert H.day_file(Session(Answer(200, NIFTY.encode())), "BSE", date(2026, 12, 24)) == NIFTY
    assert H.day_file(Session(Answer(404, b"")), "NSE", date(2026, 12, 25)) == ""
    assert H.day_file(Session(Answer(200, b"<!DOCTYPE html>")), "BSE", date(2026, 12, 25)) == ""
    with pytest.raises(OSError):
        H.day_file(Session(Answer(403, b"")), "NSE", date(2026, 12, 24))


def test_us_series():
    asked = []

    def get(query):
        asked.append(query)
        return {"query_execution_status": "Success", "rows": [
            {"date": "2026-12-22", "iv_current": "0.2141", "hv_current": "0.2055"},
            {"date": "2026-12-23", "iv_current": None, "hv_current": "0.2051"},
            {"date": "2026-12-24", "iv_current": "0.2005", "hv_current": None}]}
    reply = H.us(" brk-b", "2025-12-28", get)
    assert reply["symbol"] == "BRK-B"  # as it was asked for; the dataset writes it with a dot
    assert reply["rows"] == [["2026-12-22", 0.2141, 0.2055], ["2026-12-24", 0.2005, None]]
    assert "act_symbol = 'BRK.B' AND date >= '2025-12-28'" in asked[0]


def test_us_failures():
    assert H.us("AAPL' OR 1=1", "2025-12-28", None)["status"] == "bad_symbol"
    assert H.us("^SPX", "2025-12-28", None)["status"] == "bad_symbol"
    assert H.us("ZZZZ", "2025-12-28", lambda q: {"query_execution_status": "Success", "rows": []})["status"] == "no_data"
    late = H.us("AAPL", "2025-12-28", lambda q: {"query_execution_status": "Timeout",
                                                 "query_execution_message": "query timed out"})
    assert late["status"] == "feed_unavailable" and "query timed out" in late["message"]

    def refuse(query):
        raise OSError("HTTP 503")
    assert "HTTP 503" in H.us("AAPL", "2025-12-28", refuse)["message"]

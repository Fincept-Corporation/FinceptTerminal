"""Every share and fund an exchange lists, with its local name, from the exchange's own list.

    python exchange_listings.py venues         the venues, their sources and which columns each one fills (no network)
    python exchange_listings.py list <VENUE>   {"ok", "venue", "as_of", "columns", "rows", "count", "notes", ...}

Symbols are Yahoo Finance's (600519.SS, 0700.HK, 2330.TW). A lot, price step, ISIN, sector, stamp duty or short-selling
mark that the list does not state is null or "": nothing is filled in. Derivative warrants, bonds and structured products
are left out. Failures: {"ok": false, "status", "message"} with status not_available, unknown_venue, source_down or
unreadable.

Sources: Shanghai, Shenzhen, Hong Kong, Taiwan, Taipei, Moscow (ISS), Istanbul, Singapore, Sydney, Euronext and Xetra
publish these lists themselves, live or once per trading day. Korea: the exchange's KIND site (companies, industry) and
the daily instrument file of Korea Investment & Securities (funds, preferred shares, lots, ISINs). Answers are kept for
20 hours; when a source is down, the last answer is returned with "stale": true and its own date.
"""
from __future__ import annotations

import csv
import html
import io
import json
import re
import sys
import threading
import time
import unicodedata
import zipfile
from datetime import datetime, timedelta, timezone
from urllib.parse import urlsplit
from zoneinfo import ZoneInfo

import requests

import fincept_connector as fc
import fincept_json
import fincept_paths
import source_terms

COLUMNS = ["symbol", "code", "name", "name_local", "kind", "lot", "step", "isin", "currency", "sector", "stamp", "short"]

_KEEP_S = 20 * 3600
_TIMEOUT_S = 12
_DOWNLOAD_S = 30    # a whole download; Shenzhen's file needs 12 to 24 s from outside China
_GAP_S = 0.5        # between two requests to the same host

_session = fc.http_session()
_turns = {}
_turns_lock = threading.Lock()


# ── Reading ───────────────────────────────────────────────────────────────────────────────

def _fetch(url):
    """The body of `url`, at most two requests a second per host."""
    host = urlsplit(url).netloc
    with _turns_lock:
        at = max(time.monotonic(), _turns.get(host, 0.0))
        _turns[host] = at + _GAP_S
    time.sleep(max(0.0, at - time.monotonic()))
    parts, end = [], time.monotonic() + _DOWNLOAD_S
    with _session.get(url, timeout=_TIMEOUT_S, stream=True) as r:
        r.raise_for_status()
        for chunk in r.iter_content(1 << 16):
            parts.append(chunk)
            if time.monotonic() > end:
                raise requests.exceptions.ReadTimeout("the download took too long")
    return b"".join(parts)


def _fetch_all(urls, optional=()):
    """{name: body}, asked in parallel. A failed request in `optional` gives None, any other one raises."""
    def one(item):
        name, url = item
        try:
            return _fetch(url)
        except requests.exceptions.RequestException:
            if name not in optional:
                raise
            return None

    return fc.parallel_map(one, {name: (name, url) for name, url in urls.items()})


def _text(value):
    """Full-width letters made plain, white space collapsed."""
    return " ".join(unicodedata.normalize("NFKC", str(value or "")).split())


def _han(value):
    """_text() of a Chinese name; the exchanges pad short ones with spaces."""
    return re.sub(r"(?<=[^\x00-\x7f]) | (?=[^\x00-\x7f])", "", _text(value))


def _whole(value):
    text = str(value or "").replace(",", "").strip()
    return int(text) or None if text.isdigit() else None


def _row(symbol, code, kind, name="", name_local="", lot=None, step=None, isin="", currency="", sector="", stamp=None,
         short=None):
    return [symbol, code, name, name_local, kind, lot, step, isin, currency, sector, stamp, short]


_XL_ROW = re.compile(r"<(?:\w+:)?row\b[^>]*>(.*?)</(?:\w+:)?row>", re.S)
_XL_CELL = re.compile(r'<(?:\w+:)?c r="([A-Z]+)\d+"([^>]*?)(?:/>|>(.*?)</(?:\w+:)?c>)', re.S)
_XL_VALUE = re.compile(r"<(?:\w+:)?(?:v|t)\b[^>]*>([^<]*)<")


def _xlsx(content):
    """([{column letter: text}], creation time or "") of the first sheet. Reads the XML directly: Hong Kong's two
    workbooks of 17,000 rows take openpyxl over six seconds."""
    with zipfile.ZipFile(io.BytesIO(content)) as z:
        sheet = z.read("xl/worksheets/sheet1.xml").decode("utf-8")
        names = z.namelist()
        shared = z.read("xl/sharedStrings.xml").decode("utf-8") if "xl/sharedStrings.xml" in names else ""
        core = z.read("docProps/core.xml").decode("utf-8") if "docProps/core.xml" in names else ""
    strings = ["".join(_XL_VALUE.findall(s)) for s in re.findall(r"<(?:\w+:)?si>(.*?)</(?:\w+:)?si>", shared, re.S)]
    rows = []
    for body in _XL_ROW.findall(sheet):
        row = {}
        for column, attributes, inner in _XL_CELL.findall(body):
            value = "".join(_XL_VALUE.findall(inner))
            if value:
                value = strings[int(value)] if 't="s"' in attributes else value
                row[column] = html.unescape(value).strip()
        rows.append(row)
    created = re.search(r"created[^>]*>([^<]+)<", core)
    return rows, created[1] if created else ""


def _sheet_table(rows, first_header):
    """[{header: text}] below the row whose column A is `first_header`."""
    at = next((i for i, r in enumerate(rows) if r.get("A") == first_header), None)
    if at is None:
        raise ValueError(f"no column {first_header}")
    head = {column: "".join(name.split()) for column, name in rows[at].items()}
    return [{name: r.get(column, "") for column, name in head.items()} for r in rows[at + 1:]]


def _csv(content, delimiter=","):
    return list(csv.reader(io.StringIO(content.decode("utf-8-sig")), delimiter=delimiter))


def _html_rows(text):
    """The cells of every table row. Taiwan's page leaves some cells unclosed."""
    return [[html.unescape(re.sub(r"<[^>]+>", "", c)).strip()
             for c in re.findall(r"<td[^>]*>(.*?)(?=<td|</td>|$)", tr, re.S | re.I)]
            for tr in re.findall(r"<tr[^>]*>(.*?)</tr>", text, re.S | re.I)]


def _today(zone):
    return datetime.now(ZoneInfo(zone)).date()


# ── China ─────────────────────────────────────────────────────────────────────────────────

_SSE = "https://yunhq.sse.com.cn:32042/v1/sh1/list/exchange/{}?select=code,name,cpxxsubtype,cpxxextendname&begin=0&end=9000"
_CONNECT = ("https://www.hkex.com.hk/-/media/HKEX-Market/Mutual-Market/Stock-Connect/Eligible-Stocks/"
            "View-All-Eligible-Securities/SSE_Securities.csv")
_SSE_KINDS = {"ASH": "share", "BSH": "share", "KSH": "share", "EBS": "fund", "LOF": "fund", "RET": "reit"}


def _connect_names(content):
    """{code: English name} of Hong Kong's list of the Shanghai securities it trades."""
    rows = csv.reader(io.StringIO(content.decode("utf-16", "replace")), delimiter="\t")
    return {r[1].strip(): _text(r[3]) for r in rows if len(r) > 3 and r[1].strip().isdigit()}


def _sse():
    wanted = {"shares": _SSE.format("equity"), "funds": _SSE.format("fwr"), "english": _CONNECT}
    if source_terms.refusal("hkex"):
        del wanted["english"]
    got = _fetch_all(wanted, optional=("english",))
    shares, funds = json.loads(got["shares"]), json.loads(got["funds"])
    english = _connect_names(got["english"]) if got.get("english") else {}
    notes = ["English names come from Hong Kong's Stock Connect list; securities outside it have none." if english
             else "The names are Chinese; the exchange's list has no English ones."]
    rows = []
    for code, short_name, subtype, long_name in shares["list"] + funds["list"]:
        kind = _SSE_KINDS.get(subtype)
        if kind:
            rows.append(_row(code + ".SS", code, kind, english.get(code, ""),
                             _han(short_name if kind == "share" else long_name or short_name),
                             currency="USD" if subtype == "BSH" else "CNY"))
    day = str(shares["date"])
    return rows, f"{day[:4]}-{day[4:6]}-{day[6:]}", notes


_SZSE = "https://{}.szse.cn/api/report/ShowReport?SHOWTYPE=xlsx&CATALOGID={}&TABKEY={}"


def _szse():
    got = _fetch_all({"a": _SZSE.format("www", "1110", "tab1"), "b": _SZSE.format("www", "1110", "tab2"),
                      "funds": _SZSE.format("fund", "1000_lf", "tab1")})
    rows = []
    a_rows, created = _xlsx(got["a"])
    for letter, sheet, currency in (("A", a_rows, "CNY"), ("B", _xlsx(got["b"])[0], "HKD")):
        for r in _sheet_table(sheet, "板块"):
            code = r[letter + "股代码"]
            if code:
                rows.append(_row(code + ".SZ", code, "share", _text(r["英文名称"]), _han(r[letter + "股简称"]),
                                 currency=currency, sector=re.sub(r"^[A-Z] ", "", _text(r["所属行业"]))))
    for r in _sheet_table(_xlsx(got["funds"])[0], "基金代码"):
        rows.append(_row(r["基金代码"] + ".SZ", r["基金代码"], "fund", name_local=_han(r["基金简称"]), currency="CNY"))
    # The workbook is written when it is asked for; its only date is its creation time (UTC)
    day = datetime.strptime(created, "%Y-%m-%dT%H:%M:%SZ") + timedelta(hours=8)
    return rows, day.date().isoformat(), ["The exchange's fund list does not contain its REITs, and funds have no English name."]


# ── Hong Kong ─────────────────────────────────────────────────────────────────────────────

_HKEX = "https://www.hkex.com.hk/{}/services/trading/securities/securitieslists/ListOfSecurities{}.xlsx"
_HK_KINDS = {"Equity": "share", "Exchange Traded Products": "fund", "Real Estate Investment Trusts": "reit",
             "Equity Warrants (Main Board)": "warrant", "Equity Warrants (GEM)": "warrant"}


def _hkex():
    got = _fetch_all({"en": _HKEX.format("eng", ""), "zh": _HKEX.format("chi", "_c")}, optional=("zh",))
    sheet, _ = _xlsx(got["en"])
    day = re.search(r"(\d\d)/(\d\d)/(\d{4})", sheet[1]["A"])
    notes, chinese = [], {}
    if got["zh"]:
        chinese = {r["A"]: _han(r.get("B")) for r in _xlsx(got["zh"])[0] if r.get("A", "").isdigit()}
    else:
        notes.append("The Chinese names could not be read this time.")
    rows, left_out = [], {}
    for r in _sheet_table(sheet, "Stock Code"):
        code, category = r["StockCode"], r["Category"]
        if not code.isdigit():
            continue
        kind = "receipt" if r["Sub-Category"] == "Depositary Receipts" else _HK_KINDS.get(category)
        if not kind:
            left_out[category] = left_out.get(category, 0) + 1
            continue
        number = code.lstrip("0")
        rows.append(_row(number.zfill(4) + ".HK", number, kind, _text(r["NameofSecurities"]), chinese.get(code, ""),
                         _whole(r["BoardLot"]), None, r["ISIN"],
                         {"RMB": "CNY"}.get(r["TradingCurrency"], r["TradingCurrency"]),
                         stamp=int(r["SubjecttoStampDuty"] == "Y"), short=int(r["ShortsellEligible"] == "Y")))
    notes.append("Left out: " + ", ".join(f"{n} {name}" for name, n in left_out.items()) + ".")
    return rows, f"{day[3]}-{day[2]}-{day[1]}", notes


# ── Taiwan ────────────────────────────────────────────────────────────────────────────────

_ISIN_TW = ("https://isin.twse.com.tw/isin/e_class_main.jsp?owncode=&stockname=&isincode=&market={}&issuetype={}"
            "&industry_code=&Page=1&chklike=Y")
_TW_NAMES = {"TWSE": "https://openapi.twse.com.tw/v1/exchangeReport/STOCK_DAY_ALL",
             "TPEX": "https://www.tpex.org.tw/openapi/v1/tpex_mainboard_quotes"}
# (market, type) of the ISIN register -> kind. "C" is the Taiwan Innovation Board.
_TW_SETS = {"TWSE": {("1", "1"): "share", ("C", "C"): "share", ("1", "A"): "preferred", ("1", "I"): "fund",
                     ("1", "J"): "receipt", ("1", "N"): "reit"},
            "TPEX": {("2", "4"): "share", ("2", "A"): "preferred", ("2", "3"): "fund"}}


def _roc_date(text):
    """"1151228" (year 115 of the Republic of China) -> "2026-12-28"."""
    return f"{int(text[:-4]) + 1911}-{text[-4:-2]}-{text[-2:]}"


def _taiwan(venue, suffix):
    got = _fetch_all({**{key: _ISIN_TW.format(*key) for key in _TW_SETS[venue]}, "names": _TW_NAMES[venue]},
                     optional=("names",))
    notes, chinese, day = ["Left out: warrants, exchange-traded notes and bonds."], {}, _today("Asia/Taipei").isoformat()
    if got["names"]:
        quotes = json.loads(got["names"])
        chinese = {q.get("Code") or q.get("SecuritiesCompanyCode"): _han(q.get("Name") or q.get("CompanyName"))
                   for q in quotes}
        day = _roc_date(quotes[0]["Date"])
    else:
        notes.append("The Chinese names could not be read this time.")
    rows = []
    for key, kind in _TW_SETS[venue].items():
        for r in _html_rows(got[key].decode("cp950", "replace")):
            if len(r) < 9 or not re.fullmatch(r"[A-Z]{2}\w{10}", r[1]):
                continue
            # Funds quoted in US dollars or yuan have a code that ends in K or C
            foreign = kind == "fund" and r[2][-1] in "KC"
            rows.append(_row(r[2] + suffix, r[2], kind, _text(r[3]), chinese.get(r[2], ""), isin=r[1],
                             currency="" if foreign else "TWD", sector=_text(r[6])))
    return rows, day, notes


# ── Korea ─────────────────────────────────────────────────────────────────────────────────

_KIND = "https://kind.krx.co.kr/corpgeneral/corpList.do?method=download&searchType=13"
_KIS = "https://new.real.download.dws.co.kr/common/master/{}_code.mst.zip"
# market -> suffix, length of the fixed part of a line, where the lot and the preferred-share mark are in it
_KR_MARKETS = {"kospi": (".KS", 227, 50, 158), "kosdaq": (".KQ", 221, 45, 153)}
_KR_KINDS = {"ST": "share", "FS": "share", "EF": "fund", "FE": "fund", "MF": "fund", "IF": "fund", "SC": "fund",
             "RT": "reit", "DR": "receipt", "SW": "warrant", "SR": "warrant"}
_KR_LEFT_OUT = {"EN": "exchange-traded notes", "BC": "fund certificates", "EW": "derivative warrants"}


def _kis_lines(content, market):
    """(code, isin, name, group, lot, preferred) for each line of one instrument file, and the day it was written."""
    _, tail, lot_at, preferred_at = _KR_MARKETS[market]
    with zipfile.ZipFile(io.BytesIO(content)) as z:
        info = z.infolist()[0]
        text = z.read(info).decode("cp949")
    lines = []
    for line in text.splitlines():
        head, fixed = line[:-tail], line[-tail:]
        if len(head) > 21:
            lines.append((head[:9].strip(), head[9:21].strip(), _text(head[21:]), fixed[:2],
                          _whole(fixed[lot_at:lot_at + 5]), fixed[preferred_at] in "12"))
    return lines, "%04d-%02d-%02d" % info.date_time[:3]


def _krx():
    got = _fetch_all({"kospi": _KIS.format("kospi"), "kosdaq": _KIS.format("kosdaq"), "companies": _KIND},
                     optional=("companies",))
    notes, industry = ["The list has no English names."], {}
    if got["companies"]:
        companies = [r for r in _html_rows(got["companies"].decode("cp949", "replace")) if len(r) == 10]
        industry = {r[2]: _text(r[3]) for r in companies}
        notes.append(f"Left out: {sum(r[1] == '코넥스' for r in companies)} KONEX companies.")
    else:
        notes.append("The industries could not be read this time.")
    rows, left_out, days = [], {}, []
    for market, (suffix, *_) in _KR_MARKETS.items():
        lines, day = _kis_lines(got[market], market)
        days.append(day)
        for code, isin, name, group, lot, preferred in lines:
            kind = _KR_KINDS.get(group)
            if not kind:
                what = _KR_LEFT_OUT.get(group, "other securities")
                left_out[what] = left_out.get(what, 0) + 1
                continue
            rows.append(_row(code + suffix, code, "preferred" if preferred and kind == "share" else kind,
                             name_local=name, lot=lot, isin=isin, currency="KRW", sector=industry.get(code, "")))
    notes.append("Left out: " + ", ".join(f"{n} {what}" for what, n in left_out.items()) + ".")
    return rows, min(days), notes


# ── Moscow, Istanbul ──────────────────────────────────────────────────────────────────────

_MOEX_KINDS = {"1": "share", "2": "preferred", "D": "receipt", "9": "fund", "A": "fund", "B": "fund", "J": "fund"}


def _moex():
    import local_prices  # knows the exchange's certificate

    answer = local_prices.moex_get("engines/stock/markets/shares/boards/TQBR/securities.json", lang="ru",
                                   iss__only="securities")
    rows = [_row(s["SECID"] + ".ME", s["SECID"], _MOEX_KINDS.get(s["SECTYPE"], "other"), _text(s["LATNAME"]),
                 _text(s["SHORTNAME"]), s["LOTSIZE"], s["MINSTEP"], s["ISIN"] or "",
                 {"SUR": "RUB"}.get(s["CURRENCYID"], s["CURRENCYID"] or ""))
            for s in local_prices.table(answer, "securities")]
    return rows, _today("Europe/Moscow").isoformat(), ["Main board (TQBR), which also holds the funds."]


_BIST = "https://www.borsaistanbul.com/data/thb/{0:%Y}/{0:%m}/thb{0:%Y%m%d}1.zip"
_BIST_KINDS = {"EQT": "share", "ETF": "fund", "GMF": "fund", "GSF": "fund", "GMS": "other", "EMS": "other"}


def _istanbul():
    day = _today("Europe/Istanbul")
    for _ in range(9):  # over the longest holidays; the file of a day appears in the evening
        if day.weekday() < 5:
            try:
                content = _fetch(_BIST.format(day))
                break
            except requests.exceptions.HTTPError as e:
                if e.response.status_code != 404:
                    raise
        day -= timedelta(days=1)
    else:
        raise ValueError("no daily bulletin in the last nine days")
    with zipfile.ZipFile(io.BytesIO(content)) as z:
        table = _csv(z.read(z.namelist()[0]), ";")
    head = {name: i for i, name in enumerate(table[1])}
    code_at, name_at, group_at = head["INSTRUMENT SERIES CODE"], head["INSTRUMENT NAME"], head["INSTRUMENT GROUP"]
    rows, warrants = [], 0
    for r in table[2:]:
        if len(r) <= group_at:
            continue
        kind, code = _BIST_KINDS.get(r[group_at]), r[code_at].rsplit(".", 1)[0]
        warrants += r[group_at] in ("ECW", "EPW", "XCR")
        if kind:
            rows.append(_row(code + ".IS", code, kind, _text(r[name_at])))
    return rows, table[2][0], ["Names are in capitals without Turkish letters (TURK HAVA YOLLARI), as the bulletin has them.",
                               f"Left out: {warrants} derivative warrants and certificates."]


# ── Singapore, Sydney, Europe ─────────────────────────────────────────────────────────────

_SGX = "https://api.sgx.com/securities/v1.1?excludetypes=bonds&params=nc,n,type"
_SGX_KINDS = {"stocks": "share", "etfs": "fund", "liprod": "fund", "reits": "reit", "adrs": "receipt",
              "companywarrants": "warrant", "businesstrusts": "other", "others": "other"}


def _sgx():
    prices = json.loads(_fetch(_SGX))["data"]["prices"]
    rows = [_row(p["nc"] + ".SI", p["nc"], _SGX_KINDS[p["type"]], _text(p["n"]))
            for p in prices if p["nc"] and p["type"] in _SGX_KINDS]
    day = max(p["trading_time"] for p in prices if p.get("trading_time"))
    return rows, f"{day[:4]}-{day[4:6]}-{day[6:8]}", [
        f"Left out: {len(prices) - len(rows)} structured warrants and certificates.",
        "The list does not state currencies; some codes trade in US dollars. Business trusts have the kind \"other\"."]


_ASX = "https://www.asx.com.au/asx/research/ASXListedCompanies.csv"


def _asx():
    table = _csv(_fetch(_ASX))
    day = re.search(r"as at \w{3} (\w{3} \d+) .* (\d{4})", table[0][0])
    if table[2] != ["Company name", "ASX code", "GICS industry group"]:
        raise ValueError("other columns than before")
    rows = []
    for name, code, group in (r for r in table[3:] if len(r) == 3):
        kind = "share"
        if group == "Not Applic":
            kind, group = "fund" if re.search(r"\bETF\b", name) else "other", ""
        elif "(REITs)" in group:
            kind = "reit"
        rows.append(_row(code + ".AX", code, kind, _text(name), currency="AUD", sector=group))
    return rows, datetime.strptime(f"{day[1]} {day[2]}", "%b %d %Y").date().isoformat(), [
        "Only issuers that the exchange counts as companies: most exchange-traded funds are not in this list.",
        "The kind \"other\" holds investment companies and trusts to which the list gives no industry."]


_EURONEXT = "https://live.euronext.com/en/pd_es/data/stocks/download?mics={}"


def _euronext(mics, suffix, note):
    table = _csv(_fetch(_EURONEXT.format(mics)), ";")
    head = {name: i for i, name in enumerate(table[0])}
    rows = [_row(r[head["Symbol"]] + suffix, r[head["Symbol"]], "share", _text(r[head["Name"]]), isin=r[head["ISIN"]],
                 currency=r[head["Currency"]])
            for r in table[1:] if len(r) > 5 and r[head["Symbol"]] not in ("", "-")]
    return rows, datetime.strptime(table[2][0], "%d %b %Y").date().isoformat(), [note, "Shares only: this list has no funds."]


_XETRA = ("https://www.cashmarket.deutsche-boerse.com/resource/blob/1528/813e7057cf8c671034ab2acc0ca514a1/data/"
          "t7-xetr-allTradableInstruments.csv")


def _xetra():
    table = _csv(_fetch(_XETRA), ";")
    head = {name: i for i, name in enumerate(table[2])}
    kinds = {"CS": "share", "ETF": "fund"}
    rows, left_out = [], 0
    for r in table[3:]:
        kind = kinds.get(r[head["Instrument Type"]])
        left_out += not kind
        if kind and r[head["Mnemonic"]] and r[head["Instrument Status"]] == "Active":
            code = r[head["Mnemonic"]]
            rows.append(_row(code + ".DE", code, kind, _text(r[head["Instrument"]]),
                             lot=_whole(r[head["Minimum Order Quantity"]]), isin=r[head["ISIN"]],
                             currency=r[head["Currency"]]))
    return rows, datetime.strptime(table[1][1], "%d.%m.%Y").date().isoformat(), [
        f"Left out: {left_out} exchange-traded notes and commodities.",
        "The price step depends on the price, so there is none per share. Preferred shares have the kind \"share\"."]


# ── Venues ────────────────────────────────────────────────────────────────────────────────

# venue -> reader, fewest rows a complete answer has, source, address, delay, columns that are filled besides
# symbol, code and kind
VENUES = {
    "SSE": (_sse, 3000, "Shanghai Stock Exchange", "https://yunhq.sse.com.cn:32042/", "live",
            "name name_local currency"),
    "SZSE": (_szse, 3500, "Shenzhen Stock Exchange", "https://www.szse.cn/market/product/stock/list/index.html", "live",
             "name name_local currency sector"),
    "HKEX": (_hkex, 2800, "HKEX List of Securities", _HKEX.format("eng", ""), "updated every trading day",
             "name name_local lot isin currency stamp short"),
    "TWSE": (lambda: _taiwan("TWSE", ".TW"), 1200, "Taiwan Stock Exchange", "https://isin.twse.com.tw/isin/class_i.jsp?kind=1",
             "updated every trading day", "name name_local isin currency sector"),
    "TPEX": (lambda: _taiwan("TPEX", ".TWO"), 900, "Taipei Exchange", "https://www.tpex.org.tw/openapi/",
             "updated every trading day", "name name_local isin currency sector"),
    "KRX": (_krx, 3500, "KRX KIND; Korea Investment & Securities instrument files", _KIND, "updated every trading day",
            "name_local lot isin currency sector"),
    "MOEX": (_moex, 400, "Moscow Exchange ISS", "https://iss.moex.com/iss/engines/stock/markets/shares/boards/TQBR/securities", "live",
             "name name_local lot step isin currency"),
    "ISTANBUL": (_istanbul, 500, "Borsa Istanbul daily bulletin", "https://www.borsaistanbul.com/",
                 "every trading day in the evening", "name"),
    "SGX": (_sgx, 600, "Singapore Exchange", "https://api.sgx.com/securities/v1.1", "live", "name"),
    "ASX": (_asx, 1700, "ASX listed companies", _ASX, "updated every day", "name currency sector"),
    "XETRA": (_xetra, 4000, "Deutsche Boerse, all tradable instruments", _XETRA, "updated every trading day",
              "name lot isin currency"),
    "PARIS": (lambda: _euronext("XPAR,ALXP,XMLI", ".PA", "Euronext Paris, Growth and Access."), 600, "Euronext",
              "https://live.euronext.com/en/products/equities/list", "live", "name isin currency"),
    "MILAN": (lambda: _euronext("MTAA,EXGM", ".MI", "Euronext Milan and Growth; foreign shares of the Global Equity "
                                                    "Market are left out."), 350, "Euronext",
              "https://live.euronext.com/en/products/equities/list", "live", "name isin currency"),
}
_REFUSES = "The website of {} refuses programs, and no other official or openly licensed list is connected."
NOT_AVAILABLE = {
    "IDX": _REFUSES.format("the Indonesia Stock Exchange"),
    "HOSE": _REFUSES.format("the Ho Chi Minh Stock Exchange"),
    "UPCOM": "No list of the UPCoM market is connected yet.",
    "MYX": _REFUSES.format("Bursa Malaysia"),
    "TSX": _REFUSES.format("the Toronto Stock Exchange"),
    "TSXV": _REFUSES.format("the TSX Venture Exchange"),
    "BJSE": _REFUSES.format("the Beijing Stock Exchange"),
    "BME": "The data service of the Spanish exchange does not allow programs (robots.txt).",
    "B3": "The list of the Brazilian exchange is not connected: its terms ask for permission before commercial use.",
    "LSE": "The list of the London Stock Exchange is not connected yet.",
    **{venue: source_terms.refusal(owner) for venue, owner in
       (("HKEX", "hkex"), ("ASX", "asx"), ("PARIS", "euronext"), ("MILAN", "euronext")) if source_terms.refusal(owner)},
}


def venues():
    listed = [{"venue": v, "available": True, "source": source, "source_url": url, "delay": delay,
               "columns": ["symbol", "code", "kind"] + columns.split()}
              for v, (_, _, source, url, delay, columns) in VENUES.items() if v not in NOT_AVAILABLE]
    return {"ok": True, "venues": listed + [{"venue": v, "available": False, "status": "not_available", "message": m}
                                            for v, m in NOT_AVAILABLE.items()]}


def _failed(venue, status, message):
    return {"ok": False, "venue": venue, "status": status, "message": message}


def _kept(path):
    """(the answer in the cache, its age in seconds), or (None, None)."""
    try:
        answer = json.loads(path.read_text(encoding="utf-8"))
        at = datetime.strptime(answer["fetched_at"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
        return answer, (datetime.now(timezone.utc) - at).total_seconds()
    except (OSError, ValueError, KeyError, TypeError):
        return None, None


def list_venue(venue):
    venue = venue.strip().upper()
    if venue in NOT_AVAILABLE:
        return _failed(venue, "not_available", NOT_AVAILABLE[venue])
    if venue not in VENUES:
        return _failed(venue, "unknown_venue", f"There is no venue {venue}; the command \"venues\" shows them.")
    read, fewest, source, url, delay, _ = VENUES[venue]
    path = fincept_paths.cache_file("exchange_listings", venue + ".json")
    kept, age = _kept(path)
    if kept and 0 <= age < _KEEP_S:
        return kept
    try:
        found, as_of, notes = read()
        rows = list({r[0]: r for r in found}.values())
        if len(rows) < fewest:
            raise ValueError(f"only {len(rows)} securities")
    except requests.exceptions.RequestException as e:
        failure = _failed(venue, "source_down", fc.request_error(source, e))
    except (ValueError, LookupError, TypeError, AttributeError, zipfile.BadZipFile) as e:
        failure = _failed(venue, "unreadable", f"The list of {source} could not be read: {type(e).__name__}: {e}")
    else:
        answer = {"ok": True, "venue": venue, "as_of": as_of,
                  "fetched_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "source": source,
                  "source_url": url, "delay": delay, "columns": COLUMNS, "rows": rows, "count": len(rows),
                  "notes": notes}
        try:
            fincept_paths.atomic_write_text(path, fincept_json.dumps(answer, separators=(",", ":")))
        except OSError:
            pass  # a full disk costs the cache, not the answer
        return answer
    if kept:
        return {**kept, "stale": True, "notes": kept["notes"] + ["This is an older list: " + failure["message"]]}
    return failure


def main(argv):
    if argv[1:] == ["venues"]:
        return venues()
    if len(argv) == 3 and argv[1] == "list":
        return list_venue(argv[2])
    return {"ok": False, "status": "bad_command", "message": "Use: venues, or list <VENUE>."}


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    fincept_json.emit(main(sys.argv), separators=(",", ":"))

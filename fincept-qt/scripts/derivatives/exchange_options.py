"""Listed options and futures outside the US and India, from the exchanges' own free data (no API key).

Commands (one JSON object on stdout, exit code 0 for every handled outcome):

  exchange_options.py underlyings <ISO2>
      {"ok": true, "country", "source", "as_of", "rows": [{"symbol", "name", "kind": index|share|etf|commodity|currency,
       "root", "currency", "multiplier", "style", "source", "delay"}, ...], "missing": [...]}
  exchange_options.py chain <SYMBOL> [--expiry YYYY-MM-DD] [--max-expiries N]
      <SYMBOL> in Yahoo Finance form (^TWII, 2330.TW, 510300.SS, SBER.ME, SAP.DE ...) or an exchange root (TXO, ODAX).
      The answer of deriv_market.py `chain`, plus "country", "root", "as_of", "delay", "multiplier", "style",
      "missing" and "settle": the settlement price of each row (null = none), in the order of "rows".
      The column "last" is the last trade of the day; without one it holds the settlement price ("notes" says so).
      Eurex and Moscow need one request per expiry: at most N of them (default 6), see "partial".
  exchange_options.py futures <ISO2>
      {"ok": true, "country", "rows": [{"root", "name", "contract", "expiry", "last", "settle", "change", "volume",
       "open_interest", "currency", "multiplier", "as_of", "delay"}, ...], "missing": [...]}, near months
  exchange_options.py sources
      What serves which country (no network).

  failure: {"ok": false, "status": "no_options"|"feed_unavailable"|"bad_symbol"|"bad_request"|"not_available",
            "message": "<plain sentence>"}

Sources:
  TW  TAIFEX OpenAPI, Open Government Data Licence; end of day. Prices of the underlyings: TWSE OpenAPI.
  CN  Shanghai Stock Exchange (ETF options, quotes of the day), CFFEX (index options and futures) and SHFE / INE
      (commodity futures), end of day. All reachable from mainland China.
  RU  Moscow Exchange ISS, 15 minutes late.
  DE, FR, IT, ES, GB   Eurex market statistics, end of day. Prices of the British underlyings: Yahoo Finance.
  TR  Borsa Istanbul derivatives bulletin (VIOP), end of day. Prices of the underlyings: Yahoo Finance.
  VN  Hanoi Stock Exchange (futures only; Vietnam lists no options), end of day.
The other countries: see NOT_AVAILABLE.
"""

import csv
import io
import json
import os
import re
import sys
import threading
import time
from datetime import date, datetime, timedelta
from zoneinfo import ZoneInfo

_HERE = os.path.dirname(os.path.abspath(__file__))
for _folder in (_HERE, os.path.join(_HERE, "..")):
    if os.path.abspath(_folder) not in sys.path:
        sys.path.append(os.path.abspath(_folder))
import fincept_connector as fc
import fincept_paths
from deriv_market import CHAIN_COLUMNS, emit, fail, now_utc_iso, num, whole

GAP_S = 0.5       # between two requests to one host
TIMEOUT = (5, 12)  # some hosts publish an address that never answers: go on to the next one quickly
MAX_EXPIRIES = 6
NEAR_MONTHS = 4
OLDEST_DAYS = 12  # the longest exchange holiday (Chinese New Year)
SETTLE_NOTE = "Without a trade that day, the last price is the exchange's settlement price."

COUNTRIES = {
    "TW": ("TAIFEX", "Asia/Taipei"), "CN": ("Shanghai Stock Exchange, CFFEX, SHFE", "Asia/Shanghai"),
    "RU": ("Moscow Exchange", "Europe/Moscow"), "DE": ("Eurex", "Europe/Berlin"), "FR": ("Eurex", "Europe/Berlin"),
    "IT": ("Eurex", "Europe/Berlin"), "ES": ("Eurex", "Europe/Berlin"), "GB": ("Eurex", "Europe/Berlin"),
    "TR": ("Borsa Istanbul", "Europe/Istanbul"), "VN": ("Hanoi Stock Exchange", "Asia/Ho_Chi_Minh"),
}
NOT_AVAILABLE = {
    "HK": "Hong Kong Exchanges (HKEX) publishes daily option and futures reports, but its terms of use do not allow "
          "programs to read them without written permission.",
    "BR": "The Brazilian exchange B3 publishes daily option and futures files, but expressly forbids programs to "
          "collect them.",
    "AU": "The Australian exchange ASX shows option and futures prices on its website, but its terms of use forbid "
          "programs to read them.",
    "CA": "The Montreal Exchange lists Canadian options and futures, but its website refuses programs.",
    "KR": "The Korean exchange KRX lists options and futures, but it refuses programs; the free official data service "
          "of the Korean government needs a personal key and is not connected yet.",
    "SG": "The Singapore Exchange (SGX) lists index futures and options, but it closes its data service to programs.",
    "MY": "Bursa Malaysia lists index and palm oil futures and options, but its website refuses programs.",
    "ID": "The Indonesia Stock Exchange (IDX) lists index and stock futures, but its website refuses programs, and no "
          "other free source is known.",
}
NO_PROGRAMS_HOME = {
    "FR": "CAC 40 options and futures: Euronext forbids programs to read its prices.",
    "IT": "FTSE MIB options and futures: Euronext forbids programs to read its prices.",
    "ES": "IBEX 35 options and futures: BME closes its data service to programs.",
    "GB": "Options and futures of ICE Futures Europe: ICE forbids programs to read its prices.",
}
SUFFIX_COUNTRY = {"TW": "TW", "TWO": "TW", "SS": "CN", "SZ": "CN", "ME": "RU", "DE": "DE", "PA": "FR", "MI": "IT",
                  "MC": "ES", "L": "GB", "IS": "TR", "VN": "VN", "HK": "HK", "SA": "BR", "AX": "AU", "TO": "CA",
                  "V": "CA", "NE": "CA", "KS": "KR", "KQ": "KR", "SI": "SG", "KL": "MY", "JK": "ID"}
HOME_INDEX = {"^HSI": "HK", "^HSCE": "HK", "^BVSP": "BR", "^AXJO": "AU", "^GSPTSE": "CA", "^KS11": "KR", "^KS200": "KR",
              "^STI": "SG", "^KLSE": "MY", "^JKSE": "ID", "^FCHI": "FR", "FTSEMIB.MI": "IT", "^IBEX": "ES"}


class Unavailable(Exception):
    """The source did not deliver; the text is for the user."""


# ── Requests, cache, dates ──────────────────────────────────────────────────

_lock = threading.Lock()
_next_slot = {}
_session = fc.http_session()


def wait_turn(host):
    with _lock:
        at = max(time.monotonic(), _next_slot.get(host, 0))
        _next_slot[host] = at + GAP_S
    time.sleep(max(0, at - time.monotonic()))


def get(url, source, missing_ok=False, **params):
    """The response, or None for a missing file (404) when `missing_ok`."""
    import requests

    wait_turn(url.split("/")[2])
    try:
        r = _session.get(url, params=params or None, timeout=TIMEOUT)
        if missing_ok and r.status_code == 404:
            return None
        r.raise_for_status()
    except requests.exceptions.RequestException as e:
        raise Unavailable(fc.request_error(source, e)) from e
    return r


def get_json(url, source, **params):
    try:
        return json.loads(get(url, source, **params).content.decode("utf-8-sig"))
    except ValueError as e:
        raise Unavailable(f"{source} sent an answer that could not be read.") from e


def cached(name, ttl, fetch):
    """fetch() at most every `ttl` seconds, kept in the terminal's cache folder."""
    path = fincept_paths.cache_file("exchange_options", re.sub(r"[^A-Za-z0-9_.-]", "_", name) + ".json")
    try:
        if 0 <= time.time() - path.stat().st_mtime < ttl:
            return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    value = fetch()
    try:
        fincept_paths.atomic_write_text(path, json.dumps(value))
    except OSError:
        pass
    return value


def local_today(country):
    return datetime.now(ZoneInfo(COUNTRIES[country][1])).date()


def newest_file(country, source, load):
    """load(day) of the newest weekday for which it is not None."""
    day = local_today(country)
    for _ in range(OLDEST_DAYS):
        if day.weekday() < 5:
            found = load(day)
            if found is not None:
                return found
        day -= timedelta(days=1)
    raise Unavailable(f"{source} has no daily file of the last {OLDEST_DAYS} days.")


def nth_weekday(year, month, weekday, n):
    first = date(year, month, 1)
    return first + timedelta(days=(weekday - first.weekday()) % 7 + 7 * (n - 1))


def month_of(yymm):
    return 2000 + int(yymm[:2]), int(yymm[2:4])


def quote(text):
    """A price; None for "-", "null", "" and zero, which the sources write for "no price"."""
    return num(str(text).replace(",", "").strip(), 6) or None


def end_of_day(as_of):
    return f"end of day of {as_of}"


# ── Answers ─────────────────────────────────────────────────────────────────


def record(expiry, strike, call, bid=None, ask=None, last=None, settle=None, vol=None, oi=None, iv=None, delta=None):
    return {"expiry": expiry, "strike": num(strike, 6), "c": 1 if call else 0, "bid": quote(bid), "ask": quote(ask),
            "last": quote(last), "settle": quote(settle), "vol": whole(vol), "oi": whole(oi), "iv": quote(iv),
            "delta": num(delta, 5)}


def chain_answer(country, symbol, contract, records, as_of, quote_time, spot, source, label, delay, expiry=None,
                 notes=(), missing=(), final=True, total=None):
    """`final`: the prices are those after the close, so a contract that expired on `as_of` is over."""
    today = local_today(country).isoformat()
    alive = [r for r in records if r["strike"] and r["expiry"] >= today and (r["expiry"] > as_of or not final)]
    wanted = [r for r in alive if not expiry or r["expiry"] == expiry]
    if not wanted:
        what = f"options of {symbol} that expire on {expiry}" if expiry else f"current options of {symbol}"
        return fail("no_options", f"{label} lists no {what}.", symbol=symbol)
    wanted.sort(key=lambda r: (r["expiry"], r["strike"], r["c"]))
    expirations = sorted({r["expiry"] for r in wanted})
    place = {e: i for i, e in enumerate(expirations)}
    rows, settles = [], []
    for r in wanted:
        rows.append([place[r["expiry"]], r["strike"], r["c"], r["bid"], r["ask"], r["last"] or r["settle"], r["vol"],
                     r["oi"], r["iv"], r["delta"], None, None, None])
        settles.append(r["settle"])
    notes = list(notes)
    if any(r["settle"] and not r["last"] for r in wanted):
        notes.append(SETTLE_NOTE)
    missing = list(missing)
    if not any(r["bid"] or r["ask"] for r in wanted):
        missing.append("bid and ask: the source has none")
    if not spot.get("price"):
        missing.append("price of the underlying: the source has none for that day")
    out = {
        "ok": True, "kind": "chain", "symbol": symbol, "source": source, "source_label": label, "delayed": True,
        "fetched_at": now_utc_iso(), "country": country, "root": contract["root"], "as_of": as_of, "delay": delay,
        "multiplier": contract.get("multiplier"), "style": contract.get("style"),
        "underlying": {"price": None, "bid": None, "ask": None, "prev_close": None, "change": None, "change_pct": None,
                       "currency": contract["currency"], "quote_time": quote_time, "quote_tz": COUNTRIES[country][1],
                       **spot},
        "expirations": expirations, "columns": CHAIN_COLUMNS, "rows": rows, "settle": settles, "count": len(rows),
        "notes": notes, "missing": missing,
    }
    if total and not expiry and len(expirations) < total:
        out["partial"] = {"loaded": len(expirations), "total": total}
    return out


def underlying_row(symbol, name, kind, root, currency, multiplier, style, source, delay):
    return {"symbol": symbol, "name": name, "kind": kind, "root": root, "currency": currency, "multiplier": multiplier,
            "style": style, "source": source, "delay": delay}


def future_row(root, name, contract, expiry, last, settle, change, volume, interest, currency, multiplier, as_of,
               delay):
    return {"root": root, "name": name, "contract": contract, "expiry": expiry, "last": quote(last),
            "settle": quote(settle), "change": num(change, 6), "volume": whole(volume), "open_interest": whole(interest),
            "currency": currency, "multiplier": multiplier, "as_of": as_of, "delay": delay}


def near_months(rows, order):
    """The nearest months of each root, the roots in the given order."""
    out = []
    for root in order:
        out += sorted((r for r in rows if r["root"] == root), key=lambda r: r["expiry"] or r["contract"])[:NEAR_MONTHS]
    return out


def yahoo_close(symbol, as_of):
    """({"price": close of that day}, [note]), both empty without one: the chain is still worth showing."""
    try:
        import fincept_yahoo
        closes = fincept_yahoo.ticker_history(symbol, period="1mo", auto_adjust=False)["Close"]
        price = next((num(v) for t, v in closes.items() if t.date().isoformat() == as_of), None)
    except Exception:  # whatever the library raises, it is only the spot price that is missing
        price = None
    return ({"price": price}, ["The price of the underlying is from Yahoo Finance."]) if price else ({}, [])


# ── Taiwan: TAIFEX ──────────────────────────────────────────────────────────

TAIFEX = "https://openapi.taifex.com.tw/v1/"
TWSE = "https://openapi.twse.com.tw/v1/"
DAY_SESSION = "一般"  # the night session after it belongs to the next trading day
TW_INDEX = {  # root: (symbol, name, multiplier, name of the index at the stock exchange)
    "TXO": ("^TWII", "TAIEX options", 50, "發行量加權股價指數"),
    "TEO": ("TEO", "Electronics sector index options", 1000, "電子工業類指數"),
    "TFO": ("TFO", "Finance sector index options", 1000, "金融保險類指數"),
}
TW_FUTURES = {  # root: (name, currency, multiplier, expires on the third Wednesday)
    "TX": ("TAIEX futures", "TWD", 200, True), "MTX": ("Mini-TAIEX futures", "TWD", 50, True),
    "TMF": ("Micro TAIEX futures", "TWD", 10, True), "TE": ("Electronics sector futures", "TWD", 4000, True),
    "TF": ("Finance sector futures", "TWD", 1000, True), "RHF": ("USD/CNH futures", "CNY", 100000, True),
    "XEF": ("EUR/USD futures", "USD", 20000, True), "XJF": ("USD/JPY futures", "JPY", 20000, True),
    "GDF": ("Gold futures (USD)", "USD", 10, False), "TGF": ("Gold futures (TWD)", "TWD", 100, False),
    "BRF": ("Brent crude oil futures", "TWD", 200, False),
}


def tw_closed_days():
    """The weekdays without a session in the stock exchange's holiday list; its years count from 1911."""
    out = set()
    for h in cached("tw_holidays", 7 * 86400, lambda: get_json(TWSE + "holidaySchedule/holidaySchedule", "TWSE")):
        text = h["Date"]
        if "開始交易" in h["Name"] or "最後交易" in h["Name"]:
            continue  # first and last session around a holiday
        out.add(date(int(text[:-4]) + 1911, int(text[-4:-2]), int(text[-2:])).isoformat())
    return out


def tw_expiry(code, closed):
    """202701 = third Wednesday, 202701W1 = first Wednesday, 202701F1 = first Friday; else the next session."""
    m = re.fullmatch(r"(\d{4})(\d{2})(?:([WF])(\d))?", code.strip())
    if not m:
        return None
    day = nth_weekday(int(m[1]), int(m[2]), 4 if m[3] == "F" else 2, int(m[4] or 3))
    while day.weekday() > 4 or day.isoformat() in closed:
        day += timedelta(days=1)
    return day.isoformat()


def tw_date(text):
    return f"{text[:4]}-{text[4:6]}-{text[6:8]}"


def tw_options():
    """{root: [[code, strike, call, bid, ask, close, settlement, volume, open interest], ...]} of the last session."""
    def load():
        answer = get_json(TAIFEX + "DailyMarketReportOpt", "TAIFEX")
        roots = {}
        for r in answer:
            if r["TradingSession"] == DAY_SESSION:
                roots.setdefault(r["Contract"], []).append(
                    [r["ContractMonth(Week)"], r["StrikePrice"], r["CallPut"] == "買權", r["BestBid"], r["BestAsk"],
                     r["Close"], r["SettlementPrice"], r["Volume"], r["OpenInterest"]])
        if not roots:
            raise Unavailable("TAIFEX sent an empty option report.")
        return {"as_of": tw_date(answer[0]["Date"]), "roots": roots}
    return cached("tw_options", 1800, load)


def tw_stock_options():
    return cached("tw_stocks", 86400, lambda: get_json(TAIFEX + "SSOLists", "TAIFEX"))


def tw_contracts():
    out = {root: {"root": root, "symbol": symbol, "name": f"{name} ({root})", "kind": "index", "currency": "TWD",
                  "multiplier": size, "style": "european"} for root, (symbol, name, size, _) in TW_INDEX.items()}
    for s in tw_stock_options():
        etf = "ETF" in s["Type"]
        out[s["Contract"]] = {
            "root": s["Contract"], "symbol": s["StockCode"] + (".TWO" if "上櫃" in s["Type"] else ".TW"),
            "name": f"{s['StockName']} options ({s['Contract']})", "kind": "etf" if etf else "share", "currency": "TWD",
            "multiplier": None if etf else 2000, "style": "european"}
    return out


def tw_spot(contract, as_of):
    try:
        if contract["kind"] == "index":
            rows = cached("tw_indices", 1800, lambda: get_json(TWSE + "exchangeReport/MI_INDEX", "TWSE"))
            fields, name = ("日期", "指數", "收盤指數"), TW_INDEX[contract["root"]][3]
        else:
            rows = cached("tw_shares", 1800, lambda: get_json(TWSE + "exchangeReport/STOCK_DAY_ALL", "TWSE"))
            fields, name = ("Date", "Code", "ClosingPrice"), contract["symbol"].split(".")[0]
    except Unavailable:
        return {}
    for r in rows:
        if r[fields[1]] == name and int(r[fields[0]]) + 19110000 == int(as_of.replace("-", "")):
            return {"price": quote(r[fields[2]])}
    return {}


def tw_chain(symbol, expiry, _):
    contract = next((c for c in tw_contracts().values() if symbol in (c["symbol"], c["root"])), None)
    data = tw_options()
    if not contract or contract["root"] not in data["roots"]:
        return fail("no_options", f"TAIFEX lists no options on {symbol}.", symbol=symbol)
    closed = tw_closed_days()
    dates = {code: tw_expiry(code, closed) for code in {r[0] for r in data["roots"][contract["root"]]}}
    records = [record(dates[code], strike, call, bid, ask, last, settle, vol, oi)
               for code, strike, call, bid, ask, last, settle, vol, oi in data["roots"][contract["root"]] if dates[code]]
    as_of = data["as_of"]
    return chain_answer("TW", symbol, contract, records, as_of, as_of + "T13:45:00", tw_spot(contract, as_of), "taifex",
                        "TAIFEX (end of day)", end_of_day(as_of), expiry)


def tw_underlyings(_):
    data = tw_options()
    rows = [underlying_row(c["symbol"], c["name"], c["kind"], root, "TWD", c["multiplier"], c["style"], "TAIFEX",
                           end_of_day(data["as_of"])) for root, c in tw_contracts().items() if root in data["roots"]]
    return rows, data["as_of"], ["contract size of the ETF options: not in the source"]


def tw_futures(_):
    def load():
        return [r for r in get_json(TAIFEX + "DailyMarketReportFut", "TAIFEX")
                if r["TradingSession"] == DAY_SESSION and r["Contract"] in TW_FUTURES]
    rows, closed = [], tw_closed_days()
    for r in cached("tw_futures", 1800, load):
        code, as_of = r["ContractMonth(Week)"], tw_date(r["Date"])
        if not re.fullmatch(r"\d{6}", code):
            continue  # weekly contracts and calendar spreads
        name, currency, size, third_wednesday = TW_FUTURES[r["Contract"]]
        rows.append(future_row(r["Contract"], name, f"{code[:4]}-{code[4:]}",
                               tw_expiry(code, closed) if third_wednesday else None, quote(r["Last"]),
                               r["SettlementPrice"], r["Change"], r["Volume"], r["OpenInterest"], currency, size, as_of,
                               end_of_day(as_of)))
    return near_months(rows, TW_FUTURES), ["last trading day of the gold and oil futures: not in the source"]


# ── China: Shanghai Stock Exchange, CFFEX, SHFE, INE ────────────────────────

SSE = "http://yunhq.sse.com.cn:32041/v1/"
CFFEX_FILE = "http://www.cffex.com.cn/sj/hqsj/rtj/{0:%Y%m}/{0:%d}/{0:%Y%m%d}_1.csv"
CN_ETF = {"510050": "SSE 50 ETF", "510300": "CSI 300 ETF", "510500": "CSI 500 ETF", "588000": "STAR 50 ETF (ChinaAMC)",
          "588080": "STAR 50 ETF (E Fund)"}
CN_INDEX = {"IO": ("000300", "CSI 300 index options"), "HO": ("000016", "SSE 50 index options"),
            "MO": ("000852", "CSI 1000 index options")}
CFFEX_FUTURES = {  # root: (name, multiplier, weekday of the last trading day, which one of the month)
    "IF": ("CSI 300 futures", 300, 4, 3), "IH": ("SSE 50 futures", 300, 4, 3), "IC": ("CSI 500 futures", 200, 4, 3),
    "IM": ("CSI 1000 futures", 200, 4, 3), "T": ("10-year government bond futures", 10000, 4, 2),
    "TF": ("5-year government bond futures", 10000, 4, 2), "TS": ("2-year government bond futures", 20000, 4, 2),
    "TL": ("30-year government bond futures", 10000, 4, 2),
}
SHANGHAI_FILES = {"SHFE": "https://www.shfe.com.cn/data/tradedata/future/dailydata/kx{:%Y%m%d}.dat",
                  "INE": "https://www.ine.cn/data/tradedata/future/dailydata/kx{:%Y%m%d}.dat"}
SHANGHAI_FUTURES = {"cu": ("Copper futures", 5), "al": ("Aluminium futures", 5), "zn": ("Zinc futures", 5),
                    "au": ("Gold futures", 1000), "ag": ("Silver futures", 15), "rb": ("Steel rebar futures", 10),
                    "ru": ("Natural rubber futures", 10), "sc": ("Crude oil futures", 1000)}


def sse_list(path, fields):
    """(date, time, rows) of a list of the exchange's quote server."""
    a = get_json(f"{SSE}{path}?select={fields}&begin=0&end=1000", "The Shanghai Stock Exchange")
    day, clock = str(a["date"]), f"{int(a['time']):06d}"
    return f"{day[:4]}-{day[4:6]}-{day[6:]}", f"{clock[:2]}:{clock[2:4]}:{clock[4:]}", a["list"]


def sse_spot(code):
    try:
        day, _, rows = sse_list("sh1/list/self/" + code, "last,prev_close,change,chg_rate")
        last, prev, change, pct = rows[0]
    except (Unavailable, IndexError, ValueError):
        return None, {}
    return day, {"price": num(last), "prev_close": num(prev), "change": num(change), "change_pct": num(pct)}


def sse_records(rows):
    """510300C2701M03600: call, January 2027; it expires on the fourth Wednesday. A letter other than M marks a
    contract that was adjusted for a dividend."""
    out, adjusted = [], 0
    for code, last, strike, interest, volume in rows:
        m = re.fullmatch(r"\d{6}([CP])(\d{4})([A-Z])\d+", code)
        if m:
            adjusted += m[3] != "M"
            expiry = nth_weekday(*month_of(m[2]), 2, 4).isoformat()
            out.append(record(expiry, strike, m[1] == "C", last=last, vol=volume, oi=interest))
    return out, adjusted


def cffex_rows():
    """{"as_of", "rows": [[code, volume, open interest, close, settlement, change, delta], ...]}"""
    def load(day):
        r = get(CFFEX_FILE.format(day), "CFFEX", missing_ok=True)
        text = r.content.decode("gbk", "replace") if r is not None else ""
        if not text.startswith("合约代码"):
            return None  # an error page: no session on that day
        rows = [[c.strip() for c in line] for line in csv.reader(io.StringIO(text)) if len(line) >= 14]
        return {"as_of": day.isoformat(),
                "rows": [[r[0], r[4], r[6], r[8], r[9], r[12], r[13]] for r in rows[1:] if re.match(r"[A-Z]+\d{4}", r[0])]}
    return cached("cn_cffex", 1800, lambda: newest_file("CN", "CFFEX", load))


def cffex_records(rows, root):
    out = []
    for code, volume, interest, close, settle, _, delta in rows:
        m = re.fullmatch(root + r"(\d{4})-([CP])-(\d+)", code)
        if m:
            traded = (whole(volume) or 0) > 0  # without a trade the file repeats an older close
            out.append(record(nth_weekday(*month_of(m[1]), 4, 3).isoformat(), m[3], m[2] == "C",
                              last=close if traded else None, settle=settle, vol=volume, oi=interest, delta=delta))
    return out


def cn_chain(symbol, expiry, _):
    code = symbol.split(".")[0]
    if symbol.endswith(".SS") and code in CN_ETF:
        day, clock, rows = sse_list("sho/list/exchange/" + code, "contractid,last,exepx,open_interest,volume")
        records, adjusted = sse_records(rows)
        contract = {"root": code, "currency": "CNY", "multiplier": 10000, "style": "european"}
        notes = [f"{adjusted} contracts were adjusted for a dividend; their contract size is not 10,000."] * bool(adjusted)
        spot_day, spot = sse_spot(code)
        return chain_answer("CN", symbol, contract, records, day, f"{day}T{clock}", spot if spot_day == day else {},
                            "sse", "Shanghai Stock Exchange", f"exchange website, as of {day} {clock}", expiry, notes,
                            ["settlement prices: not in the source"], final=clock >= "15:00:00")
    root = next((r for r, (index, _) in CN_INDEX.items() if symbol in (r, index + ".SS")), None)
    if not root:
        return fail("no_options", f"No options on {symbol} are available. Options are listed on the Shanghai ETFs "
                                  f"{', '.join(CN_ETF)} and on the indices 000300, 000016 and 000852.", symbol=symbol)
    data = cffex_rows()
    contract = {"root": root, "currency": "CNY", "multiplier": 100, "style": "european"}
    spot_day, spot = sse_spot(CN_INDEX[root][0])
    return chain_answer("CN", symbol, contract, cffex_records(data["rows"], root), data["as_of"],
                        data["as_of"] + "T15:00:00", spot if spot_day == data["as_of"] else {}, "cffex",
                        "CFFEX (end of day)", end_of_day(data["as_of"]), expiry)


def cn_underlyings(_):
    data = cffex_rows()
    rows = [underlying_row(index + ".SS", f"{name} ({root})", "index", root, "CNY", 100, "european", "CFFEX",
                           end_of_day(data["as_of"])) for root, (index, name) in CN_INDEX.items()]
    rows += [underlying_row(code + ".SS", name + " options", "etf", code, "CNY", 10000, "european",
                            "Shanghai Stock Exchange", "exchange website") for code, name in CN_ETF.items()]
    return rows, data["as_of"], ["Shenzhen ETF options: the exchange's list has no prices of the day"]


def shanghai_file(exchange, day):
    r = get(SHANGHAI_FILES[exchange].format(day), exchange, missing_ok=True)
    try:
        return r and r.json().get("o_curinstrument")
    except ValueError:
        return None


def shanghai_rows(instruments, as_of):
    out = []
    for i in instruments or []:
        root, month = i["PRODUCTID"].strip().removesuffix("_f"), str(i["DELIVERYMONTH"]).strip()
        if root in SHANGHAI_FUTURES and re.fullmatch(r"\d{4}", month):
            name, size = SHANGHAI_FUTURES[root]
            out.append(future_row(root, name, "20{}-{}".format(month[:2], month[2:]), None, i["CLOSEPRICE"],
                                  i["SETTLEMENTPRICE"], quote(i["ZD2_CHG"]), i["VOLUME"], i["OPENINTEREST"], "CNY", size,
                                  as_of, end_of_day(as_of)))
    return out


def cn_futures(_):
    data = cffex_rows()
    as_of, rows = data["as_of"], []
    for code, volume, interest, close, settle, change, _ in data["rows"]:
        m = re.fullmatch(r"([A-Z]+)(\d{4})", code)
        if m and m[1] in CFFEX_FUTURES:
            name, size, weekday, n = CFFEX_FUTURES[m[1]]
            year, month = month_of(m[2])
            rows.append(future_row(m[1], name, f"{year}-{month:02d}", nth_weekday(year, month, weekday, n).isoformat(),
                                   close, settle, change, volume, interest, "CNY", size, as_of, end_of_day(as_of)))
    missing = ["Dalian and Guangzhou futures: DCE and GFEX refuse programs", "Zhengzhou futures: CZCE's site checks for "
               "a browser", "last trading day of the commodity futures: not in the source"]

    def load(exchange):
        try:
            return cached(f"cn_{exchange}", 1800, lambda: [as_of, shanghai_file(exchange, date.fromisoformat(as_of))])
        except Unavailable as e:
            return str(e)
    for exchange, part in fc.parallel_map(load, {e: e for e in SHANGHAI_FILES}).items():
        if isinstance(part, list) and part[0] == as_of and part[1]:
            rows += shanghai_rows(part[1], as_of)
        else:
            missing.append(f"{exchange} futures: {part if isinstance(part, str) else 'no file of ' + as_of}")
    return near_months(rows, [*CFFEX_FUTURES, *SHANGHAI_FUTURES]), missing


# ── Russia: Moscow Exchange ─────────────────────────────────────────────────

ISS_OPTIONS = "/statistics/engines/futures/markets/options/assets"
RU_FUTURES = {  # asset: (name, currency of the price)
    "MIX": ("MOEX Russia index futures", "RUB"), "RTS": ("RTS index futures", "points"),
    "MXI": ("MOEX Russia index futures (mini)", "RUB"), "RGBI": ("Government bond index futures", "RUB"),
    "Si": ("USD/RUB futures", "RUB"), "Eu": ("EUR/RUB futures", "RUB"), "CNY": ("CNY/RUB futures", "RUB"),
    "BR": ("Brent crude oil futures", "USD"), "NG": ("Natural gas futures", "USD"), "GOLD": ("Gold futures", "USD"),
    "SILV": ("Silver futures", "USD"),
}
RU_KINDS = {"S": "share", "I": "index", "C": "currency", "G": "commodity"}


def iss(path, **params):
    import requests
    from local_prices import moex_get

    wait_turn("iss.moex.com")
    try:
        return moex_get(path, **params)
    except (requests.exceptions.RequestException, ValueError) as e:
        raise Unavailable(fc.request_error("The Moscow Exchange", e)) from e


def iss_table(answer, block):
    from local_prices import table
    return table(answer, block)


def ru_assets():
    """What has an option board: the shares, indices, currencies and metals themselves, not the futures on them."""
    rows = cached("ru_assets", 300, lambda: iss_table(iss(ISS_OPTIONS + ".json"), "asset_volumes"))
    return {a["asset"]: a for a in rows if a["option_on_spot"]}


def ru_symbol(asset):
    return asset["asset"] + (".ME" if asset["asset_type"] in "SI" else "")


def ru_multiplier(secid):
    """Units in one contract: the value of a price step over the step."""
    rows = cached("ru_size_" + secid, 86400, lambda: iss_table(
        iss(f"/engines/futures/markets/options/securities/{secid}.json", iss__only="securities"), "securities"))
    return whole(rows[0]["STEPPRICE"] / rows[0]["MINSTEP"]) if rows else None


def ru_records(answer, expiry):
    return [record(expiry, r["STRIKE"], side == "call", r["BID"], r["OFFER"], r["LAST"], None, r["VOLTODAY"],
                   r["OPENPOSITION"], (num(r["VOLAT"]) or 0) / 100)
            for side in ("call", "put") for r in iss_table(answer, side)]


def ru_chain(symbol, expiry, limit):
    name = symbol.removesuffix(".ME")
    asset = next((a for key, a in ru_assets().items() if key.upper() == name.upper()), None)
    if not asset:
        return fail("no_options", f"The Moscow Exchange lists no options on {symbol}.", symbol=symbol)
    base = f"{ISS_OPTIONS}/{asset['asset']}"
    dates = [r["expiration_date"] for r in cached(f"ru_dates_{asset['asset']}", 3600,
                                                 lambda: iss_table(iss(base + ".json"), "expirations"))]
    wanted = [d for d in dates if not expiry or d == expiry][:limit]
    boards = fc.parallel_map(lambda d: cached(f"ru_{asset['asset']}_{d}", 120, lambda: ru_records(
        iss(base + "/optionboard.json", expiration_date=d, asset_type=asset["asset_type"]), d)), {d: d for d in wanted}, 4)
    stamp = str(asset["updatetime"]).replace(" ", "T")
    price = num(asset["asset_last_price"], 6)
    contract = {"root": asset["asset"], "currency": "RUB", "multiplier": ru_multiplier(asset["option_secid"]),
                "style": "european"}
    return chain_answer("RU", symbol, contract, [r for rows in boards.values() for r in rows], stamp[:10],
                        stamp, {"price": price, "change_pct": num(asset["asset_last_to_prev_price"])}, "moex",
                        "Moscow Exchange (delayed)", "15 min", expiry, final=False, total=len(dates),
                        missing=["settlement prices: not in the source"])


def ru_underlyings(_):
    rows = [underlying_row(ru_symbol(a), f"{a['shortname'] or a['asset']} options", RU_KINDS[a["asset_type"]], a["asset"],
                           "RUB", None, "european", "Moscow Exchange", "15 min")
            for a in sorted(ru_assets().values(), key=lambda a: -(a["openposition"] or 0)) if a["asset_type"] in RU_KINDS]
    return rows, local_today("RU").isoformat(), ["contract size: see the chain",
                                                 "options on futures: the exchange has no option board for them"]


def ru_futures(_):
    answer = cached("ru_futures", 300, lambda: iss("/engines/futures/markets/forts/securities.json",
                                                  iss__only="securities,marketdata"))
    market, rows = {m["SECID"]: m for m in iss_table(answer, "marketdata")}, []
    for s in iss_table(answer, "securities"):
        if s["ASSETCODE"] not in RU_FUTURES:
            continue
        name, currency = RU_FUTURES[s["ASSETCODE"]]
        m, expiry = market.get(s["SECID"]) or {}, s["LASTTRADEDATE"]
        rows.append(future_row(s["ASSETCODE"], name, expiry[:7], expiry, m.get("LAST"), m.get("SETTLEPRICE"),
                               m.get("SETTLETOPREVSETTLE"), m.get("VOLTODAY"), m.get("OPENPOSITION"), currency,
                               whole(s["LOTVOLUME"]), m.get("TRADEDATE"), "15 min"))
    return near_months(rows, RU_FUTURES), ["settlement before the evening clearing: the exchange's current estimate"]


# ── Germany, France, Italy, Spain, United Kingdom: Eurex ────────────────────

EUREX = "https://www.eurex.com/"
EUREX_STATISTICS = EUREX + "api/v1/overallstatistics/"
EUREX_VENUE = {"GY": ".DE", "GR": ".DE", "FP": ".PA", "IM": ".MI", "SM": ".MC", "SQ": ".MC", "LN": ".L"}
EUREX_SUFFIX = {"DE": ".DE", "FR": ".PA", "IT": ".MI", "ES": ".MC", "GB": ".L"}
EUREX_INDEX = {  # root: (symbol, number in the statistics, name, currency, multiplier, countries)
    "ODAX": ("^GDAXI", 70044, "DAX options", "EUR", 5, "DE"),
    "OESX": ("^STOXX50E", 69660, "EURO STOXX 50 options", "EUR", 10, "DE FR IT ES"),
    "OTUK": ("^FTSE", 2593804, "FTSE 100 options", "GBP", 10, "GB"),
}
EUREX_FUTURES = {  # root: (number in the statistics, name, currency, multiplier, countries)
    "FDAX": (34642, "DAX futures", "EUR", 25, "DE"), "FDXM": (34666, "Mini-DAX futures", "EUR", 5, "DE"),
    "FTUK": (2593794, "FTSE 100 futures", "GBP", 10, "GB"),
    "FESX": (34652, "EURO STOXX 50 futures", "EUR", 10, "DE FR IT ES"),
    "FGBL": (34656, "Euro-Bund futures", "EUR", 1000, "DE"), "FGBM": (34670, "Euro-Bobl futures", "EUR", 1000, "DE"),
    "FGBS": (34678, "Euro-Schatz futures", "EUR", 1000, "DE"), "FGBX": (42066, "Euro-Buxl futures", "EUR", 1000, "DE"),
    "FOAT": (34684, "Euro-OAT futures", "EUR", 1000, "FR"), "FBTP": (34680, "Euro-BTP futures", "EUR", 1000, "IT"),
    "FBTS": (42076, "Short-term Euro-BTP futures", "EUR", 1000, "IT"),
    "FBON": (34690, "Euro-BONO futures", "EUR", 1000, "ES"), "FCEU": (34688, "EUR/USD futures", "USD", 100000, "DE"),
    "FCEP": (34682, "EUR/GBP futures", "GBP", 100000, "GB"),
}


def eurex_symbol(bloomberg):
    """"BT/A LN" -> "BT-A.L"; None for a venue outside the five countries."""
    ticker, _, venue = bloomberg.strip().partition(" ")
    if venue[:2] not in EUREX_VENUE or not ticker:
        return None
    return ticker.strip("/").replace("/", "-") + EUREX_VENUE[venue[:2]]


def eurex_products(items):
    """{symbol: its share option with the most open interest}: several exist per share (weekly, European, mini)."""
    best = {}
    for p in items:
        symbol = eurex_symbol(p["BLOOMBERG_UL_CODE"]) if p["PRODUCT_GROUP"] == "SINGLE STOCK OPTIONS" else None
        interest = p["OPEN_INTEREST"] or 0
        if symbol and interest >= best.get(symbol, {}).get("interest", 0):
            best[symbol] = {"root": p["PRODUCT_ID"], "name": p["PRODUCT_NAME"], "isin": p["PRODUCT_ISIN"],
                            "currency": p["CURRENCY"], "multiplier": whole(p["CONTRACT_SIZE"]), "interest": interest,
                            "style": {"A": "american", "E": "european"}.get(p["EXERCISE_STYLE"])}
    return best


def eurex_shares():
    return cached("eurex_products", 86400,
                  lambda: eurex_products(get_json(EUREX + "ex-en!dynSearch", "Eurex")["items"]))


def eurex_number(isin):
    """The number under which the statistics know a product; its web page carries it."""
    def load():
        page = get(f"{EUREX}ex-en/markets/productSearch/product!{isin}", "Eurex").text
        m = re.search(r'data-product="(\d+)"', page)
        if not m:
            raise Unavailable("Eurex shows no statistics for this product.")
        return m[1]
    return cached("eurex_number_" + isin, 90 * 86400, load)


def eurex_days(overview):
    return [f"{t[6:10]}-{t[3:5]}-{t[:2]}" for t in overview["header"]["tradingDates"]]


def eurex_last_day():
    """The last day with a session. The list of days also holds holidays, on which the statistics repeat the prices of
    the day before; then nothing trades, not even the busiest future."""
    def load():
        busiest = get_json(f"{EUREX_STATISTICS}{EUREX_FUTURES['FESX'][0]}", "Eurex", filtertype="overview")
        days = eurex_days(busiest)
        return days[0] if any(r["volume"] for r in busiest["dataRows"]) else days[1]
    return cached("eurex_day", 1800, load)


def eurex_overview(number, day):
    return cached(f"eurex_overview_{number}_{day}", 86400, lambda: get_json(
        f"{EUREX_STATISTICS}{number}", "Eurex", filtertype="overview", busdate=day.replace("-", "")))


def eurex_records(detail, expiry):
    """The contracts of one expiry; a version other than 0 was adjusted for a corporate action."""
    return [record(expiry, r["strike"], side == "dataRowsCall", last=r["last"], settle=r["dSettle"], vol=r["volume"],
                   oi=r["openInterest"])
            for side in ("dataRowsCall", "dataRowsPut") for r in detail[side] if not r["versionNumber"]]


def eurex_pick(rows, limit):
    """One half the nearest expiries, the other half those with the most open interest."""
    rows, near = sorted(rows, key=lambda r: r["date"]), (limit + 1) // 2
    rest = sorted(rows[near:], key=lambda r: -(r["callOpenInterest"] + r["putOpenInterest"]))
    return sorted(rows[:near] + rest[:limit - near], key=lambda r: r["date"])


def eurex_chain(symbol, expiry, limit):
    index = next((r for r, v in EUREX_INDEX.items() if symbol in (r, v[0])), None)
    if index:
        _, number, _, currency, size, countries = EUREX_INDEX[index]
        country = countries.split()[0]
        contract = {"root": index, "currency": currency, "multiplier": size, "style": "european"}
    else:
        contract = eurex_shares().get(symbol)
        if not contract:
            return fail("no_options", f"Eurex lists no options on {symbol}.", symbol=symbol)
        number, country = eurex_number(contract["isin"]), SUFFIX_COUNTRY[symbol.rsplit(".", 1)[1]]
    day = eurex_last_day()
    overview = eurex_overview(number, day)
    today, rows = local_today(country).isoformat(), []
    for r in overview["dataRows"]:
        r["expiry"] = tw_date(r["date"])
        if r["expiry"] > day and r["expiry"] >= today and (not expiry or r["expiry"] == expiry):
            rows.append(r)
    details = fc.parallel_map(lambda r: cached(f"eurex_{number}_{r['date']}{r['contractType']}_{day}", 5 * 86400,
                                               lambda: eurex_records(get_json(
                                                   f"{EUREX_STATISTICS}{number}", "Eurex", filtertype="detail",
                                                   productdate=r["date"], busdate=day.replace("-", ""),
                                                   contracttype=r["contractType"]), r["expiry"])),
                              {r["date"] + r["contractType"]: r for r in eurex_pick(rows, limit)}, 8)
    spot, notes = {"price": quote(overview["header"]["underlyingClosingPrice"])}, []
    if country == "GB":  # Eurex has a London price for its newest day only, and it is the one of the day before
        spot, notes = yahoo_close(symbol, day)
    return chain_answer(country, symbol, contract, [x for part in details.values() for x in part], day,
                        day + "T17:30:00", spot, "eurex", "Eurex (end of day)", end_of_day(day), expiry, notes,
                        total=len({r["expiry"] for r in rows}))


def eurex_underlyings(country):
    rows = [underlying_row(symbol, f"{name} ({root})", "index", root, currency, size, "european", "Eurex", "end of day")
            for root, (symbol, _, name, currency, size, countries) in EUREX_INDEX.items() if country in countries.split()]
    shares = [(s, p) for s, p in eurex_shares().items() if s.endswith(EUREX_SUFFIX[country])]
    for symbol, p in sorted(shares, key=lambda x: -x[1]["interest"]):
        rows.append(underlying_row(symbol, p["name"] + " options", "share", p["root"], p["currency"], p["multiplier"],
                                   p["style"], "Eurex", "end of day"))
    return rows, None, [NO_PROGRAMS_HOME[country]] if country in NO_PROGRAMS_HOME else []


def eurex_futures(country):
    wanted = {r: v for r, v in EUREX_FUTURES.items() if country in v[4].split()}
    missing, day = [NO_PROGRAMS_HOME[country]] if country in NO_PROGRAMS_HOME else [], eurex_last_day()

    def load(root):
        number, name, currency, size, _ = wanted[root]
        try:
            overview = eurex_overview(number, day)
        except Unavailable as e:
            return str(e)
        return [future_row(root, name, f"{r['date'][:4]}-{r['date'][4:6]}", tw_date(r["date"]), r["last"], r["dSettle"],
                           None, r["volume"], r["openInt"], currency, size, day, end_of_day(day))
                for r in overview["dataRows"] if tw_date(r["date"]) > day]
    parts = fc.parallel_map(load, {r: r for r in wanted}, 8)
    rows = [r for part in parts.values() if isinstance(part, list) for r in part]
    missing += [f"{root}: {why}" for root, why in parts.items() if isinstance(why, str)]
    if not rows:
        raise Unavailable("Eurex statistics could not be loaded.")
    return near_months(rows, wanted), missing + ["change: not in the source"]


# ── Türkiye: Borsa Istanbul ─────────────────────────────────────────────────

BIST_FILE = "https://www.borsaistanbul.com/data/vadeli/viop_{:%Y%m%d}.csv"
TR_FUTURES = {  # instrument class: (root, name, currency, multiplier)
    "DE_BIST30_FUT": ("XU030", "BIST 30 futures", "TRY", 10),
    "DE_BISTLBANKA_FUT": ("BISTLBANKA", "BIST Liquid Banks futures", "TRY", None),
    "DE_USDTRY_FUT": ("USDTRY", "USD/TRY futures", "TRY", 1000), "DE_EURTRY_FUT": ("EURTRY", "EUR/TRY futures", "TRY", 1000),
    "DE_EURUSD_FUT": ("EURUSD", "EUR/USD futures", "USD", 1000),
    "DE_XAUTRY_FUT": ("XAUTRY", "Gold futures (TRY per gram)", "TRY", 1),
    "DE_XAUUSD_FUT": ("XAUUSD", "Gold futures (USD per ounce)", "USD", 1),
}


def bist_rows():
    """{"as_of", "rows": [[code, class, expiry, settlement, close, volume, open interest], ...]}"""
    def load(day):
        r = get(BIST_FILE.format(day), "Borsa Istanbul", missing_ok=True)
        text = r.content.decode("utf-8-sig", "replace") if r is not None else ""
        if not text.startswith("TARIH"):
            return None
        table = list(csv.reader(io.StringIO(text), delimiter=";"))
        at = {name.strip(): i for i, name in enumerate(table[0])}
        columns = [at[c] for c in ("SOZLESME KODU", "SOZLESME SINIFI", "VADE TARIHI", "UZLASMA FIYATI", "KAPANIS FIYATI",
                                   "ISLEM MIKTARI", "ACIK POZISYON")]
        return {"as_of": day.isoformat(), "rows": [[r[c] for c in columns] for r in table[2:] if len(r) > max(columns)]}
    return cached("tr_viop", 1800, lambda: newest_file("TR", "Borsa Istanbul", load))


def bist_records(rows, name):
    """O_GARANE0127C130.00 = European call on GARAN, January 2027, strike 130."""
    out = []
    for code, kind, expiry, settle, close, volume, interest in rows:
        m = re.fullmatch(r"DE_" + re.escape(name) + r"_E([CP])[OP]", kind)
        strike = re.search(r"\d{4}[CP]([\d.]+)$", code)
        if m and strike:
            out.append(record(expiry, strike[1], m[1] == "C", last=close, settle=settle, vol=volume, oi=interest))
    return out


def tr_chain(symbol, expiry, _):
    root = symbol.removesuffix(".IS")
    index = root in ("XU030", "BIST30")
    data = bist_rows()
    records = bist_records(data["rows"], "BIST30" if index else root)
    contract = {"root": "XU030" if index else root, "currency": "TRY", "multiplier": 10 if index else 100,
                "style": "european"}
    if not records:
        return fail("no_options", f"Borsa Istanbul lists no options on {symbol}.", symbol=symbol)
    spot, notes = yahoo_close("XU030.IS" if index else root + ".IS", data["as_of"])
    return chain_answer("TR", symbol, contract, records, data["as_of"], data["as_of"] + "T18:15:00", spot, "bist",
                        "Borsa Istanbul (end of day)", end_of_day(data["as_of"]), expiry, notes)


def tr_underlyings(_):
    data = bist_rows()
    names = sorted({m[1] for r in data["rows"] for m in [re.fullmatch(r"DE_([A-Z0-9]+)_EC[OP]", r[1])] if m})
    delay = end_of_day(data["as_of"])
    rows = [underlying_row("XU030.IS", "BIST 30 options", "index", "XU030", "TRY", 10, "european", "Borsa Istanbul",
                           delay)] if "BIST30" in names else []
    rows += [underlying_row(n + ".IS", n + " options", "share", n, "TRY", 100, "european", "Borsa Istanbul", delay)
             for n in names if n != "BIST30" and not n.startswith("USDTRY")]
    return rows, data["as_of"], ["USD/TRY options: not offered here, they have no Yahoo Finance symbol"]


def tr_futures(_):
    data = bist_rows()
    rows = [future_row(*TR_FUTURES[kind][:2], expiry[:7], expiry, close, settle, None, volume, interest,
                       *TR_FUTURES[kind][2:], data["as_of"], end_of_day(data["as_of"]))
            for _, kind, expiry, settle, close, volume, interest in data["rows"] if kind in TR_FUTURES]
    main = {}
    for r in sorted(rows, key=lambda r: r["open_interest"] or 0):
        main[r["root"], r["contract"]] = r  # the weekly currency contracts of a month have less open interest
    return near_months(main.values(), [v[0] for v in TR_FUTURES.values()]), ["multiplier of the BIST Liquid Banks futures: "
                                                                    "not in the source"]


# ── Vietnam: Hanoi Stock Exchange ───────────────────────────────────────────

HNX_PAGE = "https://hnx.vn/vi-vn/phai-sinh/ket-qua-giao-dich.html"
VN_FUTURES = {"VN30": "VN30 index futures", "VN100": "VN100 index futures"}


def vn_number(text):
    """1.646,7 -> 1646.7"""
    return num(text.replace(".", "").replace(",", "."), 6)


def hnx_futures(page):
    """The contracts of the exchange's result page; the settlement price stands before the change, at the end."""
    import html

    day = re.search(r'id="txtNgayGiaoDichHDTL"[^>]*value="(\d\d)/(\d\d)/(\d{4})"', page)
    if not day:
        raise Unavailable("The page of the Hanoi Stock Exchange has changed and could not be read.")
    as_of, rows = f"{day[3]}-{day[2]}-{day[1]}", []
    for line in re.findall(r"(?s)<tr[^>]*>(.*?)</tr>", page):
        cells = [" ".join(html.unescape(re.sub(r"<[^>]+>", " ", c)).split())
                 for c in re.findall(r"(?s)<td[^>]*>(.*?)</td>", line)]
        at = next((i for i, c in enumerate(cells) if c in VN_FUTURES), None)
        if at is None or len(cells) < at + 22 or not re.fullmatch(r"\d{4}", cells[at + 2]):
            continue
        year, month = month_of(cells[at + 2])
        value = [vn_number(c.split("/")[0].strip()) for c in cells[at + 3:]]
        # high, low, open, close, ceiling, floor, five pairs of volume and value (the last is the total),
        # open interest, settlement price, change
        rows.append(future_row(cells[at], VN_FUTURES[cells[at]], f"{year}-{month:02d}",
                               nth_weekday(year, month, 3, 3).isoformat(), value[3], value[17], value[18], value[14],
                               value[16], "VND", 100000, as_of, end_of_day(as_of)))
    return rows


def vn_futures(_):
    rows = cached("vn_futures", 1800, lambda: hnx_futures(get(HNX_PAGE, "The Hanoi Stock Exchange").text))
    if not rows:
        raise Unavailable("The Hanoi Stock Exchange shows no futures trades for the day yet.")
    return near_months(rows, VN_FUTURES), ["government bond futures: they do not trade"]


def vn_chain(symbol, *_):
    return fail("no_options", "Vietnam lists index and government bond futures, but no options.", symbol=symbol)


def vn_underlyings(_):
    return [], None, ["options: Vietnam lists index and government bond futures only"]


# ── Commands ────────────────────────────────────────────────────────────────

EUREX_COMMANDS = (eurex_chain, eurex_underlyings, eurex_futures)
COMMANDS = {"TW": (tw_chain, tw_underlyings, tw_futures), "CN": (cn_chain, cn_underlyings, cn_futures),
            "RU": (ru_chain, ru_underlyings, ru_futures), "TR": (tr_chain, tr_underlyings, tr_futures),
            "VN": (vn_chain, vn_underlyings, vn_futures), **dict.fromkeys(EUREX_SUFFIX, EUREX_COMMANDS)}


def country_of(symbol):
    """(symbol in its usual spelling, country or None)"""
    s = symbol.strip()
    upper = s.upper()
    roots = {**{r: ("TW", v[0]) for r, v in TW_INDEX.items()}, **{r: ("CN", v[0] + ".SS") for r, v in CN_INDEX.items()},
             **{r: (v[5].split()[0], v[0]) for r, v in EUREX_INDEX.items()}}
    for country, known in roots.values():
        if upper in (known, known.lstrip("^")):
            return known, country
    if upper in roots:
        return upper, roots[upper][0]
    for known, country in HOME_INDEX.items():
        if upper in (known, known.lstrip("^")):
            return known, country
    if upper.endswith("_TOM") or upper.endswith("UTSTOM"):  # currencies and metals in Moscow
        return upper, "RU"
    return upper, SUFFIX_COUNTRY.get(upper.rpartition(".")[2]) if "." in upper else None


def option(args, name, default=None):
    return args[args.index(name) + 1] if name in args and args.index(name) + 1 < len(args) else default


def cmd_chain(args):
    if not args or args[0].startswith("--"):
        return fail("bad_request", "Usage: chain <SYMBOL> [--expiry YYYY-MM-DD] [--max-expiries N]")
    symbol, country = country_of(args[0])
    expiry = option(args, "--expiry")
    if expiry and not re.fullmatch(r"\d{4}-\d{2}-\d{2}", expiry):
        return fail("bad_request", "An expiry is written YYYY-MM-DD.", symbol=symbol)
    limit = max(1, min(12, whole(option(args, "--max-expiries")) or MAX_EXPIRIES))
    if country in NOT_AVAILABLE:
        return fail("not_available", NOT_AVAILABLE[country], symbol=symbol, country=country)
    if symbol in HOME_INDEX:
        return fail("not_available", NO_PROGRAMS_HOME[country], symbol=symbol, country=country)
    if not country:
        return fail("bad_symbol", f"'{symbol}' is not a symbol of an exchange that is served here.", symbol=symbol)
    try:
        return COMMANDS[country][0](symbol, expiry, limit)
    except Unavailable as e:
        return fail("feed_unavailable", str(e), symbol=symbol, country=country)


def cmd_list(what, args):
    country = args[0].strip().upper() if args else ""
    if country in NOT_AVAILABLE:
        return fail("not_available", NOT_AVAILABLE[country], country=country)
    if country not in COMMANDS:
        return fail("bad_request", f"Usage: {what} <country>, one of {', '.join([*COMMANDS, *NOT_AVAILABLE])}.")
    out = {"ok": True, "country": country, "source": COUNTRIES[country][0], "fetched_at": now_utc_iso()}
    try:
        if what == "futures":
            out["rows"], out["missing"] = COMMANDS[country][2](country)
        else:
            out["rows"], out["as_of"], out["missing"] = COMMANDS[country][1](country)
    except Unavailable as e:
        return fail("feed_unavailable", str(e), country=country)
    if not out["rows"]:
        return fail("not_available", "Vietnam lists index and government bond futures, but no options."
                    if country == "VN" else f"{out['source']} lists nothing at the moment.", country=country)
    return out


def cmd_sources():
    rows = [{"country": c, "source": name, "chain": c != "VN", "futures": True, "delay": "15 min" if c == "RU" else
             "end of day", "missing": NO_PROGRAMS_HOME.get(c)} for c, (name, _) in COUNTRIES.items()]
    rows += [{"country": c, "source": None, "chain": False, "futures": False, "delay": None, "missing": why}
             for c, why in NOT_AVAILABLE.items()]
    return {"ok": True, "rows": rows}


def main(argv):
    command, args = (argv[0], argv[1:]) if argv else ("", [])
    try:
        if command == "chain":
            return emit(cmd_chain(args))
        if command in ("underlyings", "futures"):
            return emit(cmd_list(command, args))
        if command == "sources":
            return emit(cmd_sources())
        return emit(fail("bad_request", "Usage: exchange_options.py underlyings|chain|futures|sources ..."))
    except Exception as e:  # the terminal reads one JSON object, whatever happened
        return emit(fail("feed_unavailable", f"The exchange's data could not be read ({type(e).__name__}: {str(e)[:150]})."))


if __name__ == "__main__":
    main(sys.argv[1:])

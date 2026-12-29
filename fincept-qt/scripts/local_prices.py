"""
local_prices.py - prices from somewhere else than Yahoo Finance, in Yahoo's own shapes.

fincept_yahoo asks this module, so every script and the terminal's quote daemon get these prices
without knowing about it.

    Moscow Exchange ISS (iss.moex.com)    SBER.ME, IMOEX.ME: always. Yahoo has had no Moscow prices
        since 2022. No key; 15 minutes late. Its certificate comes from the Russian state authority,
        which is trusted for this host only (certs/russian_trusted_root_ca.pem).
    Tencent Securities (gtimg.cn)         Shanghai, Shenzhen, Beijing, Hong Kong, US shares and
        indices, currencies, some futures. No key and no published terms: the public feed of
        Tencent's stock site, which the bundled akshare reads too.
        - first, for a user in mainland China, where Yahoo Finance is not available, and for Beijing's
          shares everywhere: Yahoo has none of them;
        - for the Chinese and Hong Kong listings of everybody else when Yahoo does not answer.

    first(symbol)        name of the source asked INSTEAD of Yahoo for this user, or None
    stand_in(symbol)     name of the source asked when Yahoo does not answer, or None
    quotes(symbols)      {SYMBOL: Yahoo v7 quote row + "_source" + "_ttl"}; unknown symbols are absent
    history(symbol, interval, start, end)   (DataFrame as Ticker.history(auto_adjust=False), metadata)
    profile(symbol)      the part of Ticker.info that a quote answers (P/E, market value, 52 weeks)
    search(query)        [{"symbol", "name", "exchange", "type"}]
    moex_get(path, **params)   one JSON answer of the Moscow Exchange, for other scripts

Not to be had here: Moscow dividends (returns there are price returns), bars within a day beyond the
last 5 days for Hong Kong and US shares, and histories of futures.
"""

from __future__ import annotations

import os
import re
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from datetime import date, datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import requests

TENCENT = "Tencent"
MOEX = "Moscow Exchange"

_HERE = os.path.dirname(os.path.abspath(__file__))
_TIMEOUT_S = 12
_PARALLEL = 6
_CN = ZoneInfo("Asia/Shanghai")
_HK = ZoneInfo("Asia/Hong_Kong")
_NY = ZoneInfo("America/New_York")
_MSK = ZoneInfo("Europe/Moscow")
# Older than the longest holiday of any of these markets (Chinese New Year): not a current price.
_TOO_OLD_S = 12 * 86400


class NotFound(Exception):
    """The source does not know the symbol, or has nothing in the range."""


def _home():
    return os.environ.get("FINCEPT_HOME_COUNTRY", "").strip().upper()


def _language():
    return os.environ.get("FINCEPT_UI_LANGUAGE", "").strip().lower()[:2]


_local = threading.local()


def _session():
    s = getattr(_local, "session", None)
    if s is None:
        s = _local.session = requests.Session()
        s.headers["User-Agent"] = "Fincept-Terminal/1.0"
    return s


def _get(url, **kw):
    r = _session().get(url, timeout=_TIMEOUT_S, **kw)
    r.raise_for_status()
    return r


def _parallel(fn, items):
    items = list(items)
    if len(items) < 2:
        return [fn(i) for i in items]
    with ThreadPoolExecutor(min(_PARALLEL, len(items))) as pool:
        return list(pool.map(fn, items))


def _num(v):
    try:
        x = float(v)
    except (TypeError, ValueError):
        return None
    return x if x == x and abs(x) != float("inf") else None


def _pos(v):
    x = _num(v)
    return x if x is not None and x > 0 else None


# ════════════════════════════════════════════════════════════════════════════
# Which source has which symbol
# ════════════════════════════════════════════════════════════════════════════

_TX_INDEX = {
    "^HSI": "hkHSI", "^HSCE": "hkHSCEI", "^HSCC": "hkHSCCI", "HSTECH.HK": "hkHSTECH", "^HSTECH": "hkHSTECH",
    "^GSPC": "us.INX", "^DJI": "us.DJI", "^IXIC": "us.IXIC", "^NDX": "us.NDX", "DX-Y.NYB": "whUSDX",
}
# Pairs as Tencent writes them; the other way round is one divided by it.
_TX_PAIRS = {"USDCNY", "EURCNY", "GBPCNY", "HKDCNY", "CNYJPY", "USDHKD", "USDJPY", "GBPUSD", "EURUSD", "AUDUSD",
             "USDCHF", "USDCAD", "USDSGD", "USDTWD", "EURGBP", "HKDJPY"}
# Yahoo's future -> (code, divisor): copper is quoted in cents there and in dollars at Yahoo.
_TX_FUTURES = {"GC=F": ("hf_GC", 1), "SI=F": ("hf_SI", 1), "HG=F": ("hf_HG", 100), "CL=F": ("hf_CL", 1),
               "BZ=F": ("hf_OIL", 1), "NG=F": ("hf_NG", 1), "ZS=F": ("hf_S", 1), "ZC=F": ("hf_C", 1),
               "ZW=F": ("hf_W", 1), "ES=F": ("hf_ES", 1), "NQ=F": ("hf_NQ", 1)}
_TX_FUTURE_NAMES = {"GC=F": "Gold", "SI=F": "Silver", "HG=F": "Copper", "CL=F": "Crude Oil", "BZ=F": "Brent Crude Oil",
                    "NG=F": "Natural Gas", "ZS=F": "Soybeans", "ZC=F": "Corn", "ZW=F": "Wheat", "ES=F": "E-Mini S&P 500",
                    "NQ=F": "Nasdaq 100"}
_CN_LISTING = re.compile(r"^(\d{6})\.(SS|SZ|BJ)$")
_HK_LISTING = re.compile(r"^(\d{4,5})\.HK$")
_US_TICKER = re.compile(r"^[A-Z]{1,5}(-[A-C])?$")
_MOEX_LISTING = re.compile(r"^([A-Z0-9]{1,12})\.ME$")


def _pair(symbol):
    if not symbol.endswith("=X"):
        return None
    p = symbol[:-2]
    return p if len(p) == 6 else "USD" + p if len(p) == 3 else None


def tencent_code(symbol):
    """Tencent's name of a Yahoo symbol, None when it is not one it has. "-" in front: the other way round."""
    s = str(symbol or "").strip().upper()
    if s in _TX_INDEX:
        return _TX_INDEX[s]
    if s in _TX_FUTURES:
        return _TX_FUTURES[s][0]
    m = _CN_LISTING.match(s)
    if m:
        return {"SS": "sh", "SZ": "sz", "BJ": "bj"}[m.group(2)] + m.group(1)
    m = _HK_LISTING.match(s)
    if m:
        return "hk" + m.group(1).zfill(5)
    p = _pair(s)
    if p:
        return "wh" + p if p in _TX_PAIRS else "-wh" + p[3:] + p[:3] if p[3:] + p[:3] in _TX_PAIRS else None
    return "us" + s.replace("-", ".") if _US_TICKER.match(s) else None


def first(symbol):
    s = str(symbol or "").strip().upper()
    if _MOEX_LISTING.match(s):
        return MOEX
    if s.endswith(".BJ"):
        return TENCENT if _CN_LISTING.match(s) else None
    return TENCENT if _home() == "CN" and tencent_code(s) else None


def stand_in(symbol):
    s = str(symbol or "").strip().upper()
    chinese = _CN_LISTING.match(s) or _HK_LISTING.match(s) or s in ("^HSI", "^HSCE", "^HSCC")
    return TENCENT if chinese and not first(s) else None


def quotes(symbols):
    syms = list(dict.fromkeys(str(s).strip().upper() for s in symbols if s))
    moscow = [s for s in syms if _MOEX_LISTING.match(s)]
    others = [s for s in syms if s not in moscow and tencent_code(s)]
    jobs = [(_tencent_quotes, others[i:i + 60]) for i in range(0, len(others), 60)]
    if moscow:
        jobs.append((_moex_quotes, moscow))
    out = {}
    for part in _parallel(lambda job: job[0](job[1]), jobs):
        out.update(part)
    return out


def history(symbol, interval, start, end):
    s = str(symbol).strip().upper()
    m = _MOEX_LISTING.match(s)
    return _moex_history(m.group(1), interval, start, end) if m else _tencent_history(s, interval, start, end)


def profile(symbol):
    s = str(symbol).strip().upper()
    row = quotes([s]).get(s)
    if not row:
        return {}
    info = {k: v for k, v in row.items() if not k.startswith("_")}
    price, value = row.get("regularMarketPrice"), row.get("marketCap")
    info["currentPrice"] = price
    if price and value:
        info["sharesOutstanding"] = round(value / price)
    return info


# ════════════════════════════════════════════════════════════════════════════
# Tencent: quotes
# ════════════════════════════════════════════════════════════════════════════

def _stamp(text, fmt, tz):
    try:
        return int(datetime.strptime(text, fmt).replace(tzinfo=tz).timestamp())
    except (TypeError, ValueError):
        return None


def _state(ts, tz, opens, closes, now):
    """REGULAR while the market's hours run and it has traded today, else CLOSED."""
    local = datetime.fromtimestamp(now, tz)
    minute = local.hour * 60 + local.minute
    traded = datetime.fromtimestamp(ts, tz).date() == local.date()
    return "REGULAR" if traded and opens <= minute < closes else "CLOSED"


def _row(symbol, price, prev, ts, tz, source, **more):
    price, prev = _pos(price), _pos(prev)
    if price is None or not ts or time.time() - ts > _TOO_OLD_S:
        return None
    row = {"symbol": symbol, "regularMarketPrice": price, "regularMarketPreviousClose": prev, "regularMarketTime": ts,
           "exchangeTimezoneName": tz.key, "_source": source}
    if prev:
        row["regularMarketChange"] = price - prev
        row["regularMarketChangePercent"] = (price / prev - 1) * 100
    row.update({k: v for k, v in more.items() if v not in (None, "")})
    return row


_CN_KINDS = {"ZS": "INDEX", "ETF": "ETF", "LOF": "ETF", "QDII-ETF": "ETF"}


def _cn_lot(code):
    """Shares in one unit of Tencent's volume: 100, except on the STAR market."""
    return 1 if code.startswith(("sh688", "sh689")) else 100


def _cn_quote(symbol, code, f, now):
    ts = _stamp(f[30], "%Y%m%d%H%M%S", _CN)
    volume = _num(f[36])
    kind = _CN_KINDS.get(f[61].strip(), "EQUITY")
    value = _pos(f[45])
    where = {"sh": ("SHH", "Shanghai"), "sz": ("SHZ", "Shenzhen"), "bj": ("BJE", "Beijing")}[code[:2]]
    return _row(symbol, f[3], f[4], ts, _CN, TENCENT, quoteType=kind, longName=f[1].replace(" ", "") if _home() == "CN" or _language() == "zh" else None,
                regularMarketOpen=_pos(f[5]), regularMarketDayHigh=_pos(f[33]), regularMarketDayLow=_pos(f[34]),
                regularMarketVolume=None if volume is None else volume * _cn_lot(code), currency=f[82].strip(),
                fiftyTwoWeekHigh=_pos(f[67]), fiftyTwoWeekLow=_pos(f[68]), exchange=where[0], fullExchangeName=where[1],
                trailingPE=_pos(f[39]) if kind == "EQUITY" else None, priceToBook=_pos(f[46]) if kind == "EQUITY" else None,
                marketCap=value * 1e8 if value and kind != "INDEX" else None,
                marketState=_state(ts, _CN, 9 * 60 + 15, 15 * 60, now) if ts else None)


def _hk_quote(symbol, _code, f, now):
    ts = _stamp(f[30], "%Y/%m/%d %H:%M:%S", _HK)
    kind = {"ZS": "INDEX", "GP-FUND": "ETF"}.get(f[63].strip(), "EQUITY")
    value = _pos(f[45])
    share = kind == "EQUITY"
    return _row(symbol, f[3], f[4], ts, _HK, TENCENT, quoteType=kind,
                longName=f[1].strip() if _language() == "zh" else f[46].strip(),
                regularMarketOpen=_pos(f[5]), regularMarketDayHigh=_pos(f[33]), regularMarketDayLow=_pos(f[34]),
                regularMarketVolume=_num(f[36]) if kind != "INDEX" else None, currency=f[75].strip(),
                fiftyTwoWeekHigh=_pos(f[48]), fiftyTwoWeekLow=_pos(f[49]), exchange="HKG", fullExchangeName="HKSE",
                trailingPE=_pos(f[39]) if share else None, priceToBook=_pos(f[58]) if share else None,
                marketCap=value * 1e8 if value else None,
                marketState=_state(ts, _HK, 9 * 60, 16 * 60 + 10, now) if ts else None)


_us_codes = {}  # AAPL -> usAAPL.OQ, the name its price history goes by


def _us_quote(symbol, code, f, now):
    ts = _stamp(f[30], "%Y-%m-%d %H:%M:%S", _NY)
    index = code.startswith("us.")
    if not index:
        _us_codes[symbol] = "us" + f[2].strip()
    value = _pos(f[45])
    return _row(symbol, f[3], f[4], ts, _NY, TENCENT, quoteType="INDEX" if index else "EQUITY",
                longName=f[1].strip() if _language() == "zh" else f[46].strip(),
                regularMarketOpen=_pos(f[5]), regularMarketDayHigh=_pos(f[33]), regularMarketDayLow=_pos(f[34]),
                regularMarketVolume=_num(f[36]), currency=f[35].strip(), fiftyTwoWeekHigh=_pos(f[48]),
                fiftyTwoWeekLow=_pos(f[49]), trailingPE=None if index else _pos(f[39]),
                marketCap=value * 1e8 if value and not index else None,
                marketState=_state(ts, _NY, 9 * 60 + 30, 16 * 60, now) if ts else None)


def _fx_quote(symbol, _code, f, _now):
    ts = _stamp(f[5], "%Y%m%d%H%M%S", _CN)
    p = _pair(symbol)
    # Price, previous close, open, high, low, 52-week high and low
    v = [_pos(f[i]) for i in (3, 6, 7, 8, 9, 19, 20)]
    if p and "wh" + p != "wh" + f[2]:
        v = [None if x is None else 1 / x for x in v]
        v[3], v[4], v[5], v[6] = v[4], v[3], v[6], v[5]
    return _row(symbol, v[0], v[1], ts, ZoneInfo("Europe/London"), TENCENT, quoteType="CURRENCY" if p else "INDEX",
                shortName=p[:3] + "/" + p[3:] if p else "US Dollar Index", currency=p[3:] if p else "USD",
                regularMarketOpen=v[2], regularMarketDayHigh=v[3], regularMarketDayLow=v[4], fiftyTwoWeekHigh=v[5],
                fiftyTwoWeekLow=v[6], priceHint=4 if p else 2, marketState="REGULAR")


def _future_quote(symbol, _code, text, _now):
    f = text.split(",")
    d = _TX_FUTURES[symbol][1]
    ts = _stamp(f[12] + f[6], "%Y-%m-%d%H:%M:%S", _CN)
    v = {k: x / d if x else None for k, x in
         (("price", _pos(f[0])), ("prev", _pos(f[7])), ("open", _pos(f[8])), ("high", _pos(f[4])), ("low", _pos(f[5])))}
    return _row(symbol, v["price"], v["prev"], ts, _NY, TENCENT, quoteType="FUTURE", longName=_TX_FUTURE_NAMES[symbol], regularMarketOpen=v["open"],
                regularMarketDayHigh=v["high"], regularMarketDayLow=v["low"],
                currency="USX" if symbol in ("ZS=F", "ZC=F", "ZW=F") else "USD", marketState="REGULAR")


_TX_READERS = {"sh": _cn_quote, "sz": _cn_quote, "bj": _cn_quote, "hk": _hk_quote, "us": _us_quote, "wh": _fx_quote}


def parse_tencent(text, wanted, now=None):
    """{SYMBOL: row} of an answer `v_sh600519="1~...";`. `wanted`: {Tencent's code: [our symbols]}."""
    now = now or time.time()
    out = {}
    for code, body in re.findall(r'v_([A-Za-z0-9_.]+)="([^"]*)"', text):
        for symbol in wanted.get(code, ()):
            try:
                if code.startswith("hf_"):
                    row = _future_quote(symbol, code, body, now)
                else:
                    row = _TX_READERS[code[:2]](symbol, code, body.split("~"), now)
            except (IndexError, KeyError, ValueError):
                row = None  # another layout: no price rather than a wrong one
            if row:
                out[symbol] = row
    return out


def _tencent_quotes(symbols):
    if not symbols:
        return {}
    wanted = {}
    for s in symbols:
        wanted.setdefault(tencent_code(s).lstrip("-"), []).append(s)
    r = _get("https://qt.gtimg.cn/q=" + ",".join(wanted))
    return parse_tencent(r.content.decode("gb18030", "replace"), wanted)


# ════════════════════════════════════════════════════════════════════════════
# Tencent: price histories
# ════════════════════════════════════════════════════════════════════════════

_KLINE = "https://web.ifzq.gtimg.cn/appstock/app/"
_WINDOW_DAYS = 900  # an answer holds 640 sessions
_DAILY = ("1d", "5d", "1wk", "1mo", "3mo")
_MINUTES = {"1m": 1, "2m": 2, "5m": 5, "15m": 15, "30m": 30, "60m": 60, "90m": 90, "1h": 60}


def _day_rows(path, code, tail, start, end):
    """[[date, open, close, high, low, volume, {event}?], ...] of one window."""
    j = _get(f"{_KLINE}{path}?param={code},day,{start},{end},640{tail}").json()
    data = j.get("data")
    d = data.get(code) if isinstance(data, dict) else None
    if not isinstance(d, dict):
        return []
    rows = next((v for k, v in d.items() if k != "qt" and k.endswith("day") and isinstance(v, list)), [])
    lo, hi = str(start), str(end)
    return [r for r in rows if lo <= r[0] <= hi]


def _windows(start, end):
    out = []
    while end >= start:
        lo = max(start, end - timedelta(days=_WINDOW_DAYS))
        out.append((lo, end))
        end = lo - timedelta(days=1)
    return out


def _days(path, code, tail, start, end):
    """All windows, newest first, until one before the listing is empty."""
    rows = []
    todo = _windows(max(start, date(1990, 12, 1)), end)
    for i in range(0, len(todo), _PARALLEL):
        parts = _parallel(lambda w: _day_rows(path, code, tail, *w), todo[i:i + _PARALLEL])
        for p in parts:
            rows = p + rows
        if rows and not parts[-1]:
            break
    return rows


_PER_TEN = re.compile(r"^10(?:派[\d.]+元)?(?:送([\d.]+)股)?(?:转([\d.]+)股)?")
_BONUS = re.compile(r"每(\d+)股(?:送|转增)([\d.]+)股")
_SPLIT = re.compile(r"每(\d+)股(?:拆分|合并)成([\d.]+)股")


def split_ratio(event):
    """New shares for one old one, from the event's text: 1.8 for "10转8股", 5 for "每1股拆分成5股"."""
    if not isinstance(event, dict):
        return 1.0
    text = str(event.get("FHcontent") or "")
    ratio = 1.0
    m = _PER_TEN.match(text)
    if m:
        ratio += (float(m.group(1) or 0) + float(m.group(2) or 0)) / 10
    ratio += sum(float(n) / float(per) for per, n in _BONUS.findall(text))
    for per, n in _SPLIT.findall(str(event.get("hgcgContent") or "")):
        ratio *= float(n) / float(per)
    return ratio


def _cash_in_text(event):
    """Dividends per share the text may mean, in the listing's currency."""
    text = str(event.get("FHcontent") or "") if isinstance(event, dict) else ""
    per_ten = re.match(r"^10派([\d.]+)元", text)
    if per_ten:
        return [float(per_ten.group(1)) / 10]
    return [float(x) for x in re.findall(r"([\d.]+)港元", text) or re.findall(r"每股分配([\d.]+)美元", text)]


def _actions_in_texts(raw):
    """(splits, dividends, factors) from the event texts alone."""
    n = len(raw)
    splits, cash, factors, f = [1.0] * n, [0.0] * n, [1.0] * n, 1.0
    for i in range(n - 1, -1, -1):
        factors[i] = f
        event = raw[i][6] if len(raw[i]) > 6 else None
        if i and event:
            before = float(raw[i - 1][2])
            splits[i] = split_ratio(event)
            paid = sum(_cash_in_text(event))
            cash[i] = paid if paid < before else 0.0
            f *= (before - cash[i]) / splits[i] / before
    return splits, cash, factors


def _slope(raw, adjusted, last):
    """a of adjusted = a * raw + b over the month of bars up to `last`, None when they are on no line."""
    points = [(float(raw[j][k]), float(adjusted[raw[j][0]][k]))
              for j in range(max(0, last - 20), last + 1) if raw[j][0] in adjusted for k in (1, 2, 3, 4)]
    lo, hi = min(points), max(points)
    if hi[0] - lo[0] < 0.02 * hi[0]:
        return None
    a = (hi[1] - lo[1]) / (hi[0] - lo[0])
    b = lo[1] - a * lo[0]
    return a if all(abs(y - (a * x + b)) <= 0.0031 for x, y in points) else None


def corporate_actions(raw, adjusted):
    """(splits, dividends, factors), one per row of `raw`.

    Tencent's own adjusted prices subtract dividends (Moutai costs less than nothing in 2010), so they are not used
    as prices. But between two events adjusted = a * raw + b, and where that line jumps, the price a share was
    marked down to on the ex-date can be read off: with every dividend, rights issue and distribution in kind,
    which the event texts do not all give. `factors` turn a price as traded into one adjusted for all of them.
    None when the two series do not fit that pattern."""
    n = len(raw)
    splits, cash, factors = [1.0] * n, [0.0] * n, [1.0] * n
    a, b, factor = 1.0, 0.0, 1.0
    for i in range(n - 1, -1, -1):
        r, q = raw[i], adjusted.get(raw[i][0])
        if q is None:
            factors[i] = factor
            continue
        prices = [(float(r[k]), float(q[k])) for k in (1, 2, 3, 4)]
        close, q_close = prices[1]
        off = max(abs(y - (a * x + b)) for x, y in prices)
        if off > 0.0021 and i + 1 < n:
            event = raw[i + 1][6] if len(raw[i + 1]) > 6 else None
            ratio = split_ratio(event)
            a2 = a / ratio
            b2 = q_close - a2 * close
            if max(abs(y - (a2 * x + b2)) for x, y in prices) > 0.0021:
                # A rights issue has no text. With one, this is a fund whose prices are adjusted some other way.
                a2 = None if (event or {}).get("FHcontent") else _slope(raw, adjusted, i)
                if not a2:
                    return None
                ratio, b2 = a / a2, q_close - a2 * close
            ex_price = (q_close - b) / a
            paid = close - ex_price * ratio
            exact = [c for c in _cash_in_text(event) if abs(c - paid) <= 0.003 / a]
            if exact:
                paid = exact[0]
            if not 0 < ex_price < close * 20 or paid >= close:
                return None
            if paid < -0.003 / a:  # holders paid in: neither a split nor a dividend
                factor *= ex_price / close
            else:
                splits[i + 1] = ratio
                cash[i + 1] = max(0.0, paid)
                factor *= (close - cash[i + 1]) / ratio / close
            a, b = a2, b2
        factors[i] = factor
    return splits, cash, factors


def _yahoo_frame(times, rows, splits, cash, factors, tz):
    """Rows (open, high, low, close, volume) as traded -> a frame as Ticker.history(auto_adjust=False) gives it."""
    import pandas as pd
    out = []
    later = 1.0
    for i in range(len(rows) - 1, -1, -1):
        o, h, lo, c, v = rows[i]
        out.append((o / later, h / later, lo / later, c / later, c * factors[i], v * later, cash[i] / later,
                    splits[i] if splits[i] != 1.0 else 0.0))
        later *= splits[i]
    index = pd.DatetimeIndex(pd.to_datetime(times)).tz_localize(tz.key, ambiguous="NaT", nonexistent="shift_forward")
    return pd.DataFrame(out[::-1], index=index, columns=["Open", "High", "Low", "Close", "Adj Close", "Volume",
                                                         "Dividends", "Stock Splits"], dtype=float)


def _gathered(df, interval):
    """Days into weeks, months or quarters, stamped with the first day as Yahoo does."""
    rule = {"5d": "W-SUN", "1wk": "W-SUN", "1mo": "M", "3mo": "Q"}.get(interval)
    if rule is None or df.empty:
        return df
    tz = df.index.tz
    naive = df.index.tz_localize(None)
    g = df.groupby(naive.to_period(rule))
    out = g.agg({"Open": "first", "High": "max", "Low": "min", "Close": "last", "Adj Close": "last", "Volume": "sum",
                 "Dividends": "sum"})
    out["Stock Splits"] = g["Stock Splits"].agg(lambda s: s[s > 0].prod() if (s > 0).any() else 0.0)
    out.index = out.index.to_timestamp().tz_localize(tz)
    return out


def _market(code):
    if code[:2] == "hk":
        return _HK, "HKD", "HKG"
    if code[:2] == "us":
        return _NY, "USD", None
    if code[:2] == "wh":
        return ZoneInfo("Europe/London"), None, "CCY"
    return _CN, "CNY", {"sh": "SHH", "sz": "SHZ", "bj": "BJE"}[code[:2]]


def _tencent_history(symbol, interval, start, end):
    code = tencent_code(symbol)
    if not code or code.startswith("hf_"):
        raise NotFound(f"{TENCENT} has no price history of {symbol}.")
    inverse, code = code.startswith("-"), code.lstrip("-")
    if code.startswith("us") and not code.startswith("us."):
        if symbol not in _us_codes:
            _tencent_quotes([symbol])
        code = _us_codes.get(symbol) or code
    tz, currency, exchange = _market(code)
    if interval in _DAILY:
        df = _tencent_days(code, start, end, tz)
        df = _gathered(df, interval)
    else:
        df = _tencent_minutes(code, interval, start, end, tz)
    if df.empty:
        raise NotFound(f"{TENCENT} has no {interval} prices of {symbol} from {start} to {end}.")
    if inverse:
        high = 1 / df["Low"]
        df["Low"] = 1 / df["High"]
        df["High"] = high
        for c in ("Open", "Close", "Adj Close"):
            df[c] = 1 / df[c]
    if symbol.startswith("900") and symbol.endswith(".SS"):
        currency = "USD"
    elif symbol.startswith("200") and symbol.endswith(".SZ"):
        currency = "HKD"
    pair = _pair(symbol)
    return df, {"currency": pair[3:] if pair else currency, "exchangeTz": tz.key, "exchange": exchange,
                "instrumentType": "CURRENCY" if pair else None, "source": "tencent"}


def _tencent_days(code, start, end, tz):
    index = code.startswith(("wh", "us.", "sh000", "sz399", "hkHS"))
    path = {"hk": "hkfqkline/get", "us": None}.get(code[:2], "fqkline/get")
    asked = [("kline/kline", "")] + ([(path, ",qfq")] if path and not index else [])
    raw, *more = _parallel(lambda a: _days(a[0], code, a[1], start, end), asked)
    rows = [(float(r[1]), float(r[3]), float(r[4]), float(r[2]), float(r[5]) * (_cn_lot(code) if tz is _CN else 1))
            for r in raw]
    actions = corporate_actions(raw, {r[0]: r for r in more[0]}) if more else None
    splits, cash, factors = actions or _actions_in_texts(raw)
    return _yahoo_frame([r[0] for r in raw], rows, splits, cash, factors, tz)


def _tencent_minutes(code, interval, start, end, tz):
    import pandas as pd
    step = _MINUTES[interval]
    times, rows = [], []
    # The auctions that end a session count to its last bar.
    closes = {_CN: (11 * 60 + 30, 15 * 60), _HK: (12 * 60, 16 * 60), _NY: (0, 16 * 60)}[tz]
    if tz is _CN and step in (5, 15, 30, 60):
        j = _get(f"https://ifzq.gtimg.cn/appstock/app/kline/mkline?param={code},m{step},,800").json()
        data = j.get("data")
        d = data.get(code) if isinstance(data, dict) else {}
        for r in (d or {}).get(f"m{step}") or []:  # stamped with the end of the bar
            times.append(datetime.strptime(r[0], "%Y%m%d%H%M") - timedelta(minutes=step))
            rows.append((float(r[1]), float(r[3]), float(r[4]), float(r[2]), float(r[5]) * _cn_lot(code)))
    else:  # five days of one price a minute, with the day's volume so far
        path = "dayus/query" if code[:2] == "us" else "day/query"
        data = _get(f"{_KLINE}{path}?code={code}").json().get("data")
        d = data.get(code) if isinstance(data, dict) else {}
        for day in sorted((d or {}).get("data") or [], key=lambda x: x["date"]):
            before = 0.0
            for m in day["data"]:
                p = m.split()
                t = datetime.strptime(day["date"] + p[0], "%Y%m%d%H%M")
                price, volume = float(p[1]), float(p[2])
                minute = t.hour * 60 + t.minute
                if minute == closes[0] or minute >= closes[1]:
                    t -= timedelta(minutes=1 if minute == closes[0] else minute - closes[1] + 1)
                start_of_bar = t - timedelta(minutes=(t.hour * 60 + t.minute - _grid(tz, t)) % step)
                traded = max(0.0, volume - before) * (_cn_lot(code) if tz is _CN else 1)
                before = volume
                if times and times[-1] == start_of_bar:
                    o, h, lo, _c, v = rows[-1]
                    rows[-1] = (o, max(h, price), min(lo, price), price, v + traded)
                else:
                    times.append(start_of_bar)
                    rows.append((price, price, price, price, traded))
    keep = [i for i, t in enumerate(times) if start <= t.date() <= end]
    times, rows = [times[i] for i in keep], [rows[i] for i in keep]
    n = len(rows)
    if not n:
        return pd.DataFrame()
    splits = [1.0] * n
    if step >= 15 and tz is _CN and not code.startswith(("sh000", "sz399")):
        ratios = {r[0]: split_ratio(r[6]) for r in _day_rows("kline/kline", code, "", times[0].date(), end) if len(r) > 6}
        for i in range(1, n):
            if times[i].date() != times[i - 1].date():
                splits[i] = ratios.get(times[i].date().isoformat(), 1.0)
    factors, f = [1.0] * n, 1.0
    for i in range(n - 1, -1, -1):
        factors[i] = f
        f /= splits[i]
    return _yahoo_frame(times, rows, splits, [0.0] * n, factors, tz)


def _grid(tz, t):
    """Minute of the day the bars of this part of the session are counted from."""
    if tz is _NY or t.hour < 12:
        return 9 * 60 + 30
    return 13 * 60


# ════════════════════════════════════════════════════════════════════════════
# Tencent: search
# ════════════════════════════════════════════════════════════════════════════

_HIT_SUFFIX = {"sh": ".SS", "sz": ".SZ", "bj": ".BJ"}


def parse_search(text):
    """Hits of `v_hint="sh~600519~\\u8d35\\u5dde\\u8305\\u53f0~gzmt~GP-A^..."`."""
    m = re.search(r'v_hint="(.*)"', text, re.S)
    if not m or m.group(1) in ("", "N"):
        return []
    out = []
    for item in m.group(1).split("^"):
        f = item.split("~")
        if len(f) < 5:
            continue
        market, code, kind = f[0], f[1].upper(), f[4]
        name = re.sub(r"\\u([0-9a-fA-F]{4})", lambda u: chr(int(u.group(1), 16)), f[2])
        if market in _HIT_SUFFIX:
            symbol, exchange = code + _HIT_SUFFIX[market], {"sh": "SSE", "sz": "SZSE", "bj": "BSE"}[market]
        elif market == "hk" and code.isdigit():
            symbol, exchange = code.lstrip("0").zfill(4) + ".HK", "HKEX"
        elif market == "us" and "." in code:
            ticker, place = code.rsplit(".", 1)
            symbol, exchange = ticker.replace(".", "-"), {"OQ": "NASDAQ", "N": "NYSE", "AM": "AMEX"}.get(place, "US")
        else:
            continue
        kind = "INDEX" if kind.startswith("ZS") else "ETF" if "ETF" in kind or "FUND" in kind or kind == "LOF" else \
            "EQUITY" if kind.startswith("GP") else None
        if kind and tencent_code(symbol):
            out.append({"symbol": symbol, "name": name, "exchange": exchange, "type": kind})
    return out


def search(query):
    return parse_search(_get("https://smartbox.gtimg.cn/s3/", params={"v": 2, "q": query, "t": "all"}).text)


# ════════════════════════════════════════════════════════════════════════════
# Moscow Exchange
# ════════════════════════════════════════════════════════════════════════════

_ISS = "https://iss.moex.com/iss/"
_moex_verify = os.path.join(_HERE, "certs", "russian_trusted_root_ca.pem")
_moex_kinds = {}   # SECID -> "shares" | "index"
_moex_splits = {}  # {"at": monotonic, "rows": {SECID: [(date, new per old)]}}


def moex_get(path, **params):
    params = {"iss.meta": "off", "lang": "ru" if _language() == "ru" else "en", **params}
    r = _session().get(_ISS + path, params={k.replace("__", "."): v for k, v in params.items()}, timeout=_TIMEOUT_S,
                       verify=_moex_verify, allow_redirects=False)
    r.raise_for_status()
    return r.json()


def table(answer, name):
    """The rows of one block of an ISS answer as dicts."""
    b = answer.get(name) or {}
    return [dict(zip(b.get("columns") or [], row)) for row in b.get("data") or []]


def parse_moex(answer, kind, wanted, now=None):
    """{SYMBOL: row} from the blocks "securities" and "marketdata". `wanted`: {SECID: symbol}."""
    now = now or time.time()
    market = {r["SECID"]: r for r in table(answer, "marketdata")}
    out = {}
    for s in table(answer, "securities"):
        symbol, d = wanted.get(s["SECID"]), market.get(s["SECID"]) or {}
        if not symbol:
            continue
        clock = str(d.get("SYSTIME") or "")
        if kind == "index":
            price, prev, at = d.get("CURRENTVALUE"), d.get("LASTVALUE"), f"{d.get('TRADEDATE')} {d.get('TIME')}"
            opened, volume = d.get("OPENVALUE"), None
            state = d.get("TIME")
        else:
            price, prev, at = d.get("LAST"), s.get("PREVPRICE"), f"{clock[:10]} {d.get('TIME')}"
            opened, volume = d.get("OPEN"), _num(d.get("VOLTODAY"))
            state = d.get("TRADINGSTATUS") == "T"
            if _pos(price) is None:  # no trade yet today: the last close, dated as such
                price, prev, at, state = s.get("PREVPRICE"), None, f"{s.get('PREVDATE')} 18:50:00", False
                opened = volume = None
        ts = _stamp(at, "%Y-%m-%d %H:%M:%S", _MSK)
        currency = {"SUR": "RUB"}.get(s.get("CURRENCYID"), s.get("CURRENCYID"))
        name = s.get("NAME") if kind == "index" else (s.get("SHORTNAME") if _language() == "ru" else s.get("LATNAME"))
        row = _row(symbol, price, prev, ts, _MSK, MOEX, quoteType="INDEX" if kind == "index" else
                   "ETF" if s.get("SECTYPE") in ("J", "9", "A", "B") else "EQUITY", longName=name or s.get("SHORTNAME"),
                   regularMarketOpen=_pos(opened), regularMarketDayHigh=_pos(d.get("HIGH")),
                   regularMarketDayLow=_pos(d.get("LOW")), regularMarketVolume=volume, currency=currency,
                   marketCap=_pos(d.get("ISSUECAPITALIZATION")), exchange="MCX", fullExchangeName="MOEX",
                   exchangeDataDelayedBy=15, priceHint=s.get("DECIMALS"))
        if row:
            row["marketState"] = "REGULAR" if state and now - ts < 45 * 60 else "CLOSED"
            row["_ttl"] = 60  # a quarter of an hour late anyway
            out[symbol] = row
    return out


def _moex_quotes(symbols):
    wanted = {_MOEX_LISTING.match(s).group(1): s for s in symbols}
    out = {}
    for kind, path in (("shares", "engines/stock/markets/shares/boards/TQBR/securities.json"),
                       ("index", "engines/stock/markets/index/securities.json")):
        ids = [i for i, s in wanted.items() if s not in out and _moex_kinds.get(i, kind) == kind]
        if not ids:
            continue
        answer = moex_get(path, iss__only="securities,marketdata", securities=",".join(ids))
        found = parse_moex(answer, kind, {i: wanted[i] for i in ids})
        for r in table(answer, "securities"):
            _moex_kinds[r["SECID"]] = kind
        out.update(found)
    return out


def _splits_of(secid):
    if not _moex_splits or time.monotonic() - _moex_splits["at"] > 86400:
        rows = {}
        for r in table(moex_get("statistics/engines/stock/splits.json"), "splits"):
            rows.setdefault(r["secid"], []).append((r["tradedate"], r["after"] / r["before"]))
        _moex_splits.update(at=time.monotonic(), rows=rows)
    return dict(_moex_splits["rows"].get(secid) or [])


def moex_frame(candles, interval, splits):
    """A frame of ISS candles. Their prices are adjusted for splits, their volumes are not. The short weekend sessions
    stay out of the daily bars: the exchange's trading days are Monday to Friday."""
    times, rows = [], []
    for c in candles:
        t = datetime.strptime(c["begin"], "%Y-%m-%d %H:%M:%S")
        if interval in _DAILY and t.weekday() > 4:
            continue
        times.append(t)
        rows.append([c["open"], c["high"], c["low"], c["close"], float(c["volume"] or 0)])
    n = len(rows)
    ratios, seen = [1.0] * n, set()
    for i, t in enumerate(times):
        day = t.date().isoformat()
        for d, ratio in splits.items():
            if d not in seen and i and times[i - 1].date().isoformat() < d <= day:
                ratios[i] = ratio
                seen.add(d)
    later = 1.0
    for i in range(n - 1, -1, -1):  # back to what traded; _yahoo_frame adjusts all of it again
        rows[i] = [p * later for p in rows[i][:4]] + [rows[i][4]]
        later *= ratios[i]
    factors, f = [1.0] * n, 1.0
    for i in range(n - 1, -1, -1):
        factors[i] = f
        f /= ratios[i]
    return _yahoo_frame(times, rows, ratios, [0.0] * n, factors, _MSK)


def _moex_history(secid, interval, start, end):
    if secid not in _moex_kinds:
        _moex_quotes([secid + ".ME"])
    kind = _moex_kinds.get(secid)
    if not kind:
        raise NotFound(f"The Moscow Exchange has no symbol {secid}.")
    daily = interval in _DAILY
    code, span = (24, 480) if daily else (60, 28) if _MINUTES[interval] >= 60 else (10, 5) if interval in ("30m",) else (1, 0)
    first_day = max(start, date(1997, 1, 1))
    if not daily:  # what an answer of 500 candles or a few of them hold
        first_day = max(first_day, end - timedelta(days={60: 200, 10: 25, 1: 4}[code]))
    path = f"engines/stock/markets/{kind}/securities/{secid}/candles.json"

    def window(w):
        rows, at = [], 0
        while True:
            part = table(moex_get(path, interval=code, start=at, **{"from": w[0], "till": w[1]}), "candles")
            rows += part
            at += len(part)
            if len(part) < 500:
                return rows

    windows = []
    hi = end
    while hi >= first_day:
        lo = max(first_day, hi - timedelta(days=span))
        windows.append((lo.isoformat(), hi.isoformat()))
        hi = lo - timedelta(days=1)
    candles = []
    for i in range(0, len(windows), _PARALLEL):
        parts = _parallel(window, windows[i:i + _PARALLEL])
        for p in parts:
            candles = p + candles
        if candles and not parts[-1]:
            break
    df = moex_frame(candles, interval, _splits_of(secid) if kind == "shares" else {})
    if df.empty:
        raise NotFound(f"The Moscow Exchange has no {interval} prices of {secid} from {start} to {end}.")
    if daily:
        df = _gathered(df, interval)
    elif _MINUTES[interval] != code:
        df = df.resample(f"{_MINUTES[interval]}min").agg(
            {"Open": "first", "High": "max", "Low": "min", "Close": "last", "Adj Close": "last", "Volume": "sum",
             "Dividends": "sum", "Stock Splits": "max"}).dropna(subset=["Close"])
    return df, {"currency": "RUB", "exchangeTz": _MSK.key, "exchange": "MCX", "source": "moex",
                "instrumentType": "INDEX" if kind == "index" else None}

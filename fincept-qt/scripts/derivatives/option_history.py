"""Daily option history from public files, for the F&O tab (no API key, nothing paid).

Commands (one JSON object on stdout; a handled failure is {"ok": false, "status", "message"}, as in
deriv_market.py):

  option_history.py sessions <NSE|BSE> <YYYY-MM-DD> [<YYYY-MM-DD> ...]
      Closing prices of all option contracts on those days from the exchange's own archive, one file a day
      (NSE 1.4 MB, BSE 0.2 MB):
      {"ok": true, "exchange", "days": [{"date", "names": [[name, price of the underlying, call volume, put volume,
       call open interest, put open interest, [[expiry, strike, call, put], ...]], ...]}, ...], "message"}
      Volume and open interest are in shares and cover every expiry. The expiries are those at most MAX_DAYS away,
      each with the strike nearest to the underlying's price at which both a call and a put traded that day.
      A day without a session has no names. After a failed download no further day is tried: "message" says why.
  option_history.py us <SYMBOL> <from YYYY-MM-DD>
      Daily implied and realised volatility (decimals) of a US stock or ETF from the public dataset
      "post-no-preference/options" on DoltHub: {"ok": true, "symbol", "rows": [[date, iv, hv or null], ...]}
"""

import csv
import io
import re
import sys
import time
import zipfile
from collections import defaultdict
from datetime import date

from deriv_market import UA, emit, fail, num

ARCHIVE = {
    "NSE": "https://nsearchives.nseindia.com/content/fo/BhavCopy_NSE_FO_0_0_0_{:%Y%m%d}_F_0000.csv.zip",
    "BSE": "https://www.bseindia.com/download/Bhavcopy/Derivative/BhavCopy_BSE_FO_0_0_0_{:%Y%m%d}_F_0000.CSV",
}
MAX_DAYS = 100    # an expiry further away says little about today's volatility
NEAR = 0.05       # and so does a strike further from the underlying's price
PAUSE_S = 0.3     # between two files
DOLTHUB = "https://www.dolthub.com/api/v1alpha1/post-no-preference/options/master"


def day_file(session, exchange, day):
    """The text of that day's file; empty when the exchange has none."""
    r = session.get(ARCHIVE[exchange].format(day), timeout=(15, 60))
    if r.status_code == 404:
        return ""
    r.raise_for_status()
    data = r.content
    if data[:2] == b"PK":
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            data = archive.read(archive.namelist()[0])
    text = data.decode("utf-8", "replace")
    return text if text.startswith("TradDt") else ""  # BSE answers with its home page when there is no file


def day_names(text, exchange, day):
    """Every underlying of one day's file, as described above."""
    spot = {}
    totals = defaultdict(lambda: [0.0, 0.0, 0.0, 0.0])
    legs = defaultdict(dict)  # (name, expiry) -> strike -> [call, put], traded ones only
    for row in csv.DictReader(io.StringIO(text)):
        kind = row.get("OptnTp")
        if kind not in ("CE", "PE"):
            continue
        name, put = row["TckrSymb"], kind == "PE"
        price = num(row["UndrlygPric"])
        volume, interest = num(row["TtlTradgVol"]) or 0.0, num(row["OpnIntrst"]) or 0.0
        if exchange == "NSE":
            volume *= num(row["NewBrdLotQty"]) or 0.0  # NSE counts contracts here, BSE shares
        if not price or price <= 0:
            continue
        spot[name] = price
        totals[name][put] += volume
        totals[name][2 + put] += interest
        close, strike = num(row["ClsPric"]), num(row["StrkPric"])
        left = (date.fromisoformat(row["XpryDt"]) - day).days
        if volume > 0 and close and strike and 0 < left <= MAX_DAYS and abs(strike / price - 1) <= NEAR:
            legs[(name, row["XpryDt"])].setdefault(strike, [None, None])[put] = close
    expiries = defaultdict(list)
    for (name, expiry), strikes in sorted(legs.items()):
        both = [(abs(k - spot[name]), k, pair) for k, pair in strikes.items() if None not in pair]
        if both:
            _, strike, (call, put) = min(both)
            expiries[name].append([expiry, strike, call, put])
    return [[name, spot[name], *totals[name], expiries[name]] for name in sorted(spot)]


def sessions(exchange, days, get_file=None, pause=PAUSE_S):
    exchange = exchange.strip().upper()
    if exchange not in ARCHIVE:
        return fail("bad_request", "Unknown exchange " + exchange)
    try:
        days = [date.fromisoformat(d) for d in days]
    except ValueError:
        return fail("bad_request", "A day is written YYYY-MM-DD.")
    if get_file is None:
        import requests
        session = requests.Session()
        session.headers.update({"User-Agent": UA["User-Agent"]})

        def get_file(day):
            return day_file(session, exchange, day)
    out, message = [], ""
    for i, day in enumerate(days):
        if i:
            time.sleep(pause)
        try:
            out.append({"date": day.isoformat(), "names": day_names(get_file(day), exchange, day)})
        except (OSError, KeyError, ValueError, zipfile.BadZipFile) as e:  # requests' errors are OSErrors
            message = "The {} file of {} could not be read: {}".format(exchange, day.isoformat(), str(e)[:200])
            break
    if not out and message:
        return fail("feed_unavailable", message)
    return {"ok": True, "exchange": exchange, "days": out, "message": message}


def us(symbol, since, get=None):
    symbol = symbol.strip().upper()
    if not re.fullmatch(r"[A-Z][A-Z0-9.-]{0,9}", symbol):
        return fail("bad_symbol", "Not a US ticker: " + symbol)
    since = date.fromisoformat(since)
    query = ("SELECT date, iv_current, hv_current FROM volatility_history WHERE act_symbol = '{}' "
             "AND date >= '{}' ORDER BY date").format(symbol.replace("-", "."), since.isoformat())
    if get is None:
        import requests

        def get(q):
            r = requests.get(DOLTHUB, params={"q": q}, headers=UA, timeout=(15, 110))
            r.raise_for_status()
            return r.json()
    try:
        reply = get(query)
    except (OSError, ValueError) as e:
        return fail("feed_unavailable", "The volatility history of {} could not be loaded: {}".format(symbol, str(e)[:200]))
    if reply.get("query_execution_status") not in ("Success", "RowLimit"):
        return fail("feed_unavailable", "The volatility history of {} could not be loaded: {}".format(
            symbol, str(reply.get("query_execution_message") or "no reason given")[:200]))
    rows = [[r["date"], num(r.get("iv_current")), num(r.get("hv_current"))] for r in reply.get("rows") or []]
    rows = [r for r in rows if r[1] and r[1] > 0]
    if not rows:
        return fail("no_data", "The public dataset holds no implied volatility of {}.".format(symbol))
    return {"ok": True, "symbol": symbol, "rows": rows}


def main(argv):
    try:
        if len(argv) >= 3 and argv[0] == "sessions":
            return emit(sessions(argv[1], argv[2:]))
        if len(argv) == 3 and argv[0] == "us":
            return emit(us(argv[1], argv[2]))
        return emit(fail("bad_request", "usage: option_history.py sessions <NSE|BSE> <day> ... | us <SYMBOL> <from>"))
    except Exception as e:  # the terminal reads one JSON object, whatever happened
        return emit(fail("feed_unavailable", "The option history could not be loaded: {}".format(str(e)[:200])))


if __name__ == "__main__":
    main(sys.argv[1:])

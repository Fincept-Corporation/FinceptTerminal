#!/usr/bin/env python3
"""wmshare (WinMale): China A-share, Hong Kong and US stocks and ETFs - prices, statements, ready-made ratios, filings.

Commands:
    quote <symbol>                               last end-of-day figures of one stock or ETF
    kline <symbol> [limit=120] [adjust=none]     daily bars, oldest first; adjust none | qfq (forward) | hfq (backward)
    financials <symbol> [years=5] [statement=income]
                                                 annual statement: income | balance | cashflow
    indicators <symbol> <code> [code ...]        ready-made ratios, e.g. ROE_TTM_LAST PCT_PE_TTM_10Y_LAST (up to 20)
    codes <text> [limit=20]                      look up indicator codes, e.g. ROE (no request is sent)
    announcements <symbol> [limit=20]            company announcements, newest first (China and Hong Kong only)
    screen <where> [limit=50]                    whole China A-share market, e.g. "$ROE_TTM_LAST > 0.15 && $PE_TTM_LAST < 20"
    status                                       how the source is used (account or guest) and whether it answers

Symbols: 600519 or 600519.SS, 000001.SZ, 0700.HK, AAPL, BRK-B.
Units: ratios and changes are fractions (0.05 = 5 %), volume is in shares, prices and market values in the currency
of the listing. Works without an account on a small allowance shared by all guests; WMSHARE_CLIENT_ID and
WMSHARE_CLIENT_SECRET (Settings > Credentials) use your own. Meant for single stocks, not for bulk downloads.
"""

import base64
import os
import re
import sys
from urllib.parse import parse_qs, urlsplit

import fincept_connector as fc
import fincept_json

SOURCE = "wmshare"
DOCS = "https://open.winmale.com"
STATEMENTS = ("income", "balance", "cashflow")
ADJUSTMENTS = ("none", "qfq", "hfq")
CURRENCY = {"cn": "CNY", "hk": "HKD", "us": "USD"}
# What the source writes as 0 when it does not know it: a price, an average or a market value is never 0.
NEVER_ZERO = ("close", "ma20", "ma60", "ma120", "mv", "mv_free", "vol_ratio_5")
MAX_CODES = 20


class Refused(Exception):
    """A failure with a sentence for the user."""

    def __init__(self, message, code, **more):
        super().__init__(message)
        self.payload = {"success": False, "error": message, "code": code, **more}


def symbol_of(text):
    """(symbol as the source writes it, market) of a symbol as the terminal or a user writes it."""
    s = (text or "").strip().upper()
    m = re.fullmatch(r"(?:(?:SH|SZ|BJ)(\d{6})|(\d{6})(?:\.(?:SS|SH|SZ|BJ))?)", s)
    if m:
        return m[1] or m[2], "cn"
    m = re.fullmatch(r"(\d{1,5})\.HK|(\d{5})", s)
    if m:
        return (m[1] or m[2]).zfill(5), "hk"
    # A dot is a share class only for A to C (BRK.B); VOD.L or 7203.T are other exchanges.
    m = re.fullmatch(r"([A-Z]{1,6})(?:-([A-Z])|\.([A-C]))?", s)
    if m:
        share_class = m[2] or m[3]
        return m[1] + (f"_{share_class}" if share_class else ""), "us"
    raise Refused(f"{text!r} is not a symbol this source covers: China (600519 or 600519.SS), Hong Kong (0700.HK) "
                  "or the US (AAPL).", "bad_args")


def count_of(text, default, most):
    if text in (None, ""):
        return default
    try:
        n = int(text)
    except ValueError:
        raise Refused(f"Invalid argument {text!r}: expected a whole number.", "bad_args") from None
    if n < 1:
        raise Refused("Invalid argument: the number must be 1 or more.", "bad_args")
    return min(n, most)


def choice_of(text, choices, what):
    value = (text or choices[0]).strip().lower()
    if value not in choices:
        raise Refused(f"Invalid {what} {text!r}: must be one of {', '.join(choices)}.", "bad_args")
    return value


def direct_link(url):
    """The document itself. The source hands out links through its own counter: /v1/out?u=<address, base64url>."""
    if not url:
        return None
    parts = urlsplit(url)
    if parts.path.endswith("/v1/out"):
        packed = parse_qs(parts.query).get("u", [""])[0]
        try:
            url = base64.urlsafe_b64decode(packed + "=" * (-len(packed) % 4)).decode("utf-8")
        except ValueError:
            return None
    return url if url.startswith(("https://", "http://")) else None


def client():
    try:
        import wmshare
    except ImportError as e:
        raise Refused(f"wmshare needs the Python package {e.name!r}, which is not installed: open "
                      "Settings > Python Env and press Install Missing", "not_supported") from None
    # Only the two keys: no other setting of the environment may point the secret at another host.
    keys = {k: v for k in ("WMSHARE_CLIENT_ID", "WMSHARE_CLIENT_SECRET") if (v := os.environ.get(k, "").strip())}
    if len(keys) == 1:
        missing = ({"WMSHARE_CLIENT_ID", "WMSHARE_CLIENT_SECRET"} - set(keys)).pop()
        raise Refused(f"wmshare needs both keys: {missing} is missing. Save it in Settings > Credentials, or remove "
                      "the other one to use the source as a guest.", "missing_key", env_key=missing, docs_url=DOCS)
    return wmshare.Client.from_env(env=keys, timeout=25.0, retries=1, max_retry_after=5.0)


def quote(c, args):
    symbol, market = symbol_of(args[0])
    row = dict(c.kline.snapshot(symbol) or {})
    if not row.get("close") or not row.get("kline_date"):
        raise Refused(f"No data for {args[0]}: the source does not know this symbol.", "no_data")
    for name in NEVER_ZERO:
        if not row.get(name):
            row[name] = None
    if row.get("ma60") is None:
        row["ma60_up"] = None
    out = {"symbol": args[0].upper(), "name": row.get("name") or None, "date": row["kline_date"],
           "currency": CURRENCY[market], "close": row["close"], "change_ratio": row.get("percent"),
           "volume": row.get("volume"), "turnover": row.get("amount"), "market_value": row["mv"],
           "free_float_value": row["mv_free"], "volume_ratio_5d": row["vol_ratio_5"]}
    for name in ("chg_5d", "chg_10d", "chg_20d", "chg_90d", "roi_1y", "ma20", "ma60", "ma120", "ma60_up", "is_st",
                 "is_suspend"):
        out[name] = row.get(name)
    return {"data": [out]}


def kline(c, args):
    symbol, market = symbol_of(args[0])
    limit = count_of(args[1] if len(args) > 1 else "", 120, 500)
    adjust = choice_of(args[2] if len(args) > 2 else "", ADJUSTMENTS, "adjust")
    bars = c.kline.bars(symbol, n=limit, adj=None if adjust == "none" else adjust).to_dict("records")
    if not bars:
        raise Refused(f"No data for {args[0]}: the source has no daily bars of this symbol.", "no_data")
    names = ("date", "open", "high", "low", "close", "volume")
    rows = [{**{n: b.get(n) for n in names}, "turnover": b.get("amount"), "change_ratio": b.get("percent")} for b in bars]
    return {"data": rows, "symbol": args[0].upper(), "currency": CURRENCY[market], "adjust": adjust}


def financials(c, args):
    symbol, market = symbol_of(args[0])
    years = count_of(args[1] if len(args) > 1 else "", 5, 12)
    statement = choice_of(args[2] if len(args) > 2 else "", STATEMENTS, "statement")
    lines = getattr(c.statements, statement)(symbol, years=years).to_dict("records")
    periods = sorted({p for line in lines for p in (line.get("vals") or {})}, reverse=True)
    if not periods:
        raise Refused(f"No data for {args[0]}: the source has no {statement} statement of this symbol.", "no_data")
    rows = [{"item": line.get("k"), "name_cn": line.get("cn"), **{p: line["vals"].get(p) for p in periods}}
            for line in lines if line.get("vals")]
    currency = {"cn": "CNY", "hk": "CNY (converted by the source)", "us": "the company's reporting currency"}[market]
    return {"data": rows, "symbol": args[0].upper(), "statement": statement, "currency": currency}


def known_code(catalogue, text):
    """The indicator code of the source for what a user writes: with or without $ and _LAST."""
    code = "$" + text.strip().lstrip("$").upper()
    for candidate in (code, code + "_LAST"):
        if catalogue.metric(candidate):
            return candidate
    raise Refused(f"Unknown indicator {text!r}. The command codes <text> looks up what there is.", "bad_args")


def indicators(c, args):
    symbol, _ = symbol_of(args[0])
    wanted = [a for arg in args[1:] for a in re.split(r"[,\s]+", arg) if a]
    if len(wanted) > MAX_CODES:
        raise Refused(f"Invalid argument: at most {MAX_CODES} indicators at a time.", "bad_args")
    codes = list(dict.fromkeys(known_code(c.catalog, a) for a in wanted))
    rows = []
    for code in codes:
        got = c.indicator.get(symbol, code, with_asof=True) or {}
        rows.append({"code": code, "name_cn": (c.catalog.metric(code) or {}).get("cn"), "value": got.get("value"),
                     "as_of": got.get("as_of") or None, "period": got.get("period") or None})
    if all(r["value"] is None for r in rows):
        raise Refused(f"No data for {args[0]}: the source has none of these indicators for it.", "no_data")
    return {"data": rows, "symbol": args[0].upper()}


def codes(c, args):
    limit = count_of(args[1] if len(args) > 1 else "", 20, 200)
    found = [{"code": m["code"], "name_cn": m.get("cn")}
             for m in c.catalog.search(args[0].strip().lstrip("$"), kind="metric", limit=5000)]
    if not found:
        raise Refused(f"No indicators found for {args[0]!r}.", "no_data")
    # What the screen command and most users want first: the latest value, then the short names.
    found.sort(key=lambda r: (not r["code"].endswith("_LAST"), len(r["code"]), r["code"]))
    return {"data": found[:limit], "total": len(found)}


def announcements(c, args):
    symbol, market = symbol_of(args[0])
    if market == "us":
        raise Refused("Announcements of US companies are not supported by this source; SEC filings are in "
                      "Equity Research.", "not_supported")
    limit = count_of(args[1] if len(args) > 1 else "", 20, 100)
    rows = [{"date": n.get("date"), "title": n.get("title"), "type": n.get("type"), "company": n.get("name"),
             "url": direct_link(n.get("url")), "pdf_url": direct_link(n.get("pdf_url"))}
            for n in c.notice.list(symbol, window="1y", limit=limit).to_dict("records")]
    if not rows:
        raise Refused(f"No data for {args[0]}: no announcements in the last year.", "no_data")
    rows.sort(key=lambda r: r["date"] or "", reverse=True)
    return {"data": rows, "symbol": args[0].upper()}


def screen(c, args):
    limit = count_of(args[1] if len(args) > 1 else "", 50, 200)
    answer = c.screener.query(args[0], limit=limit)
    data = answer.get("data") or {}
    rows = data["rows"].to_dict("records") if data.get("rows") is not None else []
    if not rows:
        raise Refused("No data: no stock meets this condition.", "no_data")
    rows = [{k.lstrip("$"): v for k, v in r.items()} for r in rows]
    return {"data": rows, "total": data.get("count"), "as_of": answer.get("as_of"), "where": args[0]}


def status(c, args):
    import wmshare
    row = c.kline.last("600519") or {}
    return {"data": [{"access": "guest" if c.auth_mode == "public_pool" else "your account", "answers": bool(row),
                      "last_trading_day": row.get("date"), "sdk_version": wmshare.__version__}], "docs_url": DOCS}


COMMANDS = {  # name: (function, least number of arguments, usage)
    "quote": (quote, 1, "quote <symbol>"),
    "kline": (kline, 1, "kline <symbol> [limit] [adjust]"),
    "financials": (financials, 1, "financials <symbol> [years] [statement]"),
    "indicators": (indicators, 2, "indicators <symbol> <code> [code ...]"),
    "codes": (codes, 1, "codes <text> [limit]"),
    "announcements": (announcements, 1, "announcements <symbol> [limit]"),
    "screen": (screen, 1, "screen <where> [limit]"),
    "status": (status, 0, "status"),
}


def failure(e):
    """One plain English sentence for what the SDK raises; its own messages are Chinese and name its internals."""
    kind, code = type(e).__name__, str(getattr(e, "code", "") or "")
    own_key = bool(os.environ.get("WMSHARE_CLIENT_ID", "").strip())
    if kind == "AuthError" and code != "ip_banned":
        return {"error": "wmshare did not accept the keys: check WMSHARE_CLIENT_ID and WMSHARE_CLIENT_SECRET in "
                         "Settings > Credentials.", "code": "auth_failed", "env_key": "WMSHARE_CLIENT_ID", "docs_url": DOCS}
    if kind in ("QuotaError", "LimitError") or code == "ip_banned":
        if kind == "LimitError" and code in ("limit", "range"):
            return {"error": "Invalid argument: that is more than the source gives in one request.", "code": "bad_args"}
        return {"error": "The allowance of your wmshare account is used up or its rate limit is reached. Try again later."
                if own_key else "The allowance wmshare shares among all guests is used up or limited right now. Try again "
                "later, or save keys of your own in Settings > Credentials.", "code": "rate_limited", "docs_url": DOCS}
    if kind == "CatalogError":
        return {"error": "Unknown indicator in the request. The command codes <text> looks up what there is.",
                "code": "bad_args"}
    if kind in ("UsageError", "ApiError"):
        return {"error": "wmshare could not read the request: check the symbol, the indicator codes and the condition "
                         '(for example "$ROE_TTM_LAST > 0.15 && $PE_TTM_LAST < 20").', "code": "bad_args"}
    if kind == "DataError":
        return {"error": "wmshare sent figures that failed its own plausibility check; they are not shown.",
                "code": "upstream_down"}
    if kind in ("TransportError", "ServerError", "StreamResetError"):
        return {"error": "wmshare did not answer in time or could not be reached. Try again later.",
                "code": "upstream_down"}
    return {"error": fc.request_error(SOURCE, e, secret=os.environ.get("WMSHARE_CLIENT_SECRET"))}


def main():
    command = sys.argv[1] if len(sys.argv) > 1 else ""
    args = sys.argv[2:]
    if command not in COMMANDS:
        usage = "; ".join(u for _, _, u in COMMANDS.values())
        fincept_json.emit({"success": False, "error": f"Unknown command {command!r}. Usage: {usage}" if command
                           else f"Usage: wmshare_data.py <command>: {usage}", "code": "bad_args"})
        return 1
    run, least, usage = COMMANDS[command]
    if len([a for a in args[:least] if a.strip()]) < least:
        fincept_json.emit({"success": False, "error": f"Missing argument. Usage: {usage}", "code": "bad_args"})
        return 1
    try:
        with fincept_json.stdout_to_stderr():  # the SDK's hints
            result = run(client(), args)
        fincept_json.emit({"success": True, "source": SOURCE, **result})
        return 0
    except Refused as e:
        fincept_json.emit(e.payload)
    except Exception as e:  # noqa: BLE001 - whatever the SDK raises becomes one JSON answer
        print(fc.scrub(f"{type(e).__name__}: {e}", os.environ.get("WMSHARE_CLIENT_SECRET")), file=sys.stderr)
        fincept_json.emit({"success": False, **failure(e)})
    return 1


if __name__ == "__main__":
    sys.exit(main())

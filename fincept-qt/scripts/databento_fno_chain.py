"""
Databento FNO Chain Provider
=============================
Fetches option chain data from Databento for the FNO tab.
Produces OptionChain-compatible JSON for C++ consumption.

Everything is from one finished session, which the reply names in "session_date": the last
trade and volume of each option, its bid and ask at the close (0 when there was no two-sided
market, or the key has no access to quotes), the underlying's close and the open interest.

Commands (JSON args on argv, or `--stdin` to read them from standard input):
    list_expiries  {"symbol": "SPY"}
    get_chain      {"symbol": "SPY", "expiry": "2026-06-20"}
Both take an optional "date" (YYYY-MM-DD): that session instead of the last finished one.

The Databento API key is taken from args["api_key"] when present, else from the
DATABENTO_API_KEY environment variable (PythonRunner injects it from the
terminal's secure storage). Never pass the key on argv: any process running as
the same user can read another process's command line.

Called via PythonRunner from OptionChainService (args on stdin):
    python databento_fno_chain.py get_chain --stdin  <<< '{"symbol": "SPY", "expiry": "2026-06-20"}'
"""

import sys
import json
import os
from datetime import date as Date, datetime, timedelta
from typing import Dict, List, Any, Optional

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from databento_provider import DatabentoProvider, DATABENTO_AVAILABLE, DATABENTO_ERROR
import fincept_json  # NaN/Infinity-safe JSON boundary (scripts/, put on sys.path above)


def _diag(message: str) -> None:
    """One diagnostic line on stderr (stdout is the JSON result channel)."""
    sys.stderr.write(f"[databento_fno_chain] {message}\n")
    sys.stderr.flush()


def _fail(message: str, **extra: Any) -> Dict[str, Any]:
    """Failure envelope.

    `error` carries the human-readable message as a STRING. PythonRunner treats any
    non-empty `error` value as a failed run and surfaces that value as the error text,
    so a boolean `true` there reached the UI as the literal word "true". `message` is
    kept alongside for older readers of this payload.
    """
    out: Dict[str, Any] = {"error": message, "message": message,
                           "timestamp": int(datetime.now().timestamp())}
    out.update(extra)
    return out


def _provider_failure(res: Dict[str, Any]) -> Dict[str, Any]:
    """Re-shape a DatabentoProvider error dict (error=True + message) into _fail()."""
    return _fail(str(res.get("message") or res.get("error") or "Databento request failed"),
                 **{k: v for k, v in res.items() if k not in ("error", "message", "timestamp")})


def _parse_expiration(exp_str: str) -> Optional[datetime]:
    """Parse Databento expiration field (nanosecond epoch, ISO, or date string)."""
    s = str(exp_str).strip()
    if s.isdigit() and len(s) >= 16:
        try:
            return datetime.utcfromtimestamp(int(s) // 1_000_000_000)
        except (ValueError, OSError):
            pass
    if len(s) >= 10:
        try:
            return datetime.strptime(s[:10], "%Y-%m-%d")
        except ValueError:
            pass
    return None


def _api_key(args: Dict[str, Any]) -> str:
    """args["api_key"] if given, else the DATABENTO_API_KEY environment variable."""
    return str(args.get("api_key") or "").strip() or os.environ.get("DATABENTO_API_KEY", "").strip()


# Contracts per chain: the daily bars of each are paid for.
_MAX_CONTRACTS = 400


def _expiry_date(definition: Dict[str, Any]) -> Optional[Date]:
    exp = _parse_expiration(definition.get("expiration", ""))
    return exp.date() if exp else None


def list_expiries(args: Dict[str, Any]) -> Dict[str, Any]:
    api_key = _api_key(args)
    symbol = args.get("symbol", "SPY")

    try:
        provider = DatabentoProvider(api_key)
        defs = provider.session_definitions(symbol, args.get("date"))
        if defs.get("error"):
            return _provider_failure(defs)

        # An option trades until the afternoon of its expiry day, New York time (UTC-5; the
        # hour of summer time makes no difference to the date while the market is open).
        today = (datetime.utcnow() - timedelta(hours=5)).date()
        dates = {_expiry_date(d) for d in defs.get("data", [])}
        expiries = sorted(d.isoformat() for d in dates if d is not None and d >= today)
        return {
            "symbol": symbol,
            "expiries": expiries,
            "count": len(expiries),
            "timestamp": int(datetime.now().timestamp()),
        }

    except Exception as e:
        return _fail(f"Failed to list expiries: {e}", symbol=symbol)


def get_chain(args: Dict[str, Any]) -> Dict[str, Any]:
    api_key = _api_key(args)
    symbol = args.get("symbol", "SPY")
    expiry = args.get("expiry", "")
    strike_window_pct = int(args.get("strike_window_pct", "30"))

    if not expiry:
        return _fail("expiry is required")

    try:
        provider = DatabentoProvider(api_key)

        # Step 1: Fetch definitions (cached 24h on disk)
        defs = provider.session_definitions(symbol, args.get("date"))
        if defs.get("error"):
            return _provider_failure(defs)
        day = str(defs.get("date") or "")

        # The contracts of exactly this expiry: with daily expiries the next day's is another
        # contract at the same strike.
        target_expiry = datetime.strptime(expiry, "%Y-%m-%d").date()
        contracts = [d for d in defs.get("data", [])
                     if _expiry_date(d) == target_expiry
                     and str(d.get("instrument_class", "")).upper().strip() in ("C", "P")
                     and d.get("strike_price", 0) > 0]
        if not contracts:
            return _fail(f"No options found for {symbol} expiry {expiry}")

        # Step 2: Fetch underlying spot price
        spot = provider.underlying_close(symbol, day)

        # Step 3: Near the money, when the spot is known, and the nearest strikes first: a cut
        # anywhere else would leave holes in the chain.
        if spot > 0:
            band = spot * strike_window_pct / 100.0
            contracts = [d for d in contracts if abs(d["strike_price"] - spot) <= band] or contracts
        listed = len(contracts)
        centre = spot if spot > 0 else sorted(d["strike_price"] for d in contracts)[listed // 2]
        contracts.sort(key=lambda d: (abs(d["strike_price"] - centre), d["strike_price"], d["instrument_class"]))
        contracts = contracts[:_MAX_CONTRACTS]

        # Step 4: Daily bars, closing quotes, and open interest from the OPRA statistics schema.
        # ohlcv-1d carries no OI, so without this every strike reported OI 0 (PCR 0, a
        # meaningless max pain). Empty when the schema is not licensed / not published yet; then
        # "oi_available" is false and the terminal shows OI figures as unavailable.
        option_symbols = [d["raw_symbol"] for d in contracts]
        bars = _fetch_option_bars(provider, option_symbols, day)
        quotes = _fetch_closing_quotes(provider, option_symbols, day)
        if not bars and not quotes:
            return _fail(f"No {symbol} option expiring {expiry} traded or was quoted on {day}")
        open_interest = _fetch_option_oi(provider, option_symbols, day)

        # Step 5: One row per strike
        by_strike: Dict[float, Dict[str, Any]] = {}
        for d in contracts:
            row = by_strike.setdefault(d["strike_price"], {
                "strike": d["strike_price"],
                "lot_size": 100,
                "ce_token": 0, "pe_token": 0,
                "ce_symbol": "", "pe_symbol": "",
                "ce_bid": 0.0, "ce_ask": 0.0, "ce_ltp": 0.0,
                "ce_volume": 0, "ce_oi": 0,
                "pe_bid": 0.0, "pe_ask": 0.0, "pe_ltp": 0.0,
                "pe_volume": 0, "pe_oi": 0,
            })
            side = "ce" if str(d["instrument_class"]).upper().strip() == "C" else "pe"
            bar = bars.get(d["raw_symbol"], {})
            row[f"{side}_token"] = int(d["instrument_id"])
            row[f"{side}_symbol"] = d["raw_symbol"]
            row[f"{side}_bid"], row[f"{side}_ask"] = quotes.get(d["raw_symbol"], (0.0, 0.0))
            row[f"{side}_ltp"] = bar.get("close", 0.0)
            row[f"{side}_volume"] = bar.get("volume", 0)
            row[f"{side}_oi"] = int(open_interest.get(d["raw_symbol"], 0))

        # A strike nobody traded still counts for the put/call ratio when it has open interest.
        rows = [row for _, row in sorted(by_strike.items())
                if any(row[f"{side}_{field}"] > 0 for side in ("ce", "pe") for field in ("ltp", "bid", "oi"))]

        return {
            "symbol": symbol,
            "expiry": expiry,
            "session_date": day,
            "spot": spot,
            "rows": rows,
            "count": len(rows),
            "contracts_listed": listed,
            "contracts_loaded": len(contracts),
            "oi_available": bool(open_interest),
            "timestamp": int(datetime.now().timestamp()),
        }

    except Exception as e:
        return _fail(f"Failed to fetch chain: {e}", symbol=symbol, expiry=expiry)


# Databento StatType.OPEN_INTEREST; the value is carried in the record's `quantity`.
_STAT_OPEN_INTEREST = 9
# Databento's "undefined" sentinel for the int32 quantity field.
_UNDEF_STAT_QUANTITY = 2147483647


def _fetch_option_oi(
    provider: DatabentoProvider,
    symbols: List[str],
    day: str,
) -> Dict[str, int]:
    """Open interest per raw option symbol from OPRA.PILLAR `statistics`: the figure
    published on the morning of `day`, before trading.

    Returns {} when the schema is unavailable (not licensed / not yet published)
    or on any error — callers treat an empty dict as "OI not available".
    """
    if not symbols:
        return {}

    try:
        target_date = datetime.strptime(day, "%Y-%m-%d")
        st_start, st_end = provider._clamp_window(
            provider.OPRA_DATASET, target_date, target_date + timedelta(days=1),
            schema="statistics"
        )

        cache_key = provider.request_key("fno_oi", day, symbols)
        cached = provider._cache_load(cache_key, max_age_seconds=6 * 3600)
        if cached is not None:
            return cached

        data = provider.client.timeseries.get_range(
            dataset=provider.OPRA_DATASET,
            schema="statistics",
            symbols=symbols,
            stype_in="raw_symbol",
            start=st_start.strftime("%Y-%m-%dT%H:%M:%S"),
            end=st_end.strftime("%Y-%m-%dT%H:%M:%S"),
        )

        oi: Dict[str, int] = {}
        latest_ts: Dict[str, Any] = {}
        try:
            import pandas as pd  # noqa: F401
            df = data.to_df()
            if not df.empty and "stat_type" in df.columns and "symbol" in df.columns:
                df = df[df["stat_type"] == _STAT_OPEN_INTEREST]
                for sym, grp in df.groupby("symbol"):
                    # Last OI print in the window for this contract.
                    r = grp.iloc[-1]
                    q = int(r.get("quantity", 0))
                    if 0 <= q < _UNDEF_STAT_QUANTITY:
                        oi[str(sym)] = q
        except ImportError:
            for rec in data:
                if int(getattr(rec, "stat_type", 0)) != _STAT_OPEN_INTEREST:
                    continue
                sym = str(getattr(rec, "symbol", ""))
                q = int(getattr(rec, "quantity", 0))
                ts = getattr(rec, "ts_event", 0)
                if not sym or not (0 <= q < _UNDEF_STAT_QUANTITY):
                    continue
                if sym not in latest_ts or ts >= latest_ts[sym]:
                    latest_ts[sym] = ts
                    oi[sym] = q

        if oi:
            provider._cache_save(cache_key, oi)
        return oi

    except Exception as exc:
        # The chain is still delivered (as success) — without OI.
        _diag(f"WARNING Open interest fetch failed symbols={len(symbols)} error={type(exc).__name__}")
        return {}


def _fetch_option_bars(provider: DatabentoProvider, symbols: List[str], day: str) -> Dict[str, Dict[str, Any]]:
    """The daily bar of each option on `day` (DatabentoProvider.daily_bars). A contract that did not
    trade has none. Raises when the request fails: that is not "no trades"."""
    cache_key = provider.request_key("fno_bars", day, symbols)
    bars = provider._cache_load(cache_key, max_age_seconds=6 * 3600)
    if bars is None:
        bars = provider.daily_bars(provider.OPRA_DATASET, symbols, day)
        if bars:
            provider._cache_save(cache_key, bars)
    return bars


def _fetch_closing_quotes(provider: DatabentoProvider, symbols: List[str], day: str) -> Dict[str, List[float]]:
    """{symbol: [bid, ask]} at the close of `day`; {} when the key has no access to quotes: the
    chain is still delivered, with its last trades."""
    cache_key = provider.request_key("cbbo_close", day, symbols)
    book = provider._cache_load(cache_key, max_age_seconds=6 * 3600)
    if book is None:
        try:
            book = provider.closing_quotes(symbols, day)
        except Exception as exc:
            _diag(f"WARNING Closing quotes fetch failed symbols={len(symbols)} error={type(exc).__name__}")
            return {}
        if book["quotes"]:
            provider._cache_save(cache_key, book)
    return book["quotes"]


def main():
    if len(sys.argv) < 2:
        print(json.dumps(_fail("Usage: databento_fno_chain.py <command> [<json_args> | --stdin]",
                               commands=["list_expiries", "get_chain"],
                               databento_available=DATABENTO_AVAILABLE)), flush=True)
        sys.exit(1)

    command = sys.argv[1]

    if not DATABENTO_AVAILABLE:
        print(json.dumps(_fail(f"databento package not installed: {DATABENTO_ERROR}")), flush=True)
        sys.exit(1)

    args = {}
    if len(sys.argv) > 2:
        raw = sys.stdin.read() if sys.argv[2] == "--stdin" else sys.argv[2]
        try:
            args = json.loads(raw) if raw.strip() else {}
        except json.JSONDecodeError as e:
            print(json.dumps(_fail(f"Invalid JSON args: {e}")), flush=True)
            sys.exit(1)

    if command == "list_expiries":
        result = list_expiries(args)
    elif command == "get_chain":
        result = get_chain(args)
    else:
        result = _fail(f"Unknown command: {command}")

    # NaN/Infinity-safe (a NaN quote or greek made the whole chain invalid JSON).
    print(fincept_json.dumps(result), flush=True)


if __name__ == "__main__":
    main()

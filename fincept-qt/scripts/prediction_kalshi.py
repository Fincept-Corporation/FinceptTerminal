#!/usr/bin/env python3
"""Kalshi trading bridge for Fincept Terminal.

Invocation:
    python prediction_kalshi.py <command> --stdin      (payload JSON on stdin — what the terminal uses)
    python prediction_kalshi.py <command> <json_payload>

Commands:
    balance             — GET /portfolio/balance
    positions           — GET /portfolio/positions (every page)
    open_orders         — GET /portfolio/orders?status=resting (every page; "ticker" for one market)
    fills               — GET /portfolio/fills
    settlements         — GET /portfolio/settlements
    get_order           — GET /portfolio/orders/{order_id}
    find_order          — the order with a given client_order_id, whatever became of it
    place_order         — POST /portfolio/events/orders
    amend_order         — POST /portfolio/events/orders/{order_id}/amend
    decrease_order      — POST /portfolio/events/orders/{order_id}/decrease
    cancel_order        — DELETE /portfolio/events/orders/{order_id}
    place_orders_batch  — POST /portfolio/events/orders/batched
    cancel_orders_batch — DELETE /portfolio/events/orders/batched

Payload shape for every command:
    {
        "api_key_id":      "UUID",
        "private_key_pem": "-----BEGIN …-----\n…\n-----END …-----",   // Ed25519 or RSA
        "use_demo":        false,
        …command-specific fields…
    }

place_order fields:
        "ticker":          "KXFOO-25DEC-T3.00",
        "action":          "buy" | "sell",
        "side":            "yes" | "no",
        "count":           10,                   // contracts, in hundredths
        "yes_price_cents": 52,                   // limit price of YES, 1-99
        "no_price_cents":  48,                   // or of NO: the same price
        "time_in_force":   "GTC" | "FOK" | "FAK", // FAK (= IOC): fill what is there, cancel the rest
        "expiration_ts":   1735689600,            // 0/omitted = none
        "client_order_id": "uuid-…"

All responses are JSON on stdout; the last line is the answer.

What became of a request that changes an order is in "outcome":
    "accepted" — Kalshi carried it out (an accepted order may still have been killed unfilled);
    "rejected" — nothing happened: Kalshi refused it, or the request never left;
    "unknown"  — it left, and no answer says what became of it. Look the order up; never send it again.
place_order prints an "unknown" line with "sending": true right before its request leaves, so that whoever
started the bridge knows how far it got when it dies on the way.
"""
from __future__ import annotations

import base64
import datetime
import json
import re
import sys
import traceback
import uuid
from decimal import Decimal, InvalidOperation


def _emit(obj: dict) -> None:
    sys.stdout.write(json.dumps(obj, separators=(",", ":")))
    sys.stdout.write("\n")
    sys.stdout.flush()


def _fail(msg: str, **extra) -> None:
    _emit({"ok": False, "error": msg, **extra})


def _require_crypto():
    try:
        from cryptography.hazmat.primitives import hashes  # noqa: F401
        import requests  # noqa: F401
        return True
    except Exception as exc:
        _fail("cryptography / requests is not installed", detail=str(exc))
        return False


_API_PREFIX = "/trade-api/v2"


def _base_url(use_demo: bool) -> str:
    return "https://demo-api.kalshi.co" + _API_PREFIX if use_demo else \
           "https://api.elections.kalshi.com" + _API_PREFIX


def _load_private_key(pem: str):
    from cryptography.hazmat.primitives.serialization import load_pem_private_key
    return load_pem_private_key(pem.encode("utf-8"), password=None)


def _sign_text(priv, text: str) -> str:
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import padding
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    if isinstance(priv, Ed25519PrivateKey):  # what kalshi.com creates unless RSA is chosen
        return base64.b64encode(priv.sign(text.encode("utf-8"))).decode("utf-8")
    sig = priv.sign(
        text.encode("utf-8"),
        padding.PSS(
            mgf=padding.MGF1(hashes.SHA256()),
            salt_length=padding.PSS.DIGEST_LENGTH,
        ),
        hashes.SHA256(),
    )
    return base64.b64encode(sig).decode("utf-8")


def _auth_headers(payload: dict, method: str, signing_path: str) -> dict:
    api_key_id = payload["api_key_id"]
    pem = payload["private_key_pem"]
    priv = _load_private_key(pem)

    ts = str(int(datetime.datetime.now().timestamp() * 1000))
    # Kalshi signs `timestamp_ms + METHOD + path` where path is the full path
    # under the host *including* the /trade-api/v2 prefix and *excluding* the
    # query string. Confirmed against docs.kalshi.com quickstart (Apr 2026).
    signature = _sign_text(priv, ts + method.upper() + signing_path)
    return {
        "KALSHI-ACCESS-KEY": api_key_id,
        "KALSHI-ACCESS-SIGNATURE": signature,
        "KALSHI-ACCESS-TIMESTAMP": ts,
        "Content-Type": "application/json",
    }


def _request(payload: dict, method: str, path: str, *, params=None, body=None):
    import requests
    base = _base_url(bool(payload.get("use_demo")))
    url = base + path
    signing_path = _API_PREFIX + path  # full path under host, no query string
    headers = _auth_headers(payload, method, signing_path)
    resp = requests.request(method, url, headers=headers, params=params, json=body, timeout=30)
    ok = resp.status_code in (200, 201)
    try:
        data = resp.json()
    except Exception:
        data = {"text": resp.text}
    return ok, resp.status_code, data


_MAX_PAGES = 50  # 50 x 1000 rows: a loop guard, not an expected size


def _all_pages(payload: dict, path: str, key: str, params: dict):
    """Every row of a paged list. Returns (rows, None) or (rows so far, (HTTP status, reply))."""
    rows = []
    params = {**params, "limit": 1000}
    for _ in range(_MAX_PAGES):
        ok, code, data = _request(payload, "GET", path, params=params)
        if not ok:
            return rows, (code, data)
        rows.extend(data.get(key) or [])
        if not data.get("cursor"):
            return rows, None
        params = {**params, "cursor": data["cursor"]}
    sys.stderr.write(f"prediction_kalshi: {path} truncated after {_MAX_PAGES} pages\n")
    return rows, None


# ── Requests that change an order ───────────────────────────────────────────

# Neither done nor refused (docs.kalshi.com, Order Errors: "When the outcome is unknown"). An id that
# exists already is in the list because the terminal never uses one twice: the order arrived before.
_UNDECIDED = ("order_in_progress", "order_already_exists", "service_unavailable", "internal_server_error",
              "context_canceled", "context_deadline_exceeded")

_SHARD_HINT = ("Kalshi keeps cash per exchange shard: move it to this market's at "
               "kalshi.com/account/exchange-indexes")
_HINTS = {
    "insufficient_balance": _SHARD_HINT,
    "insufficient_shard_balance": _SHARD_HINT,
    "not_found": "it is not open any more: filled, cancelled or expired",
}


def _error_of(error: dict, status=None):
    """(code, sentence) of a refusal; Kalshi puts it under "error" or, for an unreadable request, on top."""
    if isinstance(error.get("error"), dict):
        error = error["error"]
    code = str(error.get("code") or "")
    parts = [str(error.get("message") or "").strip() or code.replace("_", " ") or f"HTTP {status}",
             str(error.get("details") or "").strip(), _HINTS.get(code, "")]
    return code, " — ".join(p for p in parts if p)


def _never_left(exc) -> bool:
    """Whether a failed request certainly did not reach Kalshi: no connection was made."""
    import requests

    if isinstance(exc, (requests.exceptions.ConnectTimeout, requests.exceptions.ProxyError)):
        return True
    reason = getattr(exc.args[0] if exc.args else None, "reason", None)
    return type(reason).__name__ in ("NewConnectionError", "NameResolutionError", "ConnectTimeoutError") \
        or "CERTIFICATE_VERIFY_FAILED" in str(exc)


def _write(payload: dict, method: str, path: str, *, params=None, body=None):
    """Sends a request that changes an order. Returns (outcome, reply): Kalshi's when accepted, else
    {"error": sentence, "code": …}."""
    import requests

    try:
        ok, status, data = _request(payload, method, path, params=params, body=body)
    except requests.exceptions.RequestException as exc:
        if _never_left(exc):
            return "rejected", {"error": f"Kalshi could not be reached, nothing was sent ({type(exc).__name__})"}
        return "unknown", {"error": f"no answer from Kalshi ({type(exc).__name__})"}
    if ok:
        return "accepted", data
    code, text = _error_of(data if isinstance(data, dict) else {}, status)
    unknown = status == 408 or status >= 500 or code in _UNDECIDED
    return ("unknown" if unknown else "rejected"), {"error": text, "code": code, "status": status}


def _refuse(msg: str, **extra) -> None:
    _fail(msg, outcome="rejected", **extra)


def _count(value) -> str:
    """A number of contracts as Kalshi takes it ("10.00"). Raises ValueError for anything it would not be."""
    try:
        n = Decimal(str(value))
    except InvalidOperation:
        raise ValueError(f"not a number of contracts: {value!r}")
    if not n.is_finite() or n <= 0 or n != n.quantize(Decimal("0.01")):
        raise ValueError(f"a number of contracts is positive and in hundredths, got {value}")
    return f"{n:.2f}"


def _yes_price(order: dict) -> str:
    """The limit price in dollars of YES: NO at 48 cents and YES at 52 are one price."""
    if "yes_price_cents" in order:
        cents = Decimal(str(order["yes_price_cents"]))
    elif "no_price_cents" in order:
        cents = 100 - Decimal(str(order["no_price_cents"]))
    else:
        raise ValueError("a limit price is required: yes_price_cents or no_price_cents")
    if not 0 < cents < 100 or cents != cents.quantize(Decimal("0.01")):
        raise ValueError(f"a price is between 0 and 100 cents, in hundredths, got {cents} for YES")
    return f"{cents / 100:.4f}"


_TIME_IN_FORCE = {"": "good_till_canceled", "GTC": "good_till_canceled", "GTD": "good_till_canceled",
                  "FOK": "fill_or_kill", "FAK": "immediate_or_cancel", "IOC": "immediate_or_cancel"}


def _order_body(order: dict) -> dict:
    """The request for one new order. Raises ValueError / KeyError when it is not one.

    A market has one book, in YES: whoever buys NO at 48 sells YES at 52 (docs.kalshi.com, Order direction).
    """
    action, side = str(order.get("action", "buy")).lower(), str(order.get("side", "yes")).lower()
    if action not in ("buy", "sell") or side not in ("yes", "no"):
        raise ValueError(f"an order buys or sells YES or NO, not {action!r} {side!r}")
    if str(order.get("order_type", "limit")).lower() != "limit":
        raise ValueError("Kalshi has no market orders any more: use FAK with a limit price")
    tif = str(order.get("time_in_force") or "").upper()
    if tif not in _TIME_IN_FORCE:
        raise ValueError(f"unknown time in force {tif!r}")
    body = {
        "ticker": str(order["ticker"]),
        "side": "bid" if (action == "buy") == (side == "yes") else "ask",
        "count": _count(order["count"]),
        "price": _yes_price(order),
        "time_in_force": _TIME_IN_FORCE[tif],
        # Never trade with one's own resting order: what is left of the new one is cancelled instead.
        "self_trade_prevention_type": "taker_at_cross",
        "client_order_id": str(order.get("client_order_id") or uuid.uuid4()),
    }
    if order.get("expiration_ts"):
        body["expiration_time"] = int(order["expiration_ts"])
    return body


def _placed(reply: dict, body: dict, side: str) -> dict:
    """What an accepted order did at once. Kalshi's 201 says it was taken, not that it rests."""
    size, filled = float(body["count"]), _to_float(reply.get("fill_count"))
    remaining = _to_float(reply.get("remaining_count"))
    out = {
        "order_id": reply.get("order_id", ""),
        "client_order_id": body["client_order_id"],
        "status": "RESTING" if remaining > 0 else "EXECUTED" if filled >= size else "CANCELED",
        "size": size, "filled": filled, "remaining": remaining,
    }
    if filled > 0 and reply.get("average_fill_price") is not None:
        yes = _to_float(reply["average_fill_price"])
        out["avg_price"] = round(yes if side == "yes" else 1 - yes, 6)
    if filled > 0 and reply.get("average_fee_paid") is not None:
        out["fees"] = round(_to_float(reply["average_fee_paid"]) * filled, 6)
    return out


# ── Commands ────────────────────────────────────────────────────────────────


def cmd_balance(payload: dict) -> None:
    ok, code, data = _request(payload, "GET", "/portfolio/balance")
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    cash = _to_float(data.get("balance_dollars"), _to_float(data.get("balance")) / 100.0)
    _emit({
        "ok": True,
        "available": cash,
        "total_value": cash,
        "currency": "USD",
    })


def _to_float(v, default=0.0):
    try:
        return float(v) if v is not None else default
    except (TypeError, ValueError):
        return default


def _time_ms(iso) -> int:
    """Epoch milliseconds of an ISO 8601 time, 0 when there is none."""
    try:
        return int(datetime.datetime.fromisoformat(str(iso or "").replace("Z", "+00:00")).timestamp() * 1000)
    except ValueError:
        return 0


# A client_order_id of the terminal starts with what the user did: "by-" bought YES, "sn-" sold NO, …
_INTENT = re.compile(r"^([bs])([yn])-")


def _direction(o: dict):
    """(outcome, action) of an order or fill, upper case: as it was placed when that is known, else as a
    purchase of the outcome it is positioned for. Selling YES and buying NO are the same order to Kalshi,
    and it has announced the end of the `side` / `action` pair that tells them apart."""
    exposure = o.get("outcome_side") or {"bid": "yes", "ask": "no"}.get(o.get("book_side"), "")
    tag = _INTENT.match(str(o.get("client_order_id") or ""))
    placed = [({"b": "buy", "s": "sell"}[tag[1]], {"y": "yes", "n": "no"}[tag[2]])] if tag else []
    placed.append((str(o.get("action") or "").lower(), str(o.get("side") or "").lower()))
    for action, side in placed:
        if action in ("buy", "sell") and side in ("yes", "no") \
                and exposure in ("", "yes" if (action == "buy") == (side == "yes") else "no"):
            return side.upper(), action.upper()
    return exposure.upper(), "BUY" if exposure else ""


def _order_row(o: dict) -> dict:
    outcome, action = _direction(o)
    filled, remaining = _filled(o), _to_float(o.get("remaining_count_fp"))
    resting = str(o.get("status") or "").lower() == "resting"
    return {
        "order_id": o.get("order_id", ""),
        "asset_id": (o.get("ticker") or "") + ":" + outcome.lower(),
        "market_id": o.get("ticker", ""),
        "outcome": outcome,
        "side": action,
        "order_type": (o.get("type") or "limit").upper(),
        "price": _to_float(o.get("no_price_dollars" if outcome == "NO" else "yes_price_dollars")),
        # Of an open order what can still trade and what has: it may have been made smaller since.
        "size": filled + remaining if resting else _to_float(o.get("initial_count_fp"), filled),
        "filled": filled,
        "remaining": remaining,
        "status": (o.get("status") or "").upper(),
        "created_ms": _time_ms(o.get("created_time")),
        "expires_ms": _time_ms(o.get("expiration_time")),
        "client_order_id": o.get("client_order_id", ""),
    }


def _filled(o: dict) -> float:
    if o.get("fill_count_fp") is not None:
        return _to_float(o["fill_count_fp"])
    return max(0.0, _to_float(o.get("initial_count_fp")) - _to_float(o.get("remaining_count_fp")))


def _markets(payload: dict, tickers) -> dict:
    """ticker -> Kalshi's own row of that market. One that could not be read is missing: a list of orders or
    positions is worth showing without its titles and prices."""
    found, wanted = {}, sorted({t for t in tickers if t})
    try:
        for i in range(0, len(wanted), 100):
            ok, code, data = _request(payload, "GET", "/markets", params={"tickers": ",".join(wanted[i:i + 100]),
                                                                          "limit": 100})
            if not ok:
                raise OSError(f"HTTP {code}")
            found.update((m.get("ticker"), m) for m in data.get("markets") or [])
    except Exception as exc:
        sys.stderr.write(f"prediction_kalshi: markets not read ({exc})\n")
    return found


def _title(market: dict) -> str:
    """The question, with what the event calls this one of its markets ("Above 4.5%")."""
    title, part = str(market.get("title") or ""), str(market.get("yes_sub_title") or "")
    return f"{title} · {part}" if part and part not in title else title


def _yes_price_now(market: dict):
    """What a YES contract is worth: what it settled at, else the middle of bid and ask, else the last trade.
    None when there is none of them."""
    if str(market.get("result") or "").lower() in ("yes", "no"):
        return 1.0 if market["result"].lower() == "yes" else 0.0
    if market.get("settlement_value_dollars"):
        return _to_float(market["settlement_value_dollars"])
    bid, ask = _to_float(market.get("yes_bid_dollars")), _to_float(market.get("yes_ask_dollars"))
    if 0 < bid <= ask < 1:
        return round((bid + ask) / 2, 6)
    return _to_float(market.get("last_price_dollars")) or None


def cmd_positions(payload: dict) -> None:
    rows, error = _all_pages(payload, "/portfolio/positions", "market_positions", {})
    if error:
        _fail(f"HTTP {error[0]}", detail=error[1])
        return
    markets = _markets(payload, [p.get("ticker") for p in rows if _to_float(p.get("position_fp"))])
    positions = []
    # As of Mar 12, 2026 Kalshi removed integer cent fields from responses.
    # Use position_fp (signed contract count, 2dp) and *_dollars (decimal $).
    # It gives what a position cost, not what it is worth: that follows from the market's price.
    for p in rows:
        position_fp = _to_float(p.get("position_fp"))
        cost = _to_float(p.get("market_exposure_dollars"))
        size = abs(position_fp)
        market = markets.get(p.get("ticker"), {})
        price = _yes_price_now(market)
        if price is not None and position_fp < 0:
            price = round(1 - price, 6)
        value = None if price is None or not size else price * size
        positions.append({
            "asset_id": (p.get("ticker") or "") + (":yes" if position_fp >= 0 else ":no"),
            "market_id": p.get("ticker", ""),
            "outcome": "YES" if position_fp >= 0 else "NO",
            "title": _title(market),
            "size": size,
            "avg_price": cost / size if size > 0 else 0.0,
            "price": price,
            "current_value": value,
            "unrealized_pnl": None if value is None else value - cost,
            "realized_pnl": _to_float(p.get("realized_pnl_dollars")),
            "fees": _to_float(p.get("fees_paid_dollars")),
            "ends_ms": _time_ms(market.get("close_time")),
            "decided": bool(market.get("result")),
        })
    _emit({"ok": True, "positions": positions})


def cmd_open_orders(payload: dict) -> None:
    params = {"status": "resting"}
    if payload.get("ticker"):
        params["ticker"] = str(payload["ticker"])
    rows, error = _all_pages(payload, "/portfolio/orders", "orders", params)
    if error:
        _fail(f"HTTP {error[0]}", detail=error[1])
        return
    markets = _markets(payload, [o.get("ticker") for o in rows])
    _emit({"ok": True, "orders": [{**_order_row(o), "title": _title(markets.get(o.get("ticker"), {}))} for o in rows]})


def cmd_fills(payload: dict) -> None:
    ok, code, data = _request(payload, "GET", "/portfolio/fills",
                              params={"limit": int(payload.get("limit", 100))})
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    # Normalize Kalshi fills to a shape consumers can render without
    # knowing Kalshi-specific field names. ts_ms is epoch ms; price is
    # decimal dollars; side is YES/NO.
    fills_out = []
    for f in data.get("fills", []) or []:
        outcome, action = _direction(f)
        fills_out.append({
            "type": "FILL",
            "fill_id": f.get("fill_id", ""),
            "trade_id": f.get("trade_id", ""),
            "order_id": f.get("order_id", ""),
            "market_id": f.get("ticker") or f.get("market_ticker", ""),
            "side": outcome,
            "action": action,
            "size": _to_float(f.get("count_fp")),
            "price": _to_float(f.get("no_price_dollars" if outcome == "NO" else "yes_price_dollars")),
            "is_taker": bool(f.get("is_taker", False)),
            "ts_ms": _time_ms(f.get("created_time")),
        })
    _emit({"ok": True, "fills": fills_out})


def cmd_settlements(payload: dict) -> None:
    params = {"limit": int(payload.get("limit", 100))}
    if payload.get("cursor"):
        params["cursor"] = str(payload["cursor"])
    if payload.get("ticker"):
        params["ticker"] = str(payload["ticker"])
    if payload.get("min_ts"):
        params["min_ts"] = int(payload["min_ts"])
    if payload.get("max_ts"):
        params["max_ts"] = int(payload["max_ts"])
    ok, code, data = _request(payload, "GET", "/portfolio/settlements", params=params)
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    _emit({"ok": True, "settlements": data.get("settlements", []) or [],
           "cursor": data.get("cursor", "")})


def cmd_place_order(payload: dict) -> None:
    try:
        body = _order_body(payload)
    except KeyError as exc:
        _refuse(f"missing {exc.args[0]}")
        return
    except (ValueError, InvalidOperation) as exc:
        _refuse(str(exc) or "unreadable price")
        return
    ids = {"client_order_id": body["client_order_id"]}
    _fail("sending the order: no answer yet", outcome="unknown", sending=True, **ids)
    outcome, reply = _write(payload, "POST", "/portfolio/events/orders", body=body)
    if outcome != "accepted":
        _fail(reply.pop("error"), outcome=outcome, **ids, **reply)
        return
    _emit({"ok": True, "outcome": outcome, **_placed(reply, body, str(payload.get("side", "yes")).lower()),
           "raw": reply})


def cmd_find_order(payload: dict) -> None:
    """The order with `client_order_id`, open or not. "found": false means that Kalshi's list, newest
    first, does not have it; that list lags a little behind the orders themselves."""
    wanted = str(payload.get("client_order_id") or "")
    if not wanted:
        _fail("find_order requires client_order_id")
        return
    params = {"limit": 1000}
    if payload.get("ticker"):
        params["ticker"] = str(payload["ticker"])
    ok, code, data = _request(payload, "GET", "/portfolio/orders", params=params)
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    for o in data.get("orders") or []:
        if o.get("client_order_id") == wanted:
            _emit({"ok": True, "found": True, "order": _order_row(o)})
            return
    _emit({"ok": True, "found": False})


def _ticker_of(payload: dict, order_id: str) -> str:
    """The market of an order. Kalshi needs it to find the matching engine the order rests on: without it a
    cancel can answer 404 while the order goes on."""
    if payload.get("ticker"):
        return str(payload["ticker"])
    ok, _, data = _request(payload, "GET", f"/portfolio/orders/{order_id}")
    return str((data.get("order") or {}).get("ticker") or "") if ok else ""


def _change(payload: dict, method: str, path: str, *, params=None, body=None, **extra) -> None:
    """One change to an existing order, and what became of it."""
    outcome, reply = _write(payload, method, path, params=params, body=body)
    if outcome == "accepted":
        _emit({"ok": True, "outcome": outcome, **extra, "raw": reply})
    else:
        _fail(reply.pop("error"), outcome=outcome, **extra, **reply)


def cmd_cancel_order(payload: dict) -> None:
    order_id = str(payload["order_id"])
    ticker = _ticker_of(payload, order_id)
    if not ticker:
        _refuse("the order's market could not be read, so the cancel was not sent", order_id=order_id)
        return
    _change(payload, "DELETE", f"/portfolio/events/orders/{order_id}", params={"market_ticker": ticker},
            order_id=order_id)


def cmd_decrease_order(payload: dict) -> None:
    order_id = str(payload["order_id"])
    try:
        reduce_by = _count(payload.get("reduce_by", 0))
    except ValueError as exc:
        _refuse(str(exc), order_id=order_id)
        return
    ticker = _ticker_of(payload, order_id)
    if not ticker:
        _refuse("the order's market could not be read, so nothing was sent", order_id=order_id)
        return
    _change(payload, "POST", f"/portfolio/events/orders/{order_id}/decrease",
            body={"reduce_by": reduce_by, "market_ticker": ticker}, order_id=order_id)


def cmd_get_order(payload: dict) -> None:
    order_id = str(payload["order_id"])
    ok, code, data = _request(payload, "GET", f"/portfolio/orders/{order_id}")
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    order = data.get("order", data)
    _emit({"ok": True, "order": order, "row": _order_row(order)})


def cmd_amend_order(payload: dict) -> None:
    """A new limit price (yes_price_cents or no_price_cents) for a resting order.

    Kalshi wants the whole order again: ticker and book side must match it, and `count` is its total with
    what has filled already. They are read from the order itself right before; a fill in between moves
    contracts from one part of that total to the other and does not change it.
    """
    order_id = str(payload["order_id"])
    if "buy_max_cost" in payload:
        _refuse("Kalshi has no buy_max_cost any more", order_id=order_id)
        return
    try:
        price = _yes_price(payload)
    except (ValueError, InvalidOperation) as exc:
        _refuse(str(exc) or "unreadable price", order_id=order_id)
        return
    ok, code, data = _request(payload, "GET", f"/portfolio/orders/{order_id}")
    if not ok:
        _refuse(f"the order could not be read, so nothing was changed (HTTP {code})", order_id=order_id)
        return
    order = data.get("order") or {}
    if str(order.get("status")).lower() != "resting":
        _refuse(f"the order is not open any more: {order.get('status') or 'no status'}", order_id=order_id)
        return
    outcome, action = _direction(order)
    body = {
        "ticker": order.get("ticker", ""),
        "side": order.get("book_side") or ("bid" if (action == "BUY") == (outcome == "YES") else "ask"),
        "price": price,
        "count": f"{_filled(order) + _to_float(order.get('remaining_count_fp')):.2f}",
    }
    if payload.get("client_order_id"):
        body["client_order_id"] = str(payload["client_order_id"])
    _change(payload, "POST", f"/portfolio/events/orders/{order_id}/amend", body=body, order_id=order_id)


def cmd_place_orders_batch(payload: dict) -> None:
    """`orders` is a list of orders as cmd_place_order takes them. A batch is not atomic: every entry of the
    reply has its own "outcome"."""
    orders_in = payload.get("orders") or []
    if not isinstance(orders_in, list) or not orders_in:
        _refuse("place_orders_batch requires a non-empty `orders` list")
        return
    bodies = []
    for n, o in enumerate(orders_in, 1):
        try:
            bodies.append(_order_body(o))
        except KeyError as exc:
            _refuse(f"order {n}: missing {exc.args[0]}")
            return
        except (ValueError, InvalidOperation) as exc:
            _refuse(f"order {n}: {exc}")
            return
    outcome, reply = _write(payload, "POST", "/portfolio/events/orders/batched", body={"orders": bodies})
    if outcome != "accepted":
        _fail(reply.pop("error"), outcome=outcome, client_order_ids=[b["client_order_id"] for b in bodies], **reply)
        return
    results = []
    for entry, body, o in zip(reply.get("orders") or [], bodies, orders_in):
        if entry.get("error"):
            code, text = _error_of(entry["error"])
            results.append({"outcome": "unknown" if code in _UNDECIDED else "rejected", "error": text, "code": code,
                            "client_order_id": body["client_order_id"]})
        else:
            results.append({"outcome": "accepted", **_placed(entry, body, str(o.get("side", "yes")).lower())})
    _emit({"ok": all(r["outcome"] == "accepted" for r in results) and len(results) == len(bodies),
           "orders": results, "raw": reply})


def cmd_cancel_orders_batch(payload: dict) -> None:
    """Cancels `order_ids` ("tickers" maps the ones known to their markets). The reply says which are
    cancelled and which are not, each with the reason."""
    ids = [str(i) for i in payload.get("order_ids") or []]
    if not ids:
        _refuse("cancel_orders_batch requires `order_ids`")
        return
    tickers = {str(k): str(v) for k, v in (payload.get("tickers") or {}).items() if v}
    if any(i not in tickers for i in ids):
        rows, error = _all_pages(payload, "/portfolio/orders", "orders", {"status": "resting"})
        if error:
            _refuse(f"the open orders could not be read, so nothing was cancelled (HTTP {error[0]})")
            return
        tickers.update({str(o.get("order_id")): str(o.get("ticker")) for o in rows})
    cancelled, failed = [], []
    known = []
    for i in ids:
        if i in tickers:
            known.append(i)
        else:
            failed.append({"order_id": i, "outcome": "rejected", "error": _HINTS["not_found"]})
    for at in range(0, len(known), 20):  # every tier may send at least 20 in one request
        chunk = known[at:at + 20]
        outcome, reply = _write(payload, "DELETE", "/portfolio/events/orders/batched",
                                body={"orders": [{"order_id": i, "market_ticker": tickers[i]} for i in chunk]})
        if outcome != "accepted":
            failed.extend({"order_id": i, "outcome": outcome, "error": reply["error"]} for i in chunk)
            continue
        answered = {str(e.get("order_id")): e for e in reply.get("orders") or []}
        for i in chunk:
            entry = answered.get(i)
            if entry is None:
                failed.append({"order_id": i, "outcome": "unknown", "error": "Kalshi did not mention this order"})
            elif entry.get("error"):
                code, text = _error_of(entry["error"])
                failed.append({"order_id": i, "outcome": "unknown" if code in _UNDECIDED else "rejected",
                               "error": text})
            else:
                cancelled.append(i)
    _emit({"ok": True, "cancelled": cancelled, "failed": failed})


def cmd_historical_fills(payload: dict) -> None:
    params = {"limit": int(payload.get("limit", 200))}
    if payload.get("cursor"):
        params["cursor"] = str(payload["cursor"])
    if payload.get("ticker"):
        params["ticker"] = str(payload["ticker"])
    if payload.get("min_ts"):
        params["min_ts"] = int(payload["min_ts"])
    if payload.get("max_ts"):
        params["max_ts"] = int(payload["max_ts"])
    ok, code, data = _request(payload, "GET", "/historical/fills",
                              params=params)
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    _emit({
        "ok": True,
        "fills": data.get("fills", []) or [],
        "cursor": data.get("cursor", ""),
    })


def cmd_historical_orders(payload: dict) -> None:
    params = {"limit": int(payload.get("limit", 200))}
    if payload.get("cursor"):
        params["cursor"] = str(payload["cursor"])
    if payload.get("ticker"):
        params["ticker"] = str(payload["ticker"])
    if payload.get("status"):
        params["status"] = str(payload["status"])
    ok, code, data = _request(payload, "GET", "/historical/orders",
                              params=params)
    if not ok:
        _fail(f"HTTP {code}", detail=data)
        return
    _emit({
        "ok": True,
        "orders": data.get("orders", []) or [],
        "cursor": data.get("cursor", ""),
    })


COMMANDS = {
    "balance": cmd_balance,
    "positions": cmd_positions,
    "open_orders": cmd_open_orders,
    "fills": cmd_fills,
    "settlements": cmd_settlements,
    "place_order": cmd_place_order,
    "find_order": cmd_find_order,
    "cancel_order": cmd_cancel_order,
    "decrease_order": cmd_decrease_order,
    "get_order": cmd_get_order,
    "amend_order": cmd_amend_order,
    "place_orders_batch": cmd_place_orders_batch,
    "cancel_orders_batch": cmd_cancel_orders_batch,
    "historical_fills": cmd_historical_fills,
    "historical_orders": cmd_historical_orders,
}


def main() -> int:
    if len(sys.argv) < 2:
        _fail("usage: prediction_kalshi.py <command> [<json_payload>]")
        return 2
    command = sys.argv[1]
    # The payload carries the RSA private key, so the terminal sends it on stdin
    # ("--stdin") — argv is readable by any same-user process and lands in crash
    # dumps. A literal JSON argv[2] is still accepted for manual / scripted use.
    if len(sys.argv) > 2 and sys.argv[2] == "--stdin":
        payload_str = sys.stdin.read()
    else:
        payload_str = sys.argv[2] if len(sys.argv) > 2 else "{}"
    try:
        payload = json.loads(payload_str or "{}")
    except json.JSONDecodeError as exc:
        # The message carries only a position, never the payload text.
        _fail(f"invalid JSON payload: {exc.msg} (line {exc.lineno}, column {exc.colno})")
        return 2
    if not isinstance(payload, dict):
        _fail("invalid JSON payload: expected an object")
        return 2

    handler = COMMANDS.get(command)
    if handler is None:
        _fail(f"unknown command: {command}", available=list(COMMANDS.keys()))
        return 2

    # Every command is an authenticated portfolio call. Without this check an
    # empty payload surfaced as "KeyError: 'api_key_id'".
    missing = [k for k in ("api_key_id", "private_key_pem") if not str(payload.get(k) or "").strip()]
    if missing:
        _fail("Kalshi credentials missing: " + ", ".join(missing)
              + " (connect a Kalshi account with an API key ID and its private key)",
              missing=missing)
        return 2

    if not _require_crypto():
        return 3

    try:
        handler(payload)
        return 0
    except Exception as exc:
        traceback.print_exc(file=sys.stderr)
        _fail(f"{type(exc).__name__}: {exc}")
        return 1


if __name__ == "__main__":
    sys.exit(main())

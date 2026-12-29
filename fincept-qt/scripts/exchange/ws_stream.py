"""
WebSocket streaming bridge — long-running Python subprocess.
Connects to exchange via ccxt.pro WebSocket and streams JSON lines to stdout.
C++ reads stdout line-by-line in a background thread.

Usage: python ws_stream.py <exchange_id> <symbol> [extra_symbols...]
Example: python ws_stream.py binance BTC/USDT ETH/USDT SOL/USDT

Each line is a JSON object with a "type" field:
  {"type":"ticker",    "symbol":"BTC/USDT", "last":70500.0, ...}
  {"type":"orderbook", "symbol":"BTC/USDT", "bids":[[p,a],...], "asks":[[p,a],...], ...}
  {"type":"ohlcv",     "symbol":"BTC/USDT", "timeframe":"1m", "candle":{...}}
  {"type":"trade",     "symbol":"BTC/USDT", "side":"buy", "price":..., "amount":...}
Sizes and volumes are in base coins, on contract markets too (exchange_client.base_size).
  {"type":"error",     "message":"..."}
  {"type":"status",    "connected":true, "exchange":"binance", "symbols":[...]}
  {"type":"feed",      "live":true, "code":"live", "detail":"", "silent_s":0, "stale":[], "time_ms":...}
                       every 5 s and at once when it changes: are prices really arriving
                       (feed_health.py)? The terminal treats a missing one as a dead stream.
"""

import asyncio
import json
import os
import sys
import signal
import time
import traceback

# Suppress Python package warnings — they go to stdout via some environments
# and corrupt the JSON line protocol the C++ side reads.
import warnings
warnings.filterwarnings("ignore")

from exchange_client import base_levels, base_size, candle_base_volume, coin_volumes
from feed_health import FeedHealth

MAX_CONSECUTIVE_ERRORS = 10

# Every watcher below reports to it what arrived and what failed.
_health = FeedHealth()

# Try orjson for ~3-5x faster JSON serialization (C extension).
try:
    import orjson as _json_mod
    def _dumps(obj):
        return _json_mod.dumps(obj, default=str).decode()
except ImportError:
    def _dumps(obj):
        return json.dumps(obj, default=str, separators=(",", ":"))

_stdout_write = sys.stdout.write
_stdout_flush  = sys.stdout.flush

# Dedicated executor for the blocking sys.stdin.readline() in the stdin command
# loop. It is NOT asyncio's default executor on purpose: a readline() parked at
# SIGTERM time would otherwise make asyncio.run()'s shutdown_default_executor()
# hang forever joining the worker thread. Keeping it in our own executor leaves the
# default executor empty (so shutdown is instant); the parked worker is then
# stepped over by the os._exit() in __main__ instead of being joined.
from concurrent.futures import ThreadPoolExecutor as _ThreadPoolExecutor
_stdin_executor = _ThreadPoolExecutor(max_workers=1, thread_name_prefix="stdin-reader")


def emit(obj):
    """Write a JSON line to stdout and flush immediately."""
    try:
        _stdout_write(_dumps(obj) + "\n")
        _stdout_flush()
    except Exception:
        pass


# ── Ticker helpers ────────────────────────────────────────────────────────────

def _market(exchange, symbol):
    return (getattr(exchange, "markets", None) or {}).get(symbol)


def _make_ticker_msg(exchange, ticker):
    """Build a ticker dict from a ccxt ticker object."""
    last = ticker.get("last")
    base_volume, quote_volume = coin_volumes(ticker, _market(exchange, ticker.get("symbol")))
    return {
        "type":         "ticker",
        "symbol":       ticker.get("symbol") or ticker.get("Symbol"),
        "last":         last,
        "bid":          ticker.get("bid"),
        "ask":          ticker.get("ask"),
        "high":         ticker.get("high"),
        "low":          ticker.get("low"),
        "open":         ticker.get("open"),
        "close":        ticker.get("close"),
        "change":       ticker.get("change"),
        "percentage":   ticker.get("percentage"),
        "base_volume":  base_volume,
        "quote_volume": quote_volume,
        "timestamp":    ticker.get("timestamp"),
    }


# Dedup: skip emitting if last price is identical and <100ms since last emit.
_last_ticker_emit  = {}   # symbol -> (last_price, monotonic_time)
_TICKER_MIN_INTERVAL = 0.1  # seconds

def _should_emit_ticker(symbol, last_price):
    now  = time.monotonic()
    prev = _last_ticker_emit.get(symbol)
    if prev is not None:
        prev_price, prev_time = prev
        if prev_price == last_price and (now - prev_time) < _TICKER_MIN_INTERVAL:
            return False
    _last_ticker_emit[symbol] = (last_price, now)
    return True


# ── Symbol normalization ──────────────────────────────────────────────────────

def resolve_symbol(exchange, requested, exchange_id):
    """
    The market streamed for `requested`: exactly the one the exchange daemon
    shows and the order path trades — both call exchange_client.resolve_market.
    (This used to be a second resolver that fell back to "any market of the
    base": on Kraken "UNI/USDT" streamed the UNI/BTC book while an order went to
    UNI/USD.) A labelled substitute (e.g. "BTC/USD" for "BTC/USDT") is streamed
    and reported; None — stream nothing — when there is no market.
    """
    from exchange_client import resolve_market
    res = resolve_market(getattr(exchange, "markets", None) or {}, requested, exchange_id)
    if res["match"] == "substituted":
        emit({"type": "info", "symbol": requested, "market_symbol": res["symbol"], "message": res["reason"]})
    elif res["symbol"] is None:
        emit({"type": "info", "symbol": requested, "message": res["reason"] + " — not streamed"})
    return res["symbol"]


# ── Per-exchange capability detection ────────────────────────────────────────

# Exchanges whose watch_ticker / watch_tickers are broken in the installed
# ccxt.pro; their tickers are polled over REST instead (poll_tickers below).
#  - hyperliquid (ccxt 4.5.64): both subscribe to "webData2" with the zero
#    address, the venue answers "Error parsing JSON into valid websocket
#    request", and ccxt rejects every pending future on that connection — so
#    each ticker retry also knocked the order book watcher into back-off (one
#    book update per ~10 s) and the watchlist got no prices at all.
#    Re-test when ccxt is upgraded.
_POLL_TICKERS_EXCHANGES = {"hyperliquid"}
TICKER_POLL_INTERVAL = 3.0  # seconds


def get_exchange_caps(exchange):
    has = exchange.describe().get("has", {})
    caps = {
        "watch_ticker":    bool(has.get("watchTicker")),
        "watch_tickers":   bool(has.get("watchTickers")),
        "watch_ohlcv":     bool(has.get("watchOHLCV")),
        "watch_trades":    bool(has.get("watchTrades")),
        "watch_orderbook": bool(has.get("watchOrderBook")),
        "poll_tickers":    False,
    }
    if getattr(exchange, "id", "") in _POLL_TICKERS_EXCHANGES and has.get("fetchTickers"):
        caps["watch_ticker"] = caps["watch_tickers"] = False
        caps["poll_tickers"] = True
    return caps


def safe_ob_limit(exchange_id):
    """
    Return a safe orderbook depth limit for each exchange.
    Exchanges that whitelist specific values will raise NotSupported for others.
    Return None to use the exchange default (always safe).
    """
    strict = {
        # Kraken only accepts 10/25/100/500/1000 — None uses the default channel
        "kraken":            None,
        "krakenfutures":     None,
        # Binance accepts most values; 20 is a safe common choice
        "binance":           20,
        "binanceusdm":       20,
        "binancecoinm":      20,
        "binanceus":         20,
        # Bybit WS watch_order_book only accepts 1/50/200/1000 — 50 is a safe default
        "bybit":             50,
        # OKX uses its own channel selector; None picks 'books' (400 levels)
        "okx":               None,
        "okxus":             None,
        # Coinbase Advanced has its own protocol
        "coinbase":          None,
        "coinbaseadvanced":  None,
        "coinbaseexchange":  None,
        # HTX/Huobi
        "htx":               20,
        "huobi":             20,
    }
    return strict.get(exchange_id, 10)


def book_params(exchange, exchange_id, symbol):
    """
    Extra subscription parameters for the order book.

    Hyperliquid pushes its default 20-level book only every 16-18 s (measured), which is
    no book to trade on; with "fast" it sends 5 levels about twice a second. ccxt has no
    switch for it but merges `params` into the subscribe message.
    """
    if exchange_id != "hyperliquid":
        return {}
    market = (getattr(exchange, "markets", None) or {}).get(symbol) or {}
    coin = market.get("baseName") if market.get("swap") else market.get("id")
    return {"subscription": {"type": "l2Book", "coin": coin, "fast": True}} if coin else {}


# ── Individual watchers ───────────────────────────────────────────────────────

async def watch_ticker(exchange, symbol):
    """Stream ticker updates. ccxt.pro awaits the next WS push — no polling."""
    errors = 0
    while True:
        try:
            ticker = await exchange.watch_ticker(symbol)
            errors = 0
            last = ticker.get("last")
            _health.data("ticker", symbol, last, ticker.get("bid"), ticker.get("ask"))
            if last and _should_emit_ticker(symbol, last):
                emit(_make_ticker_msg(exchange, ticker))
        except Exception as e:
            errors += 1
            _health.failed("ticker", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "ticker", "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                emit({"type": "error", "source": "ticker", "symbol": symbol,
                      "message": f"Stopping after {errors} consecutive errors"})
                return
            await asyncio.sleep(min(errors * 2, 30))


async def watch_orderbook(exchange, exchange_id, symbol, ticker_cache):
    """
    Stream orderbook updates.
    Also derives a fast mid-price ticker from best_bid/best_ask — this provides
    sub-second price updates on exchanges where watch_ticker is slow (e.g. Kraken
    spot pushes ~1 ticker/5s but orderbook updates arrive every ~100ms).
    """
    limit  = safe_ob_limit(exchange_id)
    params = book_params(exchange, exchange_id, symbol)
    proven = False
    errors = 0
    while True:
        try:
            ob     = await exchange.watch_order_book(symbol, limit, params)
            errors = 0
            proven = True
            bids   = base_levels(_market(exchange, symbol), ob["bids"], 10)
            asks   = base_levels(_market(exchange, symbol), ob["asks"], 10)
            best_bid  = bids[0][0] if bids else 0
            best_ask  = asks[0][0] if asks else 0
            _health.data("orderbook", symbol, bid=best_bid, ask=best_ask)
            spread    = best_ask - best_bid if best_bid and best_ask else 0
            spread_pct = (spread / best_ask * 100) if best_ask else 0
            mid_price = (best_bid + best_ask) / 2 if best_bid and best_ask else 0

            emit({
                "type":       "orderbook",
                "symbol":     symbol,
                "bids":       bids,
                "asks":       asks,
                "best_bid":   best_bid,
                "best_ask":   best_ask,
                "spread":     spread,
                "spread_pct": spread_pct,
            })

            # Emit a derived ticker from orderbook mid-price.
            # This is the fast price path — fires on every OB update.
            # Merge with the last known ticker fields (high/low/volume etc.)
            if mid_price > 0 and _should_emit_ticker(symbol + ":ob", mid_price):
                cached = ticker_cache.get(symbol, {})
                base_volume, quote_volume = coin_volumes(cached, _market(exchange, symbol))
                emit({
                    "type":         "ticker",
                    "symbol":       symbol,
                    "last":         mid_price,
                    "bid":          best_bid,
                    "ask":          best_ask,
                    "high":         cached.get("high"),
                    "low":          cached.get("low"),
                    "open":         cached.get("open"),
                    "close":        cached.get("close"),
                    "change":       cached.get("change"),
                    "percentage":   cached.get("percentage"),
                    "base_volume":  base_volume,
                    "quote_volume": quote_volume,
                    "timestamp":    None,
                })

        except Exception as e:
            errors += 1
            if not proven:
                params = {}  # refused before it ever worked: the venue's default book
            _health.failed("orderbook", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "orderbook", "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                emit({"type": "error", "source": "orderbook", "symbol": symbol,
                      "message": f"Stopping after {errors} consecutive errors"})
                return
            await asyncio.sleep(min(errors * 2, 30))


async def watch_ticker_and_cache(exchange, symbol, ticker_cache):
    """
    Watch ticker and keep ticker_cache updated with high/low/volume/etc.
    The OB watcher uses this cache to enrich its fast mid-price tickers.
    """
    errors = 0
    while True:
        try:
            ticker = await exchange.watch_ticker(symbol)
            errors = 0
            # Update cache with latest full ticker data
            ticker_cache[symbol] = ticker
            last = ticker.get("last")
            _health.data("ticker", symbol, last, ticker.get("bid"), ticker.get("ask"))
            if last and _should_emit_ticker(symbol, last):
                emit(_make_ticker_msg(exchange, ticker))
        except Exception as e:
            errors += 1
            _health.failed("ticker", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "ticker", "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                return
            await asyncio.sleep(min(errors * 2, 30))


_malformed_candle_noted = {}


def _note_malformed_candle(exchange, symbol):
    """Debug note on stderr (stdout carries the stream), at most once per symbol every 5 minutes."""
    now = time.monotonic()
    if now - _malformed_candle_noted.get(symbol, float("-inf")) < 300:
        return
    _malformed_candle_noted[symbol] = now
    try:
        sys.stderr.write(f"[ws_stream] DEBUG Malformed candle skipped "
                         f"exchange={getattr(exchange, 'id', '?')} symbol={symbol}\n")
        sys.stderr.flush()
    except Exception:
        pass


async def watch_ohlcv(exchange, symbol, timeframe="1m"):
    """Stream OHLCV candle updates — emits only the current (latest) candle."""
    errors = 0
    while True:
        try:
            candles = await exchange.watch_ohlcv(symbol, timeframe)
            errors  = 0
            _health.data("ohlcv", symbol)
            if candles:
                c = candles[-1]
                # Coerce all OHLCV values to float — some exchanges return strings
                try:
                    o, h, l, cl, v = (float(c[i]) if c[i] is not None else 0.0
                                      for i in range(1, 6))
                except (TypeError, ValueError, IndexError):
                    _note_malformed_candle(exchange, symbol)
                    continue
                if o > 0 and h > 0 and l > 0 and cl > 0 and l <= h:
                    emit({
                        "type":      "ohlcv",
                        "symbol":    symbol,
                        "timeframe": timeframe,
                        "interval":  timeframe,
                        "candle": {
                            "timestamp": int(c[0]) if c[0] is not None else 0,
                            "open":   o,
                            "high":   h,
                            "low":    l,
                            "close":  cl,
                            "volume": candle_base_volume(exchange.id, _market(exchange, symbol), v, cl),
                        },
                    })
        except Exception as e:
            errors += 1
            _health.failed("ohlcv", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "ohlcv", "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                return
            await asyncio.sleep(min(errors * 2, 30))


async def watch_trades_stream(exchange, symbol):
    """Stream public trade prints — each trade also provides a fast last price."""
    errors = 0
    while True:
        try:
            trades = await exchange.watch_trades(symbol)
            errors = 0
            _health.data("trades", symbol, trades[-1].get("price") if trades else None)
            for t in trades:
                price = t.get("price")
                if price and _should_emit_ticker(symbol + ":trade", price):
                    # Fast price path from trade stream
                    pass  # let the trade message carry the price — C++ uses it
                emit({
                    "type":      "trade",
                    "symbol":    symbol,
                    "id":        t.get("id"),
                    "timestamp": t.get("timestamp"),
                    "side":      t.get("side"),
                    "price":     price,
                    "amount":    base_size(_market(exchange, symbol), t.get("amount"), price),
                    "cost":      t.get("cost"),
                })
        except Exception as e:
            errors += 1
            _health.failed("trades", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "trades", "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                return
            await asyncio.sleep(min(errors * 2, 30))


async def watch_tickers_batch(exchange, symbols):
    """Batch ticker for watchlist symbols (exchanges supporting watchTickers).
    On repeated errors with the full set, progressively drops bad symbols
    rather than dying — ensures the valid symbols keep streaming.
    """
    active = list(symbols)
    errors = 0
    while active:
        try:
            tickers = await exchange.watch_tickers(active)
            errors  = 0
            for symbol, ticker in tickers.items():
                last = ticker.get("last")
                _health.data("tickers", symbol, last, ticker.get("bid"), ticker.get("ask"))
                if last and _should_emit_ticker(symbol, last):
                    emit(_make_ticker_msg(exchange, ticker))
        except Exception as e:
            errors += 1
            _health.failed("tickers", None, e)
            err_str = str(e)
            if errors <= 3:
                emit({"type": "error", "source": "tickers", "message": err_str})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                # Try to identify and drop the bad symbol, then reset error count
                # so the remaining valid symbols keep streaming.
                bad = None
                for sym in active:
                    if sym in err_str:
                        bad = sym
                        break
                if bad:
                    emit({"type": "info",
                          "message": f"Dropping bad symbol from batch: {bad}"})
                    active.remove(bad)
                    errors = 0
                    continue
                # Cannot identify which symbol is bad — give up
                emit({"type": "error", "source": "tickers",
                      "message": f"Too many errors, stopping batch ticker watcher"})
                return
            await asyncio.sleep(min(errors * 2, 30))


def _fill_daily_change(t):
    """Some venues (Hyperliquid) report the previous day's close but no open /
    change / percentage; derive them so the 24 h change column is not empty."""
    last = t.get("last")
    prev = t.get("previousClose")
    if t.get("percentage") is None and last and prev:
        try:
            last_f, prev_f = float(last), float(prev)
        except (TypeError, ValueError):
            return t
        if prev_f > 0:
            t = dict(t)
            t["open"] = t.get("open") or prev_f
            t["change"] = last_f - prev_f
            t["percentage"] = (last_f - prev_f) / prev_f * 100.0
    return t


async def poll_tickers(exchange, symbols_fn, ticker_cache, interval=TICKER_POLL_INTERVAL):
    """REST ticker poll for exchanges whose ticker WebSocket is unusable (see
    _POLL_TICKERS_EXCHANGES). One fetch_tickers per market type every
    `interval` seconds covers the primary and every watchlist symbol, and keeps
    ticker_cache filled for the order book's derived mid-price tickers.
    `symbols_fn` returns the current list (the primary can change in place)."""
    errors = 0
    while True:
        started = time.monotonic()
        try:
            by_type = {}
            for sym in dict.fromkeys(symbols_fn()):  # de-duplicated, order kept
                if not sym:
                    continue
                market = (exchange.markets or {}).get(sym)
                if market is not None:
                    by_type.setdefault(market.get("type"), []).append(sym)
            for mtype, group in by_type.items():
                # Hyperliquid builds tickers from its market loader; without a
                # type it loads spot, perps and every HIP-3 dex (~12 s a call),
                # with one only that list (~1 s).
                params = {"type": mtype} if exchange.id == "hyperliquid" and mtype in ("spot", "swap") else {}
                tickers = await exchange.fetch_tickers(group, params)
                for sym, t in tickers.items():
                    if not t:
                        continue
                    t = _fill_daily_change(t)
                    ticker_cache[sym] = t
                    if t.get("last"):
                        _health.data("poll", sym, t.get("last"), t.get("bid"), t.get("ask"))
                        emit(_make_ticker_msg(exchange, t))
            errors = 0
        except asyncio.CancelledError:
            raise
        except Exception as e:
            errors += 1
            _health.failed("poll", None, e)
            if errors <= 3:
                emit({"type": "error", "source": "ticker_poll", "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                return
        delay = interval if errors == 0 else min(interval * (errors + 1), 30)
        await asyncio.sleep(max(0.0, delay - (time.monotonic() - started)))


async def watch_ticker_individual(exchange, symbol):
    """Fallback per-symbol ticker for exchanges without watchTickers (e.g. htx)."""
    errors = 0
    while True:
        try:
            ticker = await exchange.watch_ticker(symbol)
            errors = 0
            last = ticker.get("last")
            _health.data("tickers", symbol, last, ticker.get("bid"), ticker.get("ask"))
            if last and _should_emit_ticker(symbol, last):
                emit(_make_ticker_msg(exchange, ticker))
        except Exception as e:
            errors += 1
            _health.failed("tickers", symbol, e)
            if errors <= 3:
                emit({"type": "error", "source": "ticker_individual",
                      "symbol": symbol, "message": str(e)})
            if errors >= MAX_CONSECUTIVE_ERRORS:
                return
            await asyncio.sleep(min(errors * 2, 30))


# ── Watcher supervision ────────────────────────────────────────────────────────

# A per-symbol/channel watcher loop returns after MAX_CONSECUTIVE_ERRORS consecutive
# errors. Without supervision that channel is dead for the life of the process even
# after a transient (~1 min) outage clears. supervise() re-runs the watcher after a
# capped backoff so streams self-heal, while staying safe against busy-looping:
# a watcher that dies immediately every time is retried with an increasing delay
# (up to RESPAWN_MAX_DELAY), and the delay resets once a watcher has run a while.

RESPAWN_BASE_DELAY = 5      # seconds — first respawn backoff
RESPAWN_MAX_DELAY  = 60     # seconds — cap so we never sleep too long
RESPAWN_RESET_AFTER = 120   # seconds — a watcher that ran this long resets backoff


async def supervise(name, factory):
    """Run a watcher coroutine forever, respawning it with backoff if it exits.

    `factory` is a zero-arg callable returning a fresh coroutine each time, so we
    can recreate the awaitable after one finishes (a coroutine cannot be re-awaited).
    """
    delay = RESPAWN_BASE_DELAY
    while True:
        started = time.monotonic()
        try:
            await factory()
        except asyncio.CancelledError:
            raise
        except Exception as e:
            emit({"type": "error", "source": "supervisor", "channel": name,
                  "message": f"watcher crashed: {e}"})
        # Watcher returned (gave up after consecutive errors) or crashed.
        ran_for = time.monotonic() - started
        if ran_for >= RESPAWN_RESET_AFTER:
            delay = RESPAWN_BASE_DELAY  # it was healthy for a while — reset backoff
        emit({"type": "info", "source": "supervisor", "channel": name,
              "message": f"respawning in {delay}s"})
        await asyncio.sleep(delay)
        delay = min(delay * 2, RESPAWN_MAX_DELAY)


# ── Feed health (see feed_health.py) ───────────────────────────────────────────

FEED_CHECK     = 1.0  # seconds between two looks at the channels
FEED_HEARTBEAT = 5.0  # seconds between two "feed" lines when nothing changes


def connection_age(exchange):
    """Seconds since any of this exchange's sockets carried anything (a message, a
    ping or a pong); None when there is no connection or ccxt does not say."""
    newest = None
    for client in list((getattr(exchange, "clients", None) or {}).values()):
        for name in ("last_message_at", "lastPong", "connectionEstablished"):
            at = getattr(client, name, None)
            if isinstance(at, (int, float)) and (newest is None or at > newest):
                newest = at
    return None if newest is None else max(0.0, time.time() - newest / 1000.0)


def drop_connections(exchange, reason):
    """Fail every socket so that the watchers reconnect and subscribe again: the
    path ccxt itself takes when a ping is not answered."""
    from ccxt import NetworkError
    for client in list((getattr(exchange, "clients", None) or {}).values()):
        try:
            client.on_error(NetworkError(reason))
        except Exception as e:
            sys.stderr.write(f"[ws_stream] could not reset a connection: {e}\n")


async def probe_price(exchange, symbol, ticker_cache):
    """The current price of a silent pair over REST: shown like any other ticker,
    and it tells a quiet pair from a stream that lost its subscription."""
    try:
        ticker = await exchange.fetch_ticker(symbol)
    except asyncio.CancelledError:
        _health.probe_failed("cancelled")
        raise
    except Exception as e:
        _health.probe_failed(e)
        return
    # bid / ask only count as a move where the stream would have shown it.
    book = _health.expects_book
    _health.probe_done(symbol, ticker.get("last"), ticker.get("bid") if book else None,
                       ticker.get("ask") if book else None)
    if ticker.get("last"):
        ticker_cache[symbol] = ticker
        emit({**_make_ticker_msg(exchange, ticker), "symbol": symbol})


async def monitor_feed(exchange, caps, ticker_cache, state):
    """Tell the terminal whether prices are arriving, ask the exchange when they are
    not, and reconnect a socket that is up but delivers nothing."""
    sent, sent_at, probe = None, 0.0, None
    try:
        while True:
            primary = state["primary"]
            if (not caps["poll_tickers"] and exchange.has.get("fetchTicker")
                    and (probe is None or probe.done()) and _health.probe_due(primary)):
                _health.probe_started()
                probe = asyncio.create_task(probe_price(exchange, primary, ticker_cache))
            verdict = _health.verdict(primary, connection_age(exchange), watching=state["watching"]())
            if _health.reconnect_due(primary, verdict):
                _health.reconnected()
                emit({"type": "info", "source": "feed", "message": "no data on an open connection, reconnecting"})
                drop_connections(exchange, "no data on an open connection")
            now = time.monotonic()
            shown = {k: v for k, v in verdict.items() if k != "silent_s"}
            if shown != sent or now - sent_at >= FEED_HEARTBEAT:
                sent, sent_at = shown, now
                emit({"type": "feed", **verdict, "time_ms": int(time.time() * 1000)})
            await asyncio.sleep(FEED_CHECK)
    finally:
        if probe is not None and not probe.done():
            probe.cancel()


# ── Primary-symbol task factory ────────────────────────────────────────────────

def make_primary_tasks(exchange, exchange_id, caps, resolved_primary, timeframe, ticker_cache):
    """Create the supervise()-wrapped watcher tasks for the PRIMARY symbol.

    Returns a list of asyncio.Task. The list is laid out as:
      [ (ticker_cache and/or orderbook and/or ticker), (ohlcv), (trades) ]
    so callers can cancel/recreate just the OHLCV task. The OHLCV task (if any)
    is tagged with task.ws_kind == "ohlcv" so it can be located unambiguously.

    `timeframe` is the OHLCV timeframe (e.g. "1m", "5m") — NOT hardcoded.
    """
    tasks = []

    # ── Price / orderbook / ticker-cache ──────────────────────────────────────
    if caps["watch_ticker"] and caps["watch_orderbook"]:
        # Run both: OB gives fast mid-price, ticker watcher keeps cache fresh
        tasks.append(asyncio.create_task(supervise(
            f"ticker_cache:{resolved_primary}",
            lambda: watch_ticker_and_cache(exchange, resolved_primary, ticker_cache))))
        tasks.append(asyncio.create_task(supervise(
            f"orderbook:{resolved_primary}",
            lambda: watch_orderbook(exchange, exchange_id, resolved_primary, ticker_cache))))
    elif caps["watch_orderbook"]:
        tasks.append(asyncio.create_task(supervise(
            f"orderbook:{resolved_primary}",
            lambda: watch_orderbook(exchange, exchange_id, resolved_primary, ticker_cache))))
    elif caps["watch_ticker"]:
        tasks.append(asyncio.create_task(supervise(
            f"ticker:{resolved_primary}",
            lambda: watch_ticker(exchange, resolved_primary))))

    # ── OHLCV (tagged so it can be recreated alone on a timeframe change) ──────
    if caps["watch_ohlcv"]:
        ohlcv_task = asyncio.create_task(supervise(
            f"ohlcv:{resolved_primary}",
            lambda: watch_ohlcv(exchange, resolved_primary, timeframe)))
        ohlcv_task.ws_kind = "ohlcv"
        tasks.append(ohlcv_task)

    # ── Trades ────────────────────────────────────────────────────────────────
    if caps["watch_trades"]:
        tasks.append(asyncio.create_task(supervise(
            f"trades:{resolved_primary}",
            lambda: watch_trades_stream(exchange, resolved_primary))))

    return tasks


async def _cancel_tasks(tasks):
    """Cancel the given tasks and await them so no 'pending' warnings remain."""
    for t in tasks:
        t.cancel()
    if tasks:
        await asyncio.gather(*tasks, return_exceptions=True)


async def stdin_command_loop(exchange, exchange_id, caps, ticker_cache, state):
    """Read newline-delimited JSON commands from stdin and re-point the primary
    stream WITHOUT restarting the process. Watchlist ticker tasks are untouched.

    Commands (malformed / unknown are ignored safely):
      {"cmd":"set_primary","symbol":"<unified pair>"}
      {"cmd":"set_timeframe","timeframe":"<tf>"}

    `state` is a dict carrying mutable shared state:
      state["primary"]   -> current resolved primary symbol
      state["timeframe"] -> current OHLCV timeframe
      state["tasks"]     -> list of current primary asyncio.Task

    Reads run on a DEDICATED single-thread executor (not the default one).
    sys.stdin.readline() blocks until a line or EOF, so on SIGTERM the worker stays
    parked — if it lived in asyncio's *default* executor, asyncio.run()'s
    shutdown_default_executor() would hang forever joining it. Keeping it out of the
    default executor lets shutdown complete; the parked worker is then stepped over
    by the os._exit() in __main__ instead of being joined.
    """
    loop = asyncio.get_event_loop()
    while True:
        line = await loop.run_in_executor(_stdin_executor, sys.stdin.readline)
        if line == "":
            break  # EOF — parent closed our stdin
        line = line.strip()
        if not line:
            continue
        try:
            cmd = json.loads(line)
        except Exception:
            continue  # malformed JSON — ignore
        if not isinstance(cmd, dict):
            continue

        action = cmd.get("cmd")

        # ── Re-point the primary symbol ───────────────────────────────────────
        if action == "set_primary":
            requested = cmd.get("symbol")
            if not requested or not isinstance(requested, str):
                continue
            try:
                resolved = resolve_symbol(exchange, requested, exchange_id)
            except Exception as e:
                emit({"type": "error", "source": "set_primary", "message": str(e)})
                continue
            if not resolved:
                # No market: stop streaming the previous primary too, so nothing
                # on screen can be mistaken for this symbol's book or prints.
                old = state["tasks"]
                state["tasks"] = []
                state["primary"] = None
                await _cancel_tasks(old)
                emit({"type": "error", "source": "set_primary", "symbol": requested,
                      "message": f"{requested}: no market on {exchange_id}"})
                continue
            # Emit the same symbol_map shape the startup path uses so C++ remaps.
            # "aliases" is merged (union) on the C++ side: the new primary's
            # updates also reach a watchlist row shown from the same market.
            if resolved != requested:
                emit({"type": "symbol_map", "map": {resolved: requested},
                      "aliases": {resolved: [requested]}})
            # Cancel the old primary tasks and spin up fresh ones at current tf.
            old = state["tasks"]
            _health.watch(resolved)
            state["tasks"] = make_primary_tasks(
                exchange, exchange_id, caps, resolved, state["timeframe"], ticker_cache)
            state["primary"] = resolved
            await _cancel_tasks(old)

        # ── Change the OHLCV timeframe only ───────────────────────────────────
        elif action == "set_timeframe":
            tf = cmd.get("timeframe")
            if not tf or not isinstance(tf, str):
                continue
            state["timeframe"] = tf
            # Recreate ONLY the ohlcv task; leave orderbook/trades/ticker running.
            if not caps["watch_ohlcv"] or not state["primary"]:
                continue
            old_ohlcv = [t for t in state["tasks"] if getattr(t, "ws_kind", None) == "ohlcv"]
            kept = [t for t in state["tasks"] if getattr(t, "ws_kind", None) != "ohlcv"]
            new_ohlcv = asyncio.create_task(supervise(
                f"ohlcv:{state['primary']}",
                lambda: watch_ohlcv(exchange, state["primary"], tf)))
            new_ohlcv.ws_kind = "ohlcv"
            state["tasks"] = kept + [new_ohlcv]
            await _cancel_tasks(old_ohlcv)

        # Unknown command — ignore silently.


# ── Main ──────────────────────────────────────────────────────────────────────

async def main():
    if len(sys.argv) < 3:
        emit({"type": "error",
              "message": "Usage: ws_stream.py <exchange_id> <symbol> [symbols...]"})
        sys.exit(1)

    exchange_id    = sys.argv[1]
    primary_symbol = sys.argv[2]
    all_symbols    = sys.argv[2:]

    # Not live until a price has arrived; the terminal shows "connecting" meanwhile.
    emit({"type": "feed", "live": False, "code": "starting", "detail": "", "silent_s": 0, "stale": [],
          "time_ms": int(time.time() * 1000)})

    # Graceful shutdown on SIGTERM/SIGINT: cancel THIS coroutine so the finally
    # block below tears every watcher down cleanly (cancel + await) before closing
    # the exchange. Doing sys.exit() from a signal handler while the event loop is
    # in select() unwinds the loop mid-flight and makes ccxt.pro's WS read callbacks
    # dump CancelledError tracebacks to stdout — handling it inside the loop avoids
    # that entirely. add_signal_handler is POSIX-only; on Windows we fall back to
    # the plain signal handler installed in __main__.
    main_task = asyncio.current_task()
    loop = asyncio.get_event_loop()
    for sig in (getattr(signal, "SIGTERM", None), getattr(signal, "SIGINT", None)):
        if sig is None:
            continue
        try:
            loop.add_signal_handler(sig, main_task.cancel)
        except (NotImplementedError, RuntimeError, ValueError):
            pass  # not supported on this platform/loop — __main__ handler covers it

    try:
        import ccxt.pro as ccxtpro
    except ImportError:
        # "code" lets the host tell a missing library (retrying is pointless until
        # it is installed) from a dropped connection (worth a respawn).
        emit({"type": "error", "code": "missing_dependency",
              "message": "ccxt.pro not available — install with: pip install ccxt"})
        sys.exit(1)

    exchange_class = getattr(ccxtpro, exchange_id, None)
    if not exchange_class:
        emit({"type": "error", "code": "unknown_exchange",
              "message": f"Exchange '{exchange_id}' not found in ccxt.pro"})
        sys.exit(1)

    # Hyperliquid is a perps DEX — its primary market type is "swap".
    # All other exchanges default to "spot".
    default_type = "swap" if exchange_id in ("hyperliquid",) else "spot"
    # 10 s per REST request, with retries on a hung connection
    # (install_get_retry). The old 30 s budget meant one stalled connection —
    # common to Kraken on some networks — kept the screen dark for minutes.
    exchange = exchange_class({
        "enableRateLimit": True,
        "timeout":         10000,
        "aiohttp_trust_env": True,  # the proxy the terminal is set to
        "options":         {"defaultType": default_type},
    })
    from exchange_client import (load_cached_market_data, save_markets_cache,
                                 apply_cached_markets, install_get_retry)
    install_get_retry(exchange)
    # Same idea for the WebSocket handshake: a healthy connect completes in
    # under 2 s, so give up on a stalled one after 5 s (ccxt default 10 s) and
    # let the watcher's retry open a fresh connection.
    try:
        exchange.streaming = {**(exchange.streaming or {}), "connectionTimeout": 5000}
    except Exception:
        pass

    # Windows DNS fix: aiohttp's default resolver (aiodns/pycares) cannot read
    # the system DNS config on Windows, so EVERY ccxt.pro REST + WS call fails
    # with ExchangeNotAvailable ("Could not contact DNS servers") — even though
    # the synchronous REST daemon (which uses requests' system resolver) works
    # fine. Force aiohttp's ThreadedResolver (same getaddrinfo path) so all
    # daemon exchanges resolve. ccxt.pro reuses this session for the WS upgrade
    # too. Gated to Windows so Linux/macOS keep the faster native resolver.
    if sys.platform == "win32":
        import aiohttp
        exchange.session = aiohttp.ClientSession(
            connector=aiohttp.TCPConnector(resolver=aiohttp.ThreadedResolver(), ttl_dns_cache=300),
            trust_env=True,
        )

    # Markets: a fresh disk cache (markets + currencies, installed with
    # set_markets() so ccxt.pro's indexes are complete) lets streaming start
    # without any REST round trip. Assigning exchange.markets directly is NOT
    # enough — it leaves currencies/safeMarket lookups incomplete and the first
    # watch_* call fails with "NoneType has no len()". A cache without
    # currencies is not trusted for that reason.
    markets_ready = False
    cached_markets, cached_currencies = load_cached_market_data(exchange_id)
    if cached_markets and cached_currencies:
        markets_ready = apply_cached_markets(exchange, cached_markets, cached_currencies)
    if markets_ready:
        emit({"type": "status", "connected": True,
              "exchange": exchange_id, "symbols": all_symbols})
    else:
        MAX_RETRIES = 5
        for attempt in range(1, MAX_RETRIES + 1):
            try:
                emit({"type": "status", "connected": False, "exchange": exchange_id,
                      "symbols": all_symbols,
                      "message": f"Loading markets (attempt {attempt}/{MAX_RETRIES})..."})
                await exchange.load_markets()
                save_markets_cache(exchange_id, exchange.markets, exchange.currencies)
                markets_ready = True
                break
            except Exception as e:
                emit({"type": "error",
                      "message": f"load_markets attempt {attempt} failed: {e}"})
                if attempt < MAX_RETRIES:
                    await asyncio.sleep(min(attempt * 2, 6))
        if not markets_ready:
            # Unreachable REST API: stream from a stale market list if we have one.
            stale_markets, stale_currencies = load_cached_market_data(exchange_id, allow_stale=True)
            if stale_markets and stale_currencies:
                markets_ready = apply_cached_markets(exchange, stale_markets, stale_currencies)
        if not markets_ready:
            emit({"type": "status", "connected": False, "exchange": exchange_id,
                  "symbols": all_symbols, "message": "load_markets failed — giving up"})
            await exchange.close()
            sys.exit(1)
        emit({"type": "status", "connected": True,
              "exchange": exchange_id, "symbols": all_symbols})

    caps = get_exchange_caps(exchange)

    # Resolve all requested symbols to valid unified symbols for this exchange.
    # resolve_symbol() returns None when a symbol has no matching market — skip those.
    # Build a reverse map: exchange_symbol → requested_symbol so C++ can remap tickers.
    original_symbols = list(all_symbols)
    # None when the primary has no market: its book / prints / candles are not
    # streamed at all (streaming the raw symbol only produced errors, and any
    # fallback market would be shown as if it were the requested one).
    primary_symbol   = resolve_symbol(exchange, primary_symbol, exchange_id)
    resolved         = [resolve_symbol(exchange, s, exchange_id) for s in original_symbols]

    # symbol_map: {exchange_symbol: requested_symbol} — only for remapped symbols
    # aliases: {exchange_symbol: [every requested symbol shown from it]} — two
    # requested pairs can resolve to one market (Hyperliquid "BTC/USDT" and the
    # exact "BTC/USDC:USDC"); the app publishes each update under all of them.
    symbol_map = {}
    aliases = {}
    seen = set()
    all_symbols = []
    for orig, res in zip(original_symbols, resolved):
        if not res:
            continue
        if res != orig:
            symbol_map.setdefault(res, orig)  # e.g. "BTC/USDC:USDC" → "BTC/USDT"
            aliases.setdefault(res, [])
            if orig not in aliases[res]:
                aliases[res].append(orig)
        if res not in seen:
            seen.add(res)
            all_symbols.append(res)
    if primary_symbol and primary_symbol not in seen:
        all_symbols.insert(0, primary_symbol)

    # Emit the symbol map so C++ can remap incoming tickers to the originally
    # requested symbol names (important for exchanges like Hyperliquid where
    # BTC/USDT resolves to BTC/USDC:USDC).
    if symbol_map:
        emit({"type": "symbol_map", "map": symbol_map, "aliases": aliases})

    # Shared ticker cache — OB watcher reads this to enrich fast mid-price tickers
    ticker_cache = {}

    # Mutable state shared with the stdin command handler so a running stream can
    # re-point its primary symbol / OHLCV timeframe without restarting the process.
    state = {
        "primary":   primary_symbol,
        "timeframe": "1m",
        "tasks":     [],   # current PRIMARY tasks (replaced on set_primary/set_timeframe)
    }

    watchlist_tasks = []
    stdin_task      = None
    state["watching"] = lambda: bool(state["tasks"] or watchlist_tasks)
    _health.expects_book = caps["watch_orderbook"]
    _health.watch(primary_symbol)
    monitor_task = asyncio.create_task(supervise(
        "feed", lambda: monitor_feed(exchange, caps, ticker_cache, state)))

    try:
        # Each watcher is wrapped in supervise() so a channel that dies after a
        # transient outage (MAX_CONSECUTIVE_ERRORS) is respawned with backoff
        # instead of staying dead for the life of the process.

        # ── Primary symbol (via the shared factory) ───────────────────────────
        state["tasks"] = make_primary_tasks(
            exchange, exchange_id, caps, state["primary"], state["timeframe"], ticker_cache) \
            if state["primary"] else []

        # ── Watchlist symbols (excluding primary) ─────────────────────────────
        # These stay connected for the whole life of the process — set_primary /
        # set_timeframe never touch them.
        other_symbols = [s for s in all_symbols if s != primary_symbol]
        if caps["poll_tickers"]:
            # One REST poll for the primary AND every launch symbol (the first
            # primary stays a watchlist row after a switch); it follows a
            # set_primary switch through state["primary"].
            watchlist_tasks.append(asyncio.create_task(supervise(
                "ticker_poll",
                lambda: poll_tickers(exchange, lambda: [state["primary"]] + all_symbols,
                                     ticker_cache))))
        elif other_symbols:
            if caps["watch_tickers"]:
                watchlist_tasks.append(asyncio.create_task(supervise(
                    "tickers_batch",
                    lambda: watch_tickers_batch(exchange, other_symbols))))
            elif caps["watch_ticker"]:
                for sym in other_symbols:
                    # Bind sym per-iteration via default arg to avoid late-binding closure bug
                    watchlist_tasks.append(asyncio.create_task(supervise(
                        f"ticker_individual:{sym}",
                        lambda s=sym: watch_ticker_individual(exchange, s))))

        if not state["tasks"] and not watchlist_tasks and state["primary"]:
            emit({"type": "error",
                  "message": f"Exchange '{exchange_id}' has no usable watch methods"})
            await exchange.close()
            sys.exit(1)

        # The stdin loop runs until EOF (parent closes our stdin). Watchlist tasks
        # run forever via supervise(). Primary tasks live in state["tasks"] and are
        # swapped out on commands; they are NOT awaited here so cancelling them does
        # not tear down the process. EOF on stdin means the terminal is gone (it
        # never closes the pipe of a stream it still reads), so the stream stops
        # then: gather() waited for the watchlist tasks too, which never end, and
        # left the process running without a parent.
        stdin_task = asyncio.create_task(
            stdin_command_loop(exchange, exchange_id, caps, ticker_cache, state))
        await stdin_task

    except asyncio.CancelledError:
        pass
    except KeyboardInterrupt:
        pass
    except Exception as e:
        emit({"type": "error", "message": f"Fatal: {e}"})
        traceback.print_exc(file=sys.stderr)
    finally:
        # Tear down every still-running task (primary + watchlist + stdin) cleanly
        # so there are no "Task was destroyed but it is pending" warnings on shutdown.
        teardown = list(state["tasks"]) + watchlist_tasks + [monitor_task]
        if stdin_task is not None:
            teardown.append(stdin_task)
        await _cancel_tasks(teardown)
        emit({"type": "status", "connected": False,
              "exchange": exchange_id, "symbols": all_symbols})
        await exchange.close()


if __name__ == "__main__":
    # Fallback SIGTERM handler for platforms where loop.add_signal_handler() is
    # unavailable (Windows). On POSIX, main() installs an asyncio signal handler
    # that supersedes this one, giving a clean cancel-and-await shutdown instead of
    # raising SystemExit from inside the event loop's select().
    try:
        signal.signal(signal.SIGTERM, lambda s, f: sys.exit(0))
    except Exception:
        pass
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
    # main() shut down cleanly (flushing its final status line as it went). The
    # stdin reader runs in a default-executor worker thread that may still be parked
    # in a blocking sys.stdin.readline(); that non-daemon thread would otherwise
    # block interpreter exit until the parent closes our stdin. os._exit() bypasses
    # the thread join (and atexit) — safe here because every emit() already flushed.
    sys.stdout.flush()
    os._exit(0)

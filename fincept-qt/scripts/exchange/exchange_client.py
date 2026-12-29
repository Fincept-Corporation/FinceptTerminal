"""
Unified exchange client — shared initialization for all exchange scripts.
Handles exchange instantiation, credential loading, and error normalization.

Called by C++ python_runner as subprocess — outputs JSON to stdout.
"""

import math
import os
import re
import sys
import json
import hashlib
import threading
import time
import ccxt

# Markets cache. A market list changes rarely, so a cached copy younger than
# a day is used as-is, and an older one is still used when the exchange cannot
# be reached — a stale symbol list beats a dead trading screen.
_MARKETS_CACHE_TTL = 24 * 3600
_MARKETS_CACHE_VERSION = 2


def _markets_cache_dir() -> str:
    """User-writable cache directory: <data root>/cache/exchange_markets.

    The scripts tree is read-only in installed builds (Program Files, /opt,
    an AppImage), so the cache lives under the app's data directory, never in
    the scripts tree. When it cannot be created the cache is simply skipped
    (loads find nothing, saves fail silently).
    """
    # The terminal always sets FINCEPT_DATA_DIR. Run by hand: the edition's own
    # default data root (fincept_paths), never com.fincept.terminal (a separate
    # private build's).
    scripts_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if scripts_root not in sys.path:
        sys.path.append(scripts_root)
    import fincept_paths
    d = os.path.join(str(fincept_paths.data_root()), "cache", "exchange_markets")
    try:
        os.makedirs(d, exist_ok=True)
    except OSError:
        pass
    return d


def get_markets_cache_path(exchange_id: str) -> str:
    """Return path to the per-exchange markets cache file."""
    return os.path.join(_markets_cache_dir(), f"markets_{exchange_id}.json")


def _diag(message: str) -> None:
    """One diagnostic line on stderr (stdout is the JSON result channel; never data or credentials)."""
    sys.stderr.write(f"[exchange_client] {message}\n")
    sys.stderr.flush()


def load_cached_market_data(exchange_id: str, allow_stale: bool = False):
    """Return (markets, currencies) from the cache, or (None, None).

    `currencies` may be None for a cache written before currencies were stored.
    With allow_stale the TTL is ignored (offline fallback).

    A list written by another ccxt version counts as stale: the structure of a
    market follows the library (Bitget orders and cancels read a "stock" key
    that lists saved by older versions do not have).
    """
    path = get_markets_cache_path(exchange_id)
    try:
        if os.path.exists(path):
            age = time.time() - os.path.getmtime(path)
            if allow_stale or age < _MARKETS_CACHE_TTL:
                with open(path, "r", encoding="utf-8") as f:
                    data = json.load(f)
                if isinstance(data, dict) and data.get("version") == _MARKETS_CACHE_VERSION:
                    if not allow_stale and data.get("ccxt") != ccxt.__version__:
                        return None, None
                    return data.get("markets") or None, data.get("currencies") or None
                if allow_stale and isinstance(data, dict) and data:
                    return data, None  # legacy file: a bare markets dict
    except Exception as exc:
        _diag(f"WARNING Markets cache unreadable, reloading from the exchange exchange={exchange_id} "
              f"file={os.path.basename(path)} error={type(exc).__name__}")
    return None, None


def load_cached_markets(exchange_id: str, allow_stale: bool = False) -> dict | None:
    """Return cached markets dict if still fresh (within TTL), else None."""
    return load_cached_market_data(exchange_id, allow_stale)[0]


def save_markets_cache(exchange_id: str, markets: dict, currencies: dict | None = None) -> None:
    """Persist markets (and currencies) so the next start can skip load_markets()."""
    if not markets:
        return
    path = get_markets_cache_path(exchange_id)
    # Unique per writer: the exchange daemon and each ws_stream process share
    # this directory and may save the same exchange's list at the same moment.
    tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump({"version": _MARKETS_CACHE_VERSION, "ccxt": ccxt.__version__, "markets": markets,
                       "currencies": currencies or {}}, f, default=str)
        os.replace(tmp, path)
    except Exception:
        try:
            os.remove(tmp)
        except OSError:
            pass


def apply_cached_markets(exchange, markets: dict, currencies: dict | None) -> bool:
    """Install cached markets via set_markets() so ccxt rebuilds its indexes
    (markets_by_id, symbols, currencies). Returns True on success."""
    try:
        exchange.set_markets(markets, currencies)
        return bool(exchange.markets)
    except Exception as exc:
        _diag(f"WARNING Cached markets could not be applied exchange={getattr(exchange, 'id', '?')} "
              f"error={type(exc).__name__}")
        return False


def _is_retryable(exc) -> bool:
    # RequestTimeout: a connection that hung. A bare NetworkError (not one of
    # its subclasses such as DDoSProtection / RateLimitExceeded /
    # ExchangeNotAvailable) is a dropped or refused connection.
    return isinstance(exc, ccxt.RequestTimeout) or type(exc) is ccxt.NetworkError


def install_get_retry(exchange, attempts: int = 3) -> None:
    """Retry idempotent GET requests that hit a hung or dropped connection.

    Some networks lose a share of new connections to an exchange (seen with
    Kraken: roughly half of fresh TLS connections stall until timeout). One
    stalled connection must not fail a quote, a candle fetch or load_markets.
    Only GET is retried: a POST may be an order, and retrying one could place
    it twice. Works for both the sync and the async (ccxt.pro) classes.
    """
    original = exchange.fetch
    import inspect
    if inspect.iscoroutinefunction(original):
        async def fetch(url, method="GET", headers=None, body=None):
            if (method or "GET").upper() != "GET":
                return await original(url, method, headers, body)
            for i in range(attempts):
                try:
                    return await original(url, method, headers, body)
                except Exception as e:
                    if i == attempts - 1 or not _is_retryable(e):
                        raise
    else:
        def fetch(url, method="GET", headers=None, body=None):
            if (method or "GET").upper() != "GET":
                return original(url, method, headers, body)
            for i in range(attempts):
                try:
                    return original(url, method, headers, body)
                except Exception as e:
                    if i == attempts - 1 or not _is_retryable(e):
                        raise
    exchange.fetch = fetch


def get_default_type(exchange_id: str) -> str:
    """Return the appropriate defaultType for an exchange.
    Hyperliquid is a perps DEX — its primary market type is swap.
    All others default to spot.
    """
    return "swap" if exchange_id in ("hyperliquid",) else "spot"


# ── Market resolution ───────────────────────────────────────────────────────
# ONE function decides which market a symbol the app shows means, for the live
# stream (ws_stream.py), every REST handler of the daemon and the order path.
# Two resolvers used to disagree: on Kraken "UNI/USDT" streamed the UNI/BTC book
# while an order went to UNI/USD.
#
# Rules (correctness over convenience):
#   * The market TYPE always matches the symbol's form: "B/Q" is spot, "B/Q:S" a
#     perpetual swap settled in S (linear, or inverse when S == B), and dated
#     futures / options are only ever matched by their full ccxt symbol.
#   * On a perps venue (Hyperliquid) a bare "B/Q" means the perpetual; it never
#     resolves to one of its spot tokens, which are user-deployed and may share a
#     ticker with an unrelated coin (spot "PEPE/USDC" is not PEPE).
#   * No exact market: the base never changes and the settle currency never
#     changes; the quote may be swapped within the USD family (USDT/USDC/USD...)
#     so a price can be SHOWN — match "substituted", tradable False. The order
#     path accepts only "exact" matches: it never trades a substitute.
#   * Nothing matching: "missing", with the nearest markets as choices.

USD_QUOTES = frozenset({"USD", "USDT", "USDC", "BUSD", "FDUSD", "TUSD", "USDE", "DAI"})
PREFERRED_USD_QUOTES = ("USDT", "USDC", "USD")
PERPS_VENUES = frozenset({"hyperliquid"})

_DATE_RX = re.compile(r"^\d{6}$")


def parse_symbol(symbol):
    """Split a ccxt unified symbol into base / quote / settle and its form:
    "spot" (B/Q), "swap" (B/Q:S), "future" (B/Q:S-YYMMDD) or "option"
    (B/Q:S-YYMMDD-STRIKE-C|P). None when it is not in one of those forms."""
    if not isinstance(symbol, str):
        return None
    s = symbol.strip()
    if s.count("/") != 1:
        return None
    base, rest = s.split("/", 1)
    settle = None
    suffix = None
    if ":" in rest:
        quote, tail = rest.split(":", 1)
        parts = tail.split("-")
        settle, suffix = parts[0], parts[1:]
    else:
        quote = rest
    if not base or not quote or (settle is not None and not settle):
        return None
    if suffix is None:
        form = "spot"
    elif not suffix:
        form = "swap"
    elif len(suffix) == 1 and _DATE_RX.match(suffix[0]):
        form = "future"
    elif len(suffix) == 3 and _DATE_RX.match(suffix[0]) and suffix[2] in ("C", "P"):
        form = "option"
    else:
        return None
    return {"base": base.upper(), "quote": quote.upper(),
            "settle": settle.upper() if settle else None, "form": form}


def market_kind(m):
    """"spot" | "swap" | "future" | "option" (or the raw type) of a ccxt market."""
    m = m or {}
    if m.get("option") or m.get("type") == "option":
        return "option"
    if m.get("future") or m.get("type") in ("future", "delivery"):
        return "future"
    if m.get("swap") or m.get("type") == "swap":
        return "swap"
    if m.get("spot") or m.get("type") == "spot":
        return "spot"
    return m.get("type") or "other"


def is_perpetual(m):
    return market_kind(m) == "swap" and not m.get("expiry")


def _upper(v):
    return (v or "").upper() if isinstance(v, str) else ""


def _compact(text):
    return re.sub(r"[^A-Z0-9]", "", _upper(text))


def search_markets(markets, exchange_id, query, limit=100):
    """The spot pairs and perpetuals a search for `query` ("btc", "BTC/USDT", "btcusdt") means, the likeliest
    first: the coin of that name before coins that only contain the text, dollar pairs before others, spot
    before its perpetual. Only what the ticket can trade: no dated futures, no options, on a perpetuals
    venue no spot."""
    wanted = _compact(query)
    found = []
    for m in (markets or {}).values():
        perpetual = is_perpetual(m)
        spot = market_kind(m) == "spot"
        if not _active(m) or not (perpetual or (spot and exchange_id not in PERPS_VENUES)):
            continue
        base, symbol = _compact(m.get("base")), _compact(m.get("symbol"))
        if wanted not in symbol:
            continue
        quote = _upper(m.get("quote"))
        found.append(((0 if base == wanted or symbol.startswith(wanted) and wanted.startswith(base) else
                       1 if base.startswith(wanted) else 2,
                       PREFERRED_USD_QUOTES.index(quote) if quote in PREFERRED_USD_QUOTES else
                       50 if quote in USD_QUOTES else 100,
                       perpetual, len(symbol), symbol), m))
    found.sort(key=lambda row: row[0])
    return [m for _rank, m in found[:limit]]


def _active(m):
    return m.get("active", True) is not False


def _quote_rank(code, wanted):
    code = _upper(code)
    if code == wanted:
        return 0
    if code in PREFERRED_USD_QUOTES:
        return 1 + PREFERRED_USD_QUOTES.index(code)
    return 8 if code in USD_QUOTES else 9


def _same_family(code, wanted):
    code = _upper(code)
    if wanted in USD_QUOTES:
        return code in USD_QUOTES
    return code == wanted


def _alternatives(markets, base, group, limit=8):
    """Active markets for `base` of the same kind group ("spot" / "perp" / a kind),
    USD quotes first — offered to the user when a pair cannot be traded as typed."""
    out = []
    for sym, m in markets.items():
        if _upper(m.get("base")) != base or not _active(m):
            continue
        if group == "perp":
            if not is_perpetual(m):
                continue
        elif market_kind(m) != group:
            continue
        out.append(m)
    out.sort(key=lambda m: (_quote_rank(m.get("settle") or m.get("quote"), "USDT"),
                            _quote_rank(m.get("quote"), "USDT"), m.get("symbol") or ""))
    return [m.get("symbol") for m in out[:limit]]


def resolve_market(markets, requested, exchange_id):
    """Resolve the symbol the app shows to a market of this exchange.

    Returns {"requested", "symbol", "match", "tradable", "reason", "alternatives"}:
      match "exact"       — `symbol` == `requested`; tradable unless inactive
      match "substituted" — `symbol` is a related market (same base, type and
                            settle; quote within the USD family) that may be
                            SHOWN with `reason`; never tradable
      match "missing"     — `symbol` None; `alternatives` lists the nearest markets
    """
    markets = markets or {}
    out = {"requested": requested, "symbol": None, "match": "missing", "tradable": False,
           "reason": "", "alternatives": []}
    if not isinstance(requested, str) or not requested.strip():
        out["reason"] = "no symbol given"
        return out
    req = requested.strip()
    out["requested"] = req
    venue = exchange_id or "this exchange"
    p = parse_symbol(req)

    if p is None:
        m = markets.get(req)
        if m is not None:
            out.update(symbol=req, match="exact", tradable=_active(m),
                       reason="" if _active(m) else f"{req} is not active on {venue}")
        else:
            out["reason"] = f"{req} is not a BASE/QUOTE symbol listed on {venue}"
        return out

    base, quote, settle, form = p["base"], p["quote"], p["settle"], p["form"]
    perps_venue = exchange_id in PERPS_VENUES

    def substitute(cands, why):
        cands.sort(key=lambda m: (_quote_rank(m.get("settle") or m.get("quote"), settle or quote),
                                  _quote_rank(m.get("quote"), quote), m.get("symbol") or ""))
        best = cands[0]["symbol"]
        out.update(symbol=best, match="substituted", tradable=False, reason=why.format(best=best))
        return out

    if perps_venue and form == "spot":
        group = "perp"
        cands = [m for m in markets.values()
                 if _upper(m.get("base")) == base and _active(m) and is_perpetual(m)
                 and m.get("linear") is not False and _same_family(m.get("settle"), quote)]
        if cands:
            substitute(cands, f"{req} is not a market on {venue}; its perpetual is {{best}}")
        else:
            out["reason"] = f"{venue} lists no {base} perpetual settled in {quote}"
    elif req in markets:
        m = markets[req]
        kind = market_kind(m)
        expected = {"spot": "spot", "swap": "swap", "future": "future", "option": "option"}[form]
        if kind != expected or _upper(m.get("base")) != base:
            out["reason"] = f"{req} on {venue} is a {kind} market, not what the symbol says"
            group = expected
        else:
            out.update(symbol=req, match="exact", tradable=_active(m),
                       reason="" if _active(m) else f"{req} is not active on {venue}")
            return out
    elif form == "spot":
        group = "spot"
        if quote in USD_QUOTES:
            cands = [m for m in markets.values()
                     if _upper(m.get("base")) == base and _active(m) and market_kind(m) == "spot"
                     and _upper(m.get("quote")) in USD_QUOTES]
            if cands:
                substitute(cands, f"{req} is not listed on {venue}; showing {{best}}")
        if out["match"] == "missing":
            out["reason"] = f"{req} is not listed on {venue}"
    elif form == "swap":
        group = "perp"
        inverse = settle == base
        cands = [m for m in markets.values()
                 if _upper(m.get("base")) == base and _active(m) and is_perpetual(m)
                 and _upper(m.get("settle")) == settle
                 and bool(m.get("inverse")) == inverse and bool(m.get("linear")) == (not inverse)
                 and _same_family(m.get("quote"), quote)]
        if cands:
            substitute(cands, f"{req} is not listed on {venue}; showing {{best}}")
        else:
            out["reason"] = f"{venue} lists no {base} perpetual settled in {settle}"
    else:
        group = form
        out["reason"] = (f"{req} is not listed on {venue} (dated futures and options are only "
                         f"matched by their exact symbol)")

    out["alternatives"] = [s for s in _alternatives(markets, base, group) if s != out["symbol"]]
    if out["symbol"]:
        out["alternatives"].insert(0, out["symbol"])
    return out


def market_descriptor(m):
    """The facts about a market the app shows next to an order."""
    m = m or {}
    limits = m.get("limits") or {}
    precision = m.get("precision") or {}
    return {
        "symbol": m.get("symbol"),
        "id": m.get("id"),
        "kind": market_kind(m),
        "base": m.get("base"), "quote": m.get("quote"), "settle": m.get("settle"),
        "linear": m.get("linear"), "inverse": m.get("inverse"),
        "contract_size": _num(m.get("contractSize")),
        "expiry": m.get("expiry"), "expiry_datetime": m.get("expiryDatetime"),
        "active": m.get("active"),
        "amount_precision": _num(precision.get("amount")),
        "price_precision": _num(precision.get("price")),
        "min_amount": _num((limits.get("amount") or {}).get("min")),
        "max_amount": _num((limits.get("amount") or {}).get("max")),
        "min_cost": _num((limits.get("cost") or {}).get("min")),
        "max_cost": _num((limits.get("cost") or {}).get("max")),
    }


def _num(v):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return None
    return f if f == f and f not in (float("inf"), float("-inf")) else None


def order_size_limits(exchange_id, market):
    """(min, max) order size in the exchange's own unit — contracts for
    derivatives, coins for spot — plus the minimum in base coins (what the
    ticket's quantity is in). ccxt's HTX linear contracts state the minimum as
    one contract's size in coins (htx.py: minAmount = contractSize); converted."""
    d = market_descriptor(market)
    mn, mx = d["min_amount"], d["max_amount"]
    cs = d["contract_size"] or 1.0
    kind = market_kind(market)
    if exchange_id == "htx" and kind != "spot" and market.get("linear") and mn:
        mn = mn / cs
    if kind == "spot":
        min_base = mn
    elif market.get("inverse"):
        min_base = None        # depends on the price
    else:
        min_base = mn * cs if mn else None
    return mn, mx, min_base


# ── Sizes in base coins ─────────────────────────────────────────────────────
# ccxt hands on what an exchange counts in: contracts on its contract markets. The app shows base coins, the
# unit of the ticket's quantity: 100 contracts of OKX's BTC perpetual are 1 BTC. Checked against the live
# books, trades and candles of 13 venues (ccxt 4.5.99): books and trades are in contracts everywhere, candles
# on these venues; on the others ccxt picks the coin volume.
CANDLE_VOLUME_IN_CONTRACTS = frozenset({"kucoin", "gate", "mexc", "bitget", "bingx", "coinbase"})


def base_size(market, size, price):
    """`size` as `market` counts it (a book level, a trade, an order) in base coins: a linear contract is
    worth contractSize coins, an inverse one contractSize units of the quote currency. None when unknown."""
    size = _num(size)
    if size is None or not (market or {}).get("contract"):
        return size
    size *= _num(market.get("contractSize")) or 1.0
    if market.get("inverse"):
        price = _num(price)
        if not price:
            return None
        size /= price
    return float(f"{size:.12g}")


def base_levels(market, levels, limit):
    """The first `limit` levels of a book side as [price, base coins]."""
    return [[lv[0], base_size(market, lv[1], lv[0])] for lv in levels[:limit]]


def candle_base_volume(exchange_id, market, volume, close):
    if exchange_id in CANDLE_VOLUME_IN_CONTRACTS:
        return base_size(market, volume, close)
    return volume


def coin_volumes(ticker, market):
    """(base, quote) volume of a ticker. For Bybit's coin-margined contracts ccxt has them the wrong way
    round; the right pair is the one whose ratio is the price."""
    base, quote = _num(ticker.get("baseVolume")), _num(ticker.get("quoteVolume"))
    price = _num(ticker.get("last")) or _num(ticker.get("close"))
    if (market or {}).get("inverse") and base and quote and price:
        if abs(math.log(base / quote / price)) < abs(math.log(quote / base / price)):
            return ticker.get("quoteVolume"), ticker.get("baseVolume")
    return ticker.get("baseVolume"), ticker.get("quoteVolume")


def next_funding(rate, now_ms):
    """When funding is paid next (ms). ccxt puts it into fundingTimestamp on some venues, into
    nextFundingTimestamp on others, and on OKX the one after it there."""
    times = [_num(rate.get(k)) for k in ("fundingTimestamp", "nextFundingTimestamp")]
    ahead = [int(t) for t in times if t and t > now_ms]
    return min(ahead) if ahead else None


def funding_hours(rate):
    """Hours from one funding payment to the next, None when the venue does not say. ccxt writes "8h", or
    bare milliseconds for a length it has no name for."""
    text = str((rate or {}).get("interval") or "")
    hours = _num(text[:-1]) if text.endswith("h") else (_num(text) or 0) / 3_600_000
    return hours if hours and hours > 0 else None


def open_interest_coins(exchange_id, market, amount, price):
    """An open interest as the venue counts it, in coins: Bitget gives coins, the others contracts."""
    return _num(amount) if exchange_id == "bitget" else base_size(market, amount, price)


# ── Order rules ─────────────────────────────────────────────────────────────
# Every combination below was checked against the request ccxt builds for it
# (scripts/exchange/tests/test_account_requests.py captures requests without
# sending them). Anything not listed is refused before it is sent — never sent in
# a degraded form.

class OrderRefused(Exception):
    """An order that cannot be made provably right; nothing was sent."""

    def __init__(self, message, alternatives=None):
        super().__init__(message)
        self.alternatives = alternatives or []


# Exchanges whose contract-order size field is a number of CONTRACTS and whose
# ccxt contractSize is the base-currency amount of one linear contract (OKX sz,
# Gate size, MEXC vol, HTX volume, KuCoin size are all contract counts). On every
# other exchange a linear contract must have contractSize 1 (then contracts ==
# coins whatever the venue counts in), or the order is refused.
LINEAR_CONTRACT_COUNT_EXCHANGES = frozenset({"okx", "gate", "mexc", "htx", "kucoin"})
# Inverse (coin-margined) contracts: size is a number of contracts of
# contractSize USD each. Only where that face value is unambiguous in ccxt's
# market (100 USD BTC / 10 USD others); bybit/kucoin/gate/bingx/bitget report
# contractSize 1 for coin-margined markets, which does not say whether the size
# is in USD or in coins there — refused.
INVERSE_CONTRACT_EXCHANGES = frozenset({"binance", "okx", "htx"})

# STOP (stop-market) and STOP-LIMIT. The ticket's rule: a SELL stop triggers
# when the price FALLS to it (it must be below the market), a BUY stop when it
# RISES to it (above the market). How that reaches ccxt, per (exchange, kind
# "spot" | "contract") and order type; anything absent is refused:
#   "slp"      {"stopLossPrice": p} — ccxt derives the direction from the side
#              (checked: the request is a plain conditional order, not a
#              reduce-only / position stop-loss)
#   "trig_dir" {"triggerPrice": p, "triggerDirection": "descending"|"ascending"}
#   "trig"     {"triggerPrice": p} — the exchange triggers on the price
#              crossing p from where it is when the order is placed
#
# Refused after reading the request (ccxt 4.5.64): OKX spot (ccxt turns the
# algo order's tdMode "cash" into "cross" — a margin order); Bybit via
# stopLossPrice (reduce-only); Bitget contracts via stopLossPrice (a position
# stop-loss); Bitget spot (a stop-market BUY is sized as a spend at today's
# price); Gate spot (expires silently after 24 h; stop-market BUY sized as a
# 0.01 quote spend); MEXC (no stop support in ccxt); HTX contracts (no trigger
# direction in the request); BingX spot (direction not in the request);
# Bitfinex via stopLossPrice (sent as a stray field on a plain market order);
# Coinbase stop-market (ccxt: not supported).
_BOTH = lambda style: {"stop": style, "stop_limit": style}   # noqa: E731
STOP_STYLES = {
    ("kraken", "spot"): _BOTH("slp"),          # ordertype stop-loss / stop-loss-limit
    ("binance", "spot"): _BOTH("slp"),         # STOP_LOSS / STOP_LOSS_LIMIT
    ("binance", "contract"): _BOTH("slp"),     # algoOrder STOP_MARKET / STOP
    ("coinbase", "spot"): {"stop_limit": "slp"},       # stop_direction STOP_DOWN (sell) / STOP_UP (buy)
    ("coinbase", "contract"): {"stop_limit": "slp"},
    ("okx", "contract"): _BOTH("slp"),         # order-algo conditional slTriggerPx
    ("bybit", "spot"): _BOTH("trig"),          # orderFilter StopOrder
    ("bybit", "contract"): _BOTH("trig_dir"),  # triggerDirection 2 (falls) / 1 (rises)
    ("kucoin", "spot"): _BOTH("slp"),          # stop "loss" (sell) / "entry" (buy); unified: DOWN / UP
    ("kucoin", "contract"): _BOTH("trig_dir"), # stop "down" / "up"; unified: triggerDirection DOWN / UP
    ("bitget", "contract"): _BOTH("trig"),     # place-plan-order normal_plan
    ("gate", "contract"): _BOTH("slp"),        # price_orders rule 2 (<=) / 1 (>=)
    ("htx", "spot"): {"stop_limit": "trig"},   # sell-stop-limit operator lte / buy-stop-limit gte
    ("cryptocom", "spot"): _BOTH("slp"),       # STOP_LOSS / STOP_LIMIT with ref_price
    ("cryptocom", "contract"): _BOTH("slp"),
    ("bingx", "contract"): _BOTH("slp"),       # STOP_MARKET / STOP
    ("bitfinex", "spot"): _BOTH("trig"),       # EXCHANGE STOP / EXCHANGE STOP LIMIT
    ("bitfinex", "contract"): _BOTH("trig"),   # STOP / STOP LIMIT
    ("hyperliquid", "contract"): _BOTH("slp"), # trigger tpsl "sl", market bound by slippage
}
# Stop-loss / take-profit legs attached to the entry order (ccxt stopLoss /
# takeProfit params): (exchange, kind) -> entry order types where the request
# was checked to carry real legs. Refused: Binance, Kraken, Coinbase, Gate,
# MEXC, HTX, Crypto.com, Bitfinex (no legs in ccxt), KuCoin spot (sent as raw
# JSON fields), BingX spot (legs dropped from the request), Bybit spot market
# entries (ccxt refuses).
_MKT_LMT = frozenset({"market", "limit"})
ATTACHED_SLTP = {
    ("okx", "spot"): _MKT_LMT,              # attachAlgoOrds slTriggerPx / tpTriggerPx, market close
    ("okx", "contract"): _MKT_LMT,
    ("bybit", "spot"): frozenset({"limit"}),  # stopLoss / takeProfit, sl/tpOrderType Market
    ("bybit", "contract"): _MKT_LMT,
    ("kucoin", "contract"): _MKT_LMT,       # st-orders triggerStopDown/UpPrice; unified sl/tpTriggerPrice
    ("bitget", "contract"): _MKT_LMT,       # presetStopLossPrice / presetStopSurplusPrice
    ("bingx", "contract"): _MKT_LMT,        # stopLoss / takeProfit STOP_MARKET / TAKE_PROFIT_MARKET
    ("hyperliquid", "contract"): _MKT_LMT,  # normalTpsl grouping, reduce-only trigger legs
}
# Contract orders whose margin mode travels with each order (OKX tdMode, Bitget
# / KuCoin marginMode, MEXC openType, HTX margin_mode — ccxt otherwise sends
# "cross" whatever the user chose): the ticket's cross/isolated choice is sent.
MARGIN_MODE_PER_ORDER = frozenset({"okx", "bitget", "kucoin", "mexc", "htx"})
# Back-compat names (read by older scripts).
STOP_MARKET_VERIFIED = STOP_LIMIT_VERIFIED = ATTACHED_SLTP_VERIFIED = frozenset()
# Market orders that need a price: Hyperliquid (a slippage-bounded IOC limit).
MARKET_SLIPPAGE = "0.02"
# Margin-mode changes that apply to the whole account, not one market.
ACCOUNT_WIDE_MARGIN_MODE = frozenset({"bybit"})

# ── Where open orders and positions sit ─────────────────────────────────────
# On most venues a stop, take-profit or trailing order that has not triggered yet
# is NOT in the plain open-order list: it has a list and a cancel request of its
# own. Per (exchange, group), those extra lists as (kind, parameters that read the
# list, parameters that cancel a row of it). The kind travels with each row to the
# app and comes back with the cancel. Read from the requests ccxt 4.5.99 builds
# and from the venues' API references; tests/test_account_requests.py checks them.
#
# Not listed, because the plain list holds them and the plain request cancels
# them: Kraken, Coinbase, Bitfinex, BingX, Hyperliquid, Binance spot, HTX spot
# stop-limits, Bybit contracts. Not shown at all: OKX iceberg / TWAP / chase
# orders and KuCoin spot OCO groups (execution strategies, no single trigger).
_TRIGGER = {"trigger": True}
_OKX_ALGO = (
    # Only "conditional" and "oco" may be asked for together (OKX algo order list).
    ("tpsl", {"trigger": True, "ordType": "conditional,oco"}, _TRIGGER),
    ("trigger", {"trigger": True, "ordType": "trigger"}, _TRIGGER),
    ("trailing", {"trailing": True}, {"trailing": True}),
)
_CRYPTOCOM_ADVANCED = (("trigger", {"advanced": True}, {"advanced": True}),)
CONDITIONAL_ORDERS = {
    ("binance", "contract"): (("trigger", _TRIGGER, _TRIGGER),),            # openAlgoOrders / algoOrder
    ("okx", "spot"): _OKX_ALGO,                                             # orders-algo-pending / cancel-algos
    ("okx", "contract"): _OKX_ALGO,
    ("bybit", "spot"): (("trigger", _TRIGGER, _TRIGGER),                    # orderFilter StopOrder
                        ("tpsl", {"orderFilter": "tpslOrder"}, {"orderFilter": "tpslOrder"})),
    ("kucoin", "spot"): (("trigger", _TRIGGER, _TRIGGER),),                 # stop-order
    ("kucoin", "contract"): (("trigger", _TRIGGER, {}),),                   # stopOrders; the plain cancel takes them
    ("bitget", "spot"): (("trigger", _TRIGGER, _TRIGGER),),                 # current-plan-order / cancel-plan-order
    ("bitget", "contract"): (("trigger", _TRIGGER, _TRIGGER),               # planType normal_plan
                             ("tpsl", {"trigger": True, "planType": "profit_loss"}, _TRIGGER),
                             ("trailing", {"trailing": True}, {"trailing": True})),   # planType track_plan
    ("gate", "spot"): (("trigger", _TRIGGER, _TRIGGER),),                   # price_orders
    ("gate", "contract"): (("trigger", _TRIGGER, _TRIGGER),),
    ("mexc", "contract"): (("trigger", _TRIGGER, _TRIGGER),),               # planorder
    ("htx", "contract"): (("trigger", _TRIGGER, _TRIGGER),                  # algo type trigger / tpsl / trailing_stop
                          ("tpsl", {"stopLossTakeProfit": True}, {"stopLossTakeProfit": True}),
                          ("trailing", {"trailing": True}, {"trailing": True})),
    # Crypto.com moved trigger orders to private/advanced/* on 2025-12-17; ccxt has
    # no method for those paths, so they are called directly (list_open_orders).
    ("cryptocom", "spot"): _CRYPTOCOM_ADVANCED,
    ("cryptocom", "contract"): _CRYPTOCOM_ADVANCED,
}
# "Unified" accounts of these venues keep every conditional kind in one list.
UNIFIED_CONDITIONAL_ORDERS = {
    "bitget": (("trigger", _TRIGGER, _TRIGGER),),                           # unfilled- / cancel-strategy-order(s)
    "kucoin": (("trigger", {"orderFilter": "ADVANCED"}, {}),),
}
# Bitget take-profit / stop-loss plans are cancelled with their own plan type,
# which each row names ("tpsl:pos_loss").
_BITGET_PLAN_TYPES = frozenset({"normal_plan", "profit_plan", "loss_plan", "pos_profit", "pos_loss",
                                "moving_plan", "track_plan"})
# Rows asked for per open-order request where the venue pages its list (a full
# page means there may be more). Absent: the venue returns every open order.
OPEN_ORDER_PAGE = {"okx": 100, "bybit": 50, "kucoin": 200, "bitget": 100, "gate": 100, "mexc": 100,
                   "htx": 50, "coinbase": 100}
# A whole-account list needs one request per product on these venues:
# (scope, group, parameters). parameters None: the venue cannot list that product
# without a market. Every other venue answers for the whole account at once.
_ALL_SPOT = ("spot", "spot", {"type": "spot"})
ORDER_SCOPES = {
    "binance": (_ALL_SPOT,
                ("linear", "contract", {"type": "swap", "subType": "linear"}),
                ("inverse", "contract", {"type": "swap", "subType": "inverse"})),
    "bybit": (_ALL_SPOT,
              ("usdt", "contract", {"type": "swap", "subType": "linear", "settleCoin": "USDT"}),
              ("usdc", "contract", {"type": "swap", "subType": "linear", "settleCoin": "USDC"}),
              ("inverse", "contract", {"type": "swap", "subType": "inverse"})),
    "kucoin": (_ALL_SPOT, ("contract", "contract", {"type": "swap"})),
    "bitget": (_ALL_SPOT,
               ("usdt", "contract", {"type": "swap", "productType": "USDT-FUTURES"}),
               ("usdc", "contract", {"type": "swap", "productType": "USDC-FUTURES"}),
               ("inverse", "contract", {"type": "swap", "productType": "COIN-FUTURES"})),
    "gate": (_ALL_SPOT,
             ("usdt", "contract", {"type": "swap", "settle": "usdt"}),
             ("inverse", "contract", {"type": "swap", "settle": "btc"}),
             ("dated", "contract", {"type": "future", "settle": "usdt"})),
    "mexc": (("spot", "spot", None), ("contract", "contract", {"type": "swap"})),
    "htx": (_ALL_SPOT,
            ("linear", "contract", {"type": "swap", "subType": "linear"}),
            ("inverse", "contract", None)),
    "bingx": (_ALL_SPOT,
              ("linear", "contract", {"type": "swap", "subType": "linear"}),
              ("inverse", "contract", {"type": "swap", "subType": "inverse"})),
}
POSITION_SCOPES = {
    "binance": (("linear", {"subType": "linear"}), ("inverse", {"subType": "inverse"})),
    "bybit": (("usdt", {"type": "swap", "subType": "linear", "settleCoin": "USDT"}),
              ("usdc", {"type": "swap", "subType": "linear", "settleCoin": "USDC"}),
              ("inverse", {"type": "swap", "subType": "inverse"})),
    "bitget": (("usdt", {"productType": "USDT-FUTURES"}),
               ("usdc", {"productType": "USDC-FUTURES", "marginCoin": "USDC"}),
               ("inverse", {"productType": "COIN-FUTURES"})),
    "gate": (("usdt", {"type": "swap", "settle": "usdt"}), ("inverse", {"type": "swap", "settle": "btc"}),
             ("dated", {"type": "future", "settle": "usdt"})),
    "htx": (("linear", {"type": "swap", "subType": "linear"}), ("inverse", {"type": "swap", "subType": "inverse"}),
            ("dated", {"type": "future", "subType": "inverse"})),
    "bingx": (("linear", {"type": "swap", "subType": "linear"}), ("inverse", {"type": "swap", "subType": "inverse"})),
}
# One wallet pays for spot and margins contracts alike on these venues.
ONE_WALLET_VENUES = frozenset({"okx", "bybit", "cryptocom"})


def _features_create_order(ex, market):
    feats = getattr(ex, "features", None) or {}
    kind = market_kind(market)
    if kind == "spot":
        node = feats.get("spot")
    else:
        top = feats.get("swap" if kind == "swap" else "future")
        node = None
        if isinstance(top, dict):
            node = top.get("inverse" if market.get("inverse") else "linear")
    if not isinstance(node, dict):
        return {}
    return node.get("createOrder") or {}


def order_capabilities(ex, exchange_id, market, closing=False):
    """What the ticket may send for this market, each refusal with its reason
    (`closing`: see contract_refusal)."""
    kind = market_kind(market)
    co = _features_create_order(ex, market)
    has = getattr(ex, "has", {}) or {}
    venue = exchange_id
    caps = {"kind": kind, "orders": True, "orders_reason": "",
            "market": True, "market_reason": "",
            "stop": False, "stop_reason": "", "stop_limit": False, "stop_limit_reason": "",
            "sl_tp": False, "sl_tp_reason": "",
            "reduce_only": kind != "spot",
            "leverage": kind in ("swap", "future") and bool(has.get("setLeverage")),
            "margin_mode": kind in ("swap", "future") and bool(has.get("setMarginMode")),
            "margin_mode_scope": "account" if exchange_id in ACCOUNT_WIDE_MARGIN_MODE else "market",
            "units": "base"}
    why = contract_refusal(exchange_id, market, closing)
    if exchange_id in PERPS_VENUES and kind == "spot":
        why = (f"{venue} spot tokens are not traded from this terminal (their tickers can "
               f"belong to unrelated coins); use the perpetual")
    elif kind == "option":
        why = "options are not traded from this ticket"
    if why:
        caps.update(orders=False, orders_reason=why)
    if kind != "spot":
        caps["units"] = "contracts"
    group = "spot" if kind == "spot" else "contract"
    where = f"{venue} {'spot' if kind == 'spot' else 'contracts'}"
    if not has.get("createOrder", True):
        caps.update(orders=False, orders_reason=f"{venue} does not support placing orders")
    styles = STOP_STYLES.get((exchange_id, group)) or {}
    for otype, label in (("stop", "STOP (stop-market)"), ("stop_limit", "STOP-LIMIT")):
        style = styles.get(otype)
        ok = bool(style) and _feature_allows(co, style)
        caps[otype] = ok
        caps[otype + "_reason"] = "" if ok else f"{label} orders on {where} are not supported here"
    sltp = ATTACHED_SLTP.get((exchange_id, group)) or ()
    attached = co.get("attachedStopLossTakeProfit") or has.get("createOrderWithTakeProfitAndStopLoss")
    caps["sl_tp"] = bool(sltp) and bool(attached)
    caps["sl_tp_types"] = sorted(sltp) if caps["sl_tp"] else []
    caps["sl_tp_reason"] = "" if caps["sl_tp"] else (
        f"stop-loss / take-profit attached to an order is not supported on {where}; place a separate "
        f"STOP order after the entry fills")
    # HTX coin-margined orders have no such field (ccxt would send it as a stray one).
    caps["margin_mode_per_order"] = kind != "spot" and exchange_id in MARGIN_MODE_PER_ORDER \
        and not (exchange_id == "htx" and bool(market.get("inverse")))
    return caps


def _feature_allows(co, style):
    """ccxt's own feature table for this market must agree with the style used."""
    if style == "slp":
        return bool(co.get("stopLossPrice"))
    if style == "trig_dir":
        return bool(co.get("triggerPrice")) and bool(co.get("triggerDirection"))
    if style == "trig":
        return bool(co.get("triggerPrice"))
    return False


def stop_params(exchange_id, market, otype, side, stop_text):
    """ccxt params for a STOP / STOP-LIMIT (see STOP_STYLES); None when refused."""
    group = "spot" if market_kind(market) == "spot" else "contract"
    style = (STOP_STYLES.get((exchange_id, group)) or {}).get(otype)
    if style == "slp":
        return {"stopLossPrice": stop_text}
    if style == "trig_dir":
        return {"triggerPrice": stop_text, "triggerDirection": "descending" if side == "sell" else "ascending"}
    if style == "trig":
        return {"triggerPrice": stop_text}
    return None


def contract_refusal(exchange_id, market, closing=False):
    """Why a base-coin quantity cannot be converted to this market's order size
    unambiguously (empty when it can).

    `closing`: a reduce-only order for the number of contracts the exchange itself
    reports. Nothing is converted then, so an unconfirmed unit is no obstacle — a
    coin-margined position must be closable even where opening one is refused."""
    kind = market_kind(market)
    if kind == "spot":
        return ""
    if kind == "option":
        return "options are not traded from this ticket"
    cs = _num(market.get("contractSize"))
    if not cs or cs <= 0:
        return f"{market.get('symbol')}: the exchange reports no contract size, so the order size is unknown"
    if closing:
        return ""
    if market.get("inverse"):
        if exchange_id not in INVERSE_CONTRACT_EXCHANGES:
            return (f"{market.get('symbol')} is a coin-margined (inverse) contract; its size unit on "
                    f"{exchange_id} cannot be confirmed from the market data, so it is not traded here")
        return ""
    if not market.get("linear"):
        return f"{market.get('symbol')}: neither linear nor inverse — contract size unit unknown"
    if cs != 1 and exchange_id not in LINEAR_CONTRACT_COUNT_EXCHANGES:
        return (f"{market.get('symbol')} has a contract size of {cs:g} {market.get('base')} and the "
                f"size unit on {exchange_id} is not verified, so it is not traded here")
    return ""


def client_order_id(exchange_id, market, token):
    """(param name, value) carrying the app's idempotency token in the form this
    exchange accepts, or (None, None) when it has none. Deterministic from
    `token`: the same ticket pressed again reuses the id."""
    t = re.sub(r"[^0-9a-f]", "", str(token or "").lower())
    if len(t) < 16:
        return None, None
    t = (t * 2)[:32]
    kind = market_kind(market)
    uuid = f"{t[:8]}-{t[8:12]}-{t[12:16]}-{t[16:20]}-{t[20:32]}"
    if exchange_id == "hyperliquid":
        return "clientOrderId", "0x" + t                # 128-bit hex cloid
    if exchange_id in ("kraken", "kucoin"):
        return "clientOrderId", uuid                    # cl_ord_id / clientOid
    if exchange_id == "coinbase":
        return "client_order_id", uuid                  # ccxt drops clientOrderId and sends its own
    if exchange_id == "gate":
        # Gate's "text" must start with "t-" (28 chars at most). ccxt adds the
        # prefix for plain orders but not for trigger orders, so send it.
        return "clientOrderId", "t-" + t[:26]
    if exchange_id == "htx":
        return ("clientOrderId", t) if kind == "spot" else ("clientOrderId", int(t[:13], 16))
    if exchange_id == "bitfinex":
        return "clientOrderId", int(t[:11], 16)         # cid: 45-bit integer
    if exchange_id == "cryptocom":
        return "client_oid", t                          # ccxt drops clientOrderId there
    if exchange_id in ("binance", "okx", "bybit", "bitget", "mexc", "bingx"):
        return "clientOrderId", t
    return None, None


def same_client_order_id(exchange_id, sent, reported):
    """Whether the clientOrderId an exchange reports is the one we sent."""
    if sent is None or reported is None:
        return False
    a, b = str(sent).lower(), str(reported).lower()
    if exchange_id == "gate":
        a, b = a[2:] if a.startswith("t-") else a, b[2:] if b.startswith("t-") else b
    return a == b


def order_has_client_id(exchange_id, sent, order):
    """Whether `order` (a ccxt order) carries the client order id we sent. Trigger
    orders keep it in fields ccxt does not map (OKX algoClOrdId, Gate
    initial.text), so the raw row is searched too — for long text values only,
    where an accidental match is impossible."""
    if same_client_order_id(exchange_id, sent, order.get("clientOrderId")):
        return True
    info = order.get("info")
    if not isinstance(info, dict):
        return False
    values = list(info.values())
    for v in list(values):
        if isinstance(v, dict):
            values.extend(v.values())
    return any(isinstance(v, str) and len(v) >= 16 and same_client_order_id(exchange_id, sent, v) for v in values)


# ── Requests that read or change the open orders of an account ──────────────

def market_group(market):
    return "spot" if market_kind(market) == "spot" else "contract"


def is_unified_account(ex, exchange_id):
    """Whether the account uses the venue's unified endpoints. KuCoin is asked
    (ccxt remembers the answer); Bitget's answer is known after any order or
    position request, which every caller has made by then."""
    if exchange_id == "kucoin":
        return bool(ex.is_uta_enabled())
    return exchange_id == "bitget" and (getattr(ex, "options", None) or {}).get("uta") is True


def conditional_lists(ex, exchange_id, group):
    if exchange_id in UNIFIED_CONDITIONAL_ORDERS and is_unified_account(ex, exchange_id):
        return UNIFIED_CONDITIONAL_ORDERS[exchange_id]
    return CONDITIONAL_ORDERS.get((exchange_id, group)) or ()


def open_order_queries(ex, exchange_id, market=None):
    """Yield every request needed to see all open orders of `market`, or of the
    whole account (None): {"kind", "scope", "symbol", "params"}. The plain list of
    a product comes before its conditional lists: ccxt learns from it whether the
    account is unified (see is_unified_account). params None: not listable."""
    if market is not None:
        scopes = (("", market_group(market), {}),)
        symbol = market["symbol"]
    else:
        # Venues with one account-wide list keep the conditional kinds of both groups alike.
        scopes = ORDER_SCOPES.get(exchange_id) or (("", "contract", {}),)
        symbol = None
    for scope, group, base in scopes:
        yield {"kind": "order", "scope": scope, "symbol": symbol, "params": base}
        if base is None:
            continue
        for kind, params, _cancel in conditional_lists(ex, exchange_id, group):
            yield {"kind": kind, "scope": scope, "symbol": symbol, "params": {**base, **params}}


def list_open_orders(ex, exchange_id, query):
    """The ccxt orders one query of open_order_queries() returns."""
    symbol = query["symbol"]
    params = dict(query["params"])
    limit = OPEN_ORDER_PAGE.get(exchange_id)
    if params.pop("advanced", False):
        reply = ex.request("private/advanced/get-open-orders", ["v1", "private"], "POST",
                           {"instrument_name": ex.market_id(symbol)} if symbol else {})
        rows = ((reply or {}).get("result") or {}).get("data") or []
        return ex.parse_orders(rows, ex.market(symbol) if symbol else None)
    if exchange_id == "bybit" and symbol is None and params.get("subType") == "inverse":
        # ccxt adds settleCoin=USDT to every account-wide contract list, which
        # matches no coin-margined order; Bybit lists them all by category alone.
        reply = ex.privateGetV5OrderRealtime({"category": "inverse", "limit": limit})
        rows = ((reply or {}).get("result") or {}).get("list") or []
        return ex.parse_orders(rows)
    if exchange_id == "kucoin":
        params["pageSize"] = limit      # ccxt passes no page size for its contract lists
        limit = None
    elif exchange_id == "mexc":
        limit = None                    # ccxt asks for the maximum (100) unless told otherwise
    return ex.fetch_open_orders(symbol, None, limit, params)


def describe_open_order(exchange_id, kind, order):
    """`order` plus what the app needs to show and cancel it: "kind" (send it back
    with cancel_order), "conditional" and "trigger_price"."""
    info = order.get("info") if isinstance(order.get("info"), dict) else {}
    trigger = _num(order.get("triggerPrice")) or _num(order.get("stopPrice"))
    if not trigger and kind != "order":
        # A plain order may carry these for its attached legs; on a conditional row
        # they are the trigger itself.
        for v in (order.get("stopLossPrice"), order.get("takeProfitPrice"), info.get("ref_price"),
                  info.get("moveTriggerPx"), info.get("activePx")):
            trigger = trigger or _num(v)
    tag = kind
    if exchange_id == "bitget" and kind == "tpsl" and info.get("planType") in _BITGET_PLAN_TYPES:
        tag = f"tpsl:{info['planType']}"
    return dict(order, kind=tag, conditional=bool(kind != "order" or trigger), trigger_price=trigger or None)


def merge_open_orders(rows):
    """One row per order. Bybit's plain lists (and maybe KuCoin's unified ones)
    repeat the conditional orders their own lists return; the conditional row
    wins, since only its kind cancels the order."""
    out, at = [], {}
    for o in rows:
        key = (o.get("symbol"), str(o.get("id")), o.get("side"), o.get("amount"))
        if key in at:
            if out[at[key]]["kind"] == "order":
                out[at[key]] = o
            continue
        at[key] = len(out)
        out.append(o)
    return out


def cancel_params(ex, exchange_id, market, kind):
    """ccxt parameters that cancel an open order of `kind` (see
    describe_open_order), or None when this market has no such kind."""
    name, _, detail = str(kind or "order").partition(":")
    if name == "order":
        return {}
    for k, _list, cancel in conditional_lists(ex, exchange_id, market_group(market)):
        if k != name:
            continue
        params = dict(cancel)
        if detail:
            if exchange_id != "bitget" or detail not in _BITGET_PLAN_TYPES:
                return None
            params["planType"] = detail
        return params
    return None


def cancel_open_order(ex, exchange_id, order_id, symbol, params):
    """Send one cancel. The ccxt order the venue answered with (often nearly empty)."""
    params = dict(params)
    if params.pop("advanced", False):
        reply = ex.request("private/advanced/cancel-order", ["v1", "private"], "POST", {"order_id": str(order_id)})
        return ex.parse_order((reply or {}).get("result") or {}, ex.market(symbol))
    return ex.cancel_order(order_id, symbol, params) or {}


def cancel_outcome(ex, exchange_id, market, kind, order):
    """("accepted" | "rejected" | "unknown", reason) of a cancel the venue answered
    without an error. Some answer "OK" while the row itself was not cancelled, and
    ccxt passes that on (HTX contracts even as status "canceled")."""
    info = order.get("info") if isinstance(order.get("info"), dict) else {}
    if str(order.get("status") or "").lower() == "rejected":
        return "rejected", str(info.get("sMsg") or info.get("msg") or f"{exchange_id} refused the cancel")
    data = info.get("data", info)
    if exchange_id == "htx" and market is not None and market_group(market) == "contract":
        # Coin-margined: {"errors": [...], "successes": "77"}. USDT-margined: the
        # order's own row, which for stop orders has a code of its own.
        row = data if isinstance(data, dict) else {}
        errors = [e for e in row.get("errors") or [] if isinstance(e, dict)]
        if errors:
            return "rejected", str(errors[0].get("err_msg") or f"htx refused the cancel ({errors[0].get('err_code')})")
        if row.get("code") is not None and str(row["code"]) != "200":
            return "rejected", str(row.get("message") or f"htx refused the cancel ({row['code']})")
        if not any(row.get(k) for k in ("order_id", "algo_id", "successes")):
            return "unknown", "htx did not confirm the cancel"
    if exchange_id == "kucoin" and isinstance(data, dict) and data.get("cancelledOrderIds") == []:
        return "rejected", "kucoin cancelled no order: it is no longer open"
    if exchange_id == "kraken":
        result = info.get("result") if isinstance(info.get("result"), dict) else {}
        if _num(result.get("count")) == 0 and not result.get("pending"):
            return "rejected", "kraken cancelled no order: it is no longer open"
    if exchange_id == "bitget" and str(kind or "order") != "order" and not order.get("id") \
            and market is not None and market_group(market) == "contract" and not is_unified_account(ex, exchange_id):
        return "rejected", "bitget does not list the order among those it cancelled"
    return "accepted", ""


def order_history_calls(ex, market):
    """[(ccxt method, params)] that together return the finished orders of a market,
    filled and cancelled ones: one call where the venue has a list of all states."""
    has = getattr(ex, "has", {}) or {}
    if has.get("fetchOrders") is True:
        if ex.id == "htx" and market.get("linear"):     # listed per margin mode; ccxt asks for cross
            return [("fetch_orders", {"marginMode": mode}) for mode in ("cross", "isolated")]
        calls = [("fetch_orders", {})]
        if ex.id == "bingx":
            calls.append(("fetch_closed_orders", {}))   # fetch_orders covers its contracts only
        return calls
    if has.get("fetchCanceledAndClosedOrders") is True:
        return [("fetch_canceled_and_closed_orders", {})]
    calls = [("fetch_closed_orders", {})] if has.get("fetchClosedOrders") else []
    if has.get("fetchCanceledOrders") is True:
        calls.append(("fetch_canceled_orders", {}))
    return calls


def position_params(exchange_id, market):
    """fetch_positions parameters for one market. ccxt takes the product from the
    symbol on most venues, but not on these: without them the coin-margined
    position of the symbol asked for is looked up among the USDT ones."""
    if market_kind(market) == "spot":
        return {}
    sub = "inverse" if market.get("inverse") else "linear"
    product = "future" if market_kind(market) == "future" else "swap"
    if exchange_id == "binance":
        return {"subType": sub}
    if exchange_id == "gate":
        return {"type": product, "settle": str(market.get("settleId") or market.get("settle") or "").lower()}
    if exchange_id == "htx":
        # One list holds every linear contract, dated ones included.
        return {"type": product if sub == "inverse" else "swap", "subType": sub}
    if exchange_id == "bingx":
        return {"type": "swap", "subType": sub}
    return {}


def normalize_position(exchange_id, position):
    """`position` with what ccxt leaves out for closing it:
    Bitfinex: "contracts" is empty and the size — in coins, one contract being one
    coin — sits in "notional"; without a count the position looked closed.
    Crypto.com: the id of an isolated position. Its close request needs it: without
    it the cross position of the same market would be closed instead."""
    if exchange_id == "bitfinex" and position.get("contracts") is None:
        size = _num(position.get("notional"))
        return dict(position, contracts=abs(size) if size else 0, contractSize=1, notional=None)
    if exchange_id == "cryptocom":
        info = position.get("info") if isinstance(position.get("info"), dict) else {}
        isolation = str(info.get("isolation_id") or "")
        if isolation not in ("", "0"):
            return dict(position, marginMode="isolated", close_args={"isolation_id": isolation})
    return position


def margin_ratio(position):
    """How much of the margin behind a position its maintenance needs: 1 = it is liquidated. None when the
    exchange does not say."""
    ratio = _num(position.get("marginRatio"))
    if ratio is None:
        needed, behind = _num(position.get("maintenanceMargin")), _num(position.get("collateral"))
        if needed and behind and behind > 0:
            ratio = needed / behind
    return ratio if ratio and ratio > 0 else None


def balance_params(ex, exchange_id, market=None):
    """(fetch_balance parameters, wallet) for the wallet an order on `market` is paid
    from. Wallet: "spot", "futures", "futures_coin" (coin-margined) or "account"
    (one wallet for everything); "" without a market (the venue's default one)."""
    if exchange_id in ONE_WALLET_VENUES:
        return {}, "account"
    if market is None:
        return {}, ""
    if market_kind(market) == "spot":
        # The default type set for Hyperliquid is its perpetuals account.
        return ({"type": "spot"} if exchange_id == "hyperliquid" else {}), "spot"
    inverse = bool(market.get("inverse"))
    wallet = "futures_coin" if inverse else "futures"
    product = "future" if market_kind(market) == "future" else "swap"
    settle_id = str(market.get("settleId") or market.get("settle") or "")
    if exchange_id == "binance":
        return {"type": "swap", "subType": "inverse" if inverse else "linear"}, wallet
    if exchange_id == "kucoin":
        if is_unified_account(ex, exchange_id):
            return {}, "account"
        return {"type": "swap", "code": market.get("settle")}, wallet
    if exchange_id == "gate":
        return {"type": product, "settle": settle_id.lower()}, wallet
    if exchange_id == "bitget":
        # A unified account answers with its one wallet whatever is asked for.
        products = {"USDT": "USDT-FUTURES", "USDC": "USDC-FUTURES"}
        return {"type": "swap", "productType": "COIN-FUTURES" if inverse
                else products.get(market.get("settle"), "USDT-FUTURES")}, wallet
    if exchange_id == "htx":
        # ccxt reads "defaultSubType" here; its class default (linear) wins over a "subType".
        return {"type": product if inverse else "swap", "defaultSubType": "inverse" if inverse else "linear"}, wallet
    if exchange_id == "bingx":
        return {"type": "swap", "subType": "inverse" if inverse else "linear"}, wallet
    if exchange_id == "bitfinex":
        return {"type": "derivatives"}, wallet
    if exchange_id == "coinbase":
        return {"type": "future"}, wallet
    return {"type": "swap"}, wallet


def balance_rows(exchange_id, market, balance):
    """{currency: {"free", "used", "total"}} of a ccxt balance, empty currencies left
    out."""
    rows = {}
    for currency, total in (balance.get("total") or {}).items():
        if total and float(total) > 0:
            rows[currency] = {"free": (balance.get("free") or {}).get(currency, 0),
                              "used": (balance.get("used") or {}).get(currency, 0), "total": total}
    if exchange_id == "cryptocom" and market is not None and market_group(market) == "contract":
        # One wallet, but margin held by positions is not in the per-coin rows; the
        # account's own figure for new orders is in USD, the contracts' settlement.
        info = balance.get("info") if isinstance(balance.get("info"), dict) else {}
        data = (info.get("result") or {}).get("data") or []
        row = data[0] if data and isinstance(data[0], dict) else {}
        free = _num(row.get("total_available_balance"))
        if free is not None and market.get("settle") == "USD":
            rows["USD"] = {"free": free, "used": _num(row.get("total_initial_margin")),
                           "total": _num(row.get("total_margin_balance"))}
    return rows


def credential_fingerprint(creds):
    """Same value as ExchangeDaemonPool::credential_fingerprint in the app: the
    first 16 hex chars of SHA-256(api_key|secret|password|wallet|private_key)."""
    c = creds or {}
    fields = [c.get(k) or "" for k in ("api_key", "secret", "password", "wallet_address", "private_key")]
    if not any(fields):
        return ""
    return hashlib.sha256("|".join(fields).encode("utf-8")).hexdigest()[:16]


def account_label(creds):
    """A non-secret label for the account an order goes to."""
    c = creds or {}
    if c.get("wallet_address"):
        w = str(c["wallet_address"])
        return f"wallet {w[:6]}…{w[-4:]}" if len(w) > 12 else f"wallet {w}"
    k = str(c.get("api_key") or "")
    if not k:
        return "no API key"
    return f"API key {k[:4]}…{k[-4:]}" if len(k) > 10 else "API key ****"


_URL_QUERY_RX = re.compile(r"(https?://[^\s\"'?]+)\?[^\s\"']*")


def scrub_message(message, creds=None):
    """Error text safe to show and log: URL query strings (HTX puts the API key
    id there) and any credential value removed."""
    text = _URL_QUERY_RX.sub(r"\1?…", str(message))
    for v in (creds or {}).values():
        if isinstance(v, str) and len(v) >= 6:
            text = text.replace(v, "***")
    return text


def make_exchange(exchange_id: str, credentials: dict = None,
                  sandbox: bool = False, timeout_ms: int = 10000) -> ccxt.Exchange:
    """Create and configure a ccxt exchange instance.

    timeout_ms defaults to 10s (was 30s) — fast failure on slow exchanges.
    WS stream sets its own timeout directly on the ccxt.pro instance.
    """
    if exchange_id not in ccxt.exchanges:
        raise ValueError(f"Unknown exchange: {exchange_id}. Available: {len(ccxt.exchanges)}")

    config = {
        "enableRateLimit": True,
        "timeout": timeout_ms,
        "requests_trust_env": True,  # the proxy the terminal is set to
        "options": {"defaultType": get_default_type(exchange_id)},
    }

    if credentials:
        if credentials.get("api_key"):
            config["apiKey"] = credentials["api_key"]
        if credentials.get("secret"):
            config["secret"] = credentials["secret"]
        if credentials.get("password"):
            config["password"] = credentials["password"]
        if credentials.get("uid"):
            config["uid"] = credentials["uid"]

    exchange_class = getattr(ccxt, exchange_id)
    exchange = exchange_class(config)
    install_get_retry(exchange)

    if sandbox:
        exchange.set_sandbox_mode(True)

    return exchange


def output_success(data: dict | list):
    """Print JSON result to stdout for C++ python_runner to extract.
    Uses compact separators to reduce payload size (no whitespace)."""
    print(json.dumps({"success": True, "data": data}, default=str, separators=(",", ":")))


def output_error(message: str, code: str = "EXCHANGE_ERROR"):
    """Print JSON error to stdout."""
    print(json.dumps({"success": False, "error": message, "code": code}, default=str, separators=(",", ":")))
    sys.exit(1)


def parse_credentials_from_stdin() -> dict:
    """Read credentials from stdin (passed by C++ via execute_with_stdin)."""
    data = ""
    try:
        data = sys.stdin.read()
        if data.strip():
            return json.loads(data)
    except (json.JSONDecodeError, EOFError) as exc:
        # Size only — never the credentials.
        _diag(f"WARNING Credentials on stdin are not valid JSON bytes={len(data)} error={type(exc).__name__}")
    return {}


def run_with_error_handling(func):
    """Decorator to catch ccxt exceptions and output normalized errors.

    Most specific class first: OrderNotFound derives from InvalidOrder and
    ExchangeNotAvailable from NetworkError, so the base-class clause used to
    catch them and their own codes were never produced."""
    def wrapper(*args, **kwargs):
        try:
            return func(*args, **kwargs)
        except ccxt.AuthenticationError as e:
            output_error(f"Authentication failed: {e}", "AUTH_ERROR")
        except ccxt.InsufficientFunds as e:
            output_error(f"Insufficient funds: {e}", "INSUFFICIENT_FUNDS")
        except ccxt.OrderNotFound as e:
            output_error(f"Order not found: {e}", "ORDER_NOT_FOUND")
        except ccxt.InvalidOrder as e:
            output_error(f"Invalid order: {e}", "INVALID_ORDER")
        except ccxt.RateLimitExceeded as e:
            output_error(f"Rate limit exceeded: {e}", "RATE_LIMIT")
        except ccxt.ExchangeNotAvailable as e:
            output_error(f"Exchange unavailable: {e}", "EXCHANGE_UNAVAILABLE")
        except ccxt.NetworkError as e:
            output_error(f"Network error: {e}", "NETWORK_ERROR")
        except ccxt.ExchangeError as e:
            output_error(f"Exchange error: {e}", "EXCHANGE_ERROR")
        except Exception as e:
            output_error(f"Unexpected error: {e}", "UNKNOWN_ERROR")
    return wrapper

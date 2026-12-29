"""Is the live stream delivering? Rules of feed_health.py and the monitor of ws_stream.py (no network)."""

import asyncio

import pytest

import feed_health as F
import ws_stream as W

BTC, ETH = "BTC/USD", "ETH/USD"


class Clock:
    def __init__(self):
        self.now = 1000.0

    def __call__(self):
        return self.now


@pytest.fixture
def clock():
    return Clock()


@pytest.fixture
def health(clock):
    h = F.FeedHealth(clock)
    h.watch(BTC)
    return h


def tick(h, clock, seconds, channel="ticker", last=100.0, symbol=BTC, **kw):
    clock.now += seconds
    h.data(channel, symbol, last, **kw)


# ── Verdicts ─────────────────────────────────────────────────────────────────

def test_not_live_before_the_first_price(health, clock):
    v = health.verdict(BTC, 0.5)
    assert (v["live"], v["code"]) == (False, "starting")
    tick(health, clock, 2)
    v = health.verdict(BTC, 0.5)
    assert (v["live"], v["code"], v["stale"]) == (True, "live", [])


def test_nothing_ever_arrived(health, clock):
    clock.now += F.PRICE_SILENCE_S + 1
    assert health.verdict(BTC, None)["code"] == "no_answer"
    health.failed("ticker", BTC, "handshake refused")
    v = health.verdict(BTC, None)
    assert (v["live"], v["code"], v["detail"]) == (False, "failing", "handshake refused")


def test_other_pairs_do_not_vouch_for_the_one_on_screen(health, clock):
    tick(health, clock, 1)
    for _ in range(30):
        tick(health, clock, 1, "tickers", symbol=ETH)
    assert health.silence(BTC) == 30
    assert health.probe_due(BTC)


def test_a_quiet_pair_on_a_live_connection_stays_live(health, clock):
    tick(health, clock, 1)
    clock.now += 40
    assert health.verdict(BTC, connection_age=3)["live"]
    # Neither the socket nor the exchange has said anything: not live.
    v = health.verdict(BTC, connection_age=F.CONNECTION_ALIVE_S + 1)
    assert (v["live"], v["code"]) == (False, "no_answer")


def test_the_exchange_confirms_a_quiet_pair(health, clock):
    tick(health, clock, 1, last=100.0)
    for _ in range(6):  # an unchanged price, asked for again and again
        clock.now += 20
        assert health.probe_due(BTC)
        health.probe_started()
        assert not health.probe_due(BTC)
        health.probe_done(BTC, 100.0)
        v = health.verdict(BTC, connection_age=None)
        assert v["live"] and not health.reconnect_due(BTC, v)


def test_waits_for_the_first_answer_before_giving_up(health, clock):
    tick(health, clock, 1)
    clock.now += F.PRICE_SILENCE_S + 1
    health.probe_started()
    v = health.verdict(BTC, connection_age=None)
    assert v["live"] and not health.reconnect_due(BTC, v)
    clock.now += F.PRICE_SILENCE_S  # still no answer: that is an answer too
    assert health.verdict(BTC, connection_age=None)["code"] == "no_answer"


def test_a_price_that_moves_behind_the_stream_is_a_dead_stream(health, clock):
    tick(health, clock, 1, last=100.0)
    clock.now += 21
    health.probe_started()
    health.probe_done(BTC, 101.0)
    assert health.verdict(BTC, 1)["live"]  # one difference may be a message on its way
    clock.now += 15
    health.probe_started()
    health.probe_done(BTC, 102.0)
    v = health.verdict(BTC, connection_age=1)  # an open, chatty socket does not help
    assert (v["live"], v["code"]) == (False, "silent")
    assert health.reconnect_due(BTC, v)
    health.reconnected()
    assert not health.reconnect_due(BTC, v)  # not again right away
    clock.now += F.RECONNECT_INTERVAL_S
    assert health.reconnect_due(BTC, v)
    tick(health, clock, 1, last=103.0)
    assert health.verdict(BTC, 1)["live"]


def test_failing_watchers(health, clock):
    tick(health, clock, 1)
    health.failed("ticker", BTC, "ping-pong keepalive missing")
    health.failed("orderbook", BTC, "ping-pong keepalive missing")
    clock.now += 5
    assert health.verdict(BTC, 1)["live"]  # a normal reconnect takes a few seconds
    clock.now += F.PRICE_SILENCE_S
    v = health.verdict(BTC, 1)
    assert (v["live"], v["code"], v["detail"]) == (False, "failing", "ping-pong keepalive missing")
    assert not health.reconnect_due(BTC, v)  # those watchers reconnect themselves


def test_one_broken_channel_does_not_condemn_a_quiet_pair(health, clock):
    health.failed("ticker", BTC, "watchTicker() is not supported for this market")
    health.failed("tickers", None, "bad symbol XYZ")
    tick(health, clock, 1, "orderbook", None, bid=99.0, ask=101.0)
    clock.now += 60
    assert health.verdict(BTC, connection_age=2)["live"]


def test_no_market(health):
    assert health.verdict(None, None, watching=False)["code"] == "no_market"
    assert not health.probe_due(None)


def test_watchlist_only_stream(clock):
    h = F.FeedHealth(clock)
    tick(h, clock, 1, "tickers", symbol=ETH)
    assert h.verdict(None, 1)["live"]
    clock.now += 30
    assert h.verdict(None, 1)["live"] and not h.verdict(None, 60)["live"]


# ── Single channels ──────────────────────────────────────────────────────────

def test_a_book_that_stops_while_the_price_moves(health, clock):
    tick(health, clock, 1, "orderbook", None, bid=99.0, ask=101.0)
    for i in range(40):
        tick(health, clock, 1, "trades", 100.0 + i)
    v = health.verdict(BTC, 1)
    assert v["live"] and v["stale"] == ["orderbook"]
    assert health.reconnect_due(BTC, v)
    tick(health, clock, 1, "orderbook", None, bid=139.0, ask=140.0)
    assert health.verdict(BTC, 1)["stale"] == []


def test_a_book_that_never_arrives(health, clock):
    for i in range(40):
        tick(health, clock, 1, "ticker", 100.0 + i)
    assert health.verdict(BTC, 1)["stale"] == ["orderbook"]
    health.expects_book = False  # a venue without a streamed book
    v = health.verdict(BTC, 1)
    assert v["stale"] == [] and not health.reconnect_due(BTC, v)


def test_a_quiet_book_is_not_stale(health, clock):
    tick(health, clock, 1, "orderbook", None, bid=99.0, ask=101.0)
    for _ in range(300):
        tick(health, clock, 1, "ticker", 100.0)
    assert health.verdict(BTC, 1)["stale"] == []


def test_a_failing_book_does_not_reset_the_healthy_channels(health, clock):
    health.failed("orderbook", BTC, "not supported")
    for i in range(40):
        tick(health, clock, 1, "ticker", 100.0 + i)
    v = health.verdict(BTC, 1)
    assert v["live"] and v["stale"] == ["orderbook"]
    assert not health.reconnect_due(BTC, v)


def test_failing_trades_and_candles_are_named(health, clock):
    tick(health, clock, 1)
    health.data("ohlcv", BTC)
    health.failed("trades", BTC, "x")
    health.failed("ohlcv", BTC, "x")
    clock.now += 5
    assert health.verdict(BTC, 1)["stale"] == []
    clock.now += F.CHANNEL_FAILING_S
    assert health.verdict(BTC, 1)["stale"] == ["trades", "ohlcv"]


def test_a_switch_of_pair_starts_afresh(health, clock):
    tick(health, clock, 1)
    clock.now += 600
    health.watch(ETH)
    assert health.verdict(ETH, 1)["code"] == "starting"
    clock.now += 600
    health.watch(BTC)  # back to a pair whose old times must not count
    assert health.verdict(BTC, 1)["code"] == "starting"


# ── The monitor ──────────────────────────────────────────────────────────────

class FakeClient:
    def __init__(self, last_message_at=None):
        self.last_message_at = last_message_at
        self.errors = []

    def on_error(self, error):
        self.errors.append(error)


class FakeExchange:
    has = {"fetchTicker": True}

    def __init__(self, prices):
        self.clients = {"wss://x": FakeClient()}
        self.prices = list(prices)
        self.asked = 0

    async def fetch_ticker(self, symbol):
        self.asked += 1
        price = self.prices.pop(0) if len(self.prices) > 1 else self.prices[0]
        if isinstance(price, Exception):
            raise price
        return {"symbol": symbol, "last": price, "timestamp": 1}


def run_monitor(monkeypatch, exchange, seconds=0.5, primary=BTC, feed=None, caps=None):
    """Run monitor_feed for a moment with every limit shortened; returns the emitted lines."""
    lines = []
    monkeypatch.setattr(W, "emit", lines.append)
    for name, value in (("PRICE_SILENCE_S", 0.05), ("PROBE_INTERVAL_S", 0.03), ("RECONNECT_INTERVAL_S", 10.0)):
        monkeypatch.setattr(F, name, value)
    monkeypatch.setattr(W, "FEED_CHECK", 0.01)
    monkeypatch.setattr(W, "FEED_HEARTBEAT", 0.1)
    monkeypatch.setattr(W, "_health", F.FeedHealth())
    W._health.watch(primary)

    async def go():
        state = {"primary": primary, "tasks": [1], "watching": lambda: True}
        task = asyncio.create_task(W.monitor_feed(exchange, caps or {"poll_tickers": False}, {}, state))
        if feed:
            await feed()
        await asyncio.sleep(seconds)
        task.cancel()
        await asyncio.gather(task, return_exceptions=True)
    asyncio.run(go())
    return lines


def test_monitor_reports_a_stream_that_went_quiet_and_reconnects(monkeypatch):
    ex = FakeExchange([100.0, 101.0, 102.0, 103.0, 104.0])

    async def first():
        W._health.data("ticker", BTC, 99.0)
        await asyncio.sleep(0.03)
    lines = run_monitor(monkeypatch, ex, feed=first)
    feed = [l for l in lines if l["type"] == "feed"]
    codes = [l["code"] for l in feed]
    assert codes[0] == "live" and codes[-1] == "silent", codes
    assert all(isinstance(l["time_ms"], int) for l in feed)
    assert len(ex.clients["wss://x"].errors) == 1  # one forced reconnect within the interval
    # The prices it asked for are shown, under the pair's own symbol.
    assert [l["last"] for l in lines if l["type"] == "ticker"][:3] == [100.0, 101.0, 102.0]
    assert {l["symbol"] for l in lines if l["type"] == "ticker"} == {BTC}


def test_monitor_leaves_a_quiet_pair_alone(monkeypatch):
    ex = FakeExchange([99.0])

    async def first():
        W._health.data("ticker", BTC, 99.0)
        await asyncio.sleep(0.03)
    lines = run_monitor(monkeypatch, ex, feed=first)
    assert ex.asked >= 2
    assert {l["code"] for l in lines if l["type"] == "feed"} == {"live"}
    assert ex.clients["wss://x"].errors == []


def test_monitor_says_when_nobody_answers(monkeypatch):
    ex = FakeExchange([ConnectionError("no route to host")])
    lines = run_monitor(monkeypatch, ex)
    last = [l for l in lines if l["type"] == "feed"][-1]
    assert (last["live"], last["code"], last["detail"]) == (False, "no_answer", "no route to host")
    assert not [l for l in lines if l["type"] == "ticker"]


def test_monitor_keeps_beating_when_nothing_changes(monkeypatch):
    async def first():
        W._health.data("ticker", BTC, 99.0)
    lines = run_monitor(monkeypatch, FakeExchange([99.0]), feed=first)
    assert len([l for l in lines if l["type"] == "feed"]) >= 4


def test_monitor_does_not_probe_a_polled_venue(monkeypatch):
    ex = FakeExchange([100.0])
    run_monitor(monkeypatch, ex, caps={"poll_tickers": True})
    assert ex.asked == 0


def test_connection_age(monkeypatch):
    ex = FakeExchange([1.0])
    ex.clients = {}
    assert W.connection_age(ex) is None
    monkeypatch.setattr(W.time, "time", lambda: 1000.0)
    old, new = FakeClient(900_000), FakeClient(None)
    new.lastPong = 990_000
    ex.clients = {"a": old, "b": new}
    assert W.connection_age(ex) == pytest.approx(10.0)


# ── The watchers report what they see ────────────────────────────────────────

class ScriptedPro:
    """Answers each watch_* call from a list; an exception in it is raised."""
    id = "scripted"

    def __init__(self, answers):
        self.answers = answers

    async def _next(self):
        if not self.answers:
            await asyncio.sleep(3600)
        item = self.answers.pop(0)
        if isinstance(item, Exception):
            raise item
        return item

    async def watch_ticker(self, *_):
        return await self._next()

    async def watch_tickers(self, *_):
        return await self._next()

    async def watch_order_book(self, *_):
        return await self._next()

    async def watch_trades(self, *_):
        return await self._next()

    async def watch_ohlcv(self, *_):
        return await self._next()


@pytest.mark.parametrize("channel, watch, good", [
    ("ticker", lambda ex: W.watch_ticker(ex, BTC), {"symbol": BTC, "last": 5.0}),
    ("ticker", lambda ex: W.watch_ticker_and_cache(ex, BTC, {}), {"symbol": BTC, "last": 5.0}),
    ("orderbook", lambda ex: W.watch_orderbook(ex, "kraken", BTC, {}), {"bids": [[4.0, 1]], "asks": [[6.0, 1]]}),
    ("trades", lambda ex: W.watch_trades_stream(ex, BTC), [{"price": 5.0, "amount": 1, "side": "buy"}]),
    ("ohlcv", lambda ex: W.watch_ohlcv(ex, BTC), [[1, 5.0, 6.0, 4.0, 5.0, 1.0]]),
    ("tickers", lambda ex: W.watch_tickers_batch(ex, [BTC]), {BTC: {"symbol": BTC, "last": 5.0}}),
    ("tickers", lambda ex: W.watch_ticker_individual(ex, BTC), {"symbol": BTC, "last": 5.0}),
])
def test_every_watcher_feeds_the_health_record(monkeypatch, channel, watch, good):
    monkeypatch.setattr(W, "emit", lambda obj: None)
    monkeypatch.setattr(W, "_health", F.FeedHealth())
    real_sleep = asyncio.sleep
    monkeypatch.setattr(W.asyncio, "sleep", lambda s: real_sleep(min(s, 0.01) if s < 100 else s))

    async def go(answers):
        task = asyncio.create_task(watch(ScriptedPro(answers)))
        await real_sleep(0.08)
        task.cancel()
        await asyncio.gather(task, return_exceptions=True)
    asyncio.run(go([ConnectionError("down")]))
    key = (channel, None) if watch.__code__.co_names[1] == "watch_tickers_batch" else (channel, BTC)
    assert W._health._errors[key][1] == "down"
    assert not W._health.has_data(BTC)
    asyncio.run(go([ConnectionError("down"), good]))
    assert (channel, BTC) in W._health._data_at
    assert key not in W._health._errors


# ── The order book subscription ──────────────────────────────────────────────

def test_hyperliquid_asks_for_the_fast_book():
    class Venue:
        markets = {"BTC/USDC:USDC": {"id": "0", "swap": True, "baseName": "BTC"},
                   "PURR/USDC": {"id": "PURR/USDC", "swap": False, "baseName": "PURR"},
                   "OLD/USDC:USDC": {"id": "7", "swap": True}}
    ask = lambda symbol, venue="hyperliquid": W.book_params(Venue(), venue, symbol)
    assert ask("BTC/USDC:USDC") == {"subscription": {"type": "l2Book", "coin": "BTC", "fast": True}}
    assert ask("PURR/USDC")["subscription"]["coin"] == "PURR/USDC"  # spot goes by its id
    assert ask("OLD/USDC:USDC") == {}  # no wire name known: the venue's default book
    assert ask("NOPE/USDC:USDC") == {}
    assert ask("BTC/USDC:USDC", "kraken") == {}


def test_the_fast_book_goes_out_as_one_subscription():
    """Through the installed ccxt: the parameters must land inside "subscription"."""
    import ccxt.pro as pro
    sent = []

    async def go():
        ex = pro.hyperliquid()
        try:
            market = {"id": "0", "symbol": "BTC/USDC:USDC", "swap": True, "baseName": "BTC", "type": "swap"}
            ex.markets = {"BTC/USDC:USDC": market}
            ex.market = lambda symbol: market

            async def watch(url, message_hash, message, *a, **k):
                sent.append(message)
                raise ConnectionError("stop here")
            ex.watch = watch
            with pytest.raises(ConnectionError):
                await ex.watch_order_book("BTC/USDC:USDC", 10, W.book_params(ex, "hyperliquid", "BTC/USDC:USDC"))
        finally:
            await ex.close()
    asyncio.run(go())
    assert sent == [{"method": "subscribe", "subscription": {"type": "l2Book", "coin": "BTC", "fast": True}}]


@pytest.mark.parametrize("answers, expected", [
    ([ConnectionError("refused"), {"bids": [[4.0, 1]], "asks": [[6.0, 1]]}], ["fast", "default"]),
    ([{"bids": [[4.0, 1]], "asks": [[6.0, 1]]}, ConnectionError("dropped"),
      {"bids": [[4.0, 1]], "asks": [[6.0, 1]]}], ["fast", "fast", "fast"]),
])
def test_a_refused_fast_book_falls_back_to_the_default(monkeypatch, answers, expected):
    monkeypatch.setattr(W, "emit", lambda obj: None)
    monkeypatch.setattr(W, "_health", F.FeedHealth())
    real_sleep = asyncio.sleep
    monkeypatch.setattr(W.asyncio, "sleep", lambda s: real_sleep(min(s, 0.01) if s < 100 else s))
    used = []

    class Pro(ScriptedPro):
        markets = {BTC: {"swap": True, "baseName": "BTC"}}

        async def watch_order_book(self, symbol, limit=None, params=None):
            if self.answers:
                used.append("fast" if params else "default")
            return await self._next()

    async def go():
        task = asyncio.create_task(W.watch_orderbook(Pro(list(answers)), "hyperliquid", BTC, {}))
        await real_sleep(0.1)
        task.cancel()
        await asyncio.gather(task, return_exceptions=True)
    asyncio.run(go())
    assert used == expected

"""Sizes of public market data in base coins (exchange_client.base_size and friends), against the saved market
lists of the exchanges and, for the daemon's replies, a client whose answers are set here."""

import asyncio
import json

import ccxt
import pytest

import exchange_client as C
import exchange_daemon as D
import ws_stream as W


@pytest.mark.parametrize("exchange_id,symbol,size,price,coins", [
    ("okx", "BTC/USDT:USDT", 100, 50000, 1.0),        # 0.01 BTC a contract: the book showed 100 BTC
    ("gate", "BTC/USDT:USDT", 13551, 48131.9, 1.3551),
    ("mexc", "BTC/USDT:USDT", 398507, 48141.8, 39.8507),
    ("htx", "BTC/USDT:USDT", 1449, 48136.2, 1.449),
    ("kucoin", "BTC/USDT:USDT", 303, 48185.5, 0.303),
    ("binance", "BTC/USDT:USDT", 8.835, 48152.1, 8.835),   # counts coins
    ("hyperliquid", "BTC/USDC:USDC", 0.00407, 48141, 0.00407),
    ("binance", "BTC/USD:BTC", 718, 50000, 1.436),    # 100 USD a contract
    ("okx", "BTC/USD:BTC", 10, 50000, 0.02),
    ("bybit", "BTC/USD:BTC", 5000, 50000, 0.1),       # 1 USD a contract
    ("kraken", "BTC/USD", 2.5, 50000, 2.5),           # spot: coins already
])
def test_sizes_in_coins(markets, exchange_id, symbol, size, price, coins):
    m = markets[exchange_id][symbol]
    assert C.base_size(m, size, price) == pytest.approx(coins, rel=1e-12)
    assert C.base_levels(m, [[price, size], [price, size]], 1) == [[price, pytest.approx(coins)]]


def test_size_not_known(markets):
    inverse = markets["okx"]["BTC/USD:BTC"]
    assert C.base_size(inverse, 10, None) is None     # so many dollars, but at what price?
    assert C.base_size(inverse, None, 50000) is None
    assert C.base_size(None, 7, 1) == 7               # no market data: as it came
    assert C.base_size(markets["okx"]["BTC/USDT:USDT"], "300", 1) == 3.0


def test_candle_volume(markets):
    # Gate counts contracts in its candles, HTX coins.
    assert C.candle_base_volume("gate", markets["gate"]["BTC/USDT:USDT"], 33408600, 48000) == pytest.approx(3340.86)
    assert C.candle_base_volume("htx", markets["htx"]["BTC/USDT:USDT"], 176.942, 48000) == 176.942
    assert C.candle_base_volume("mexc", markets["mexc"]["BTC/USD:BTC"], 8145, 48000) == pytest.approx(16.96875)


def test_day_volume_the_right_way_round(markets):
    inverse, linear = markets["bybit"]["BTC/USD:BTC"], markets["bybit"]["BTC/USDT:USDT"]
    # As ccxt has them for Bybit: dollars as "base".
    assert C.coin_volumes({"baseVolume": 210155672.0, "quoteVolume": 4293.8, "last": 48069.4}, inverse) == \
        (4293.8, 210155672.0)
    right = {"baseVolume": 116.9, "quoteVolume": 5685200.0, "last": 48025.7}
    assert C.coin_volumes(right, inverse) == (116.9, 5685200.0)
    assert C.coin_volumes({"baseVolume": 98767.4, "quoteVolume": 4.84e9, "last": 48123.1}, linear) == (98767.4, 4.84e9)
    assert C.coin_volumes({"baseVolume": None, "quoteVolume": 5.0, "last": 1.0}, inverse) == (None, 5.0)


def test_next_funding():
    now = 1_000_000
    assert C.next_funding({"fundingTimestamp": 1_500_000, "nextFundingTimestamp": None}, now) == 1_500_000  # Binance
    assert C.next_funding({"fundingTimestamp": None, "nextFundingTimestamp": 1_600_000}, now) == 1_600_000  # BingX
    assert C.next_funding({"fundingTimestamp": 1_500_000, "nextFundingTimestamp": 9_000_000}, now) == 1_500_000  # OKX
    assert C.next_funding({"fundingTimestamp": 900_000, "nextFundingTimestamp": 1_900_000}, now) == 1_900_000
    assert C.next_funding({"fundingTimestamp": 900_000}, now) is None
    assert C.next_funding({}, now) is None


def test_funding_hours():
    assert C.funding_hours({"interval": "8h"}) == 8 and C.funding_hours({"interval": "1h"}) == 1
    assert C.funding_hours({"interval": "10800000"}) == 3   # ccxt has no name for three hours
    for unknown in ({"interval": None}, {"interval": ""}, {"interval": "0h"}, {"interval": "soon"}, {}, None):
        assert C.funding_hours(unknown) is None


@pytest.fixture
def ask(markets, monkeypatch):
    """ask(exchange, handler, args, {method: answer}) -> the daemon's reply."""
    def run(exchange_id, handler, args, answers):
        ex = getattr(ccxt, exchange_id)()
        ex.set_markets(markets[exchange_id])
        for method, answer in answers.items():
            setattr(ex, method, lambda *a, _answer=answer, **k: _answer)
            ex.has[method] = True
        replies = []
        monkeypatch.setattr(D, "_get_exchange", lambda *a, **k: ex)
        monkeypatch.setattr(D, "_funding_lists", {})
        monkeypatch.setattr(D, "_ensure_markets", lambda *a, **k: None)
        monkeypatch.setattr(D, "_respond", lambda _id, ok, data=None, **k: replies.append((ok, data)))
        handler("1", exchange_id, args)
        assert len(replies) == 1 and replies[0][0], replies
        return replies[0][1]
    return run


PERP = {"symbol": "BTC/USDT:USDT"}


def test_book_and_tape_of_a_contract_market(ask):
    book = ask("okx", D._handle_fetch_orderbook, PERP, {"fetch_order_book": {
        "bids": [[50000.0, 300], [49999.0, 50]], "asks": [[50001.0, 100]]}})
    assert book["bids"] == [[50000.0, 3.0], [49999.0, 0.5]] and book["asks"] == [[50001.0, 1.0]]
    tape = ask("okx", D._handle_fetch_trades, PERP, {"fetch_trades": [
        {"id": "1", "side": "buy", "price": 50000.0, "amount": 25, "cost": 12500.0, "timestamp": 1}]})
    assert tape["trades"][0]["amount"] == 0.25


def test_own_fills_say_both(ask):
    fill = ask("okx", D._handle_fetch_my_trades, {"symbol": "BTC/USD:BTC"}, {"fetch_my_trades": [
        {"symbol": "BTC/USD:BTC", "side": "sell", "price": 50000.0, "amount": 10, "cost": 0.02}]})["trades"][0]
    assert fill["amount"] == 10 and fill["base_amount"] == 0.02
    assert fill["quote_cost"] == pytest.approx(1000.0)      # its cost of 0.02 is bitcoin, not dollars


@pytest.mark.parametrize("exchange_id,symbol,answer,coins,money", [
    # Only an amount: contracts, and no price to turn them into money.
    ("kucoin", "BTC/USDT:USDT", {"openInterestAmount": 25000, "openInterestValue": None}, 25.0, None),
    ("okx", "BTC/USDT:USDT", {"openInterestAmount": 300000, "openInterestValue": 1.5e8}, 3000.0, 1.5e8),
    ("hyperliquid", "BTC/USDC:USDC", {"openInterestAmount": 100, "info": {"markPx": "50000"}}, 100.0, 5e6),
    # An inverse contract is so many dollars whatever the price.
    ("binance", "BTC/USD:BTC", {"openInterestAmount": 5000}, None, 500000.0),
])
def test_open_interest(ask, exchange_id, symbol, answer, coins, money):
    got = ask(exchange_id, D._handle_fetch_open_interest, {"symbol": symbol}, {"fetch_open_interest": answer})
    assert got["open_interest"] == coins and got["open_interest_value"] == money


def test_bitget_counts_open_interest_in_coins():
    inverse = {"contract": True, "inverse": True, "contractSize": 1}
    assert D._coins_and_money("bitget", inverse, 1500.0, None, None) == (1500.0, None)     # not 1500 dollars
    assert D._coins_and_money("bitget", inverse, 1500.0, None, 50000.0) == (1500.0, 7.5e7)
    assert D._coins_and_money("bybit", inverse, 7.5e7, None, 50000.0) == (1500.0, 7.5e7)
    assert D._coins_and_money("bybit", inverse, None, 7.5e7, 50000.0) == (1500.0, 7.5e7)   # as ccxt gives one pair
    assert D._coins_and_money("bybit", inverse, None, None, 50000.0) == (None, None)


def test_open_interest_from_the_ticker(ask):
    got = ask("gate", D._handle_fetch_open_interest, PERP, {"fetch_ticker": {
        "last": 50000.0, "timestamp": 7, "info": {"total_size": "1000000"}}})
    assert (got["open_interest"], got["open_interest_value"], got["timestamp"]) == (100.0, 5e6, 7)


def test_how_often_funding_is_paid(ask):
    rate = {"symbol": "BTC/USDT:USDT", "fundingRate": 0.0001, "markPrice": 50000.0, "interval": None}
    got = ask("binance", D._handle_fetch_funding_rate, PERP, {
        "fetch_funding_rate": rate, "fetch_funding_intervals": {"BTC/USDT:USDT": {"interval": "4h", "fundingRate": None}}})
    assert got["funding_hours"] == 4 and got["funding_rate"] == 0.0001 and got["mark_price"] == 50000.0
    got = ask("binance", D._handle_fetch_funding_rate, PERP, {"fetch_funding_rate": rate, "fetch_funding_intervals": {}})
    assert got["funding_hours"] is None      # never taken for eight
    got = ask("okx", D._handle_fetch_funding_rate, PERP, {"fetch_funding_rate": {**rate, "interval": "8h"}})
    assert got["funding_hours"] == 8


def test_all_perpetuals(ask):
    rates = {"BTC/USDT:USDT": {"symbol": "BTC/USDT:USDT", "fundingRate": -0.0002, "markPrice": 50000.0, "interval": "8h"},
             "GONE/USDT:USDT": {"symbol": "GONE/USDT:USDT", "fundingRate": 0.1, "interval": "8h"}}
    got = ask("gate", D._handle_fetch_perpetuals, {}, {"fetch_funding_rates": rates, "fetch_tickers": {
        "BTC/USDT:USDT": {"last": 50010.0, "percentage": 1.5, "baseVolume": 100.0, "quoteVolume": 5e6,
                          "info": {"total_size": "1000000"}}}})
    row = got["perpetuals"][0]
    assert {r["symbol"] for r in got["perpetuals"]} == {"BTC/USDT:USDT"}     # the delisted one is not a market
    assert (row["funding_rate"], row["funding_hours"], row["mark_price"], row["percentage"]) == (-0.0002, 8, 50000.0, 1.5)
    assert (row["open_interest"], row["open_interest_value"], row["quote_volume"]) == (100.0, 5e6, 5e6)
    assert got["partial"] is False


def test_a_list_that_fails_leaves_the_others(markets, monkeypatch):
    ex = ccxt.bybit()
    ex.set_markets(markets["bybit"])

    def rates(_symbols, params):
        assert params["type"] == "swap"          # the app's clients take spot when nothing is said
        if params["subType"] == "inverse":
            raise ccxt.ExchangeNotAvailable("down")
        return {"BTC/USDT:USDT": {"symbol": "BTC/USDT:USDT", "fundingRate": 0.0001, "interval": "8h"}}

    ex.fetch_funding_rates, ex.fetch_tickers = rates, lambda *_a: {"BTC/USDT:USDT": {"last": 50000.0, "info": {}}}
    replies = []
    monkeypatch.setattr(D, "_get_exchange", lambda *a, **k: ex)
    monkeypatch.setattr(D, "_respond", lambda _id, ok, data=None, **k: replies.append((ok, data)))
    D._handle_fetch_perpetuals("1", "bybit", {})
    ok, got = replies[0]
    assert ok and len(got["perpetuals"]) == 1 and got["partial"] and got["errors"][0]["scope"] == "inverse"
    assert got["perpetuals"][0]["open_interest"] is None                     # not reported is not zero
    ex.fetch_tickers = lambda *_a: (_ for _ in ()).throw(ccxt.ExchangeNotAvailable("down"))
    with pytest.raises(ccxt.ExchangeNotAvailable):                            # nothing at all is an error
        D._handle_fetch_perpetuals("1", "bybit", {})


def test_a_long_list_never_delays_an_order(monkeypatch):
    queued = []

    class Worker:
        def __init__(self, name):
            self.queue = self
            self.put = lambda item, name=name: queued.append((name, item[2]))

    monkeypatch.setattr(D, "_ExchangeWorker", Worker)
    monkeypatch.setattr(D, "_workers", {})
    for method in ("fetch_perpetuals", "place_order"):
        D._dispatch(json.dumps({"id": "1", "method": method, "exchange": "okx", "args": {}}), 0.0)
    assert queued == [("okx lists", "fetch_perpetuals"), ("okx", "place_order")]


def test_positions_in_coins_with_their_margin_ratio(ask):
    got = ask("okx", D._handle_fetch_positions, {"symbol": "BTC/USDT:USDT"}, {"fetch_positions": [
        {"symbol": "BTC/USDT:USDT", "side": "long", "contracts": 30.0, "contractSize": 0.01, "markPrice": 50000.0,
         "marginRatio": 0.031},
        {"symbol": "BTC/USD:BTC", "side": "short", "contracts": 10.0, "contractSize": 100.0, "entryPrice": 50000.0,
         "maintenanceMargin": 2.0, "collateral": 50.0},
        {"symbol": "ETH/USDT:USDT", "side": "long", "contracts": 1.0, "maintenanceMargin": 2.0, "collateral": None},
        {"symbol": "ETH/USDT:USDT", "side": "long", "contracts": 0.0}]})
    long, short, silent = got["positions"]
    assert long["base_amount"] == 0.3 and long["contracts"] == 30.0 and long["margin_ratio"] == 0.031
    assert short["base_amount"] == 0.02 and short["margin_ratio"] == 0.04
    assert silent["margin_ratio"] is None  # no guess


@pytest.mark.parametrize("exchange_id,query,first,also", [
    ("binance", "btc", "BTC/USDT", "BTC/USDT:USDT"),
    ("bybit", "BTC/USDT", "BTC/USDT", "BTC/USDT:USDT"),
    ("okx", "btcusdt", "BTC/USDT", "BTC/USDT:USDT"),
    ("gate", "BTC/USDT:USDT", "BTC/USDT:USDT", None),
    ("hyperliquid", "eth", "ETH/USDC:USDC", None),
    ("kraken", "eth", "ETH/USDT", None),
])
def test_search_finds_perpetuals_too(markets, exchange_id, query, first, also):
    found = [m["symbol"] for m in C.search_markets(markets[exchange_id], exchange_id, query, 100)]
    assert found[0] == first
    assert also is None or found.index(also) < 6
    for symbol in found:
        m = markets[exchange_id][symbol]
        assert C.is_perpetual(m) or (C.market_kind(m) == "spot" and exchange_id != "hyperliquid")


def test_search_limits(markets):
    assert len(C.search_markets(markets["binance"], "binance", "usdt", 5)) == 5
    assert C.search_markets(markets["binance"], "binance", "NOSUCHCOIN") == []
    assert C.search_markets({}, "binance", "btc") == C.search_markets(None, "binance", "btc") == []


def test_stream_sends_coins(markets, monkeypatch):
    """One book, one trade and one candle of OKX's and Gate's perpetual through the live watchers."""
    sent = []
    monkeypatch.setattr(W, "emit", sent.append)
    monkeypatch.setattr(W, "_last_ticker_emit", {})

    class Venue:
        def __init__(self, exchange_id):
            self.id, self.markets, self.calls = exchange_id, markets[exchange_id], 0

        async def once(self, value):
            self.calls += 1
            if self.calls > 1:
                raise asyncio.CancelledError
            return value

        async def watch_order_book(self, *a):
            return await self.once({"bids": [[50000.0, 300]], "asks": [[50001.0, 100]]})

        async def watch_trades(self, *a):
            return await self.once([{"side": "buy", "price": 50000.0, "amount": 25}])

        async def watch_ohlcv(self, *a):
            return await self.once([[1, 50000.0, 50100.0, 49900.0, 50000.0, 20000]])

    def run(watcher):
        with pytest.raises(asyncio.CancelledError):
            asyncio.run(watcher)

    run(W.watch_orderbook(Venue("okx"), "okx", "BTC/USDT:USDT", {}))
    run(W.watch_trades_stream(Venue("okx"), "BTC/USDT:USDT"))
    run(W.watch_ohlcv(Venue("gate"), "BTC/USDT:USDT"))
    book = next(m for m in sent if m["type"] == "orderbook")
    assert book["bids"] == [[50000.0, 3.0]] and book["asks"] == [[50001.0, 1.0]]
    assert next(m for m in sent if m["type"] == "trade")["amount"] == 0.25
    assert next(m for m in sent if m["type"] == "ohlcv")["candle"]["volume"] == 2.0

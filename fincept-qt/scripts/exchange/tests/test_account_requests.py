"""What the exchange scripts ask each venue about an account: open orders of every
kind, cancels, positions, balances, closing orders — checked on the HTTP request
ccxt builds. The client is real, its transport is replaced: nothing is sent.
"""

import copy
import json
import re

import ccxt
import pytest

import exchange_client as C
import exchange_daemon as D
from test_order_units import PRICES, SECRET, TOKEN

EMPTY = {
    "binance": [], "okx": {"code": "0", "data": []}, "bybit": {"retCode": 0, "result": {"list": []}},
    "kucoin": {"code": "200000", "data": {"items": []}}, "gate": [],
    "mexc": {"success": True, "code": 0, "data": []}, "htx": {"status": "ok", "code": 200, "data": {"orders": []}},
    "cryptocom": {"code": 0, "result": {"data": []}}, "bingx": {"code": 0, "data": {"orders": []}},
    "bitfinex": [], "hyperliquid": [], "kraken": {"error": [], "result": {"open": {}, "closed": {}}},
    "coinbase": {"orders": []}, "bitget": {"code": "00000", "data": {}},
}
ORDER_TYPES = ["LIMIT", "MARKET", "STOP", "STOP_MARKET", "TAKE_PROFIT", "TAKE_PROFIT_MARKET",
               "TRAILING_STOP_MARKET", "STOP_LOSS", "STOP_LOSS_LIMIT", "TAKE_PROFIT_LIMIT", "LIMIT_MAKER"]


def _short(url):
    """Host-less URL without the signing parameters."""
    path = re.sub(r"^https?://[^/]+", "", url)
    path = re.sub(r"(signature|Signature\w*|timestamp|Timestamp|recvWindow|AccessKeyId|nonce)=[^&]*&?", "", path)
    return path.rstrip("&?")


@pytest.fixture
def wire(markets, monkeypatch):
    """wire(exchange_id) -> the daemon's authenticated client. `ex.sent` collects
    (method, path, body); `ex.answer(method, path, body)` may return a reply or
    raise, None gives the venue's empty one."""
    monkeypatch.setattr(D, "_reference_price",
                        lambda ex, e, s: PRICES.get((ex.markets[s].get("base") or "").upper(), 1.0))
    monkeypatch.setattr(C, "load_cached_market_data", lambda *a, **k: (None, None))

    def make(eid, unified=False):
        creds = {"wallet_address": "0x" + "11" * 20, "private_key": "0x" + "22" * 32} if eid == "hyperliquid" \
            else {"api_key": "dummykey0123456789", "secret": SECRET, "password": "p"}
        listed = copy.deepcopy(markets[eid])
        for m in listed.values():
            m.setdefault("stock", False)
            if eid == "binance":
                m["info"] = {"orderTypes": ORDER_TYPES}
        monkeypatch.setattr(D, "load_cached_market_data", lambda *a, **k: (listed, None))
        monkeypatch.setitem(D._credentials, eid, creds)
        D._exchange_pool.pop((eid, True), None)
        ex = D._get_exchange(eid, need_auth=True)
        ex.enableRateLimit = False
        if eid in ("kucoin", "bitget"):
            ex.options["uta"] = unified
        if eid == "bybit":
            ex.options.update(enableUnifiedMargin=True, enableUnifiedAccount=True, unifiedMarginStatus=6)
        if eid == "htx":
            ex.accounts = [{"id": "123", "type": "spot"}]
        ex.sent, ex.answer = [], None

        def fetch(url, method="GET", headers=None, body=None):
            path = _short(url)
            ex.sent.append((method, path, body))
            reply = ex.answer(method, path, body) if ex.answer else None
            return copy.deepcopy(EMPTY[eid]) if reply is None else reply
        ex.fetch = fetch
        return ex
    yield make
    for key in [k for k in D._exchange_pool if k[1]]:
        D._exchange_pool.pop(key)


def ask(ex, method, **args):
    return D.run_cli(method, ex.id, args, emit=False)[1]


def paths(ex):
    return [p for _m, p, _b in ex.sent if "account/detail" not in p and "userAbstraction" not in str(_b)]


# ── Open orders: which lists are read ───────────────────────────────────────

@pytest.mark.parametrize("eid,symbol,expected", [
    ("binance", "BTC/USDT", ["/api/v3/openOrders"]),
    ("binance", "BTC/USDT:USDT", ["/fapi/v1/openOrders", "/fapi/v1/openAlgoOrders"]),
    ("binance", "BTC/USD:BTC", ["/dapi/v1/openOrders", "/dapi/v1/openAlgoOrders"]),
    ("okx", "BTC/USDT:USDT", ["orders-pending", "ordType=conditional%2Coco", "ordType=trigger",
                              "ordType=move_order_stop"]),
    ("okx", "BTC/USDT", ["orders-pending", "ordType=conditional%2Coco", "ordType=trigger",
                         "ordType=move_order_stop"]),
    ("bybit", "BTC/USDT", ["category=spot&limit=50", "orderFilter=StopOrder", "orderFilter=tpslOrder"]),
    ("bybit", "BTC/USDT:USDT", ["category=linear"]),
    ("kucoin", "BTC/USDT", ["/api/v1/orders?", "/api/v1/stop-order?"]),
    ("kucoin", "BTC/USDT:USDT", ["/api/v1/orders?", "/api/v1/stopOrders?"]),
    ("bitget", "BTC/USDT", ["unfilled-orders", "current-plan-order"]),
    ("bitget", "BTC/USDT:USDT", ["orders-pending", "planType=normal_plan", "planType=profit_loss",
                                 "planType=track_plan"]),
    ("gate", "BTC/USDT", ["/spot/open_orders", "/spot/price_orders"]),
    ("gate", "BTC/USDT:USDT", ["/futures/usdt/orders", "/futures/usdt/price_orders"]),
    ("mexc", "BTC/USDT:USDT", ["order/list/open_orders", "planorder/list/orders"]),
    ("htx", "BTC/USDT:USDT", ["/v5/trade/order/opens", "type=trigger", "type=tpsl", "type=trailing_stop"]),
    ("htx", "BTC/USD:BTC", ["swap_openorders", "swap_trigger_openorders", "swap_tpsl_openorders",
                            "swap_track_openorders"]),
    ("htx", "BTC/USDT", ["/v1/order/openOrders"]),
    ("cryptocom", "BTC/USD:USD", ["private/get-open-orders", "private/advanced/get-open-orders"]),
    ("bingx", "BTC/USDT:USDT", ["/swap/v2/trade/openOrders"]),
    ("bitfinex", "BTC/USDT:USDT", ["/auth/r/orders/"]),
    ("hyperliquid", "BTC/USDC:USDC", ["/info"]),
    ("kraken", "BTC/USD", ["OpenOrders"]),
    ("coinbase", "BTC/USD", ["order_status=OPEN"]),
])
def test_every_kind_of_open_order_is_read(wire, eid, symbol, expected):
    ex = wire(eid)
    r = ask(ex, "fetch_open_orders", symbol=symbol)
    assert r["success"], r
    assert r["data"]["orders"] == [] and r["data"]["partial"] is False and r["data"]["truncated"] is False
    seen = paths(ex)
    assert len(seen) == len(expected)
    for path, part in zip(seen, expected):
        assert part in path


@pytest.mark.parametrize("eid,expected", [
    ("binance", ["/api/v3/openOrders", "/fapi/v1/openOrders", "/fapi/v1/openAlgoOrders", "/dapi/v1/openOrders",
                 "/dapi/v1/openAlgoOrders"]),
    ("bybit", ["category=spot", "orderFilter=StopOrder", "orderFilter=tpslOrder", "settleCoin=USDT",
               "settleCoin=USDC", "category=inverse&limit=50"]),
    ("bitget", ["spot/trade/unfilled-orders", "current-plan-order"]
     + [f"productType={p}-FUTURES" for p in ("USDT", "USDC", "COIN") for _ in range(4)]),
    ("gate", ["/spot/open_orders", "/spot/price_orders", "/futures/usdt/orders", "/futures/usdt/price_orders",
              "/futures/btc/orders", "/futures/btc/price_orders", "/delivery/usdt/orders",
              "/delivery/usdt/price_orders"]),
    ("okx", ["orders-pending", "conditional%2Coco", "ordType=trigger", "move_order_stop"]),
    ("kraken", ["OpenOrders"]),
])
def test_whole_account_covers_every_product(wire, eid, expected):
    ex = wire(eid)
    r = ask(ex, "fetch_open_orders")
    assert r["success"] and r["data"]["partial"] is False, r
    seen = paths(ex)
    assert len(seen) == len(expected)
    for path, part in zip(seen, expected):
        assert part in path


def test_products_that_cannot_be_listed_for_the_account_are_named(wire):
    for eid, scope in (("mexc", "spot"), ("htx", "inverse")):
        r = ask(wire(eid), "fetch_open_orders")
        assert r["success"] and r["data"]["partial"] is True
        assert [(e["scope"], e["code"]) for e in r["data"]["errors"]] == [(scope, "NOT_LISTABLE")]


def test_unified_accounts_use_their_one_conditional_list(wire):
    ex = wire("bitget", unified=True)
    assert ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")["success"]
    assert [p.split("?")[0] for p in paths(ex)] == ["/api/v3/trade/unfilled-orders",
                                                    "/api/v3/trade/unfilled-strategy-orders"]
    ex = wire("kucoin", unified=True)
    assert ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")["success"]
    assert len(paths(ex)) == 2 and "orderFilter=ADVANCED" in paths(ex)[1]


# ── Rows: kind, trigger price, duplicates, partial and cut lists ────────────

def _okx_algo(algo_id, **kw):
    return dict({"algoId": algo_id, "instId": "BTC-USDT-SWAP", "side": "sell", "sz": "5", "ordType": "conditional",
                 "state": "live", "slTriggerPx": "40000", "slOrdPx": "-1", "ordPx": "", "cTime": "1700000000000",
                 "algoClOrdId": TOKEN, "tdMode": "cross"}, **kw)


def _okx_order(order_id):
    return {"ordId": order_id, "clOrdId": "", "instId": "BTC-USDT-SWAP", "side": "buy", "sz": "1", "px": "45000",
            "ordType": "limit", "state": "live", "cTime": "1700000000000", "accFillSz": "0", "avgPx": "",
            "slTriggerPx": "", "tpTriggerPx": "", "fee": "0", "feeCcy": "USDT"}


def test_stop_orders_are_listed_and_tagged(wire):
    ex = wire("okx")

    def answer(_m, path, _b):
        if "orders-pending" in path:
            return {"code": "0", "data": [_okx_order("1")]}
        if "conditional" in path:
            return {"code": "0", "data": [_okx_algo("77")]}
        return None
    ex.answer = answer
    rows = ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")["data"]["orders"]
    assert [(o["id"], o["kind"], o["conditional"], o["trigger_price"]) for o in rows] == [
        ("1", "order", False, None), ("77", "tpsl", True, 40000.0)]


def test_one_failing_list_hides_nothing_else(wire):
    ex = wire("okx")

    def answer(_m, path, _b):
        if "orders-pending" in path:
            return {"code": "0", "data": [_okx_order("1")]}
        raise ccxt.ExchangeNotAvailable("okx busy, apiKey=dummykey0123456789")
    ex.answer = answer
    r = ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")
    assert r["success"] and [o["id"] for o in r["data"]["orders"]] == ["1"]
    assert r["data"]["partial"] is True
    assert [e["kind"] for e in r["data"]["errors"]] == ["tpsl", "trigger", "trailing"]
    assert "dummykey0123456789" not in json.dumps(r)

    def nothing(_m, _p, _b):
        raise ccxt.AuthenticationError("okx invalid key")
    ex.answer = nothing
    ex.sent.clear()
    r = ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")
    assert not r["success"] and r["code"] == "AUTH_ERROR"
    assert len(ex.sent) == 1                    # a refused key is not tried on every list


def test_a_product_the_key_may_not_read_leaves_the_others(wire):
    ex = wire("binance")

    def answer(_m, path, _b):
        if "/fapi/" in path:
            raise ccxt.PermissionDenied("binance no futures permission")
        return None
    ex.answer = answer
    r = ask(ex, "fetch_open_orders")
    assert r["success"] and r["data"]["partial"] is True
    assert [(e["scope"], e["kind"], e["code"]) for e in r["data"]["errors"]] == [("linear", "order", "AUTH_ERROR")]


def test_a_full_page_is_reported_as_possibly_cut(wire):
    ex = wire("okx")
    ex.answer = lambda _m, path, _b: {"code": "0", "data": [_okx_order(str(i)) for i in range(100)]} \
        if "orders-pending" in path else None
    r = ask(ex, "fetch_open_orders", symbol="BTC/USDT:USDT")
    assert len(r["data"]["orders"]) == 100 and r["data"]["truncated"] is True


def test_a_stop_repeated_by_the_plain_list_is_one_row(wire):
    row = {"symbol": "BTC/USDT", "id": "9", "side": "sell", "amount": 1.0}
    plain = C.describe_open_order("bybit", "order", dict(row, triggerPrice=40000))
    stop = C.describe_open_order("bybit", "trigger", dict(row, triggerPrice=40000))
    other = C.describe_open_order("bybit", "order", dict(row, id="10"))
    merged = C.merge_open_orders([plain, other, stop])
    assert [(o["id"], o["kind"]) for o in merged] == [("9", "trigger"), ("10", "order")]


@pytest.mark.parametrize("eid,kind,order,tag,trigger", [
    ("bitget", "tpsl", {"info": {"planType": "pos_loss"}, "stopLossPrice": 39000}, "tpsl:pos_loss", 39000.0),
    ("bitget", "tpsl", {"info": {"planType": "surprise"}, "triggerPrice": 1}, "tpsl", 1.0),
    ("cryptocom", "trigger", {"info": {"ref_price": "41000"}}, "trigger", 41000.0),
    ("kraken", "order", {"triggerPrice": 30000}, "order", 30000.0),
    ("okx", "order", {"stopLossPrice": 30000, "info": {}}, "order", None),   # attached leg of a plain order
    ("okx", "trailing", {"info": {"moveTriggerPx": ""}}, "trailing", None),
])
def test_trigger_price_and_kind_of_a_row(eid, kind, order, tag, trigger):
    d = C.describe_open_order(eid, kind, order)
    assert (d["kind"], d["trigger_price"]) == (tag, trigger)
    assert d["conditional"] is (kind != "order" or trigger is not None)


# ── Cancel ──────────────────────────────────────────────────────────────────

@pytest.mark.parametrize("eid,symbol,kind,path,body", [
    ("binance", "BTC/USDT:USDT", "trigger", "/fapi/v1/algoOrder?symbol=BTCUSDT&algoId=77", None),
    ("binance", "BTC/USDT:USDT", "order", "/fapi/v1/order?symbol=BTCUSDT&orderId=77", None),
    ("okx", "BTC/USDT:USDT", "tpsl", "cancel-algos", '"algoId":"77"'),
    ("okx", "BTC/USDT:USDT", "trailing", "cancel-algos", '"algoId":"77"'),
    ("bybit", "BTC/USDT", "trigger", "order/cancel", '"orderFilter":"StopOrder"'),
    ("bybit", "BTC/USDT", "tpsl", "order/cancel", '"orderFilter":"tpslOrder"'),
    ("kucoin", "BTC/USDT", "trigger", "/api/v1/stop-order/77", None),
    ("bitget", "BTC/USDT:USDT", "tpsl:pos_loss", "cancel-plan-order", '"planType":"pos_loss"'),
    ("bitget", "BTC/USDT:USDT", "trailing", "cancel-plan-order", '"planType":"track_plan"'),
    ("bitget", "BTC/USDT", "trigger", "spot/trade/cancel-plan-order", None),
    ("gate", "BTC/USDT:USDT", "trigger", "/futures/usdt/price_orders/77", None),
    ("mexc", "BTC/USDT:USDT", "trigger", "planorder/cancel", None),
    ("htx", "BTC/USDT:USDT", "tpsl", "/v5/algo/cancel_orders", '"algo_id":"77"'),
    ("htx", "BTC/USD:BTC", "trailing", "swap_track_cancel", None),
    ("cryptocom", "BTC/USD:USD", "trigger", "private/advanced/cancel-order", '"order_id":"77"'),
])
def test_cancel_goes_to_the_list_the_order_is_in(wire, eid, symbol, kind, path, body):
    ex = wire(eid)
    ask(ex, "cancel_order", order_id="77", symbol=symbol, kind=kind)
    _m, sent, data = ex.sent[-1]
    assert path in sent and (body is None or body in data)
    assert len(paths(ex)) == 1


def test_a_kind_the_market_does_not_have_is_not_sent(wire):
    for eid, symbol, kind in (("kraken", "BTC/USD", "trigger"), ("bitget", "BTC/USDT:USDT", "tpsl:nonsense"),
                              ("okx", "BTC/USDT:USDT", "surprise")):
        ex = wire(eid)
        r = ask(ex, "cancel_order", order_id="77", symbol=symbol, kind=kind)
        assert r["outcome"] == "rejected" and r["sent"] is False and ex.sent == []


def test_cancel_without_a_kind_tries_the_conditional_list_after_not_found(wire):
    ex = wire("okx")

    def answer(_m, path, _b):
        if path.endswith("trade/cancel-order"):
            raise ccxt.OrderNotFound("okx no such order")
        return {"code": "0", "data": [{"algoId": "77", "sCode": "0", "sMsg": ""}]}
    ex.answer = answer
    r = ask(ex, "cancel_order", order_id="77", symbol="BTC/USDT:USDT")
    assert r["success"] and r["data"]["outcome"] == "accepted"
    assert [p.split("/")[-1] for p in paths(ex)] == ["cancel-order", "cancel-algos"]
    # With the kind known there is no second guess.
    ex.sent.clear()
    r = ask(ex, "cancel_order", order_id="77", symbol="BTC/USDT:USDT", kind="order")
    assert not r["success"] and r["outcome"] == "rejected" and len(ex.sent) == 1


@pytest.mark.parametrize("eid,symbol,kind,reply,outcome", [
    ("htx", "BTC/USD:BTC", "order", {"status": "ok", "data": {"errors": [
        {"order_id": "77", "err_code": 987654, "err_msg": "Repeated withdraw."}], "successes": ""}}, "rejected"),
    ("htx", "BTC/USD:BTC", "order", {"status": "ok", "data": {"errors": [], "successes": "77"}}, "accepted"),
    ("htx", "BTC/USDT:USDT", "order", {"code": 555555, "message": "odd", "data": None}, "unknown"),
    ("htx", "BTC/USDT:USDT", "order", {"code": 200, "data": {"order_id": "77"}}, "accepted"),
    ("htx", "BTC/USDT:USDT", "tpsl", {"code": 200, "data": [{"algo_id": "77", "code": 200}]}, "accepted"),
    ("htx", "BTC/USDT:USDT", "tpsl", {"code": 200, "data": [
        {"algo_id": "77", "code": 5555, "message": "not found"}]}, "rejected"),
    ("htx", "BTC/USDT", "order", {"status": "ok", "data": "77"}, "accepted"),
    ("kucoin", "BTC/USDT:USDT", "trigger", {"code": "200000", "data": {"cancelledOrderIds": []}}, "rejected"),
    ("kucoin", "BTC/USDT:USDT", "trigger", {"code": "200000", "data": {"cancelledOrderIds": ["77"]}}, "accepted"),
    ("kraken", "BTC/USD", "order", {"error": [], "result": {"count": 0}}, "rejected"),
    ("kraken", "BTC/USD", "order", {"error": [], "result": {"count": 1}}, "accepted"),
    ("bitget", "BTC/USDT:USDT", "tpsl", {"code": "00000", "data": {"successList": [], "failureList": [
        {"orderId": "77", "errorMsg": "gone"}]}}, "rejected"),
    ("bitget", "BTC/USDT:USDT", "tpsl", {"code": "00000", "data": {"successList": [{"orderId": "77"}]}}, "accepted"),
])
def test_an_answer_that_cancelled_nothing_is_not_a_success(wire, eid, symbol, kind, reply, outcome):
    ex = wire(eid)
    ex.answer = lambda *_a: copy.deepcopy(reply)
    r = ask(ex, "cancel_order", order_id="77", symbol=symbol, kind=kind)
    assert (r.get("outcome") or r["data"]["outcome"]) == outcome
    assert r["success"] is (outcome == "accepted")


# ── Looking an unconfirmed order up ─────────────────────────────────────────

def test_an_unconfirmed_stop_is_found_by_our_id(wire):
    ex = wire("okx")
    ex.answer = lambda _m, path, _b: {"code": "0", "data": [_okx_algo("5", algoClOrdId="x" * 32), _okx_algo("77")]} \
        if "conditional" in path else None
    r = ask(ex, "find_order", symbol="BTC/USDT:USDT", client_order_token=TOKEN)["data"]
    assert r["found"] and r["order"]["id"] == "77" and r["order"]["kind"] == "tpsl"


def test_not_found_is_only_complete_when_every_list_answered(wire):
    ex = wire("okx")
    r = ask(ex, "find_order", symbol="BTC/USDT:USDT", client_order_token=TOKEN)["data"]
    assert r["found"] is False and r["complete"] is True and r["searched"] == ["closed", "open"]
    assert any("state=canceled" in p for p in paths(ex)) and any("state=filled" in p for p in paths(ex))

    def answer(_m, path, _b):
        if "conditional" in path:
            raise ccxt.RequestTimeout("okx timed out")
        return None
    ex.answer = answer
    r = ask(ex, "find_order", symbol="BTC/USDT:USDT", client_order_token=TOKEN)["data"]
    assert r["found"] is False and r["complete"] is False and r["errors"][0]["kind"] == "tpsl"


@pytest.mark.parametrize("eid,symbol,history", [
    ("binance", "BTC/USDT", ["/api/v3/allOrders"]),
    ("binance", "BTC/USDT:USDT", ["/fapi/v1/allOrders"]),
    ("bybit", "BTC/USDT:USDT", ["/v5/order/history"]),
    ("kucoin", "BTC/USDT:USDT", ["status=done"]),
    ("bitget", "BTC/USDT:USDT", ["/api/v2/mix/order/orders-history"]),
    ("gate", "BTC/USDT:USDT", ["status=finished"]),
    ("mexc", "BTC/USDT:USDT", ["history_orders"]),
    ("htx", "BTC/USDT:USDT", ["margin_mode=cross", "margin_mode=isolated"]),
    ("cryptocom", "BTC/USD:USD", ["private/get-order-history"]),
    ("bingx", "BTC/USDT", ["/spot/v1/trade/historyOrders"]),
    ("bitfinex", "BTC/USDT:USDT", ["/hist"]),
    ("kraken", "BTC/USD", ["ClosedOrders"]),
    ("coinbase", "BTC/USD", ["historical/batch?product_id"]),
])
def test_finished_orders_are_searched_too(wire, eid, symbol, history):
    ex = wire(eid)
    r = ask(ex, "find_order", symbol=symbol, client_order_token=TOKEN)
    assert r["success"] and r["data"]["complete"] is True, r
    for path, part in zip(paths(ex)[-len(history):], history):
        assert part in path


def test_an_order_sent_without_our_id_cannot_be_looked_up(wire):
    ex = wire("cryptocom")
    r = ask(ex, "find_order", symbol="BTC/USD:USD", client_order_token=TOKEN, client_order_id=None)["data"]
    assert r["supported"] is False and ex.sent == []


# ── Positions ───────────────────────────────────────────────────────────────

@pytest.mark.parametrize("eid,expected", [
    ("bybit", ["settleCoin=USDT", "settleCoin=USDC", "category=inverse"]),
    ("gate", ["/futures/usdt/positions", "/futures/btc/positions", "/delivery/usdt/positions"]),
    ("htx", ["/v5/trade/position/opens", "swap_position_info", "contract_position_info"]),
    ("bingx", ["/swap/v2/user/positions", "/cswap/v1/user/positions"]),
    ("okx", ["account/positions"]),
])
def test_positions_of_the_whole_account(wire, eid, expected):
    ex = wire(eid)
    r = ask(ex, "fetch_positions")
    assert r["success"] and r["data"] == {"positions": [], "exchange": eid, "partial": False, "errors": []}
    assert len(paths(ex)) == len(expected)
    for path, part in zip(paths(ex), expected):
        assert part in path


def test_an_unreadable_product_is_reported_with_the_positions_read(wire):
    ex = wire("bitget")
    ex.answer = lambda _m, path, _b: {"code": "00000", "data": [
        {"symbol": "BTCUSDT", "holdSide": "long", "total": "0.5", "marginMode": "crossed", "leverage": "3",
         "openPriceAvg": "50000", "markPrice": "50000", "posMode": "one_way_mode"}]} \
        if "USDT-FUTURES" in path else {"code": "00000", "data": []}
    d = ask(ex, "fetch_positions")["data"]
    assert [(p["symbol"], p["contracts"], p["side"]) for p in d["positions"]] == [("BTC/USDT:USDT", 0.5, "long")]
    assert d["partial"] and [(e["scope"], e["code"]) for e in d["errors"]] == [("inverse", "NOT_SUPPORTED")]

    def denied(*_a):
        raise ccxt.AuthenticationError("bitget bad key")
    ex.answer = denied
    r = ask(ex, "fetch_positions")
    assert not r["success"] and r["code"] == "AUTH_ERROR"


def test_position_of_one_symbol_is_looked_up_in_its_own_product(wire):
    for eid, part in (("gate", "/futures/btc/positions"), ("htx", "swap_position_info"), ("bingx", "/cswap/")):
        ex = wire(eid)
        symbol = next(s for s, m in ex.markets.items() if m.get("inverse") and m.get("swap"))
        assert ask(ex, "fetch_positions", symbol=symbol)["success"]
        assert part in paths(ex)[0] and len(paths(ex)) == 1


def test_bitfinex_and_isolated_cryptocom_positions_can_be_closed(wire):
    ex = wire("bitfinex")
    ex.answer = lambda *_a: [["tBTCF0:USTF0", "ACTIVE", -0.25, 50000, 0, 0, 10, 1, 60000, 5, None, 1, 1700000000000,
                              1700000000000, None, 0, None, 0, None, {}]]
    p = ask(ex, "fetch_positions")["data"]["positions"]
    assert [(x["symbol"], x["contracts"], x["side"]) for x in p] == [("BTC/USDT:USDT", 0.25, "short")]
    row = C.normalize_position("cryptocom", {"symbol": "BTC/USD:USD", "contracts": 1, "info": {"isolation_id": "42"}})
    assert row["close_args"] == {"isolation_id": "42"} and row["marginMode"] == "isolated"
    assert "close_args" not in C.normalize_position("cryptocom", {"contracts": 1, "info": {"isolation_id": "0"}})


# ── Closing orders ──────────────────────────────────────────────────────────

def close(ex, symbol, **kw):
    args = {"symbol": symbol, "side": "sell", "type": "market", "amount": 7, "amount_unit": "contracts",
            "reduce_only": True, "client_order_token": TOKEN, "margin_mode": "cross", "leverage": 3}
    args.update(kw)
    prepared = D._prepare_order(ex, ex.id, args)
    ex.sent.clear()
    try:
        ex.create_order(*D._create_order_args(prepared["create_order"]))
    except ccxt.BaseError:
        pass                                    # the canned reply is no order; the request is what counts
    method, path, body = [s for s in ex.sent if s[0] != "GET" and "/info" not in s[1]][-1]
    try:
        body = json.loads(body)
    except (TypeError, ValueError):
        pass
    return prepared, path, body


def test_a_coin_margined_position_can_be_closed_but_not_opened(wire):
    for eid, field in (("bybit", "qty"), ("kucoin", "size"), ("gate", "size")):
        ex = wire(eid)
        prepared, _path, body = close(ex, "BTC/USD:BTC")
        assert abs(float(body[field])) == 7
        assert body.get("reduceOnly") is True or body.get("reduce_only") is True
        assert prepared["base_amount"] is None and prepared["notional"] is None   # not stated: not certain
        with pytest.raises(C.OrderRefused, match="inverse"):
            D._prepare_order(ex, eid, {"symbol": "BTC/USD:BTC", "side": "buy", "type": "market", "amount": 7,
                                       "amount_unit": "contracts", "margin_mode": "cross", "leverage": 3})


def test_htx_coin_margined_orders_carry_offset_and_leverage(wire):
    ex = wire("htx")
    _p, path, body = close(ex, "BTC/USD:BTC", leverage=5)
    assert "swap_order" in path and body["offset"] == "close" and body["lever_rate"] == 5
    assert body["direction"] == "sell" and body["volume"] == "7" and "marginMode" not in body
    _p, _path, body = close(ex, "BTC/USD:BTC", reduce_only=False, side="buy")
    assert body["offset"] == "open" and "reduce_only" not in body


def test_coinbase_close_names_the_size_and_only_closes_at_market(wire):
    ex = wire("coinbase")
    symbol = next(s for s, m in ex.markets.items() if m.get("contract") and not m.get("option"))
    _p, path, body = close(ex, symbol, amount=2)
    assert path.endswith("orders/close_position") and float(body["size"]) == 2
    with pytest.raises(C.OrderRefused, match="at once"):
        D._prepare_order(ex, "coinbase", {"symbol": symbol, "side": "sell", "type": "limit", "amount": 2,
                                          "amount_unit": "contracts", "price": 60000, "reduce_only": True})


def test_cryptocom_reduce_only_reaches_the_exchange(wire):
    ex = wire("cryptocom")
    prepared, path, body = close(ex, "BTC/USD:USD", amount=1)
    assert path.endswith("private/close-position")
    assert body["params"] == {"instrument_name": "BTCUSD-PERP", "type": "MARKET", "quantity": "1"}
    assert prepared["client_order_id"] is None
    _p, _path, body = close(ex, "BTC/USD:USD", amount=1, whole_position=True, isolation_id="42")
    assert body["params"] == {"instrument_name": "BTCUSD-PERP", "type": "MARKET", "isolation_id": "42"}
    _p, path, body = close(ex, "BTC/USD:USD", amount=1, type="stop", stop_price=40000)
    assert path.endswith("private/advanced/create-order")
    assert body["params"] == {"instrument_name": "BTCUSD-PERP", "side": "SELL", "type": "STOP_LOSS",
                              "quantity": "1", "ref_price": "40000", "client_oid": TOKEN,
                              "exec_inst": ["REDUCE_ONLY"]}
    _p, path, body = close(ex, "BTC/USD:USD", amount=1, reduce_only=False)
    assert path.endswith("private/create-order") and "exec_inst" not in body["params"]


def test_small_positions_are_not_blocked_by_the_minimum_value(wire):
    ex = wire("binance")
    ex.markets["BTC/USDT:USDT"]["limits"]["cost"]["min"] = 100.0
    prepared, _path, body = close(ex, "BTC/USDT:USDT", amount=0.001)
    assert "reduceOnly=true" in body and any("may refuse" in w for w in prepared["warnings"])
    with pytest.raises(C.OrderRefused, match="below the exchange minimum"):
        D._prepare_order(ex, "binance", {"symbol": "BTC/USDT:USDT", "side": "buy", "type": "market",
                                         "amount": 0.001, "client_order_token": TOKEN})


def test_hyperliquid_orders_carry_no_builder_after_client_setup(wire):
    ex = wire("hyperliquid")
    _p, _path, body = close(ex, "BTC/USDC:USDC", amount=1)
    assert body["action"]["orders"][0]["r"] is True and "builder" not in body["action"]
    assert ex.options["approvedBuilderFee"] is False
    assert not any(k in json.dumps(ex.sent) for k in ("approveBuilderFee", "setReferrer"))


def test_okx_stop_carries_the_id_its_algo_list_reports(wire):
    _p, path, body = close(wire("okx"), "BTC/USDT:USDT", type="stop", stop_price=40000)
    assert path.endswith("order-algo") and body["algoClOrdId"] == TOKEN and body["reduceOnly"] is True


# ── Balance of the wallet that pays ─────────────────────────────────────────

@pytest.mark.parametrize("eid,symbol,wallet,path", [
    ("binance", "BTC/USDT", "spot", "/api/v3/account"),
    ("binance", "BTC/USDT:USDT", "futures", "/fapi/v3/account"),
    ("binance", "BTC/USD:BTC", "futures_coin", "/dapi/v1/account"),
    ("okx", "BTC/USDT:USDT", "account", "account/balance"),
    ("bybit", "BTC/USDT:USDT", "account", "accountType=UNIFIED"),
    ("kucoin", "BTC/USD:BTC", "futures_coin", "currency=BTC"),
    ("gate", "BTC/USDT:USDT", "futures", "/futures/usdt/accounts"),
    ("gate", "BTC/USDT", "spot", "/spot/accounts"),
    ("bitget", "BTC/USDC:USDC", "futures", "productType=USDC-FUTURES"),
    ("mexc", "BTC/USDT:USDT", "futures", "private/account/assets"),
    ("htx", "BTC/USDT:USDT", "futures", "/v5/account/balance"),
    ("htx", "BTC/USD:BTC", "futures_coin", "swap_account_info"),
    ("bingx", "BTC/USDT:USDT", "futures", "/swap/v3/user/balance"),
])
def test_balance_comes_from_the_wallet_that_pays(wire, eid, symbol, wallet, path):
    ex = wire(eid)
    ex.answer = lambda *_a: {"code": {"okx": "0", "bitget": "00000", "kucoin": "200000"}.get(eid, 0),
                             "status": "ok", "retCode": 0, "success": True, "data": {}, "result": {}} \
        if eid != "gate" else []
    r = ask(ex, "fetch_balance", symbol=symbol)
    assert path in paths(ex)[-1], r
    if r["success"]:
        assert r["data"]["wallet"] == wallet
    assert C.balance_params(ex, eid, ex.markets[symbol])[1] == wallet


def test_cryptocom_margin_is_the_accounts_own_figure(markets):
    m = markets["cryptocom"]["BTC/USD:USD"]
    bal = {"total": {"USD": 100.0, "BTC": 0.0}, "free": {"USD": 100.0}, "used": {"USD": 0.0},
           "info": {"result": {"data": [{"total_available_balance": "40.5", "total_initial_margin": "59.5",
                                         "total_margin_balance": "100"}]}}}
    assert C.balance_rows("cryptocom", m, bal) == {"USD": {"free": 40.5, "used": 59.5, "total": 100.0}}
    assert C.balance_rows("cryptocom", markets["cryptocom"]["BTC/USDT"], bal) == {
        "USD": {"free": 100.0, "used": 0.0, "total": 100.0}}


# ── Market list cache ───────────────────────────────────────────────────────

def test_a_market_list_of_another_ccxt_version_is_not_used_as_current(tmp_path, monkeypatch):
    path = tmp_path / "x.json"
    monkeypatch.setattr(C, "get_markets_cache_path", lambda _e: str(path))
    C.save_markets_cache("x", {"BTC/USDT": {}}, {})
    assert C.load_cached_market_data("x")[0] == {"BTC/USDT": {}}
    data = json.loads(path.read_text(encoding="utf-8"))
    path.write_text(json.dumps(dict(data, ccxt="0.0.1")), encoding="utf-8")
    assert C.load_cached_market_data("x") == (None, None)
    assert C.load_cached_market_data("x", allow_stale=True)[0] == {"BTC/USDT": {}}    # exchange unreachable

"""Orders on Kalshi and Polymarket through their bridges (run: python -m unittest discover -s <this dir>):
what leaves the terminal, and what is said about it when no clear answer comes back. No network; the
Polymarket client package is replaced by a stand-in.
"""
import base64
import contextlib
import io
import json
import os
import sys
import types
import unittest
from unittest import mock

import requests
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ed25519, padding, rsa

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")))

import prediction_kalshi as kalshi  # noqa: E402
import prediction_polymarket as polymarket  # noqa: E402


def run(bridge, command, payload):
    """Every JSON line `command` prints; the last one is the answer."""
    out = io.StringIO()
    with mock.patch.object(sys, "argv", ["bridge", command, "--stdin"]), \
            mock.patch.object(sys, "stdin", io.StringIO(json.dumps(payload))), \
            contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
        bridge.main()
    return [json.loads(line) for line in out.getvalue().splitlines()]


def pem(key):
    return key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                             serialization.NoEncryption()).decode()


ED25519 = ed25519.Ed25519PrivateKey.generate()
RSA = rsa.generate_private_key(public_exponent=65537, key_size=2048)


class Answer:
    def __init__(self, status, body):
        self.status_code, self.body, self.text = status, body, body if isinstance(body, str) else ""

    def json(self):
        if isinstance(self.body, str):
            raise ValueError("not JSON")
        return self.body


class KalshiCase(unittest.TestCase):
    """`self.answers` holds what Kalshi says to each request in turn: (status, body) or an exception."""

    def setUp(self):
        self.key, self.answers, self.sent = ED25519, [], []
        patch = mock.patch.object(requests, "request", self.exchange)
        patch.start()
        self.addCleanup(patch.stop)

    def exchange(self, method, url, headers, params, json, timeout):
        base = "https://api.elections.kalshi.com"
        self.assertTrue(url.startswith(base + "/trade-api/v2/"), url)
        text = (headers["KALSHI-ACCESS-TIMESTAMP"] + method + url[len(base):]).encode()
        signature = base64.b64decode(headers["KALSHI-ACCESS-SIGNATURE"])
        if self.key is RSA:
            RSA.public_key().verify(signature, text, padding.PSS(padding.MGF1(hashes.SHA256()), 32), hashes.SHA256())
        else:
            ED25519.public_key().verify(signature, text)
        self.sent.append((method, url[len(base) + len("/trade-api/v2"):], params, json))
        answer = self.answers.pop(0)
        if isinstance(answer, Exception):
            raise answer
        return Answer(*answer)

    def kalshi(self, command, **payload):
        return run(kalshi, command, {"api_key_id": "id", "private_key_pem": pem(self.key), **payload})

    def place(self, answer=None, **changes):
        self.answers = [answer or (201, {"order_id": "o1", "fill_count": "0.00", "remaining_count": "10.00"})]
        order = {"ticker": "KXT-1", "action": "buy", "side": "yes", "count": 10, "yes_price_cents": 52,
                 "client_order_id": "by-1", **changes}
        return self.kalshi("place_order", **{k: v for k, v in order.items() if v is not None})


class KalshiPlaceTest(KalshiCase):
    def test_every_direction_in_the_one_book(self):
        """Buying NO at 48 is selling YES at 52."""
        for action, side, price, book in (("buy", "yes", {"yes_price_cents": 52}, "bid"),
                                          ("sell", "yes", {"yes_price_cents": 52}, "ask"),
                                          ("buy", "no", {"yes_price_cents": None, "no_price_cents": 48}, "ask"),
                                          ("sell", "no", {"yes_price_cents": None, "no_price_cents": 48}, "bid")):
            self.sent.clear()
            self.place(action=action, side=side, **price)
            self.assertEqual(self.sent, [("POST", "/portfolio/events/orders", None, {
                "ticker": "KXT-1", "side": book, "count": "10.00", "price": "0.5200",
                "time_in_force": "good_till_canceled", "self_trade_prevention_type": "taker_at_cross",
                "client_order_id": "by-1"})], (action, side))

    def test_time_in_force_and_expiry(self):
        for code, wanted in (("FOK", "fill_or_kill"), ("FAK", "immediate_or_cancel"), ("GTC", "good_till_canceled")):
            self.place(time_in_force=code, expiration_ts=1798761600, count=2.5)
            body = self.sent[-1][3]
            self.assertEqual((body["time_in_force"], body["expiration_time"], body["count"]), (wanted, 1798761600, "2.50"))

    def test_an_rsa_key(self):
        self.key = RSA
        self.assertEqual(self.place()[-1]["outcome"], "accepted")

    def test_what_an_accepted_order_did(self):
        got = self.place()[-1]
        self.assertEqual((got["ok"], got["status"], got["filled"], got["remaining"]), (True, "RESTING", 0.0, 10.0))
        self.assertNotIn("avg_price", got)
        filled = {"order_id": "o1", "fill_count": "4.00", "remaining_count": "0.00",
                  "average_fill_price": "0.5000", "average_fee_paid": "0.0175"}
        got = self.place((201, filled))[-1]
        self.assertEqual((got["status"], got["filled"], got["avg_price"], got["fees"]), ("CANCELED", 4.0, 0.5, 0.07))
        got = self.place((201, {**filled, "average_fill_price": "0.5500"}), count=4, action="buy", side="no",
                         yes_price_cents=None, no_price_cents=48)[-1]
        self.assertEqual((got["status"], got["avg_price"]), ("EXECUTED", 0.45))  # NO was bought at 45 cents

    def test_said_before_it_leaves(self):
        lines = self.place()
        self.assertEqual([line["outcome"] for line in lines], ["unknown", "accepted"])
        self.assertEqual((lines[0]["sending"], lines[0]["client_order_id"]), (True, "by-1"))

    def test_refusals_are_told_from_silence(self):
        refused = requests.exceptions.ConnectionError(types.SimpleNamespace(reason=type("NewConnectionError", (), {})()))
        for answer, outcome, text in (
                ((400, {"error": {"code": "invalid_price", "message": "invalid price", "details": "not on the grid"}}),
                 "rejected", "invalid price — not on the grid"),
                ((400, {"code": "bad_request", "message": "bad request"}), "rejected", "bad request"),
                ((400, {"error": {"code": "insufficient_balance", "message": "insufficient balance"}}), "rejected",
                 "exchange-indexes"),
                ((409, {"error": {"code": "market_inactive"}}), "rejected", "market inactive"),
                ((410, {"error": {"code": "deprecated_v1_order_endpoint"}}), "rejected", "deprecated"),
                ((429, {"error": {"code": "too_many_requests"}}), "rejected", "too many"),
                (requests.exceptions.ConnectTimeout(), "rejected", "nothing was sent"),
                (refused, "rejected", "nothing was sent"),
                ((409, {"error": {"code": "order_in_progress"}}), "unknown", "order in progress"),
                ((409, {"error": {"code": "order_already_exists"}}), "unknown", "already exists"),
                ((408, {"error": {"code": "context_canceled"}}), "unknown", ""),
                ((503, {"error": {"code": "service_unavailable"}}), "unknown", ""),
                ((504, "<html>gateway</html>"), "unknown", "HTTP 504"),
                (requests.exceptions.ReadTimeout(), "unknown", "no answer"),
                (requests.exceptions.ConnectionError("Connection aborted."), "unknown", "no answer")):
            got = self.place(answer)[-1]
            self.assertEqual((got["ok"], got["outcome"], got["client_order_id"]), (False, outcome, "by-1"), answer)
            self.assertIn(text, got["error"])

    def test_no_order_never_leaves(self):
        for wrong in ({"order_type": "market"}, {"count": 0}, {"count": -1}, {"count": 1.005}, {"count": "x"},
                      {"count": float("nan")}, {"yes_price_cents": 0}, {"yes_price_cents": 100},
                      {"yes_price_cents": 52.001}, {"yes_price_cents": None}, {"side": "maybe"}, {"action": "hold"},
                      {"ticker": None}, {"time_in_force": "DAY"}):
            lines = self.place(**wrong)
            self.assertEqual((len(lines), lines[0]["ok"], lines[0]["outcome"]), (1, False, "rejected"), wrong)
        self.assertEqual(self.sent, [])

    def test_a_batch_answers_for_each_order(self):
        self.answers = [(201, {"orders": [
            {"order_id": "a", "fill_count": "0.00", "remaining_count": "1.00"},
            {"error": {"code": "insufficient_balance", "message": "insufficient balance"}},
            {"error": {"code": "service_unavailable", "message": "service unavailable"}}]})]
        order = {"ticker": "KXT-1", "count": 1, "yes_price_cents": 5}
        got = self.kalshi("place_orders_batch", orders=[order, order, order])[-1]
        self.assertEqual((got["ok"], [o["outcome"] for o in got["orders"]]), (False, ["accepted", "rejected", "unknown"]))
        self.assertEqual(self.sent[0][1], "/portfolio/events/orders/batched")
        self.assertEqual(self.kalshi("place_orders_batch", orders=[order, {"ticker": "X"}])[-1]["outcome"], "rejected")


def listed(order_id, **fields):
    return {"order_id": order_id, "ticker": "KXT-1", "client_order_id": "x", "status": "resting", "type": "limit",
            "outcome_side": "yes", "book_side": "bid", "yes_price_dollars": "0.5200", "no_price_dollars": "0.4800",
            "initial_count_fp": "10.00", "fill_count_fp": "4.00", "remaining_count_fp": "6.00",
            "created_time": "2026-12-28T15:00:00.123456Z", "expiration_time": None, **fields}


class KalshiOrdersTest(KalshiCase):
    def test_open_orders_of_every_page(self):
        self.answers = [(200, {"orders": [listed("a")], "cursor": "next"}), (200, {"orders": [listed("b")], "cursor": ""})]
        got = self.kalshi("open_orders", ticker="KXT-1")[-1]["orders"]
        self.assertEqual([o["order_id"] for o in got], ["a", "b"])
        self.assertEqual(self.sent[1][2], {"status": "resting", "ticker": "KXT-1", "limit": 1000, "cursor": "next"})
        self.assertEqual((got[0]["size"], got[0]["filled"], got[0]["remaining"], got[0]["price"]), (10.0, 4.0, 6.0, 0.52))
        self.assertEqual((got[0]["created_ms"], got[0]["expires_ms"]), (1798470000123, 0))

    def test_what_a_position_is_worth(self):
        held = [{"ticker": "KXT-1", "position_fp": "10.00", "market_exposure_dollars": "4.0000",
                 "realized_pnl_dollars": "1.5000", "fees_paid_dollars": "0.1700"},
                {"ticker": "KXT-2", "position_fp": "-20.00", "market_exposure_dollars": "12.0000"},
                {"ticker": "KXT-3", "position_fp": "5.00", "market_exposure_dollars": "2.0000"},
                {"ticker": "KXT-4", "position_fp": "0.00", "market_exposure_dollars": "0.0000"},
                {"ticker": "KXT-5", "position_fp": "3.00", "market_exposure_dollars": "1.0000"}]
        markets = [{"ticker": "KXT-1", "title": "Rate in March?", "yes_sub_title": "Above 4.5%",
                    "yes_bid_dollars": "0.5000", "yes_ask_dollars": "0.5400", "close_time": "2027-03-18T18:00:00Z"},
                   {"ticker": "KXT-2", "title": "Rain?", "yes_sub_title": "Rain", "yes_bid_dollars": "0.0000",
                    "yes_ask_dollars": "0.3000", "last_price_dollars": "0.2500"},
                   {"ticker": "KXT-3", "title": "Over", "result": "yes"}]
        self.answers = [(200, {"market_positions": held}), (200, {"markets": markets})]
        got = self.kalshi("positions")[-1]["positions"]
        self.assertEqual(self.sent[1][1:3], ("/markets", {"tickers": "KXT-1,KXT-2,KXT-3,KXT-5", "limit": 100}))
        yes, no, decided, none, unknown = got
        self.assertEqual((yes["title"], yes["avg_price"], yes["price"]), ("Rate in March? · Above 4.5%", 0.4, 0.52))
        self.assertEqual((round(yes["current_value"], 6), round(yes["unrealized_pnl"], 6)), (5.2, 1.2))
        self.assertEqual((yes["realized_pnl"], yes["fees"], yes["ends_ms"]), (1.5, 0.17, 1805392800000))
        # No bid: the last trade counts, and a NO contract is worth what YES is not.
        self.assertEqual((no["asset_id"], no["title"], no["price"], no["current_value"]), ("KXT-2:no", "Rain?", 0.75, 15.0))
        self.assertEqual((decided["price"], decided["decided"], decided["unrealized_pnl"]), (1.0, True, 3.0))
        self.assertEqual((none["current_value"], none["unrealized_pnl"]), (None, None))
        self.assertEqual((unknown["title"], unknown["price"], unknown["current_value"]), ("", None, None))
        # Without the markets the positions are still there, without a made-up worth.
        self.answers = [(200, {"market_positions": held}), (503, {})]
        got = self.kalshi("positions")[-1]["positions"]
        self.assertEqual((len(got), got[0]["avg_price"], got[0]["current_value"]), (5, 0.4, None))

    def test_orders_carry_the_question(self):
        self.answers = [(200, {"orders": [listed("a")]}), (200, {"markets": [{"ticker": "KXT-1", "title": "Rain?"}]})]
        self.assertEqual(self.kalshi("open_orders")[-1]["orders"][0]["title"], "Rain?")

    def test_an_order_reads_as_it_was_placed(self):
        ask = {"outcome_side": "no", "book_side": "ask"}
        for fields, wanted in (({}, ("BUY", "YES", 0.52)), (ask, ("BUY", "NO", 0.48)),
                               ({**ask, "client_order_id": "sy-1"}, ("SELL", "YES", 0.52)),
                               ({**ask, "client_order_id": "bn-1"}, ("BUY", "NO", 0.48)),
                               ({"client_order_id": "sn-1"}, ("SELL", "NO", 0.48)),
                               ({**ask, "client_order_id": "by-other-app"}, ("BUY", "NO", 0.48)),
                               ({**ask, "side": "yes", "action": "sell"}, ("SELL", "YES", 0.52))):
            self.answers = [(200, {"orders": [listed("a", **fields)]})]
            row = self.kalshi("open_orders")[-1]["orders"][0]
            self.assertEqual((row["side"], row["outcome"], row["price"]), wanted, fields)

    def test_an_order_by_its_client_id(self):
        done = listed("b", client_order_id="by-7", status="canceled", remaining_count_fp="0.00")
        self.answers = [(200, {"orders": [listed("a"), done]})]
        got = self.kalshi("find_order", client_order_id="by-7", ticker="KXT-1")[-1]
        self.assertEqual((got["found"], got["order"]["order_id"], got["order"]["status"]), (True, "b", "CANCELED"))
        self.assertEqual((got["order"]["size"], got["order"]["filled"], got["order"]["remaining"]), (10.0, 4.0, 0.0))
        self.answers = [(200, {"orders": [listed("a")]})]
        self.assertEqual(self.kalshi("find_order", client_order_id="by-7")[-1], {"ok": True, "found": False})
        self.answers = [(500, {})]
        self.assertFalse(self.kalshi("find_order", client_order_id="by-7")[-1]["ok"])

    def test_cancel_names_the_market(self):
        self.answers = [(200, {"order_id": "a", "reduced_by": "6.00"})]
        self.assertEqual(self.kalshi("cancel_order", order_id="a", ticker="KXT-1")[-1]["outcome"], "accepted")
        self.assertEqual(self.sent, [("DELETE", "/portfolio/events/orders/a", {"market_ticker": "KXT-1"}, None)])
        self.answers = [(200, {"order": listed("a")}), (404, {"error": {"code": "not_found", "message": "not found"}})]
        got = self.kalshi("cancel_order", order_id="a")[-1]
        self.assertEqual((got["outcome"], self.sent[-1][2]), ("rejected", {"market_ticker": "KXT-1"}))
        self.assertIn("not open any more", got["error"])
        self.answers = [(500, {})]
        self.assertIn("not sent", self.kalshi("cancel_order", order_id="a")[-1]["error"])
        self.assertEqual(self.sent[-1][0], "GET")
        self.answers = [requests.exceptions.ReadTimeout()]
        self.assertEqual(self.kalshi("cancel_order", order_id="a", ticker="KXT-1")[-1]["outcome"], "unknown")

    def test_cancel_many_says_what_is_left(self):
        ids = [f"o{n}" for n in range(25)]
        first = [{"order_id": i, "reduced_by": "1.00"} for i in ids[:19]]
        first.append({"order_id": ids[19], "error": {"code": "not_found", "message": "not found"}})
        self.answers = [(200, {"orders": [listed(i) for i in ids[1:]]}), (200, {"orders": first}),
                        requests.exceptions.ReadTimeout()]
        got = self.kalshi("cancel_orders_batch", order_ids=ids + ["gone"], tickers={"o0": "KXT-0"})[-1]
        self.assertEqual(got["cancelled"], ids[:19])
        self.assertEqual([(f["order_id"], f["outcome"]) for f in got["failed"]],
                         [("gone", "rejected"), ("o19", "rejected")] + [(i, "unknown") for i in ids[20:]])
        self.assertEqual(self.sent[1][3]["orders"][:2], [{"order_id": "o0", "market_ticker": "KXT-0"},
                                                        {"order_id": "o1", "market_ticker": "KXT-1"}])

    def test_amend_repeats_the_whole_order(self):
        self.answers = [(200, {"order": listed("a", outcome_side="no", book_side="ask", initial_count_fp="12.00")}),
                        (200, {"order_id": "a"})]
        self.assertEqual(self.kalshi("amend_order", order_id="a", no_price_cents=40)[-1]["outcome"], "accepted")
        self.assertEqual(self.sent[-1], ("POST", "/portfolio/events/orders/a/amend", None,
                                         {"ticker": "KXT-1", "side": "ask", "price": "0.6000", "count": "10.00"}))
        self.answers = [(200, {"order": listed("a", status="executed")})]
        self.assertIn("not open any more", self.kalshi("amend_order", order_id="a", yes_price_cents=40)[-1]["error"])
        self.assertEqual(self.sent[-1][0], "GET")

    def test_decrease(self):
        self.answers = [(200, {"order_id": "a", "remaining_count": "4.00"})]
        self.kalshi("decrease_order", order_id="a", reduce_by=2, ticker="KXT-1")
        self.assertEqual(self.sent[-1][3], {"reduce_by": "2.00", "market_ticker": "KXT-1"})

    def test_balance_and_fills(self):
        self.answers = [(200, {"balance": 1234, "balance_dollars": "12.3456"}), (200, {"balance": 1234})]
        self.assertEqual([self.kalshi("balance")[-1]["available"] for _ in range(2)], [12.3456, 12.34])
        fill = {"ticker": "KXT-1", "outcome_side": "no", "book_side": "ask", "count_fp": "2.00",
                "yes_price_dollars": "0.7000", "no_price_dollars": "0.3000", "created_time": "2026-12-28T15:00:00Z"}
        self.answers = [(200, {"fills": [fill]})]
        got = self.kalshi("fills")[-1]["fills"][0]
        self.assertEqual((got["action"], got["side"], got["price"], got["ts_ms"]), ("BUY", "NO", 0.3, 1798470000000))


class PolyApiException(Exception):
    def __init__(self, status=None, message=None, cause=None):
        super().__init__(message)
        self.status_code, self.error_msg = status, message
        self.__context__ = cause


class Clob:
    """The parts of ClobClient the bridge uses. `posts` holds the answer to the next order."""
    chain_id, signer = 137, object()

    def __init__(self):
        self.posts, self.orders, self.trades, self.sent, self.lookup_error = [], {}, [], [], None

    def __call__(self, **kwargs):
        return self

    def assert_level_2_auth(self):
        pass

    def get_tick_size(self, token):
        return "0.01"

    def get_neg_risk(self, token):
        return False

    def create_order(self, args, options):
        return args

    def post_order(self, signed, order_type):
        self.sent.append((signed, order_type))
        answer = self.posts.pop(0)
        if isinstance(answer, Exception):
            raise answer
        return answer

    def get_order(self, order_id):
        if self.lookup_error:
            raise self.lookup_error
        if order_id not in self.orders:
            raise PolyApiException(404, {"error": "Order not found"})
        return self.orders[order_id]

    def get_open_orders(self, params=None):
        return [o for o in self.orders.values() if o["status"] == "LIVE"]

    def get_trades(self, params=None):
        return self.trades

    def cancel_order(self, payload):
        answer = self.posts.pop(0)
        if isinstance(answer, Exception):
            raise answer
        return answer


class PublicAnswer(Answer):
    def __init__(self, body):
        super().__init__(200, body)

    def raise_for_status(self):
        pass


class PolymarketCase(unittest.TestCase):
    HASH = "0xabc"

    def setUp(self):
        self.clob = Clob()
        anything = lambda **kwargs: types.SimpleNamespace(**kwargs)  # noqa: E731
        client = types.ModuleType("py_clob_client_v2")
        for name in ("ApiCreds", "OrderArgs", "PartialCreateOrderOptions", "OrderPayload", "OpenOrderParams", "TradeParams"):
            setattr(client, name, anything)
        client.ClobClient = self.clob
        client.OrderType = types.SimpleNamespace(GTC="GTC", FOK="FOK", GTD="GTD", FAK="FAK")
        errors = types.ModuleType("py_clob_client_v2.exceptions")
        errors.PolyApiException = PolyApiException
        for patch in (mock.patch.dict(sys.modules, {"py_clob_client_v2": client, "py_clob_client_v2.exceptions": errors}),
                      mock.patch.object(polymarket, "_is_protocol_v2_asset", lambda token: False),
                      mock.patch.object(polymarket, "_order_hash", lambda *args: self.HASH)):
            patch.start()
            self.addCleanup(patch.stop)

    def polymarket(self, command, **payload):
        return run(polymarket, command, {"private_key": "k", "signature_type": 0, **payload})

    def place(self, answer, **changes):
        self.clob.posts = [answer]
        return self.polymarket("place_order", **{"token_id": "7", "side": "BUY", "price": 0.52, "size": 10,
                                                 "order_type": "GTC", **changes})

    def order(self, **fields):
        return {"id": self.HASH, "asset_id": "7", "side": "BUY", "price": "0.52", "original_size": "10",
                "size_matched": "4", "status": "LIVE", "created_at": 1_800_000_000, **fields}


class PolymarketTest(PolymarketCase):
    def test_accepted(self):
        lines = self.place({"success": True, "orderID": self.HASH, "status": "live"})
        self.assertEqual((lines[0]["sending"], lines[0]["order_id"], lines[0]["outcome"]), (True, self.HASH, "unknown"))
        self.assertEqual((lines[-1]["ok"], lines[-1]["outcome"], lines[-1]["filled"], lines[-1]["remaining"]),
                         (True, "accepted", 0.0, 10.0))
        self.clob.orders[self.HASH] = self.order()
        got = self.place({"success": True, "orderID": self.HASH, "status": "matched"})[-1]
        self.assertEqual((got["filled"], got["remaining"]), (4.0, 6.0))
        self.clob.orders.clear()
        got = self.place({"success": True, "orderID": self.HASH, "status": "matched"})[-1]
        self.assertTrue(got["ok"] and "filled" not in got)  # not known is not zero

    def test_refusals_are_told_from_silence(self):
        timeout = type("ReadTimeout", (Exception,), {})()
        no_route = type("ConnectError", (Exception,), {})()
        for answer, outcome, text in (
                (PolyApiException(400, {"error": "not enough balance / allowance"}), "rejected", "not enough balance"),
                (PolyApiException(425, "Too Early"), "rejected", "Too Early"),
                (PolyApiException(500, {"error": "order timed out"}), "rejected", "timed out"),
                (PolyApiException(503, {"error": "Trading is currently cancel-only."}), "rejected", "cancel-only"),
                (PolyApiException(None, "Request exception!", no_route), "rejected", "nothing was sent"),
                (PolyApiException(None, "Request exception!", timeout), "unknown", "no answer"),
                (PolyApiException(400, {"error": "could not process order"}), "unknown", "could not process"),
                (PolyApiException(500, {"error": "could not insert order"}), "unknown", "could not insert"),
                (PolyApiException(502, "<html>bad gateway</html>"), "unknown", "HTTP 502"),
                (KeyError("x"), "unknown", "no readable answer"), ("text", "unknown", "no readable answer"),
                ({"success": True, "orderID": "", "errorMsg": "post-only mode"}, "rejected", "post-only"),
                ({"success": True}, "unknown", "names no order")):
            got = self.place(answer)[-1]
            self.assertEqual((got["ok"], got["outcome"]), (False, outcome), str(answer))
            self.assertEqual(got["order_id"], self.HASH if outcome == "unknown" else "")
            self.assertIn(text, got["error"])

    def test_no_order_never_leaves(self):
        for wrong in ({"token_id": ""}, {"size": 10.005}, {"size": 0}, {"size": "x"}, {"price": 0.525}, {"price": 1.0},
                      {"side": "HOLD"}, {"signature_type": 3}):
            lines = self.place({}, **wrong)
            self.assertEqual((len(lines), lines[0]["ok"], lines[0]["outcome"]), (1, False, "rejected"), wrong)
        self.assertEqual(self.clob.sent, [])

    def test_positions_and_the_questions_of_orders(self):
        asked = []

        def get(url, params, timeout):
            asked.append((url, params))
            if "gamma" in url:
                return PublicAnswer([{"conditionId": "0xc1", "question": "Rain?"}])
            return PublicAnswer({"data": [
                {"token_id": "7", "condition_id": "0xc1", "title": "Rain?", "outcome": "Yes", "current_size": 200.0,
                 "avg_price": 0.5, "current_price": 0.7385, "current_value": 147.7, "unrealized_pnl": 47.7,
                 "realized_pnl": None, "redeemable": False, "end_date": "2028-11-08"},
                {"token_id": "8", "condition_id": "0xc2", "outcome": "No", "current_size": 1.0, "avg_price": 0.5,
                 "current_price": None, "redeemable": True}]})
        with mock.patch.object(requests, "get", get):
            priced, unpriced = self.polymarket("positions", user="0xme")[-1]["positions"]
            self.assertEqual((priced["title"], priced["price"], priced["current_value"], priced["unrealized_pnl"]),
                             ("Rain?", 0.7385, 147.7, 47.7))
            self.assertEqual((priced["realized_pnl"], priced["ends_ms"], priced["decided"]), (0.0, 1857254400000, False))
            self.assertEqual((unpriced["price"], unpriced["current_value"], unpriced["ends_ms"], unpriced["decided"]),
                             (None, None, 0, True))
            self.clob.orders = {"a": self.order(market="0xc1"), "b": self.order(market="0xc9")}
            orders = self.polymarket("open_orders")[-1]["orders"]
            self.assertEqual([o["title"] for o in orders], ["Rain?", ""])
            self.assertEqual(asked[-1][1], [("condition_ids", "0xc1"), ("condition_ids", "0xc9"), ("limit", 2)])
        with mock.patch.object(requests, "get", side_effect=requests.exceptions.ConnectionError("down")):
            self.assertEqual([o["title"] for o in self.polymarket("open_orders")[-1]["orders"]], ["", ""])

    def find(self, **changes):
        return self.polymarket("find_order", **{"order_id": self.HASH, "token_id": "7", "side": "BUY", "price": 0.52,
                                                "sent_ms": 1_800_000_000_000, **changes})[-1]

    def test_the_order_is_found_by_its_hash(self):
        self.assertEqual(self.find(), {"ok": True, "found": False})
        self.clob.orders[self.HASH] = self.order(status="CANCELED")
        got = self.find()["order"]
        self.assertEqual((got["status"], got["size"], got["filled"], got["remaining"]), ("CANCELED", 10.0, 4.0, 0.0))
        self.clob.lookup_error = PolyApiException(500, {"error": "Internal server error"})
        self.assertFalse(self.find()["ok"])  # not asked is not "not there"

    def test_or_by_what_it_is(self):
        self.clob.orders["0xother"] = self.order(id="0xother")
        self.assertEqual(self.find()["order"]["order_id"], "0xother")
        self.assertFalse(self.find(price=0.53)["found"])
        self.assertFalse(self.find(side="SELL")["found"])
        self.assertFalse(self.find(sent_ms=1_800_000_060_000)["found"])  # that one is older
        self.clob.orders.clear()
        fill = {"trader_side": "TAKER", "side": "BUY", "size": "3", "match_time": "1800000001", "taker_order_id": "0xt"}
        self.clob.trades = [fill, {**fill, "size": "2"}, {**fill, "trader_side": "MAKER", "size": "50"},
                            {**fill, "match_time": "1799990000", "size": "70"}]
        got = self.find(order_id="")["order"]
        self.assertEqual((got["order_id"], got["filled"], got["status"]), ("0xt", 5.0, "MATCHED"))

    def test_cancel(self):
        for answer, ok, outcome in (({"canceled": ["a"]}, True, "accepted"),
                                    ({"canceled": [], "not_canceled": {"a": "already matched"}}, False, "rejected"),
                                    (PolyApiException(None, "Request exception!"), False, "unknown")):
            self.clob.posts = [answer]
            got = self.polymarket("cancel_order", order_id="a")[-1]
            self.assertEqual((got["ok"], got["outcome"]), (ok, outcome))


if __name__ == "__main__":
    unittest.main()

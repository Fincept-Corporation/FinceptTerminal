"""
Whether the live stream is really delivering prices.

A running ws_stream.py used to look healthy whatever happened inside it: a watcher
that kept failing, or a connection that died without closing, left the terminal on
LIVE over a price that no longer moved. FeedHealth keeps, per channel, when data
last arrived and whether the watcher is failing, and turns that into one verdict.

A quiet pair is not a dead stream. When nothing has arrived for a while the stream
asks the exchange for the current price over REST (a "probe"): unchanged means the
pair is quiet, a price that moved without the stream saying so means the
subscription is gone.

No I/O and no asyncio in here, and the clock is passed in, so the rules are testable.
"""

import time

PRICE_SILENCE_S = 20.0       # nothing for the pair on screen this long: ask the exchange
BOOK_SILENCE_S = 30.0        # a book this old while the price kept moving is not the market's
CHANNEL_FAILING_S = 15.0     # a watcher in its error loop this long is reported
CONNECTION_ALIVE_S = 45.0    # the socket carried something (message, ping, pong) this recently
PROBE_INTERVAL_S = 15.0      # while silent, the price is asked for this often
RECONNECT_INTERVAL_S = 60.0  # a new connection is forced at most this often

# Price changes the stream did not report before its silence counts as a fault
# rather than as a message that is still on its way.
STREAM_MISSED_MOVES = 2
BOOK_MISSED_MOVES = 3

BOOK = "orderbook"
STREAM_CHANNELS = ("ticker", BOOK, "trades", "tickers")  # push channels that carry a price
PRICE_CHANNELS = STREAM_CHANNELS + ("poll",)             # plus the REST ticker poll (Hyperliquid)
REPORTED_CHANNELS = (BOOK, "trades", "ohlcv")            # each has its own panel in the terminal


class FeedHealth:
    def __init__(self, clock=time.monotonic):
        self.expects_book = True  # False on a venue whose book is not streamed
        self._clock = clock
        self._started = clock()
        self._watched_since = {}  # symbol -> when it became the primary
        self._data_at = {}        # (channel, symbol) -> last data
        self._errors = {}         # (channel, symbol or None) -> (failing since, message)
        self._seen = {}           # symbol -> last value of each price field
        self._missed_stream = {}  # symbol -> moves seen elsewhere since the last pushed price
        self._missed_book = {}    # symbol -> moves seen elsewhere since the last book
        self._probe_at = None
        self._probe_running = False
        self._probe_ok_at = {}    # symbol -> last probe that answered
        self._probe_error = ""
        self._reconnected_at = None

    # ── What happened ────────────────────────────────────────────────────────

    def watch(self, symbol):
        """`symbol` became the pair on screen: its own channels start counting afresh."""
        if symbol is None:
            return
        self._watched_since[symbol] = self._clock()
        for channel in ("ticker", BOOK, "trades", "ohlcv"):
            self._data_at.pop((channel, symbol), None)
            self._errors.pop((channel, symbol), None)
        self._missed_stream[symbol] = 0
        self._missed_book[symbol] = 0
        self._probe_ok_at.pop(symbol, None)

    def data(self, channel, symbol, last=None, bid=None, ask=None):
        """`channel` delivered for `symbol`."""
        self._data_at[(channel, symbol)] = self._clock()
        self._errors.pop((channel, symbol), None)
        if channel == "tickers":
            self._errors.pop((channel, None), None)  # one watcher for the whole list
        seen = self._seen.setdefault(symbol, {})
        moved = False
        for field, value in (("last", last), ("bid", bid), ("ask", ask)):
            if not value:
                continue
            if field in seen and seen[field] != value:
                moved = True
            seen[field] = value
        if channel == BOOK:
            self._missed_book[symbol] = 0
        elif moved:
            self._missed_book[symbol] = self._missed_book.get(symbol, 0) + 1
        if channel in STREAM_CHANNELS:
            self._missed_stream[symbol] = 0
        elif moved:
            self._missed_stream[symbol] = self._missed_stream.get(symbol, 0) + 1

    def failed(self, channel, symbol, error):
        """The watcher of `channel` raised (symbol None: a watcher for the whole list)."""
        since = self._errors.get((channel, symbol), (self._clock(), ""))[0]
        self._errors[(channel, symbol)] = (since, str(error))

    # ── Probe (the current price over REST while the stream is silent) ───────

    def probe_due(self, primary):
        if primary is None or self._probe_running or self.silence(primary) < PRICE_SILENCE_S:
            return False
        return self._probe_at is None or self._clock() - self._probe_at >= PROBE_INTERVAL_S

    def probe_started(self):
        self._probe_running = True
        self._probe_at = self._clock()

    def probe_done(self, symbol, last=None, bid=None, ask=None):
        self._probe_running = False
        self._probe_error = ""
        self._probe_ok_at[symbol] = self._clock()
        self.data("probe", symbol, last, bid, ask)

    def probe_failed(self, error):
        self._probe_running = False
        self._probe_error = str(error)

    # ── Verdict ──────────────────────────────────────────────────────────────

    def silence(self, primary):
        """Seconds since a price of `primary` arrived (None: of anything on the list)."""
        now = self._clock()
        times = [at for (channel, symbol), at in self._data_at.items()
                 if channel in PRICE_CHANNELS and (primary is None or symbol == primary)]
        since = max(times) if times else self._watched_since.get(primary, self._started)
        return max(0.0, now - since)

    def has_data(self, primary):
        return any(channel in PRICE_CHANNELS and (primary is None or symbol == primary)
                   for channel, symbol in self._data_at)

    def _failure(self, primary):
        """The latest error of the watchers of `primary`, or "" when one of them works
        (delivered and is not failing: that pair is only quiet)."""
        def mine(channel, symbol):
            return channel in PRICE_CHANNELS and (
                primary is None or symbol == primary or (channel == "poll" and symbol is None))
        if any(mine(*key) and key not in self._errors for key in self._data_at):
            return ""
        found = [error for key, error in self._errors.items() if mine(*key)]
        return max(found)[1] if found else ""

    def book_stale(self, primary):
        """The order book stopped although other channels saw the price move."""
        if not self.expects_book or primary is None:
            return False
        at = self._data_at.get((BOOK, primary), self._watched_since.get(primary, self._started))
        return (self._clock() - at >= BOOK_SILENCE_S
                and self._missed_book.get(primary, 0) >= BOOK_MISSED_MOVES)

    def stale_channels(self, primary):
        """Channels of the pair on screen that are not updating (their panel says so)."""
        if primary is None:
            return []
        now = self._clock()
        out = []
        for channel in REPORTED_CHANNELS:
            failing = self._errors.get((channel, primary))
            since = self._data_at.get((channel, primary), failing[0] if failing else now)
            if (failing and now - since >= CHANNEL_FAILING_S) or (channel == BOOK and self.book_stale(primary)):
                out.append(channel)
        return out

    def verdict(self, primary, connection_age=None, watching=True):
        """
        {"live", "code", "detail", "silent_s", "stale"}.

        `connection_age`: seconds since any socket carried anything (None: unknown).
        `watching`: False when nothing is streamed at all.
        Codes: live · starting (no first price yet) · failing (the watchers raise) ·
        silent (the market moved, the stream did not say so) · no_answer (neither the
        stream nor the exchange answers) · no_market (nothing to stream).
        """
        silent = self.silence(primary)
        out = {"live": False, "code": "", "detail": "", "silent_s": int(silent),
               "stale": self.stale_channels(primary)}
        if not watching:
            out["code"] = "no_market"
            return out
        has_data = self.has_data(primary)
        if silent < PRICE_SILENCE_S:
            out["live"] = has_data
            out["code"] = "live" if has_data else "starting"
            return out

        failure = self._failure(primary)
        if failure:
            out["code"], out["detail"] = "failing", failure
        elif self._missed_stream.get(primary, 0) >= STREAM_MISSED_MOVES:
            out["code"] = "silent"
        elif has_data and (self._asking(silent) or self._quiet(primary, connection_age)):
            out["live"], out["code"] = True, "live"
        elif not has_data and self._recently_probed(primary):
            out["code"] = "silent"  # the exchange has a price, the stream never sent one
        else:
            out["code"], out["detail"] = "no_answer", self._probe_error
        return out

    def _asking(self, silent):
        """The first question is still open: neither quiet nor dead yet."""
        return self._probe_running and not self._probe_error and silent < 2 * PRICE_SILENCE_S

    def _recently_probed(self, primary):
        at = self._probe_ok_at.get(primary)
        return at is not None and self._clock() - at < 2 * PROBE_INTERVAL_S + PRICE_SILENCE_S

    def _quiet(self, primary, connection_age):
        """Nothing new because nothing happened: the exchange or the socket says so."""
        if self._recently_probed(primary):
            return True
        return connection_age is not None and connection_age < CONNECTION_ALIVE_S

    # ── Forced reconnect ─────────────────────────────────────────────────────

    def reconnect_due(self, primary, verdict):
        """
        Open a new connection? Only for a socket that is up but delivers nothing: a
        failing watcher already reconnects by itself, and ccxt notices a dead socket
        only after two missed pings (six minutes on Binance).
        """
        book_failing = (BOOK, primary) in self._errors
        broken = verdict["code"] in ("silent", "no_answer") or (self.book_stale(primary) and not book_failing)
        if not broken:
            return False
        return self._reconnected_at is None or self._clock() - self._reconnected_at >= RECONNECT_INTERVAL_S

    def reconnected(self):
        self._reconnected_at = self._clock()

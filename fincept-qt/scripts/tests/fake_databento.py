"""A Databento client without network or package: tables of contracts, bars and quotes that answer
timeseries.get_range as the service does (time range on the record's stamp, end exclusive)."""
import tempfile
from unittest import mock

import pandas as pd

import databento_provider

OPRA = "OPRA.PILLAR"
GLBX = "GLBX.MDP3"


def occ(symbol, expiry, side, strike):
    """OSI symbol: "SPY   261229C00600000"."""
    return f"{symbol:<6}{expiry[2:4]}{expiry[5:7]}{expiry[8:]}{side}{int(round(strike * 1000)):08d}"


class Reply:
    def __init__(self, frame):
        self.frame = frame

    def to_df(self):
        return self.frame


class FakeDatabento:
    """`end` is where everything published ends (UTC, ISO)."""

    def __init__(self, end):
        self.end = end
        self.contracts = {}  # (symbol, day) -> [(expiry, side, strike)]
        self.closes = {}  # (symbol, day) -> [(venue's close, volume), ...]
        self.interest = {}  # (raw symbol, day) -> open interest
        self.quotes = {}  # (raw symbol, day) -> [(New York "HH:MM", bid, ask), ...]
        self.futures = {}  # (continuous symbol, day) -> (raw symbol, close)
        self.equity_dataset = "DBEQ.BASIC"
        self.refuses = set()  # schemas or datasets the key has no access to
        self.asked = []
        self.metadata = self
        self.timeseries = self

    def get_dataset_range(self, dataset):
        return {"start": "2013-04-01T00:00:00.000000000Z", "end": self.end + ".000000000Z"}

    def get_range(self, dataset, schema, symbols, stype_in, start, end):
        self.asked.append((dataset, schema, tuple(symbols), start))
        if schema in self.refuses or dataset in self.refuses:
            raise RuntimeError(f"403 no access to {dataset} {schema}")
        first, last = pd.Timestamp(start, tz="UTC"), pd.Timestamp(end, tz="UTC")
        rows = []

        def add(at, symbol, **fields):
            if first <= at < last:
                rows.append({"ts": at, "symbol": symbol, **fields})

        def midnight(day):
            return pd.Timestamp(day, tz="UTC")

        if dataset == GLBX:
            for (symbol, day), (raw, close) in self.futures.items():
                if symbol in symbols:
                    fields = {"raw_symbol": raw} if schema == "definition" else {"close": close, "volume": 5}
                    add(midnight(day), symbol, instrument_id=sum(map(ord, raw)), **fields)
        elif schema == "definition":
            for (symbol, day), listed in self.contracts.items():
                for i, (expiry, side, strike) in enumerate(listed if f"{symbol}.OPT" in symbols else ()):
                    raw = occ(symbol, expiry, side, strike)
                    add(midnight(day), raw, raw_symbol=raw, instrument_class=side, strike_price=strike,
                        expiration=midnight(expiry), underlying=symbol, instrument_id=i + 1)
        elif schema == "statistics":
            for (raw, day), oi in self.interest.items():
                if raw in symbols:
                    add(midnight(day), raw, stat_type=9, quantity=oi)
        elif schema == "cbbo-1m":
            for (raw, day), records in self.quotes.items():
                for clock, bid, ask in records if raw in symbols else ():
                    at = pd.Timestamp(f"{day} {clock}", tz="America/New_York").tz_convert("UTC")
                    add(at, raw, bid_px_00=bid, ask_px_00=ask)
        elif schema == "ohlcv-1d" and dataset in (OPRA, self.equity_dataset):
            for (symbol, day), venues in self.closes.items():
                for close, volume in venues if symbol in symbols else ():
                    add(midnight(day), symbol, open=close - 1, high=close + volume, low=close - volume, close=close,
                        volume=volume)
        frame = pd.DataFrame(rows)
        return Reply(frame.set_index("ts").sort_index(kind="stable") if rows else frame)


def connect(test, market):
    """Every DatabentoProvider made during `test` talks to `market` and caches in a temporary folder."""
    folder = tempfile.TemporaryDirectory()
    test.addCleanup(folder.cleanup)

    def init(provider, api_key):
        provider._range_cache = {}
        provider.client = market

    cls = databento_provider.DatabentoProvider
    for patch in (mock.patch.object(cls, "__init__", init),
                  mock.patch.object(cls, "_cache_dir", lambda provider: folder.name)):
        patch.start()
        test.addCleanup(patch.stop)
    return cls("db-test")

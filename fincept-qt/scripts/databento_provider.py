"""
Databento Market Data Provider
===============================
Institutional-grade market data fetching for Surface Analytics.
Provides options chains, historical bars, and volatility surface data.

Based on Databento Python SDK documentation:
- https://databento.com/docs
- https://pypi.org/project/databento/

NOTE: Databento is a paid service - be mindful of API usage costs.
"""

import sys
import hashlib
import json
import time
from datetime import datetime, timedelta
from typing import Dict, List, Optional, Any
import math
import os

try:
    import fincept_json  # NaN/Infinity-safe JSON boundary shared by the app's scripts
except ImportError:  # imported from a directory that does not put scripts/ on sys.path
    sys.path.append(os.path.dirname(os.path.abspath(__file__)))
    import fincept_json

# Check for databento package
DATABENTO_AVAILABLE = False
DATABENTO_ERROR = None
try:
    import databento as db
    DATABENTO_AVAILABLE = True
except ImportError as e:
    DATABENTO_ERROR = str(e)

try:
    import pandas as pd
    PANDAS_AVAILABLE = True
except ImportError:
    PANDAS_AVAILABLE = False

try:
    import numpy as np
    NUMPY_AVAILABLE = True
except ImportError:
    NUMPY_AVAILABLE = False

try:
    from scipy.stats import norm as scipy_norm
    from scipy.optimize import brentq
    SCIPY_AVAILABLE = True
except ImportError:
    SCIPY_AVAILABLE = False


# ── Black-Scholes helpers for IV and Greeks ─────────────────────────────────
def _bs_price(S, K, T, r, sigma, is_call=True):
    """Black-Scholes option price"""
    if T <= 0 or sigma <= 0 or S <= 0 or K <= 0:
        return 0.0
    d1 = (math.log(S / K) + (r + 0.5 * sigma ** 2) * T) / (sigma * math.sqrt(T))
    d2 = d1 - sigma * math.sqrt(T)
    if SCIPY_AVAILABLE:
        N = scipy_norm.cdf
    else:
        N = lambda x: 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))
    if is_call:
        return S * N(d1) - K * math.exp(-r * T) * N(d2)
    else:
        return K * math.exp(-r * T) * N(-d2) - S * N(-d1)


def _implied_vol(price, S, K, T, r, is_call=True):
    """Compute implied volatility using Brent's method or bisection"""
    if price <= 0 or T <= 0 or S <= 0 or K <= 0:
        return 0.0
    intrinsic = max(0, (S - K) if is_call else (K - S))
    if price < intrinsic + 0.001:
        return 0.0
    try:
        if SCIPY_AVAILABLE:
            iv = brentq(lambda sig: _bs_price(S, K, T, r, sig, is_call) - price,
                        0.001, 5.0, xtol=1e-6, maxiter=100)
            return iv
        else:
            # Bisection fallback
            lo, hi = 0.001, 5.0
            for _ in range(80):
                mid = (lo + hi) / 2
                p = _bs_price(S, K, T, r, mid, is_call)
                if p < price:
                    lo = mid
                else:
                    hi = mid
            return (lo + hi) / 2
    except Exception:
        return 0.0


def _bs_greeks(S, K, T, r, sigma, is_call=True):
    """Compute Black-Scholes Greeks"""
    if T <= 0 or sigma <= 0 or S <= 0 or K <= 0:
        return {"delta": 0.0, "gamma": 0.0, "vega": 0.0, "theta": 0.0}
    sqrt_T = math.sqrt(T)
    d1 = (math.log(S / K) + (r + 0.5 * sigma ** 2) * T) / (sigma * sqrt_T)
    d2 = d1 - sigma * sqrt_T
    if SCIPY_AVAILABLE:
        N = scipy_norm.cdf
        n = scipy_norm.pdf
    else:
        N = lambda x: 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))
        n = lambda x: math.exp(-0.5 * x * x) / math.sqrt(2.0 * math.pi)

    gamma = n(d1) / (S * sigma * sqrt_T)
    vega = S * n(d1) * sqrt_T / 100.0  # per 1% move

    if is_call:
        delta = N(d1)
        theta = (-(S * n(d1) * sigma) / (2 * sqrt_T)
                 - r * K * math.exp(-r * T) * N(d2)) / 365.0
    else:
        delta = N(d1) - 1.0
        theta = (-(S * n(d1) * sigma) / (2 * sqrt_T)
                 + r * K * math.exp(-r * T) * N(-d2)) / 365.0

    return {"delta": delta, "gamma": gamma, "vega": vega, "theta": theta}


class DatabentoProvider:
    """
    Databento API wrapper for Surface Analytics.

    Provides:
    - Options chain data for volatility surfaces
    - Historical OHLCV for correlations and PCA
    - Instrument definitions with strikes/expirations
    """

    # Dataset identifiers - Use strings directly
    OPRA_DATASET = "OPRA.PILLAR"  # US equity options (paid)
    XNAS_DATASET = "XNAS.ITCH"    # NASDAQ equities (paid)
    GLBX_DATASET = "GLBX.MDP3"    # CME futures (paid)
    DBEQ_DATASET = "DBEQ.BASIC"   # Free sample equity data

    def __init__(self, api_key: str):
        """Initialize Databento client"""
        if not DATABENTO_AVAILABLE:
            raise ImportError(
                f"databento package not available: {DATABENTO_ERROR}. "
                "Run: pip install databento"
            )

        if not api_key:
            raise ValueError("API key is required")

        # Allow keys that might not start with 'db-' in case format changes
        if not api_key.strip():
            raise ValueError("API key cannot be empty")

        self.api_key = api_key.strip()
        # Per-dataset available end timestamp cache. Populated lazily via
        # _available_end(); used to clamp user-supplied end dates so the
        # API never sees a window that runs past the dataset's edge.
        self._range_cache = {}
        try:
            self.client = db.Historical(key=self.api_key)
        except Exception as e:
            raise ValueError(f"Failed to initialize Databento client: {e}")

    def test_connection(self) -> Dict[str, Any]:
        """Test API connection and verify key validity by listing datasets"""
        try:
            # Actually call the API to validate the key — list_datasets is free
            datasets = self.client.metadata.list_datasets()
            return {
                "error": False,
                "message": f"API key valid — {len(datasets)} datasets available",
                # Only the "db-" family marker — this JSON is shown verbatim in the
                # "View raw response" modal, so don't print more of the secret than that.
                "key_prefix": self.api_key[:3] + "..." if len(self.api_key) > 8 else "***",
                "datasets": [str(d) for d in datasets[:10]],
                "timestamp": int(datetime.now().timestamp())
            }
        except Exception as e:
            error_msg = str(e)
            if "401" in error_msg or "auth" in error_msg.lower() or "unauthorized" in error_msg.lower():
                error_msg = (
                    "Authentication failed. Your API key may be invalid or expired. "
                    "Verify at https://databento.com/portal/api-keys"
                )
            return {
                "error": True,
                "message": f"Connection test failed: {error_msg}",
                "timestamp": int(datetime.now().timestamp())
            }

    def get_historical_ohlcv(
        self,
        symbols: List[str],
        days: int = 30,
        dataset: str = None,
        schema: str = "ohlcv-1d",
        end: str = None,
    ) -> Dict[str, Any]:
        """
        Fetch historical OHLCV bars for symbols.
        Uses DBEQ.BASIC (free sample) first, falls back to XNAS.ITCH if available.

        Args:
            symbols: List of ticker symbols (e.g., ['SPY', 'AAPL'])
            days: Number of days of history
            dataset: Override dataset (default: tries free DBEQ.BASIC first)
            schema: OHLCV schema (ohlcv-1d, ohlcv-1h, ohlcv-1m, ohlcv-1s, ohlcv-eod)
            end: Last day wanted, YYYY-MM-DD (default: the latest there is)

        Returns:
            Dict with OHLCV data per symbol
        """
        # Validate schema
        valid_schemas = ['ohlcv-1d', 'ohlcv-1h', 'ohlcv-1m', 'ohlcv-1s', 'ohlcv-eod']
        if schema not in valid_schemas:
            return {
                "error": True,
                "message": f"Invalid schema '{schema}'. Valid options: {', '.join(valid_schemas)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

        try:
            end_date = datetime.now()
            if end:
                end_date = min(end_date, datetime.strptime(end, "%Y-%m-%d") + timedelta(days=1))
            start_date = end_date - timedelta(days=days)

            # For high-frequency schemas, limit the time range to avoid excessive costs
            if schema == 'ohlcv-1s' and days > 5:
                start_date = end_date - timedelta(days=5)
                days = 5
            elif schema == 'ohlcv-1m' and days > 30:
                start_date = end_date - timedelta(days=30)
                days = 30
            elif schema == 'ohlcv-1h' and days > 90:
                start_date = end_date - timedelta(days=90)
                days = 90

            # Try different datasets based on availability
            datasets_to_try = [dataset] if dataset else [self.DBEQ_DATASET, self.XNAS_DATASET]
            last_error = None

            for ds in datasets_to_try:
                if not ds:
                    continue
                try:
                    first, last = self._clamp_window(ds, start_date, end_date, schema=schema)
                    data = self.client.timeseries.get_range(
                        dataset=ds,
                        symbols=symbols,
                        schema=schema,
                        stype_in="raw_symbol",
                        start=first.strftime("%Y-%m-%d"),
                        end=last.strftime("%Y-%m-%d"),
                    )

                    if PANDAS_AVAILABLE:
                        df = self._one_bar_per_time(data.to_df())
                        if df.empty:
                            continue

                        # Process and group by symbol
                        result = {}
                        for sym in symbols:
                            if 'symbol' in df.columns:
                                sym_df = df[df['symbol'] == sym]
                            else:
                                sym_df = df

                            # Convert DataFrame to records
                            records = []
                            for _, row in sym_df.iterrows():
                                record = {
                                    "date": str(row.name) if hasattr(row, 'name') else str(row.get('ts_event', '')),
                                    "open": float(row.get('open', 0)) / 1e9 if row.get('open', 0) > 1e6 else float(row.get('open', 0)),
                                    "high": float(row.get('high', 0)) / 1e9 if row.get('high', 0) > 1e6 else float(row.get('high', 0)),
                                    "low": float(row.get('low', 0)) / 1e9 if row.get('low', 0) > 1e6 else float(row.get('low', 0)),
                                    "close": float(row.get('close', 0)) / 1e9 if row.get('close', 0) > 1e6 else float(row.get('close', 0)),
                                    "volume": int(row.get('volume', 0)),
                                }
                                records.append(record)

                            if records:
                                result[sym] = records

                        if result:
                            return {
                                "error": False,
                                "symbols": symbols,
                                "days": days,
                                "schema": schema,
                                "dataset_used": ds,
                                "records": sum(len(v) for v in result.values()),
                                "data": result,
                                "timestamp": int(datetime.now().timestamp())
                            }
                    else:
                        # Fallback without pandas
                        result = {sym: [] for sym in symbols}
                        for row in data:
                            sym = getattr(row, 'symbol', symbols[0] if symbols else 'UNKNOWN')
                            # Handle fixed-point prices (divide by 1e9 if large)
                            open_val = getattr(row, 'open', 0)
                            high_val = getattr(row, 'high', 0)
                            low_val = getattr(row, 'low', 0)
                            close_val = getattr(row, 'close', 0)

                            record = {
                                "ts_event": str(getattr(row, 'ts_event', 0)),
                                "open": open_val / 1e9 if open_val > 1e6 else open_val,
                                "high": high_val / 1e9 if high_val > 1e6 else high_val,
                                "low": low_val / 1e9 if low_val > 1e6 else low_val,
                                "close": close_val / 1e9 if close_val > 1e6 else close_val,
                                "volume": getattr(row, 'volume', 0),
                            }
                            if sym in result:
                                result[sym].append(record)

                        if any(result.values()):
                            return {
                                "error": False,
                                "symbols": symbols,
                                "days": days,
                                "schema": schema,
                                "dataset_used": ds,
                                "data": result,
                                "timestamp": int(datetime.now().timestamp())
                            }

                except Exception as e:
                    last_error = str(e)
                    continue

            return {
                "error": True,
                "message": f"Failed to fetch data from any dataset. Last error: {last_error}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch historical OHLCV: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    @staticmethod
    def _one_bar_per_time(df):
        """Equity bars come once per venue: one per symbol and time instead, with the open and close
        of the venue that traded most, and the extremes and the volume of all of them."""
        if df.empty or "symbol" not in df.columns or "volume" not in df.columns:
            return df
        flat = df.rename_axis("_time").reset_index().sort_values("volume", kind="stable")
        return flat.groupby(["_time", "symbol"]).agg(
            {"open": "last", "high": "max", "low": "min", "close": "last", "volume": "sum"}).reset_index("symbol")

    def _parse_iso(self, s: str) -> Optional[datetime]:
        """
        Parse a Databento ISO string. The API returns 9-digit nanosecond
        precision (e.g. '2026-04-27T13:30:00.000000000Z') which Python's
        strptime cannot handle directly — %f tops out at microseconds. We
        peel the fractional + zone suffix and parse the leading 19 chars.
        """
        if not s:
            return None
        try:
            return datetime.strptime(str(s)[:19], "%Y-%m-%dT%H:%M:%S")
        except (ValueError, TypeError):
            return None

    def _available_end(self, dataset: str, schema: Optional[str] = None) -> Optional[datetime]:
        """
        Return the dataset's most-recent available end as a UTC datetime.
        Cached for the life of the provider instance.

        Databento publishes data with multi-hour-to-multi-day lag depending
        on schema; "today midnight" is almost always *after* the available
        end and yields a `data_end_after_available_end` 422. Callers must
        clamp their end-of-window to this value.

        When `schema` is given, returns the per-schema end (e.g. ohlcv-1d
        often lags definitions by 2-3 days). Otherwise returns the dataset
        envelope's end.

        NOTE: the Databento SDK returns a *dict*, not an object, so we use
        subscript access not getattr.
        """
        cache_key = f"{dataset}:{schema or '*'}"
        if cache_key in self._range_cache:
            return self._range_cache[cache_key]
        try:
            r = self.client.metadata.get_dataset_range(dataset=dataset)
            # SDK returns dict: {"start": "...", "end": "...", "schema": {...}}
            end_str = ""
            if isinstance(r, dict):
                if schema and isinstance(r.get("schema"), dict):
                    sch = r["schema"].get(schema)
                    if isinstance(sch, dict):
                        end_str = sch.get("end") or ""
                if not end_str:
                    end_str = r.get("end") or ""
            else:
                # Object-style fallback (older SDK shape)
                end_str = str(getattr(r, "end", "")) or ""
            parsed = self._parse_iso(end_str)
            self._range_cache[cache_key] = parsed
            return parsed
        except Exception:
            self._range_cache[cache_key] = None
            return None

    def _cache_dir(self) -> str:
        """
        Disk cache for expensive Databento responses (definitions, OHLCV) in
        the edition's cache folder (fincept_paths): it persists across app
        sessions; each entry is used only while younger than its max age.
        """
        import fincept_paths
        try:
            return str(fincept_paths.cache_dir("databento"))
        except OSError:
            # Not creatable: loads find nothing and saves fail silently, as before.
            return os.path.join(str(fincept_paths.data_root()), "cache", "scripts", "databento")

    def _cache_load(self, key: str, max_age_seconds: int = 6 * 3600):
        """Load a cached JSON blob if it exists and is younger than max_age."""
        path = os.path.join(self._cache_dir(), key + ".json")
        if not os.path.exists(path):
            return None
        try:
            age = time.time() - os.path.getmtime(path)
            if age > max_age_seconds:
                return None
            with open(path, "r", encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return None

    def _cache_save(self, key: str, value) -> None:
        """Persist a JSON-serialisable blob to the cache. Failures are silent."""
        path = os.path.join(self._cache_dir(), key + ".json")
        try:
            with open(path, "w", encoding="utf-8") as f:
                json.dump(value, f)
        except (OSError, TypeError):
            pass

    def _clamp_window(self, dataset: str, start: datetime, end: datetime,
                      schema: Optional[str] = None) -> tuple:
        """
        Clamp [start, end] so end is never beyond the dataset's available end.
        If the resulting window is empty, walk start back enough days to make
        a 24h window valid against the cap.
        """
        cap = self._available_end(dataset, schema)
        if cap is None:
            # Metadata lookup failed — defensive: cap to "yesterday" since
            # Databento data is never published instantaneously.
            cap = datetime.utcnow() - timedelta(days=1)
        if end > cap:
            end = cap
        if start >= end:
            start = end - timedelta(days=1)
        return start, end

    # ========================================================================
    # One finished session: prices of the option, the underlying and the future
    # that are compared with each other must be from the same moment.
    # ========================================================================

    # Weekdays tried, newest first, when the last ones were holidays.
    _SESSION_TRIES = 5

    def session_days(self, dataset: str, date: Optional[str] = None) -> List[str]:
        """The weekdays that may be the last finished session (up to `date` when given), newest
        first. Daily bars are UTC days: a day is finished when the bars run to its end."""
        end = self._available_end(dataset, "ohlcv-1d") or datetime.utcnow()
        day = end.date() - timedelta(days=1)
        if date:
            day = min(day, datetime.strptime(date, "%Y-%m-%d").date())
        days: List[str] = []
        while len(days) < self._SESSION_TRIES:
            if day.weekday() < 5:
                days.append(day.isoformat())
            day -= timedelta(days=1)
        return days

    def session_definitions(self, symbol: str, date: Optional[str] = None) -> Dict[str, Any]:
        """Option definitions of the last finished session up to `date` (cached 24h on disk); its
        day is in "date". A holiday has none: then the day before it. An error is returned as is."""
        defs: Dict[str, Any] = {}
        for day in self.session_days(self.OPRA_DATASET, date):
            defs = self.get_options_definitions(symbol, day)
            if defs.get("error") or defs.get("data"):
                break
        return defs

    def daily_bars(self, dataset: str, symbols: List[str], day: str,
                   stype_in: str = "raw_symbol") -> Dict[str, Dict[str, Any]]:
        """{symbol: {"close", "volume", "day"}} of one day; a symbol that did not trade is missing.

        There is one bar per venue: the close is that of the venue that traded most, the volume that
        of all of them. Empty when the dataset does not reach `day` yet. Raises when the request
        fails: that is not "no trades".
        """
        start = datetime.strptime(day, "%Y-%m-%d")
        first, last = self._clamp_window(dataset, start, start + timedelta(days=1), schema="ohlcv-1d")
        if first != start:
            return {}
        df = self.client.timeseries.get_range(
            dataset=dataset, schema="ohlcv-1d", symbols=symbols, stype_in=stype_in,
            start=first.strftime("%Y-%m-%dT%H:%M:%S"), end=last.strftime("%Y-%m-%dT%H:%M:%S"),
        ).to_df()
        bars: Dict[str, Dict[str, Any]] = {}
        if df.empty or "symbol" not in df.columns:
            return bars
        for sym, grp in df.groupby("symbol"):
            most = grp.sort_values("volume", ascending=False).iloc[0]
            close = float(most["close"])
            if close > 0:  # also false for NaN
                bars[str(sym)] = {"close": close, "volume": int(grp["volume"].sum()),
                                  "day": most.name.date().isoformat()}
        return bars

    def underlying_close(self, symbol: str, day: str) -> float:
        """Close of a stock or ETF on `day`; 0.0 when the key's equity datasets do not have it.
        Never another day's: with option prices of `day` it would put every volatility off."""
        for dataset in (self.DBEQ_DATASET, self.XNAS_DATASET):
            try:
                bar = self.daily_bars(dataset, [symbol], day).get(symbol)
            except Exception as exc:  # no access to this dataset: the other one may have it
                sys.stderr.write(f"[databento] no {symbol} close from {dataset}: {type(exc).__name__}\n")
                continue
            if bar:
                return bar["close"]
        return 0.0

    def closing_quotes(self, symbols: List[str], day: str) -> Dict[str, Any]:
        """The market of each option at the end of `day`: {"time": "16:00", "quotes": {symbol: [bid, ask]}}.

        The last consolidated quote (cbbo-1m) of the final quarter of an hour, New York time; on a
        short day trading ends at 13:00. A one-sided or crossed market is left out.
        """
        for hour in (16, 13):
            end = pd.Timestamp(day, tz="America/New_York") + pd.Timedelta(hours=hour)
            # A record is stamped with the end of its minute, and the end of a request is exclusive.
            window = [t.tz_convert("UTC").strftime("%Y-%m-%dT%H:%M:%S")
                      for t in (end - pd.Timedelta(minutes=14), end + pd.Timedelta(minutes=1))]
            df = self.client.timeseries.get_range(
                dataset=self.OPRA_DATASET, schema="cbbo-1m", symbols=symbols, stype_in="raw_symbol",
                start=window[0], end=window[1],
            ).to_df()
            if df.empty or "symbol" not in df.columns:
                continue
            last = df.groupby("symbol").tail(1)
            quotes = {str(s): [float(b), float(a)]
                      for s, b, a in zip(last["symbol"], last["bid_px_00"], last["ask_px_00"])
                      if b > 0 and a >= b}
            if quotes:
                return {"time": f"{hour}:00", "quotes": quotes}
        return {"time": "16:00", "quotes": {}}

    def request_key(self, kind: str, day: str, symbols: List[str]) -> str:
        """Cache name of a request: the same day and exactly the same contracts."""
        digest = hashlib.sha1("\n".join(sorted(symbols)).encode("utf-8")).hexdigest()[:16]
        return f"{kind}_{self.OPRA_DATASET.replace('.', '_')}_{day}_{digest}"

    def get_options_definitions(
        self,
        symbol: str,
        date: str = None,
    ) -> Dict[str, Any]:
        """
        Fetch options instrument definitions for a given underlying.
        NOTE: Requires OPRA.PILLAR access (paid dataset).

        Args:
            symbol: Underlying symbol (e.g., 'SPY', 'AAPL')
            date: Date in YYYY-MM-DD format (default: yesterday)

        Returns:
            Dict with options definitions
        """
        try:
            if not date:
                date = (datetime.now() - timedelta(days=1)).strftime("%Y-%m-%d")

            # Definitions are stable for any past date — cache them aggressively.
            # First fetch for SPY takes ~40s (12k rows); subsequent fetches for
            # the same (symbol, date) hit the disk cache in <100ms.
            cache_key = f"defs_{self.OPRA_DATASET.replace('.', '_')}_{symbol}_{date}"
            cached = self._cache_load(cache_key, max_age_seconds=24 * 3600)
            if cached is not None:
                return cached

            target_date = datetime.strptime(date, "%Y-%m-%d")
            window_start, window_end = self._clamp_window(
                self.OPRA_DATASET,
                target_date,
                target_date + timedelta(days=1),
                schema="definition",
            )

            # Fetch option definitions using parent symbology
            data = self.client.timeseries.get_range(
                dataset=self.OPRA_DATASET,
                schema="definition",
                symbols=[f"{symbol}.OPT"],
                stype_in="parent",
                start=window_start.strftime("%Y-%m-%dT%H:%M:%S"),
                end=window_end.strftime("%Y-%m-%dT%H:%M:%S"),
            )

            # Vectorised processing via pandas — ~5x faster than the row-by-row
            # Python loop on 12k+ rows. Falls back to iteration if pandas is
            # unavailable.
            options = []
            if PANDAS_AVAILABLE:
                df = data.to_df()
                if not df.empty:
                    # Dedup by raw_symbol — OPRA fans out one row per venue.
                    if 'raw_symbol' in df.columns:
                        df = df.drop_duplicates(subset=['raw_symbol'])
                    # Normalise fixed-point strike (1e9 scale).
                    if 'strike_price' in df.columns:
                        df['_strike'] = df['strike_price'].apply(
                            lambda v: v / 1e9 if v and v > 1e6 else v)
                    else:
                        df['_strike'] = 0.0
                    cols = {
                        'ts_recv': df.get('ts_recv', ''),
                        'raw_symbol': df.get('raw_symbol', ''),
                        'expiration': df.get('expiration', 0),
                        'instrument_class': df.get('instrument_class', ''),
                        'underlying': df.get('underlying', ''),
                        'instrument_id': df.get('instrument_id', 0),
                    }
                    for i in range(len(df)):
                        options.append({
                            "ts_recv": str(cols['ts_recv'].iloc[i]) if hasattr(cols['ts_recv'], 'iloc') else "",
                            "raw_symbol": str(cols['raw_symbol'].iloc[i]) if hasattr(cols['raw_symbol'], 'iloc') else "",
                            "expiration": str(cols['expiration'].iloc[i]) if hasattr(cols['expiration'], 'iloc') else "0",
                            "instrument_class": str(cols['instrument_class'].iloc[i]) if hasattr(cols['instrument_class'], 'iloc') else "",
                            "strike_price": float(df['_strike'].iloc[i]),
                            "underlying": str(cols['underlying'].iloc[i]) if hasattr(cols['underlying'], 'iloc') else "",
                            "instrument_id": int(cols['instrument_id'].iloc[i]) if hasattr(cols['instrument_id'], 'iloc') else 0,
                        })
            else:
                for row in data:
                    strike_raw = getattr(row, 'strike_price', 0)
                    strike = strike_raw / 1e9 if strike_raw > 1e6 else strike_raw
                    options.append({
                        "ts_recv": str(getattr(row, 'ts_recv', 0)),
                        "raw_symbol": str(getattr(row, 'raw_symbol', '')),
                        "expiration": str(getattr(row, 'expiration', 0)),
                        "instrument_class": str(getattr(row, 'instrument_class', '')),
                        "strike_price": strike,
                        "underlying": str(getattr(row, 'underlying', '')),
                        "instrument_id": int(getattr(row, 'instrument_id', 0)),
                    })

            result = {
                "error": False,
                "symbol": symbol,
                "date": date,
                "dataset": self.OPRA_DATASET,
                "records": len(options),
                "data": options,
                "timestamp": int(datetime.now().timestamp())
            }
            self._cache_save(cache_key, result)
            return result

        except Exception as e:
            error_msg = str(e)
            # Provide helpful error messages
            if "401" in error_msg or "auth" in error_msg.lower() or "unauthorized" in error_msg.lower():
                error_msg = (
                    "Authentication failed. Your API key may be invalid or expired. "
                    "Please verify your key at https://databento.com/portal/api-keys. "
                    f"Original error: {error_msg}"
                )
            elif "403" in error_msg or "forbidden" in error_msg.lower():
                error_msg = (
                    f"Access denied. Your API key may not have access to {self.OPRA_DATASET} dataset. "
                    "OPRA options data requires a paid subscription. "
                    f"Original error: {error_msg}"
                )
            elif "404" in error_msg or "not found" in error_msg.lower():
                error_msg = (
                    f"Symbol '{symbol}' not found in {self.OPRA_DATASET} dataset. "
                    "Try a different symbol like 'SPY' or 'AAPL'. "
                    f"Original error: {error_msg}"
                )

            return {
                "error": True,
                "message": f"Failed to fetch options definitions: {error_msg}",
                "symbol": symbol,
                "date": date,
                "timestamp": int(datetime.now().timestamp())
            }

    def resolve_symbols(
        self,
        symbols: List[str],
        dataset: str = None,
        stype_in: str = "raw_symbol",
        stype_out: str = "instrument_id",
        start_date: str = None,
        end_date: str = None,
    ) -> Dict[str, Any]:
        """
        Resolve/validate symbols using Databento symbology API.
        Useful for searching and validating symbols before queries.

        Args:
            symbols: List of symbols to resolve
            dataset: Dataset to resolve against (default: XNAS.ITCH)
            stype_in: Input symbol type (raw_symbol, parent, smart, figi, isin, etc.)
            stype_out: Output symbol type
            start_date: Start date for resolution
            end_date: End date for resolution

        Returns:
            Dict with resolved symbol mappings
        """
        try:
            if not start_date:
                start_date = (datetime.now() - timedelta(days=1)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            ds = dataset or self.XNAS_DATASET

            result = self.client.symbology.resolve(
                dataset=ds,
                symbols=symbols,
                stype_in=stype_in,
                stype_out=stype_out,
                start_date=start_date,
                end_date=end_date,
            )

            # Process the symbology result
            mappings = []
            if hasattr(result, 'mappings'):
                for mapping in result.mappings:
                    mappings.append({
                        "raw_symbol": str(getattr(mapping, 'raw_symbol', '')),
                        "instrument_id": str(getattr(mapping, 'instrument_id', '')),
                        "start_date": str(getattr(mapping, 'start_date', '')),
                        "end_date": str(getattr(mapping, 'end_date', '')),
                    })

            return {
                "error": False,
                "symbols": symbols,
                "dataset": ds,
                "stype_in": stype_in,
                "stype_out": stype_out,
                "mappings": mappings,
                "count": len(mappings),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to resolve symbols: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def list_datasets(self) -> Dict[str, Any]:
        """
        List all available datasets from Databento.

        Returns:
            Dict with available datasets and their info
        """
        try:
            datasets = self.client.metadata.list_datasets()

            dataset_list = []
            for ds in datasets:
                dataset_list.append({
                    "id": str(ds),
                    "name": str(ds),
                })

            return {
                "error": False,
                "datasets": dataset_list,
                "count": len(dataset_list),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to list datasets: {str(e)}",
                "timestamp": int(datetime.now().timestamp())
            }

    def get_dataset_info(self, dataset: str) -> Dict[str, Any]:
        """
        Get detailed info about a dataset including date range.

        Args:
            dataset: Dataset identifier (e.g., 'XNAS.ITCH')

        Returns:
            Dict with dataset information
        """
        try:
            # Get date range
            date_range = self.client.metadata.get_dataset_range(dataset=dataset)

            # Get available schemas
            schemas = self.client.metadata.list_schemas(dataset=dataset)
            schema_list = [str(s) for s in schemas] if schemas else []

            return {
                "error": False,
                "dataset": dataset,
                "start_date": str(date_range.start) if hasattr(date_range, 'start') else None,
                "end_date": str(date_range.end) if hasattr(date_range, 'end') else None,
                "schemas": schema_list,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get dataset info: {str(e)}",
                "dataset": dataset,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_cost_estimate(
        self,
        dataset: str,
        symbols: List[str],
        schema: str,
        start_date: str,
        end_date: str,
    ) -> Dict[str, Any]:
        """
        Estimate the cost of a query before executing it.

        Args:
            dataset: Dataset identifier
            symbols: List of symbols
            schema: Data schema (e.g., 'ohlcv-1d', 'trades', 'mbp-1')
            start_date: Start date (YYYY-MM-DD)
            end_date: End date (YYYY-MM-DD)

        Returns:
            Dict with cost estimate and record count
        """
        try:
            # Get record count
            record_count = self.client.metadata.get_record_count(
                dataset=dataset,
                symbols=symbols,
                schema=schema,
                start=start_date,
                end=end_date,
            )

            # Get cost estimate
            cost = self.client.metadata.get_cost(
                dataset=dataset,
                symbols=symbols,
                schema=schema,
                start=start_date,
                end=end_date,
            )

            return {
                "error": False,
                "dataset": dataset,
                "symbols": symbols,
                "schema": schema,
                "start_date": start_date,
                "end_date": end_date,
                "record_count": int(record_count) if record_count else 0,
                "cost_usd": float(cost) if cost else 0.0,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get cost estimate: {str(e)}",
                "dataset": dataset,
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def list_schemas(self, dataset: str = None) -> Dict[str, Any]:
        """
        List available schemas for a dataset.

        Args:
            dataset: Dataset identifier (optional, defaults to XNAS.ITCH)

        Returns:
            Dict with available schemas
        """
        try:
            ds = dataset or self.XNAS_DATASET
            schemas = self.client.metadata.list_schemas(dataset=ds)

            schema_list = []
            for schema in schemas:
                schema_list.append({
                    "id": str(schema),
                    "name": str(schema),
                })

            return {
                "error": False,
                "dataset": ds,
                "schemas": schema_list,
                "count": len(schema_list),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to list schemas: {str(e)}",
                "dataset": dataset,
                "timestamp": int(datetime.now().timestamp())
            }

    def list_publishers(self, dataset: Optional[str] = None) -> Dict[str, Any]:
        """
        List all publishers (venues) — optionally filtered to one dataset.
        Used by the Surface Analytics control panel to populate the OPRA-venue
        multi-select for option-surface fetches.
        """
        try:
            publishers = self.client.metadata.list_publishers()
            rows = []
            for p in publishers:
                row = {
                    "publisher_id": getattr(p, "publisher_id", None),
                    "dataset": getattr(p, "dataset", None),
                    "venue": getattr(p, "venue", None),
                    "description": getattr(p, "description", None),
                }
                # Some SDK versions return dicts instead of objects
                if all(v is None for v in row.values()) and isinstance(p, dict):
                    row = {k: p.get(k) for k in row}
                if dataset and row.get("dataset") != dataset:
                    continue
                rows.append(row)
            return {
                "error": False,
                "dataset": dataset,
                "publishers": rows,
                "count": len(rows),
                "timestamp": int(datetime.now().timestamp())
            }
        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to list publishers: {str(e)}",
                "dataset": dataset,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_dataset_range(self, dataset: str) -> Dict[str, Any]:
        """
        Return per-schema available date range for a dataset. Surface Analytics
        uses this to set sensible default start/end dates in date-edits.
        """
        try:
            r = self.client.metadata.get_dataset_range(dataset=dataset)
            schema_ranges = {}
            schemas = getattr(r, "schema", None)
            if isinstance(schemas, dict):
                for schema_name, rng in schemas.items():
                    if isinstance(rng, dict):
                        schema_ranges[str(schema_name)] = {
                            "start": str(rng.get("start")) if rng.get("start") else None,
                            "end": str(rng.get("end")) if rng.get("end") else None,
                        }
                    else:
                        schema_ranges[str(schema_name)] = {
                            "start": str(getattr(rng, "start", None)),
                            "end": str(getattr(rng, "end", None)),
                        }
            return {
                "error": False,
                "dataset": dataset,
                "start": str(getattr(r, "start", None)),
                "end": str(getattr(r, "end", None)),
                "schemas": schema_ranges,
                "timestamp": int(datetime.now().timestamp())
            }
        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get dataset range: {str(e)}",
                "dataset": dataset,
                "timestamp": int(datetime.now().timestamp())
            }

    def symbol_search(
        self,
        query: str,
        dataset: Optional[str] = None,
        limit: int = 50,
    ) -> Dict[str, Any]:
        """
        Search for raw_symbols whose prefix matches `query` against a dataset's
        instrument definitions. Walks back up to 7 days to give the latest
        in-force universe. Used by the Surface Analytics asset-search field.
        """
        try:
            ds = dataset or self.XNAS_DATASET
            end = datetime.now()
            # Definitions for OPRA / GLBX are end-of-day — walk back enough days
            # to land on a populated session.
            start = end - timedelta(days=7)
            try:
                data = self.client.timeseries.get_range(
                    dataset=ds,
                    schema="definition",
                    start=start.strftime("%Y-%m-%dT00:00:00"),
                    end=end.strftime("%Y-%m-%dT00:00:00"),
                    limit=2000,
                )
            except Exception:
                # Fallback: if the user has only a search index, try resolving
                # the raw query directly.
                resolution = self.client.symbology.resolve(
                    dataset=ds,
                    symbols=[query],
                    stype_in="raw_symbol",
                    stype_out="instrument_id",
                    start_date=start.strftime("%Y-%m-%d"),
                    end_date=end.strftime("%Y-%m-%d"),
                )
                hits = []
                for sym, mappings in (resolution.get("result", {}) or {}).items():
                    if mappings:
                        hits.append({"raw_symbol": sym})
                return {
                    "error": False,
                    "query": query,
                    "dataset": ds,
                    "matches": hits[:limit],
                    "count": len(hits[:limit]),
                    "timestamp": int(datetime.now().timestamp())
                }

            seen = set()
            matches = []
            q_upper = query.upper().strip()
            for record in data:
                raw = getattr(record, "raw_symbol", None)
                if not raw:
                    continue
                rs = raw.strip()
                if rs in seen:
                    continue
                if q_upper and q_upper not in rs.upper():
                    continue
                seen.add(rs)
                matches.append({
                    "raw_symbol": rs,
                    "asset": getattr(record, "asset", None),
                    "underlying": getattr(record, "underlying", None),
                    "instrument_class": getattr(record, "instrument_class", None),
                    "exchange": getattr(record, "exchange", None),
                })
                if len(matches) >= limit:
                    break
            return {
                "error": False,
                "query": query,
                "dataset": ds,
                "matches": matches,
                "count": len(matches),
                "timestamp": int(datetime.now().timestamp())
            }
        except Exception as e:
            return {
                "error": True,
                "message": f"Symbol search failed: {str(e)}",
                "query": query,
                "dataset": dataset,
                "timestamp": int(datetime.now().timestamp())
            }

    # ========================================================================
    # Reference Data API (security_master, corporate_actions, adjustment_factors)
    # ========================================================================

    def get_security_master(
        self,
        symbols: List[str],
        dataset: str = None,
    ) -> Dict[str, Any]:
        """
        Get security master data (instrument metadata, fundamental info).
        Uses Reference API.

        Args:
            symbols: List of symbols to get metadata for
            dataset: Dataset identifier

        Returns:
            Dict with security master data
        """
        try:
            ds = dataset or self.XNAS_DATASET

            # Initialize Reference client
            ref_client = db.Reference(key=self.api_key)

            # Get security master data
            result = ref_client.security_master.get(
                dataset=ds,
                symbols=symbols,
            )

            # Process result
            securities = []
            if hasattr(result, '__iter__'):
                for sec in result:
                    securities.append({
                        "raw_symbol": str(getattr(sec, 'raw_symbol', '')),
                        "instrument_id": str(getattr(sec, 'instrument_id', '')),
                        "security_type": str(getattr(sec, 'security_type', '')),
                        "exchange": str(getattr(sec, 'exchange', '')),
                        "currency": str(getattr(sec, 'currency', '')),
                        "name": str(getattr(sec, 'name', '')),
                        "description": str(getattr(sec, 'description', '')),
                        "sector": str(getattr(sec, 'sector', '')),
                        "industry": str(getattr(sec, 'industry', '')),
                        "market_cap": float(getattr(sec, 'market_cap', 0)) if getattr(sec, 'market_cap', None) else None,
                        "shares_outstanding": int(getattr(sec, 'shares_outstanding', 0)) if getattr(sec, 'shares_outstanding', None) else None,
                    })

            return {
                "error": False,
                "symbols": symbols,
                "dataset": ds,
                "securities": securities,
                "count": len(securities),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get security master: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_corporate_actions(
        self,
        symbols: List[str],
        start_date: str = None,
        end_date: str = None,
        action_type: str = None,
    ) -> Dict[str, Any]:
        """
        Get corporate actions (dividends, splits, spinoffs, etc.).
        Uses Reference API.

        Args:
            symbols: List of symbols
            start_date: Start date (YYYY-MM-DD)
            end_date: End date (YYYY-MM-DD)
            action_type: Filter by type (dividend, split, spinoff, etc.)

        Returns:
            Dict with corporate actions data
        """
        try:
            if not start_date:
                start_date = (datetime.now() - timedelta(days=365)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            # Initialize Reference client
            ref_client = db.Reference(key=self.api_key)

            # Build request parameters
            params = {
                "symbols": symbols,
                "start_date": start_date,
                "end_date": end_date,
            }
            if action_type:
                params["action_type"] = action_type

            # Get corporate actions
            result = ref_client.corporate_actions.get(**params)

            # Process result
            actions = []
            if hasattr(result, '__iter__'):
                for action in result:
                    actions.append({
                        "raw_symbol": str(getattr(action, 'raw_symbol', '')),
                        "action_type": str(getattr(action, 'action_type', '')),
                        "ex_date": str(getattr(action, 'ex_date', '')),
                        "record_date": str(getattr(action, 'record_date', '')),
                        "payment_date": str(getattr(action, 'payment_date', '')),
                        "amount": float(getattr(action, 'amount', 0)) if getattr(action, 'amount', None) else None,
                        "ratio": str(getattr(action, 'ratio', '')) if getattr(action, 'ratio', None) else None,
                        "currency": str(getattr(action, 'currency', 'USD')),
                        "description": str(getattr(action, 'description', '')),
                    })

            return {
                "error": False,
                "symbols": symbols,
                "start_date": start_date,
                "end_date": end_date,
                "actions": actions,
                "count": len(actions),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get corporate actions: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_adjustment_factors(
        self,
        symbols: List[str],
        start_date: str = None,
        end_date: str = None,
    ) -> Dict[str, Any]:
        """
        Get adjustment factors for splits, dividends, etc.
        Used to adjust historical prices.

        Args:
            symbols: List of symbols
            start_date: Start date (YYYY-MM-DD)
            end_date: End date (YYYY-MM-DD)

        Returns:
            Dict with adjustment factors
        """
        try:
            if not start_date:
                start_date = (datetime.now() - timedelta(days=365 * 5)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            # Initialize Reference client
            ref_client = db.Reference(key=self.api_key)

            # Get adjustment factors
            result = ref_client.adjustment_factors.get(
                symbols=symbols,
                start_date=start_date,
                end_date=end_date,
            )

            # Process result
            factors = []
            if hasattr(result, '__iter__'):
                for factor in result:
                    factors.append({
                        "raw_symbol": str(getattr(factor, 'raw_symbol', '')),
                        "date": str(getattr(factor, 'date', '')),
                        "split_factor": float(getattr(factor, 'split_factor', 1.0)),
                        "dividend_factor": float(getattr(factor, 'dividend_factor', 1.0)),
                        "cumulative_factor": float(getattr(factor, 'cumulative_factor', 1.0)),
                    })

            return {
                "error": False,
                "symbols": symbols,
                "start_date": start_date,
                "end_date": end_date,
                "factors": factors,
                "count": len(factors),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get adjustment factors: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    # ========================================================================
    # Order Book Data API (MBO, MBP_1, MBP_10 schemas)
    # ========================================================================

    def get_order_book(
        self,
        symbols: List[str],
        dataset: str = None,
        schema: str = "mbp-1",
        start_time: str = None,
        duration_seconds: int = 60,
    ) -> Dict[str, Any]:
        """
        Get order book data (market-by-price or market-by-order).

        Schemas:
        - mbp-1: Top of book (best bid/ask)
        - mbp-10: 10 price levels
        - mbo: Full market-by-order (every order event)

        Args:
            symbols: List of symbols
            dataset: Dataset identifier (default: XNAS.ITCH)
            schema: Order book schema (mbp-1, mbp-10, mbo)
            start_time: Start datetime (ISO format, default: market open yesterday)
            duration_seconds: Duration in seconds (default: 60)

        Returns:
            Dict with order book data
        """
        try:
            ds = dataset or self.XNAS_DATASET

            # Validate schema
            valid_schemas = ['mbp-1', 'mbp-10', 'mbo', 'tbbo']
            if schema not in valid_schemas:
                return {
                    "error": True,
                    "message": f"Invalid schema '{schema}'. Valid options: {', '.join(valid_schemas)}",
                    "timestamp": int(datetime.now().timestamp())
                }

            # Default start time: yesterday market open
            if not start_time:
                yesterday = datetime.now() - timedelta(days=1)
                market_open = yesterday.replace(hour=9, minute=30, second=0, microsecond=0)
                start_time = market_open.strftime("%Y-%m-%dT%H:%M:%S")

            # Parse start time and calculate end time
            start_dt = datetime.fromisoformat(start_time.replace('Z', ''))
            end_dt = start_dt + timedelta(seconds=duration_seconds)

            # Fetch order book data
            data = self.client.timeseries.get_range(
                dataset=ds,
                schema=schema,
                symbols=symbols,
                stype_in="raw_symbol",
                start=start_dt.strftime("%Y-%m-%dT%H:%M:%S"),
                end=end_dt.strftime("%Y-%m-%dT%H:%M:%S"),
            )

            # Process order book data based on schema
            records = []
            for row in data:
                try:
                    record = {
                        "ts_event": str(getattr(row, 'ts_event', 0)),
                        "symbol": str(getattr(row, 'symbol', '')),
                        "action": str(getattr(row, 'action', '')),
                        "side": str(getattr(row, 'side', '')),
                    }

                    # Handle levels for MBP schemas
                    if hasattr(row, 'levels'):
                        levels = []
                        for level in getattr(row, 'levels', []):
                            bid_px = getattr(level, 'bid_px', 0)
                            ask_px = getattr(level, 'ask_px', 0)
                            bid_sz = getattr(level, 'bid_sz', 0)
                            ask_sz = getattr(level, 'ask_sz', 0)
                            bid_ct = getattr(level, 'bid_ct', 0)
                            ask_ct = getattr(level, 'ask_ct', 0)

                            # Handle fixed-point prices
                            levels.append({
                                "bid_px": bid_px / 1e9 if bid_px > 1e6 else bid_px,
                                "ask_px": ask_px / 1e9 if ask_px > 1e6 else ask_px,
                                "bid_sz": int(bid_sz),
                                "ask_sz": int(ask_sz),
                                "bid_ct": int(bid_ct),
                                "ask_ct": int(ask_ct),
                            })
                        record["levels"] = levels

                    # Handle MBO specific fields
                    if schema == 'mbo':
                        record["order_id"] = str(getattr(row, 'order_id', ''))
                        price = getattr(row, 'price', 0)
                        record["price"] = price / 1e9 if price > 1e6 else price
                        record["size"] = int(getattr(row, 'size', 0))

                    records.append(record)
                except Exception:
                    continue

            return {
                "error": False,
                "symbols": symbols,
                "dataset": ds,
                "schema": schema,
                "start_time": start_time,
                "duration_seconds": duration_seconds,
                "records": records,
                "count": len(records),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get order book: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_order_book_snapshot(
        self,
        symbols: List[str],
        dataset: str = None,
        levels: int = 10,
        snapshot_time: str = None,
    ) -> Dict[str, Any]:
        """
        Get order book snapshot at a specific point in time.
        Uses MBP-10 schema and aggregates to show book state.

        Args:
            symbols: List of symbols
            dataset: Dataset identifier
            levels: Number of price levels (1-10)
            snapshot_time: Datetime for snapshot (ISO format)

        Returns:
            Dict with aggregated order book snapshot
        """
        try:
            ds = dataset or self.XNAS_DATASET
            levels = min(max(levels, 1), 10)
            schema = f"mbp-{levels}" if levels > 1 else "mbp-1"

            # Default to yesterday close
            if not snapshot_time:
                yesterday = datetime.now() - timedelta(days=1)
                snapshot_time = yesterday.replace(hour=15, minute=59, second=0).strftime("%Y-%m-%dT%H:%M:%S")

            # Fetch a short window and take the last record
            result = self.get_order_book(
                symbols=symbols,
                dataset=ds,
                schema=schema,
                start_time=snapshot_time,
                duration_seconds=60,
            )

            if result.get("error"):
                return result

            # Aggregate into snapshot per symbol
            snapshots = {}
            for rec in result.get("records", []):
                sym = rec.get("symbol", "")
                if sym and rec.get("levels"):
                    snapshots[sym] = {
                        "symbol": sym,
                        "ts_event": rec.get("ts_event"),
                        "levels": rec.get("levels", [])[:levels],
                    }

            return {
                "error": False,
                "symbols": symbols,
                "dataset": ds,
                "schema": schema,
                "levels": levels,
                "snapshot_time": snapshot_time,
                "snapshots": list(snapshots.values()),
                "count": len(snapshots),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get order book snapshot: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_options_quotes(
        self,
        symbol: str,
        date: str = None,
        duration_minutes: int = 5,
    ) -> Dict[str, Any]:
        """
        Bid and ask of a spread of option contracts at the close of the last finished session (up to
        `date`). NOTE: Requires OPRA.PILLAR access (paid dataset).

        Args:
            symbol: Underlying symbol (e.g., 'SPY')
            date: Date in YYYY-MM-DD format
            duration_minutes: No longer used (one closing quote per contract is read)

        Returns:
            Dict with options quotes including mid prices
        """
        try:
            q = self._surface_quotes(symbol, 0.0, date)
            if q.get("error"):
                return q
            result = [{
                "symbol": c["symbol"], "raw_symbol": c["symbol"],
                "mid_price": 0.5 * (c["bid"] + c["ask"]), "bid": c["bid"], "ask": c["ask"], "quote_count": 1,
                "expiration": c["expiry"].isoformat(), "instrument_class": "C" if c["is_call"] else "P",
                "strike_price": c["strike"], "underlying": symbol,
            } for c in q["contracts"]]
            return {
                "error": False,
                "symbol": symbol,
                "date": q["day"],
                "dataset": self.OPRA_DATASET,
                "records": len(result),
                "data": result,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            error_msg = str(e)
            if "401" in error_msg or "auth" in error_msg.lower():
                error_msg = f"Authentication failed. Please verify your API key. Original: {error_msg}"
            elif "403" in error_msg:
                error_msg = f"Access denied. OPRA options data requires paid subscription. Original: {error_msg}"

            return {
                "error": True,
                "message": f"Failed to fetch options quotes: {error_msg}",
                "symbol": symbol,
                "timestamp": int(datetime.now().timestamp())
            }

    # Contracts per surface, and expiries they are spread over (at most two years out).
    _SURFACE_CONTRACTS = 400
    _SURFACE_EXPIRIES = 10
    _NEAR_STRIKES = 5

    def _surface_contracts(self, definitions: List[Dict[str, Any]], centre: float, day: str) -> List[Dict[str, Any]]:
        """The contracts that describe a whole surface: per expiry, calls and puts at the strikes
        next to the price (for the forward and the dividend), and the out-of-the-money side of more
        strikes as far as the price can reasonably go by then."""
        session = datetime.strptime(day, "%Y-%m-%d").date()
        chain: Dict[Any, Dict[float, Dict[str, str]]] = {}
        for d in definitions:
            text = str(d.get("expiration", "")).strip()
            side = str(d.get("instrument_class", "")).strip().upper()
            strike = d.get("strike_price", 0)
            if side not in ("C", "P") or not strike > 0:
                continue
            try:
                expiry = (datetime.utcfromtimestamp(int(text) // 1_000_000_000) if text.isdigit() and len(text) >= 16
                          else datetime.strptime(text[:10], "%Y-%m-%d")).date()
            except (ValueError, OSError):
                continue
            if 1 <= (expiry - session).days <= 730:
                chain.setdefault(expiry, {}).setdefault(strike, {})[side] = d["raw_symbol"]

        expiries = sorted(chain)
        if len(expiries) > self._SURFACE_EXPIRIES:
            last = len(expiries) - 1
            expiries = sorted({expiries[round(i * last / (self._SURFACE_EXPIRIES - 1))]
                               for i in range(self._SURFACE_EXPIRIES)})
        both = {e: {k for k, sides in chain[e].items() if len(sides) == 2} for e in expiries}
        common = set.intersection(*both.values()) if both else set()

        out: List[Dict[str, Any]] = []
        for e in expiries:
            days = (e - session).days
            pool = common if len(common) >= 3 else both[e]
            near = sorted(pool, key=lambda k: abs(k - centre))[:self._NEAR_STRIKES]
            band = centre * min(0.30, max(0.05, 1.4 * math.sqrt(days / 365.0)))
            wings = [k for k in sorted(chain[e]) if k not in near and abs(k - centre) <= band
                     and ("P" if k < centre else "C") in chain[e][k]]
            room = self._SURFACE_CONTRACTS // self._SURFACE_EXPIRIES - 2 * len(near)
            if len(wings) > room:
                wings = [wings[round(i * (len(wings) - 1) / (room - 1))] for i in range(room)]
            picks = [(k, side) for k in near for side in ("C", "P")] + [(k, "P" if k < centre else "C") for k in wings]
            out.extend({"expiry": e, "days": days, "strike": float(k), "is_call": side == "C", "symbol": chain[e][k][side]}
                       for k, side in picks)
        return out

    def _surface_quotes(self, symbol: str, spot: float, date: Optional[str]) -> Dict[str, Any]:
        """Bid and ask of the surface's contracts at the close of the last finished session up to
        `date`: {"day", "time", "spot", "contracts": [...with bid, ask]}, or an error reply.
        `spot` only places the strikes when the key has no equity dataset with that day's close."""
        now = int(datetime.now().timestamp())
        defs = self.session_definitions(symbol, date)
        if defs.get("error"):
            return defs
        day = str(defs.get("date") or "")
        if not defs.get("data"):
            return {"error": True, "message": f"No option definitions for {symbol} up to {day}", "timestamp": now}
        close = self.underlying_close(symbol, day)
        if not (close or spot) > 0:
            return {"error": True, "message": f"No price of {symbol} for {day} with this key: the strikes cannot be "
                                              "placed", "timestamp": now}
        contracts = self._surface_contracts(defs["data"], close or spot, day)
        if not contracts:
            return {"error": True, "message": f"{symbol} has no option expiring within two years of {day}",
                    "timestamp": now}
        symbols = [c["symbol"] for c in contracts]
        key = self.request_key("cbbo_close", day, symbols)
        book = self._cache_load(key, max_age_seconds=24 * 3600)
        if book is None:
            book = self.closing_quotes(symbols, day)
            if book["quotes"]:
                self._cache_save(key, book)
        quoted = [dict(c, bid=book["quotes"][c["symbol"]][0], ask=book["quotes"][c["symbol"]][1])
                  for c in contracts if c["symbol"] in book["quotes"]]
        if not quoted:
            return {"error": True, "message": f"No {symbol} option was quoted at the close of {day}", "timestamp": now}
        return {"error": False, "day": day, "time": book["time"], "spot": close or spot, "spot_is_close": close > 0,
                "contracts": quoted}

    def build_vol_surface(
        self,
        symbol: str,
        spot: float,
        date: str = None,
        duration_minutes: int = 5,
        risk_free_rate: float = 0.05,
    ) -> Dict[str, Any]:
        """
        Implied volatility and Greeks over strikes and expiries, from the consolidated bid and ask
        at the close of the last finished session (up to `date`).

        Each expiry's forward comes from put-call parity at the strikes next to the price, so
        neither dividends nor the rate assumption bend the smile (the rate only discounts).
        European Black-Scholes on the mid.

        Returns JSON with:
          - session_date, spot (the underlying at that close)
          - options: [{strike, expiry_days, iv, delta, gamma, vega, theta, mid_price, is_call}, ...]
          - skew:    [{dte, delta, skew}, ...]  (IV in %, by call delta)
          - chain:   the quotes themselves, in the format of derivatives/deriv_market.py `chain`
        """
        try:
            q = self._surface_quotes(symbol, spot, date)
            if q.get("error"):
                return q
            by_expiry: Dict[Any, List[Dict[str, Any]]] = {}
            for c in q["contracts"]:
                by_expiry.setdefault(c["expiry"], []).append(c)
            expiries = sorted(by_expiry)
            late_close_days = (16 - int(q["time"].split(":")[0])) / 24.0  # quoted at 13:00 on a short day

            options_out, skew_out = [], []
            for e in expiries:
                contracts = by_expiry[e]
                dte = contracts[0]["days"]
                T = (dte + late_close_days) / 365.0
                discount = math.exp(-risk_free_rate * T)
                mids: Dict[float, Dict[bool, float]] = {}
                for c in contracts:
                    mids.setdefault(c["strike"], {})[c["is_call"]] = 0.5 * (c["bid"] + c["ask"])
                pairs = sorted((k for k, m in mids.items() if len(m) == 2), key=lambda k: abs(k - q["spot"]))
                forwards = sorted(k + (mids[k][True] - mids[k][False]) / discount for k in pairs[:self._NEAR_STRIKES])
                # Without a pair: no dividends.
                forward = forwards[len(forwards) // 2] if forwards else q["spot"] / discount
                carried_spot = forward * discount
                by_call_delta = []
                for c in sorted(contracts, key=lambda c: (c["strike"], c["is_call"])):
                    mid = 0.5 * (c["bid"] + c["ask"])
                    iv = _implied_vol(mid, carried_spot, c["strike"], T, risk_free_rate, c["is_call"])
                    if iv <= 0.001 or iv > 5.0:
                        continue
                    greeks = _bs_greeks(carried_spot, c["strike"], T, risk_free_rate, iv, c["is_call"])
                    options_out.append({
                        "strike": round(c["strike"], 2), "expiry_days": dte, "dte": dte, "iv": round(iv, 6),
                        "delta": round(greeks["delta"], 6), "gamma": round(greeks["gamma"], 8),
                        "vega": round(greeks["vega"], 6), "theta": round(greeks["theta"], 6),
                        "mid_price": round(mid, 4), "is_call": c["is_call"],
                    })
                    if c["is_call"] == (c["strike"] >= forward):  # the smile: the out-of-the-money side
                        by_call_delta.append((greeks["delta"] + (0.0 if c["is_call"] else 1.0), iv))
                for bucket in (10, 25, 50, 75, 90) if by_call_delta else ():
                    _, iv = min(by_call_delta, key=lambda point: abs(point[0] - bucket / 100.0))
                    skew_out.append({"dte": dte, "delta": bucket, "skew": round(iv * 100, 4)})

            if not options_out:
                return {"error": True,
                        "message": f"Could not compute IV for any {symbol} options (got {len(q['contracts'])} quotes)",
                        "timestamp": int(datetime.now().timestamp())}

            index = {e: i for i, e in enumerate(expiries)}
            chain = {
                "ok": True, "symbol": symbol, "source": "databento", "source_label": "Databento OPRA",
                "fetched_at": datetime.utcnow().strftime("%Y-%m-%dT%H:%M:%SZ"),
                "underlying": {"price": q["spot"], "currency": "USD",
                               "quote_time": f"{q['day']}T{q['time']}:00", "quote_tz": "America/New_York"},
                "expirations": [e.isoformat() for e in expiries],
                "columns": ["e", "k", "c", "bid", "ask"],
                "rows": [[index[c["expiry"]], c["strike"], int(c["is_call"]), c["bid"], c["ask"]]
                         for c in q["contracts"]],
                "notes": [] if q["spot_is_close"] else
                         [f"No close of {symbol} for {q['day']} with this key: today's price is used in its place."],
            }
            return {
                "error": False,
                "symbol": symbol,
                "spot": q["spot"],
                "session_date": q["day"],
                "records": len(options_out),
                "options": options_out,
                "skew": skew_out,
                "chain": chain,
                "timestamp": int(datetime.now().timestamp()),
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to build vol surface: {str(e)}",
                "symbol": symbol,
                "timestamp": int(datetime.now().timestamp()),
            }

    # ========================================================================
    # Surface Analytics — derived surface builders
    # Each builds a surface from raw Databento data for the C++ screen.
    # ========================================================================

    def build_local_vol(self, symbol: str, spot: float, date: str = None,
                        duration_minutes: int = 5, r: float = 0.05) -> Dict[str, Any]:
        """Not computed here: local volatility needs a smile fitted per expiry, which the terminal
        does (services/options/ChainSurfaces) from the quotes of `options_chain`."""
        return {"error": True, "type": "local_vol", "symbol": symbol,
                "message": "Local volatility is computed by the terminal (Surface Analytics, LOCAL VOL) from the "
                           "option quotes. options_chain returns those quotes and the implied volatilities.",
                "timestamp": int(datetime.now().timestamp())}

    def build_implied_dividend(self, symbol: str, spot: float, date: str = None,
                               duration_minutes: int = 5, r: float = 0.05) -> Dict[str, Any]:
        """Present value of the dividends up to each expiry by put-call parity,
        D = S - (C - P) - K*exp(-rT), at the strikes next to the price. The rate matters: over a
        year, one point of it moves D by one percent of the strike."""
        try:
            q = self._surface_quotes(symbol, spot, date)
            if q.get("error"):
                return q
            mids: Dict[tuple, Dict[bool, float]] = {}
            for c in q["contracts"]:
                mids.setdefault((c["days"], c["strike"]), {})[c["is_call"]] = 0.5 * (c["bid"] + c["ask"])
            value = {(dte, k): round(q["spot"] - (m[True] - m[False]) - k * math.exp(-r * dte / 365.0), 4)
                     for (dte, k), m in mids.items() if len(m) == 2}
            if not value:
                return {"error": True, "message": "Not enough put/call pairs",
                        "timestamp": int(datetime.now().timestamp())}
            strikes, dtes = sorted({k for _, k in value}), sorted({d for d, _ in value})
            return {
                "error": False, "type": "implied_dividend", "symbol": symbol, "session_date": q["day"],
                "strikes": strikes, "expirations": dtes, "z": [[value.get((d, k)) for k in strikes] for d in dtes],
                "risk_free_rate": r,
                "timestamp": int(datetime.now().timestamp()),
            }
        except Exception as e:
            return {"error": True, "message": f"Implied dividend failed: {e}",
                    "timestamp": int(datetime.now().timestamp())}

    def build_liquidity_heatmap(self, symbol: str, spot: float,
                                date: str = None) -> Dict[str, Any]:
        """Bid-ask spread in basis points of the mid (smaller = more liquid), out-of-the-money side."""
        try:
            q = self._surface_quotes(symbol, spot, date)
            if q.get("error"):
                return q
            value = {(c["days"], c["strike"]): round((c["ask"] - c["bid"]) / (0.5 * (c["ask"] + c["bid"])) * 1e4, 1)
                     for c in q["contracts"] if c["is_call"] == (c["strike"] >= q["spot"])}
            strikes, dtes = sorted({k for _, k in value}), sorted({d for d, _ in value})
            return {
                "error": False, "type": "liquidity", "symbol": symbol, "session_date": q["day"],
                "strikes": strikes, "expirations": dtes, "z": [[value.get((d, k)) for k in strikes] for d in dtes],
                "timestamp": int(datetime.now().timestamp()),
            }
        except Exception as e:
            return {"error": True, "message": f"Liquidity heatmap failed: {e}",
                    "timestamp": int(datetime.now().timestamp())}

    def _futures_history(self, symbols: List[str], days: int, date: Optional[str] = None) -> Dict[str, List[Dict[str, Any]]]:
        """{symbol: [{"day", "id", "close"}, ...]} of continuous futures over `days` calendar days up
        to the last finished one, oldest first. "id" is the contract behind the continuous symbol on
        that day: where it changes, two prices are of two contracts."""
        end = datetime.strptime(self.session_days(self.GLBX_DATASET, date)[0], "%Y-%m-%d") + timedelta(days=1)
        first, last = self._clamp_window(self.GLBX_DATASET, end - timedelta(days=days), end, schema="ohlcv-1d")
        df = self.client.timeseries.get_range(
            dataset=self.GLBX_DATASET, schema="ohlcv-1d", symbols=symbols, stype_in="continuous",
            start=first.strftime("%Y-%m-%dT%H:%M:%S"), end=last.strftime("%Y-%m-%dT%H:%M:%S"),
        ).to_df()
        history: Dict[str, List[Dict[str, Any]]] = {}
        if df.empty or "symbol" not in df.columns:
            return history
        for sym, grp in df.sort_index().groupby("symbol"):
            # Sunday's bar is the first hour of Monday's session.
            history[str(sym)] = [{"day": ts.date().isoformat(), "id": int(i), "close": float(c)}
                                 for ts, i, c in zip(grp.index, grp["instrument_id"], grp["close"])
                                 if c > 0 and ts.weekday() < 5]
        return history

    def build_commodity_vol(self, root_symbol: str = "CL",
                            num_contracts: int = 6, date: str = None) -> Dict[str, Any]:
        """Realised volatility (annualised, %) of the next futures contracts over the last 5, 10, 20
        and 30 trading days: rows = days, columns = contract number."""
        try:
            symbols = [f"{root_symbol}.c.{i}" for i in range(num_contracts)]
            windows = [5, 10, 20, 30]
            history = self._futures_history(symbols, days=60, date=date)
            returns: Dict[str, List[float]] = {}
            for sym, bars in history.items():
                # The step from one contract to the next is not a price move.
                returns[sym] = [math.log(b["close"] / a["close"]) for a, b in zip(bars, bars[1:]) if a["id"] == b["id"]]

            def realised(sym: str, window: int) -> Optional[float]:
                r = returns.get(sym, [])[-window:]
                return round(math.sqrt(sum(x * x for x in r) / window * 252) * 100, 2) if len(r) == window else None

            z = [[realised(sym, w) for sym in symbols] for w in windows]
            if not any(v is not None for row in z for v in row):
                return {"error": True, "message": f"Not enough daily prices of {root_symbol} futures",
                        "timestamp": int(datetime.now().timestamp())}
            return {
                "error": False, "type": "commodity_vol",
                "commodity": root_symbol,
                "session_date": max(bars[-1]["day"] for bars in history.values() if bars),
                "strikes": [float(i + 1) for i in range(num_contracts)], "expirations": windows, "z": z,
                "timestamp": int(datetime.now().timestamp()),
            }
        except Exception as e:
            return {"error": True, "message": f"Commodity vol failed: {e}",
                    "timestamp": int(datetime.now().timestamp())}

    # CME delivery-month letters: "CLG7" is February 2027.
    _MONTH_CODES = "FGHJKMNQUVXZ"

    def _delivery_months(self, symbols: List[str], day: str) -> Dict[str, str]:
        """{continuous symbol: "2027-02"}: the delivery month of the contract behind it on `day`."""
        start = datetime.strptime(day, "%Y-%m-%d")
        df = self.client.timeseries.get_range(
            dataset=self.GLBX_DATASET, schema="definition", symbols=symbols, stype_in="continuous",
            start=start.strftime("%Y-%m-%dT%H:%M:%S"), end=(start + timedelta(days=1)).strftime("%Y-%m-%dT%H:%M:%S"),
        ).to_df()
        months: Dict[str, str] = {}
        if df.empty or "symbol" not in df.columns or "raw_symbol" not in df.columns:
            return months
        for sym, raw in zip(df["symbol"], df["raw_symbol"]):
            code = str(raw).strip()[len(str(sym).split(".")[0]):]  # "G7"
            if len(code) < 2 or code[0] not in self._MONTH_CODES or not code[1:].isdigit():
                continue
            # The year is its last digit (or two): the next one that ends so.
            year = start.year + (int(code[1:]) - start.year) % 10 ** (len(code) - 1)
            months[str(sym)] = f"{year}-{self._MONTH_CODES.index(code[0]) + 1:02d}"
        return months

    def build_crack_spread(self, num_contracts: int = 6, date: str = None) -> Dict[str, Any]:
        """Refining margins in $ per barrel by delivery month, all legs of the same month and day:
        gasoline (RB - CL), heating oil (HO - CL), and 3-2-1 (2 RB + 1 HO - 3 CL, per barrel of crude)."""
        try:
            roots = ("CL", "RB", "HO")
            # Crude stops trading earlier than its products: one more contract to find the same months.
            symbols = {r: [f"{r}.c.{i}" for i in range(num_contracts + 1)] for r in roots}
            every = [s for group in symbols.values() for s in group]
            bars: Dict[str, Dict[str, Any]] = {}
            day = ""
            for day in self.session_days(self.GLBX_DATASET, date):
                bars = self.daily_bars(self.GLBX_DATASET, every, day, stype_in="continuous")
                if bars:
                    break
            if not bars:
                return {"error": True, "message": "No prices of crude oil, gasoline and heating oil futures",
                        "timestamp": int(datetime.now().timestamp())}
            month_of = self._delivery_months(every, day)
            price = {r: {month_of[s]: bars[s]["close"] for s in symbols[r] if s in bars and s in month_of} for r in roots}
            months = sorted(set(price["CL"]) & set(price["RB"]) & set(price["HO"]))[:num_contracts]
            if not months:
                return {"error": True, "message": "No delivery month with crude oil, gasoline and heating oil prices",
                        "timestamp": int(datetime.now().timestamp())}
            gallons = 42  # per barrel; the products are quoted per gallon
            rows = {
                "Gasoline (RB - CL)": lambda c, g, h: g - c,
                "Heating oil (HO - CL)": lambda c, g, h: h - c,
                "3-2-1 (2 RB + HO - 3 CL)": lambda c, g, h: (2 * g + h - 3 * c) / 3,
            }
            z = [[round(f(price["CL"][m], price["RB"][m] * gallons, price["HO"][m] * gallons), 2) for m in months]
                 for f in rows.values()]
            return {
                "error": False, "type": "crack_spread", "session_date": day,
                "spread_types": list(rows), "contract_months": list(range(1, len(months) + 1)),
                "delivery_months": months, "z": z,
                "timestamp": int(datetime.now().timestamp()),
            }
        except Exception as e:
            return {"error": True, "message": f"Crack spread failed: {e}",
                    "timestamp": int(datetime.now().timestamp())}

    def build_stress_test(self, symbols: List[str] = None,
                          days: int = 252, date: str = None) -> Dict[str, Any]:
        """The worst moves of each symbol in the closes of `days` calendar days up to `date` (%): what
        did happen in that time, not a named crisis and not a forecast."""
        try:
            if not symbols:
                symbols = ["SPY", "QQQ", "IWM", "GLD", "TLT"]
            data_result = self.get_historical_ohlcv(symbols, days, end=date)
            if data_result.get("error"):
                return data_result

            closes: Dict[str, List[float]] = {}
            span: List[str] = []
            for sym in symbols:
                by_day: Dict[str, Dict[str, Any]] = {}
                for bar in data_result.get("data", {}).get(sym, []):
                    day = str(bar.get("date") or "")[:10]
                    # One bar per venue: the one that traded most.
                    if bar.get("close", 0) > 0 and bar.get("volume", 0) >= by_day.get(day, {}).get("volume", 0):
                        by_day[day] = bar
                if len(by_day) > 21:
                    closes[sym] = [by_day[d]["close"] for d in sorted(by_day)]
                    span = [min([min(by_day)] + span[:1]), max([max(by_day)] + span[1:])]
            if not closes:
                return {"error": True, "message": "Fewer than 22 daily closes for every symbol",
                        "timestamp": int(datetime.now().timestamp())}

            def worst_run(c: List[float], n: int) -> float:
                return min(c[i + n] / c[i] - 1 for i in range(len(c) - n))

            def worst_tail(c: List[float]) -> float:
                moves = sorted(b / a - 1 for a, b in zip(c, c[1:]))
                tail = moves[:max(1, len(moves) // 20)]
                return sum(tail) / len(tail)

            scenarios = {
                "Worst day": lambda c: worst_run(c, 1),
                "Worst 5 days in a row": lambda c: worst_run(c, 5),
                "Worst 10 days in a row": lambda c: worst_run(c, 10),
                "Worst 21 days in a row": lambda c: worst_run(c, 21),
                "Average of the worst 5% of days": worst_tail,
            }
            return {
                "error": False, "type": "stress_test",
                "scenarios": list(scenarios), "portfolios": list(closes),
                "z": [[round(f(c) * 100, 2) for c in closes.values()] for f in scenarios.values()],
                "from_date": span[0], "to_date": span[1],
                "timestamp": int(datetime.now().timestamp()),
            }
        except Exception as e:
            return {"error": True, "message": f"Stress test failed: {e}",
                    "timestamp": int(datetime.now().timestamp())}

    # ========================================================================
    # Futures API (GLBX.MDP3 dataset, SMART symbology)
    # ========================================================================

    # Common futures contracts reference
    FUTURES_CONTRACTS = {
        # Equity Index Futures
        "ES": {"name": "E-mini S&P 500", "exchange": "CME", "tick_size": 0.25, "multiplier": 50},
        "NQ": {"name": "E-mini NASDAQ-100", "exchange": "CME", "tick_size": 0.25, "multiplier": 20},
        "YM": {"name": "E-mini Dow", "exchange": "CBOT", "tick_size": 1.0, "multiplier": 5},
        "RTY": {"name": "E-mini Russell 2000", "exchange": "CME", "tick_size": 0.1, "multiplier": 50},
        "MES": {"name": "Micro E-mini S&P 500", "exchange": "CME", "tick_size": 0.25, "multiplier": 5},
        "MNQ": {"name": "Micro E-mini NASDAQ", "exchange": "CME", "tick_size": 0.25, "multiplier": 2},
        # Energy Futures
        "CL": {"name": "Crude Oil", "exchange": "NYMEX", "tick_size": 0.01, "multiplier": 1000},
        "NG": {"name": "Natural Gas", "exchange": "NYMEX", "tick_size": 0.001, "multiplier": 10000},
        "RB": {"name": "RBOB Gasoline", "exchange": "NYMEX", "tick_size": 0.0001, "multiplier": 42000},
        "HO": {"name": "Heating Oil", "exchange": "NYMEX", "tick_size": 0.0001, "multiplier": 42000},
        # Metals Futures
        "GC": {"name": "Gold", "exchange": "COMEX", "tick_size": 0.1, "multiplier": 100},
        "SI": {"name": "Silver", "exchange": "COMEX", "tick_size": 0.005, "multiplier": 5000},
        "HG": {"name": "Copper", "exchange": "COMEX", "tick_size": 0.0005, "multiplier": 25000},
        "PL": {"name": "Platinum", "exchange": "NYMEX", "tick_size": 0.1, "multiplier": 50},
        # Agricultural Futures
        "ZC": {"name": "Corn", "exchange": "CBOT", "tick_size": 0.25, "multiplier": 50},
        "ZS": {"name": "Soybeans", "exchange": "CBOT", "tick_size": 0.25, "multiplier": 50},
        "ZW": {"name": "Wheat", "exchange": "CBOT", "tick_size": 0.25, "multiplier": 50},
        # Treasury Futures
        "ZN": {"name": "10-Year T-Note", "exchange": "CBOT", "tick_size": 0.015625, "multiplier": 1000},
        "ZB": {"name": "30-Year T-Bond", "exchange": "CBOT", "tick_size": 0.03125, "multiplier": 1000},
        "ZF": {"name": "5-Year T-Note", "exchange": "CBOT", "tick_size": 0.0078125, "multiplier": 1000},
        # Currency Futures
        "6E": {"name": "Euro FX", "exchange": "CME", "tick_size": 0.00005, "multiplier": 125000},
        "6J": {"name": "Japanese Yen", "exchange": "CME", "tick_size": 0.0000005, "multiplier": 12500000},
        "6B": {"name": "British Pound", "exchange": "CME", "tick_size": 0.0001, "multiplier": 62500},
    }

    def list_futures_contracts(self) -> Dict[str, Any]:
        """
        List available futures contracts with their specifications.

        Returns:
            Dict with futures contract information
        """
        contracts = []
        for symbol, info in self.FUTURES_CONTRACTS.items():
            contracts.append({
                "symbol": symbol,
                "smart_symbol": f"{symbol}.c.0",  # Front month continuous
                **info
            })

        return {
            "error": False,
            "contracts": contracts,
            "count": len(contracts),
            "dataset": self.GLBX_DATASET,
            "note": "Use SMART symbology (e.g., ES.c.0) for continuous contracts",
            "timestamp": int(datetime.now().timestamp())
        }

    def get_futures_data(
        self,
        symbols: List[str],
        days: int = 30,
        schema: str = "ohlcv-1d",
        stype_in: str = "continuous",
    ) -> Dict[str, Any]:
        """
        Fetch historical futures data using continuous symbology.

        Continuous symbology examples:
        - ES.c.0 = Front month E-mini S&P 500
        - ES.c.1 = 2nd month E-mini S&P 500
        - CL.c.0 = Front month Crude Oil

        Args:
            symbols: List of continuous symbols (e.g., ['ES.c.0', 'NQ.c.0'])
            days: Number of days of history
            schema: Data schema (ohlcv-1d, ohlcv-1h, trades, mbp-1, etc.)
            stype_in: Symbol type ('continuous' for .c.N, 'raw_symbol' for specific contract)

        Returns:
            Dict with futures OHLCV data
        """
        try:
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            # Limit days for high-frequency schemas
            if schema == 'ohlcv-1s' and days > 3:
                start_date = end_date - timedelta(days=3)
            elif schema == 'ohlcv-1m' and days > 14:
                start_date = end_date - timedelta(days=14)
            elif schema in ['trades', 'mbp-1', 'mbp-10'] and days > 1:
                start_date = end_date - timedelta(days=1)

            if schema.startswith("ohlcv"):  # whole days: never past what is published yet
                start_date, end_date = self._clamp_window(self.GLBX_DATASET, start_date, end_date, schema=schema)
            data = self.client.timeseries.get_range(
                dataset=self.GLBX_DATASET,
                symbols=symbols,
                schema=schema,
                stype_in=stype_in,
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
            )

            # Process data based on schema
            if PANDAS_AVAILABLE:
                df = data.to_df()
                if df.empty:
                    return {
                        "error": True,
                        "message": f"No data found for symbols: {symbols}",
                        "symbols": symbols,
                        "timestamp": int(datetime.now().timestamp())
                    }

                result = {}
                for sym in symbols:
                    if 'symbol' in df.columns:
                        sym_df = df[df['symbol'] == sym]
                    else:
                        sym_df = df

                    records = []
                    for _, row in sym_df.iterrows():
                        record = {
                            "date": str(row.name) if hasattr(row, 'name') else str(row.get('ts_event', '')),
                        }

                        # OHLCV fields (prices in fixed-point)
                        for field in ['open', 'high', 'low', 'close']:
                            val = row.get(field, 0)
                            record[field] = float(val) / 1e9 if val > 1e6 else float(val)

                        if 'volume' in row:
                            record['volume'] = int(row.get('volume', 0))

                        records.append(record)

                    if records:
                        result[sym] = records

                return {
                    "error": False,
                    "symbols": symbols,
                    "days": days,
                    "schema": schema,
                    "stype_in": stype_in,
                    "dataset": self.GLBX_DATASET,
                    "records": sum(len(v) for v in result.values()),
                    "data": result,
                    "timestamp": int(datetime.now().timestamp())
                }

            else:
                # Fallback without pandas
                result = {sym: [] for sym in symbols}
                for row in data:
                    sym = getattr(row, 'symbol', symbols[0] if symbols else 'UNKNOWN')
                    record = {
                        "ts_event": str(getattr(row, 'ts_event', 0)),
                    }
                    for field in ['open', 'high', 'low', 'close']:
                        val = getattr(row, field, 0)
                        record[field] = val / 1e9 if val > 1e6 else val
                    record["volume"] = getattr(row, 'volume', 0)

                    if sym in result:
                        result[sym].append(record)

                return {
                    "error": False,
                    "symbols": symbols,
                    "schema": schema,
                    "dataset": self.GLBX_DATASET,
                    "data": result,
                    "timestamp": int(datetime.now().timestamp())
                }

        except Exception as e:
            error_msg = str(e)
            if "403" in error_msg or "forbidden" in error_msg.lower():
                error_msg = (
                    f"Access denied. Your API key may not have access to {self.GLBX_DATASET} dataset. "
                    "CME futures data requires a paid subscription. "
                    f"Original error: {error_msg}"
                )
            return {
                "error": True,
                "message": f"Failed to fetch futures data: {error_msg}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_futures_definitions(
        self,
        symbols: List[str],
        date: str = None,
    ) -> Dict[str, Any]:
        """
        Get futures contract definitions (expiration, underlying, etc.)

        Args:
            symbols: List of SMART symbols or raw symbols
            date: Date for definitions (default: yesterday)

        Returns:
            Dict with futures instrument definitions
        """
        try:
            if not date:
                date = (datetime.now() - timedelta(days=1)).strftime("%Y-%m-%d")

            target_date = datetime.strptime(date, "%Y-%m-%d")

            data = self.client.timeseries.get_range(
                dataset=self.GLBX_DATASET,
                schema="definition",
                symbols=symbols,
                stype_in="smart",
                start=target_date.strftime("%Y-%m-%d"),
                end=(target_date + timedelta(days=1)).strftime("%Y-%m-%d"),
            )

            definitions = []
            for row in data:
                expiration_raw = getattr(row, 'expiration', 0)
                # Convert nanoseconds to date
                exp_date = None
                if expiration_raw and expiration_raw > 0:
                    exp_date = datetime.fromtimestamp(expiration_raw / 1e9).strftime("%Y-%m-%d")

                definitions.append({
                    "raw_symbol": str(getattr(row, 'raw_symbol', '')),
                    "instrument_id": int(getattr(row, 'instrument_id', 0)),
                    "exchange": str(getattr(row, 'exchange', '')),
                    "underlying": str(getattr(row, 'underlying', '')),
                    "expiration": exp_date,
                    "contract_multiplier": float(getattr(row, 'contract_multiplier', 1)),
                    "min_price_increment": float(getattr(row, 'min_price_increment', 0)) / 1e9,
                    "currency": str(getattr(row, 'currency', 'USD')),
                })

            return {
                "error": False,
                "symbols": symbols,
                "date": date,
                "dataset": self.GLBX_DATASET,
                "definitions": definitions,
                "count": len(definitions),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get futures definitions: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_futures_term_structure(
        self,
        root_symbol: str,
        num_contracts: int = 6,
        date: str = None,
    ) -> Dict[str, Any]:
        """
        Get term structure (curve) for one or more futures root symbols: the last trade of each
        contract on one day, the last finished one up to `date` (not the exchange's settlement price).

        root_symbol can be a single symbol ("ES") or comma-separated ("CL,NG,GC").
        Returns term_structure as a dict keyed by root symbol, each value is an
        array of {price, volume} in contract month order — matching the C++ parser.
        A contract that did not trade that day has the price null.
        """
        try:
            # Support comma-separated root symbols
            root_symbols = [s.strip() for s in root_symbol.split(",") if s.strip()]
            symbols = {root: [f"{root}.c.{i}" for i in range(num_contracts)] for root in root_symbols}
            bars: Dict[str, Dict[str, Any]] = {}
            day = ""
            for day in self.session_days(self.GLBX_DATASET, date):
                bars = self.daily_bars(self.GLBX_DATASET, [s for group in symbols.values() for s in group], day,
                                       stype_in="continuous")
                if bars:
                    break

            term_structure = {}  # root -> [{price, volume}, ...]
            for root, group in symbols.items():
                if any(sym in bars for sym in group):
                    term_structure[root] = [{"price": bars.get(sym, {}).get("close"),
                                             "volume": bars.get(sym, {}).get("volume", 0),
                                             "contract_month": i} for i, sym in enumerate(group)]

            if not term_structure:
                return {
                    "error": True,
                    "message": f"No futures data available for {root_symbol}",
                    "timestamp": int(datetime.now().timestamp()),
                }

            return {
                "error": False,
                "session_date": day,
                "root_symbols": root_symbols,
                "term_structure": term_structure,
                "count": sum(len(v) for v in term_structure.values()),
                "timestamp": int(datetime.now().timestamp()),
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to get term structure: {str(e)}",
                "root_symbol": root_symbol,
                "timestamp": int(datetime.now().timestamp()),
            }

    # ========================================================================
    # Batch Download API (submit_job, list_jobs, list_files, download)
    # ========================================================================

    def submit_batch_job(
        self,
        dataset: str,
        symbols: List[str],
        schema: str,
        start_date: str,
        end_date: str,
        encoding: str = "dbn",
        compression: str = "zstd",
        stype_in: str = "raw_symbol",
        split_duration: str = "day",
        delivery: str = "download",
    ) -> Dict[str, Any]:
        """
        Submit a batch download job for large data requests.
        Jobs are processed asynchronously and can be downloaded when done.

        Args:
            dataset: Dataset identifier (e.g., 'XNAS.ITCH')
            symbols: List of symbols
            schema: Data schema (e.g., 'trades', 'ohlcv-1d')
            start_date: Start date (YYYY-MM-DD)
            end_date: End date (YYYY-MM-DD)
            encoding: Output encoding ('dbn', 'csv', 'json')
            compression: Compression type ('zstd', 'none')
            stype_in: Symbol type input
            split_duration: How to split output files ('day', 'week', 'month', 'none')
            delivery: Delivery method ('download', 's3', 'disk')

        Returns:
            Dict with job_id and job details
        """
        try:
            result = self.client.batch.submit_job(
                dataset=dataset,
                symbols=symbols,
                schema=schema,
                start=start_date,
                end=end_date,
                encoding=encoding,
                compression=compression,
                stype_in=stype_in,
                split_duration=split_duration,
                delivery=delivery,
            )

            return {
                "error": False,
                "job_id": result.get("job_id", ""),
                "state": result.get("state", ""),
                "dataset": dataset,
                "symbols": symbols,
                "schema": schema,
                "start_date": start_date,
                "end_date": end_date,
                "encoding": encoding,
                "compression": compression,
                "cost": result.get("cost", 0),
                "record_count": result.get("record_count", 0),
                "ts_received": result.get("ts_received", ""),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to submit batch job: {str(e)}",
                "dataset": dataset,
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def list_batch_jobs(
        self,
        states: str = "queued,processing,done",
        since_days: int = 7,
    ) -> Dict[str, Any]:
        """
        List batch download jobs.

        Args:
            states: Comma-separated job states to filter (queued, processing, done, expired)
            since_days: Only show jobs from the last N days

        Returns:
            Dict with list of jobs
        """
        try:
            since = (datetime.now() - timedelta(days=since_days)).strftime("%Y-%m-%d")

            jobs = self.client.batch.list_jobs(
                states=states,
                since=since,
            )

            job_list = []
            for job in jobs:
                job_list.append({
                    "job_id": job.get("job_id", ""),
                    "state": job.get("state", ""),
                    "dataset": job.get("dataset", ""),
                    "schema": job.get("schema", ""),
                    "symbols": job.get("symbols", []),
                    "start": job.get("start", ""),
                    "end": job.get("end", ""),
                    "encoding": job.get("encoding", ""),
                    "compression": job.get("compression", ""),
                    "cost": job.get("cost", 0),
                    "record_count": job.get("record_count", 0),
                    "ts_received": job.get("ts_received", ""),
                    "ts_process_start": job.get("ts_process_start", ""),
                    "ts_process_done": job.get("ts_process_done", ""),
                    "size_bytes": job.get("size_bytes", 0),
                })

            return {
                "error": False,
                "jobs": job_list,
                "count": len(job_list),
                "states_filter": states,
                "since": since,
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to list batch jobs: {str(e)}",
                "timestamp": int(datetime.now().timestamp())
            }

    def list_batch_files(
        self,
        job_id: str,
    ) -> Dict[str, Any]:
        """
        List files available for download from a completed batch job.

        Args:
            job_id: The batch job ID

        Returns:
            Dict with list of downloadable files
        """
        try:
            files = self.client.batch.list_files(job_id=job_id)

            file_list = []
            for f in files:
                file_list.append({
                    "filename": f.get("filename", ""),
                    "size_bytes": f.get("size_bytes", 0),
                    "hash": f.get("hash", ""),
                    "urls": f.get("urls", {}),
                })

            return {
                "error": False,
                "job_id": job_id,
                "files": file_list,
                "count": len(file_list),
                "total_size_bytes": sum(f.get("size_bytes", 0) for f in files),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to list batch files: {str(e)}",
                "job_id": job_id,
                "timestamp": int(datetime.now().timestamp())
            }

    def download_batch_job(
        self,
        job_id: str,
        output_dir: str = None,
        filename: str = None,
    ) -> Dict[str, Any]:
        """
        Download files from a completed batch job.

        Args:
            job_id: The batch job ID
            output_dir: Directory to save files (default: the edition's
                <data root>/script-data/exports/databento)
            filename: Specific filename to download (optional)

        Returns:
            Dict with downloaded file paths
        """
        try:
            if not output_dir:
                import fincept_paths
                output_dir = str(fincept_paths.user_data_dir("exports", "databento"))

            downloaded_paths = self.client.batch.download(
                job_id=job_id,
                output_dir=output_dir,
                filename_to_download=filename,
                keep_zip=False,
            )

            paths = [str(p) for p in downloaded_paths]

            return {
                "error": False,
                "job_id": job_id,
                "output_dir": output_dir,
                "downloaded_files": paths,
                "count": len(paths),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to download batch job: {str(e)}",
                "job_id": job_id,
                "timestamp": int(datetime.now().timestamp())
            }

    # ==========================================================================
    # Additional Schemas API (TRADES, IMBALANCE, STATISTICS, STATUS)
    # ==========================================================================

    def get_trades_data(
        self,
        symbols: List[str],
        dataset: str = None,
        days: int = 1,
        limit: int = 1000,
    ) -> Dict[str, Any]:
        """
        Fetch trades data for symbols.

        Args:
            symbols: List of symbols
            dataset: Dataset (default: XNAS.ITCH)
            days: Number of days of history
            limit: Maximum number of records per symbol

        Returns:
            Dict with trades data
        """
        try:
            dataset = dataset or self.XNAS_DATASET
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            data = self.client.timeseries.get_range(
                dataset=dataset,
                symbols=symbols,
                schema="trades",
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
                limit=limit,
            )

            trades = []
            for record in data:
                trade = {
                    "ts_event": str(record.ts_event) if hasattr(record, 'ts_event') else None,
                    "symbol": str(record.symbol) if hasattr(record, 'symbol') else None,
                    "price": float(record.price) / 1e9 if hasattr(record, 'price') else 0,
                    "size": int(record.size) if hasattr(record, 'size') else 0,
                    "action": str(record.action) if hasattr(record, 'action') else None,
                    "side": str(record.side) if hasattr(record, 'side') else None,
                    "sequence": int(record.sequence) if hasattr(record, 'sequence') else 0,
                }
                trades.append(trade)

            return {
                "error": False,
                "schema": "trades",
                "dataset": dataset,
                "symbols": symbols,
                "trades": trades,
                "count": len(trades),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch trades: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_imbalance_data(
        self,
        symbols: List[str],
        dataset: str = None,
        days: int = 1,
    ) -> Dict[str, Any]:
        """
        Fetch auction imbalance data (opening/closing imbalances).

        Args:
            symbols: List of symbols
            dataset: Dataset (default: XNAS.ITCH)
            days: Number of days of history

        Returns:
            Dict with imbalance data
        """
        try:
            dataset = dataset or self.XNAS_DATASET
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            data = self.client.timeseries.get_range(
                dataset=dataset,
                symbols=symbols,
                schema="imbalance",
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
            )

            imbalances = []
            for record in data:
                imbalance = {
                    "ts_event": str(record.ts_event) if hasattr(record, 'ts_event') else None,
                    "symbol": str(record.symbol) if hasattr(record, 'symbol') else None,
                    "ref_price": float(record.ref_price) / 1e9 if hasattr(record, 'ref_price') else 0,
                    "paired_qty": int(record.paired_qty) if hasattr(record, 'paired_qty') else 0,
                    "imbalance_qty": int(record.imbalance_qty) if hasattr(record, 'imbalance_qty') else 0,
                    "imbalance_side": str(record.imbalance_side) if hasattr(record, 'imbalance_side') else None,
                    "auction_type": str(record.auction_type) if hasattr(record, 'auction_type') else None,
                }
                imbalances.append(imbalance)

            return {
                "error": False,
                "schema": "imbalance",
                "dataset": dataset,
                "symbols": symbols,
                "imbalances": imbalances,
                "count": len(imbalances),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch imbalance data: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_statistics_data(
        self,
        symbols: List[str],
        dataset: str = None,
        days: int = 5,
    ) -> Dict[str, Any]:
        """
        Fetch exchange statistics (trading halts, circuit breakers, etc.).

        Args:
            symbols: List of symbols
            dataset: Dataset (default: XNAS.ITCH)
            days: Number of days of history

        Returns:
            Dict with statistics data
        """
        try:
            dataset = dataset or self.XNAS_DATASET
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            data = self.client.timeseries.get_range(
                dataset=dataset,
                symbols=symbols,
                schema="statistics",
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
            )

            statistics = []
            for record in data:
                stat = {
                    "ts_event": str(record.ts_event) if hasattr(record, 'ts_event') else None,
                    "symbol": str(record.symbol) if hasattr(record, 'symbol') else None,
                    "stat_type": str(record.stat_type) if hasattr(record, 'stat_type') else None,
                    "price": float(record.price) / 1e9 if hasattr(record, 'price') else 0,
                    "quantity": int(record.quantity) if hasattr(record, 'quantity') else 0,
                    "sequence": int(record.sequence) if hasattr(record, 'sequence') else 0,
                    "ts_ref": str(record.ts_ref) if hasattr(record, 'ts_ref') else None,
                }
                statistics.append(stat)

            return {
                "error": False,
                "schema": "statistics",
                "dataset": dataset,
                "symbols": symbols,
                "statistics": statistics,
                "count": len(statistics),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch statistics: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_status_data(
        self,
        symbols: List[str],
        dataset: str = None,
        days: int = 5,
    ) -> Dict[str, Any]:
        """
        Fetch instrument status (trading status, reg SHO, etc.).

        Args:
            symbols: List of symbols
            dataset: Dataset (default: XNAS.ITCH)
            days: Number of days of history

        Returns:
            Dict with status data
        """
        try:
            dataset = dataset or self.XNAS_DATASET
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            data = self.client.timeseries.get_range(
                dataset=dataset,
                symbols=symbols,
                schema="status",
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
            )

            statuses = []
            for record in data:
                status = {
                    "ts_event": str(record.ts_event) if hasattr(record, 'ts_event') else None,
                    "symbol": str(record.symbol) if hasattr(record, 'symbol') else None,
                    "action": str(record.action) if hasattr(record, 'action') else None,
                    "reason": str(record.reason) if hasattr(record, 'reason') else None,
                    "trading_event": str(record.trading_event) if hasattr(record, 'trading_event') else None,
                    "is_short_sell_restricted": bool(record.is_short_sell_restricted) if hasattr(record, 'is_short_sell_restricted') else None,
                }
                statuses.append(status)

            return {
                "error": False,
                "schema": "status",
                "dataset": dataset,
                "symbols": symbols,
                "statuses": statuses,
                "count": len(statuses),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch status data: {str(e)}",
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }

    def get_schema_data(
        self,
        symbols: List[str],
        schema: str,
        dataset: str = None,
        days: int = 1,
        limit: int = 1000,
    ) -> Dict[str, Any]:
        """
        Generic method to fetch data for any schema.

        Args:
            symbols: List of symbols
            schema: Schema type (trades, imbalance, statistics, status, etc.)
            dataset: Dataset (default: XNAS.ITCH)
            days: Number of days of history
            limit: Maximum records

        Returns:
            Dict with schema data
        """
        # Route to specific methods if available
        if schema == "trades":
            return self.get_trades_data(symbols, dataset, days, limit)
        elif schema == "imbalance":
            return self.get_imbalance_data(symbols, dataset, days)
        elif schema == "statistics":
            return self.get_statistics_data(symbols, dataset, days)
        elif schema == "status":
            return self.get_status_data(symbols, dataset, days)

        # Generic handling for other schemas
        try:
            dataset = dataset or self.XNAS_DATASET
            end_date = datetime.now()
            start_date = end_date - timedelta(days=days)

            data = self.client.timeseries.get_range(
                dataset=dataset,
                symbols=symbols,
                schema=schema,
                start=start_date.strftime("%Y-%m-%d"),
                end=end_date.strftime("%Y-%m-%d"),
                limit=limit,
            )

            records = []
            for record in data:
                rec_dict = {}
                for attr in dir(record):
                    if not attr.startswith('_'):
                        try:
                            val = getattr(record, attr)
                            if not callable(val):
                                if isinstance(val, (int, float)):
                                    rec_dict[attr] = val
                                else:
                                    rec_dict[attr] = str(val)
                        except Exception:
                            pass
                records.append(rec_dict)

            return {
                "error": False,
                "schema": schema,
                "dataset": dataset,
                "symbols": symbols,
                "records": records,
                "count": len(records),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return {
                "error": True,
                "message": f"Failed to fetch {schema} data: {str(e)}",
                "schema": schema,
                "symbols": symbols,
                "timestamp": int(datetime.now().timestamp())
            }


def compute_implied_volatility(
    option_price: float,
    spot: float,
    strike: float,
    time_to_expiry: float,
    risk_free_rate: float = 0.043,
    is_call: bool = True,
    max_iterations: int = 100,
    tolerance: float = 1e-6,
) -> Optional[float]:
    """
    Compute implied volatility using Newton-Raphson method.
    Based on Black-Scholes model.
    """
    if option_price <= 0 or time_to_expiry <= 0:
        return None

    def norm_cdf(x):
        return 0.5 * (1 + math.erf(x / math.sqrt(2)))

    def norm_pdf(x):
        return math.exp(-0.5 * x * x) / math.sqrt(2 * math.pi)

    def bs_price(sigma):
        d1 = (math.log(spot / strike) + (risk_free_rate + sigma**2 / 2) * time_to_expiry) / (sigma * math.sqrt(time_to_expiry))
        d2 = d1 - sigma * math.sqrt(time_to_expiry)

        if is_call:
            return spot * norm_cdf(d1) - strike * math.exp(-risk_free_rate * time_to_expiry) * norm_cdf(d2)
        else:
            return strike * math.exp(-risk_free_rate * time_to_expiry) * norm_cdf(-d2) - spot * norm_cdf(-d1)

    def bs_vega(sigma):
        d1 = (math.log(spot / strike) + (risk_free_rate + sigma**2 / 2) * time_to_expiry) / (sigma * math.sqrt(time_to_expiry))
        return spot * norm_pdf(d1) * math.sqrt(time_to_expiry)

    # Initial guess
    sigma = math.sqrt(2 * math.pi / time_to_expiry) * option_price / spot
    sigma = max(0.01, min(5.0, sigma))

    for _ in range(max_iterations):
        price = bs_price(sigma)
        diff = price - option_price

        if abs(diff) < tolerance:
            return sigma

        vega = bs_vega(sigma)
        if vega < 1e-10:
            break

        sigma = sigma - diff / vega
        if sigma <= 0.001 or sigma > 10:
            break

    return None


# Every command name (and alias) main() dispatches; checked before the API key.
_KNOWN_COMMANDS = frozenset({
    "test_connection", "historical_ohlcv", "historical_bars", "options_definitions", "definitions",
    "options_chain", "options_quotes", "local_vol", "implied_dividend", "liquidity_heatmap",
    "commodity_vol", "crack_spread", "stress_test", "resolve_symbols", "symbology", "list_datasets",
    "datasets", "get_dataset_info", "dataset_info", "get_cost_estimate", "cost", "list_schemas",
    "schemas", "list_publishers", "publishers", "dataset_range", "symbol_search", "security_master",
    "corporate_actions", "adjustment_factors", "order_book", "order_book_snapshot", "list_futures",
    "futures_contracts", "futures_data", "futures_definitions", "futures_term_structure",
    "term_structure", "submit_batch_job", "batch_submit", "list_batch_jobs", "batch_jobs",
    "list_batch_files", "batch_files", "download_batch_job", "batch_download", "trades",
    "get_trades", "imbalance", "get_imbalance", "statistics", "get_statistics", "status",
    "get_status", "schema_data", "get_schema_data",
})


def main():
    """CLI entry point for Databento data fetching"""
    available_commands = [
        "test_connection",
        "historical_ohlcv",
        "options_definitions",
        "options_chain",
        "options_quotes",
        "resolve_symbols",
        "list_datasets",
        "get_dataset_info",
        "get_cost_estimate",
        "list_schemas",
        # Reference Data
        "security_master",
        "corporate_actions",
        "adjustment_factors",
        # Order Book
        "order_book",
        "order_book_snapshot",
        # Futures
        "list_futures",
        "futures_data",
        "futures_definitions",
        "futures_term_structure",
        # Batch Download
        "submit_batch_job",
        "list_batch_jobs",
        "list_batch_files",
        "download_batch_job",
        # Additional Schemas
        "trades",
        "imbalance",
        "statistics",
        "status",
        "schema_data",
    ]

    if len(sys.argv) < 2:
        print(json.dumps({
            "error": True,
            "message": "Usage: python databento_provider.py <command> <args_json>",
            "available_commands": available_commands,
            "databento_available": DATABENTO_AVAILABLE,
            "databento_error": DATABENTO_ERROR,
            "timestamp": int(datetime.now().timestamp())
        }))
        sys.exit(1)

    command = sys.argv[1]

    # Parse args - support both JSON and simple args
    args = {}
    if len(sys.argv) > 2:
        try:
            args = json.loads(sys.argv[2])
        except json.JSONDecodeError:
            # Treat as simple key=value pairs
            for arg in sys.argv[2:]:
                if '=' in arg:
                    k, v = arg.split('=', 1)
                    args[k] = v

    # An unknown command used to be reported as "API key is required" when no key was set.
    if command not in _KNOWN_COMMANDS:
        print(fincept_json.dumps({
            "error": True,
            "message": f"Unknown command: {command}",
            "available_commands": available_commands,
            "timestamp": int(datetime.now().timestamp())
        }))
        sys.exit(1)

    try:
        # Check databento availability
        if not DATABENTO_AVAILABLE:
            print(json.dumps({
                "error": True,
                "message": f"databento package not installed. Error: {DATABENTO_ERROR}. Run: pip install databento",
                "timestamp": int(datetime.now().timestamp())
            }))
            sys.exit(1)

        # Get API key from args or environment
        api_key = args.get('api_key', '').strip()
        if not api_key:
            api_key = os.environ.get('DATABENTO_API_KEY', '').strip()

        if not api_key:
            print(json.dumps({
                "error": True,
                "message": "API key is required. Provide via args {'api_key': 'db-...'} or DATABENTO_API_KEY env var",
                "timestamp": int(datetime.now().timestamp())
            }))
            sys.exit(1)

        provider = DatabentoProvider(api_key)

        if command == "test_connection":
            result = provider.test_connection()

        elif command == "historical_ohlcv" or command == "historical_bars":
            symbols = args.get('symbols', ['SPY', 'QQQ'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            days = int(args.get('days', 30))
            dataset = args.get('dataset')
            schema = args.get('schema', 'ohlcv-1d')
            result = provider.get_historical_ohlcv(symbols, days, dataset, schema, args.get('date'))

        elif command == "options_definitions" or command == "definitions":
            symbol = args.get('symbol', 'SPY')
            date = args.get('date')
            result = provider.get_options_definitions(symbol, date)

        elif command == "options_chain" or command == "options_quotes":
            symbol = args.get('symbol', 'SPY')
            spot = float(args.get('spot', 0))
            date = args.get('date')
            duration = int(args.get('duration_minutes', 5))
            if spot > 0:
                # Build full vol surface with IV and Greeks for C++ surface analytics
                result = provider.build_vol_surface(symbol, spot, date, duration)
            else:
                # Fallback: raw quotes without Greeks
                result = provider.get_options_quotes(symbol, date, duration)

        # ── Surface Analytics derived commands ─────────────────────────────
        elif command == "local_vol":
            symbol = args.get('symbol', 'SPY')
            spot = float(args.get('spot', 450))
            date = args.get('date')
            result = provider.build_local_vol(symbol, spot, date)

        elif command == "implied_dividend":
            symbol = args.get('symbol', 'SPY')
            spot = float(args.get('spot', 450))
            date = args.get('date')
            result = provider.build_implied_dividend(symbol, spot, date)

        elif command == "liquidity_heatmap":
            symbol = args.get('symbol', 'SPY')
            spot = float(args.get('spot', 450))
            date = args.get('date')
            result = provider.build_liquidity_heatmap(symbol, spot, date)

        elif command == "commodity_vol":
            root_symbol = args.get('root_symbol', 'CL')
            num_contracts = int(args.get('num_contracts', 6))
            result = provider.build_commodity_vol(root_symbol, num_contracts, args.get('date'))

        elif command == "crack_spread":
            num_contracts = int(args.get('num_contracts', 6))
            result = provider.build_crack_spread(num_contracts, args.get('date'))

        elif command == "stress_test":
            symbols = args.get('symbols', 'SPY,QQQ,IWM,GLD,TLT')
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            days = int(args.get('days', 252))
            result = provider.build_stress_test(symbols, days, args.get('date'))

        elif command == "resolve_symbols" or command == "symbology":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            stype_in = args.get('stype_in', 'raw_symbol')
            stype_out = args.get('stype_out', 'instrument_id')
            start_date = args.get('start_date')
            end_date = args.get('end_date')
            result = provider.resolve_symbols(symbols, dataset, stype_in, stype_out, start_date, end_date)

        elif command == "list_datasets" or command == "datasets":
            result = provider.list_datasets()

        elif command == "get_dataset_info" or command == "dataset_info":
            dataset = args.get('dataset', 'XNAS.ITCH')
            result = provider.get_dataset_info(dataset)

        elif command == "get_cost_estimate" or command == "cost":
            dataset = args.get('dataset', 'XNAS.ITCH')
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            schema = args.get('schema', 'ohlcv-1d')
            start_date = args.get('start_date', (datetime.now() - timedelta(days=30)).strftime("%Y-%m-%d"))
            end_date = args.get('end_date', datetime.now().strftime("%Y-%m-%d"))
            result = provider.get_cost_estimate(dataset, symbols, schema, start_date, end_date)

        elif command == "list_schemas" or command == "schemas":
            dataset = args.get('dataset')
            result = provider.list_schemas(dataset)

        elif command == "list_publishers" or command == "publishers":
            dataset = args.get('dataset')
            result = provider.list_publishers(dataset)

        elif command == "dataset_range":
            dataset = args.get('dataset', 'OPRA.PILLAR')
            result = provider.get_dataset_range(dataset)

        elif command == "symbol_search":
            query = args.get('query', '')
            dataset = args.get('dataset')
            limit = int(args.get('limit', 50))
            result = provider.symbol_search(query, dataset, limit)

        # Reference Data commands
        elif command == "security_master":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            result = provider.get_security_master(symbols, dataset)

        elif command == "corporate_actions":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            start_date = args.get('start_date')
            end_date = args.get('end_date')
            action_type = args.get('action_type')
            result = provider.get_corporate_actions(symbols, start_date, end_date, action_type)

        elif command == "adjustment_factors":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            start_date = args.get('start_date')
            end_date = args.get('end_date')
            result = provider.get_adjustment_factors(symbols, start_date, end_date)

        # Order Book commands
        elif command == "order_book":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            schema = args.get('schema', 'mbp-1')
            start_time = args.get('start_time')
            duration = int(args.get('duration_seconds', 60))
            result = provider.get_order_book(symbols, dataset, schema, start_time, duration)

        elif command == "order_book_snapshot":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            levels = int(args.get('levels', 10))
            snapshot_time = args.get('snapshot_time')
            result = provider.get_order_book_snapshot(symbols, dataset, levels, snapshot_time)

        # Futures commands
        elif command == "list_futures" or command == "futures_contracts":
            result = provider.list_futures_contracts()

        elif command == "futures_data":
            symbols = args.get('symbols', ['ES.c.0'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            days = int(args.get('days', 30))
            schema = args.get('schema', 'ohlcv-1d')
            stype_in = args.get('stype_in', 'smart')
            result = provider.get_futures_data(symbols, days, schema, stype_in)

        elif command == "futures_definitions":
            symbols = args.get('symbols', ['ES.c.0'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            date = args.get('date')
            result = provider.get_futures_definitions(symbols, date)

        elif command == "futures_term_structure" or command == "term_structure":
            root_symbol = args.get('root_symbol', 'ES')
            num_contracts = int(args.get('num_contracts', 6))
            result = provider.get_futures_term_structure(root_symbol, num_contracts, args.get('date'))

        # Batch Download commands
        elif command == "submit_batch_job" or command == "batch_submit":
            dataset = args.get('dataset', 'XNAS.ITCH')
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            schema = args.get('schema', 'ohlcv-1d')
            start_date = args.get('start_date', (datetime.now() - timedelta(days=30)).strftime("%Y-%m-%d"))
            end_date = args.get('end_date', datetime.now().strftime("%Y-%m-%d"))
            encoding = args.get('encoding', 'dbn')
            compression = args.get('compression', 'zstd')
            stype_in = args.get('stype_in', 'raw_symbol')
            split_duration = args.get('split_duration', 'day')
            delivery = args.get('delivery', 'download')
            result = provider.submit_batch_job(
                dataset, symbols, schema, start_date, end_date,
                encoding, compression, stype_in, split_duration, delivery
            )

        elif command == "list_batch_jobs" or command == "batch_jobs":
            states = args.get('states', 'queued,processing,done')
            since_days = int(args.get('since_days', 7))
            result = provider.list_batch_jobs(states, since_days)

        elif command == "list_batch_files" or command == "batch_files":
            job_id = args.get('job_id', '')
            if not job_id:
                result = {
                    "error": True,
                    "message": "job_id is required",
                    "timestamp": int(datetime.now().timestamp())
                }
            else:
                result = provider.list_batch_files(job_id)

        elif command == "download_batch_job" or command == "batch_download":
            job_id = args.get('job_id', '')
            if not job_id:
                result = {
                    "error": True,
                    "message": "job_id is required",
                    "timestamp": int(datetime.now().timestamp())
                }
            else:
                output_dir = args.get('output_dir')
                filename = args.get('filename')
                result = provider.download_batch_job(job_id, output_dir, filename)

        # Additional Schemas commands
        elif command == "trades" or command == "get_trades":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            days = int(args.get('days', 1))
            limit = int(args.get('limit', 1000))
            result = provider.get_trades_data(symbols, dataset, days, limit)

        elif command == "imbalance" or command == "get_imbalance":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            days = int(args.get('days', 1))
            result = provider.get_imbalance_data(symbols, dataset, days)

        elif command == "statistics" or command == "get_statistics":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            days = int(args.get('days', 5))
            result = provider.get_statistics_data(symbols, dataset, days)

        elif command == "status" or command == "get_status":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            dataset = args.get('dataset')
            days = int(args.get('days', 5))
            result = provider.get_status_data(symbols, dataset, days)

        elif command == "schema_data" or command == "get_schema_data":
            symbols = args.get('symbols', ['SPY'])
            if isinstance(symbols, str):
                symbols = [s.strip() for s in symbols.split(',')]
            schema = args.get('schema', 'trades')
            dataset = args.get('dataset')
            days = int(args.get('days', 1))
            limit = int(args.get('limit', 1000))
            result = provider.get_schema_data(symbols, schema, dataset, days, limit)

        else:
            result = {
                "error": True,
                "message": f"Unknown command: {command}",
                "available_commands": available_commands,
                "timestamp": int(datetime.now().timestamp())
            }

        # NaN/Infinity-safe: a single NaN from a Databento frame made the whole payload
        # invalid JSON (QJsonDocument rejects it).
        print(fincept_json.dumps(result))

    except Exception as e:
        print(json.dumps({
            "error": True,
            "message": str(e),
            "type": type(e).__name__,
            "timestamp": int(datetime.now().timestamp())
        }))
        sys.exit(1)


if __name__ == "__main__":
    main()

"""
Bars of a run: the user's broker for the symbols the terminal read there, the price store for the rest.

The terminal sends with the request (only for symbols of the broker's own exchanges):
    brokerCandles     {symbol as it was typed: [{t, o, h, l, c, v}, ...]}. t = start of the bar on the
                      exchange's clock, in seconds (a daily bar: midnight of its session), the same
                      tz-naive time the price store's frames carry
    brokerDataSource  the broker's id
    brokerErrors      {symbol: why the broker has no bars of it}
A symbol without broker bars comes from the price store, and the result says so. A contract has no price
there: MCX:GOLD would be read as the US share GOLD.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Sequence

_CONTRACT_EXCHANGES = ('NFO', 'BFO', 'CDS', 'BCD', 'MCX', 'NCO', 'NCDEX')
_MIN_BARS = 5
YAHOO = 'yahoo'


@dataclass
class RunBars:
    frames: Dict[str, Any] = field(default_factory=dict)            # OHLCV frame of each symbol
    provenance: Dict[str, Dict[str, Any]] = field(default_factory=dict)
    errors: Dict[str, str] = field(default_factory=dict)            # symbol -> why it has none
    warnings: List[Dict[str, Any]] = field(default_factory=list)
    source: str = YAHOO                                             # of the traded symbols
    network_calls: int = 0


def combined_source(sources: Sequence[str]) -> str:
    """'yahoo', 'broker:zerodha', or 'broker:zerodha + yahoo' when a run used both."""
    return ' + '.join(sorted(set(sources))) or YAHOO


def describe(source: str) -> str:
    """The data source line of a run that used broker bars."""
    parts = source.split(' + ')
    text = f"Bars from {parts[0].partition(':')[2]} as it delivers them (not adjusted here for splits or dividends)"
    return text + ('; the other symbols from Yahoo Finance (split/dividend-adjusted prices)' if YAHOO in parts else '')


def adjustment(source: str) -> str:
    if not source.startswith('broker:'):
        return 'split+dividend'
    return "the broker's own" + ('; Yahoo: split+dividend' if YAHOO in source.split(' + ') else '')


def _frame(rows, start: str, end: str):
    import pandas as pd
    idx = pd.to_datetime([int(r['t']) for r in rows], unit='s')
    f = pd.DataFrame({'Open': [float(r.get('o', r['c'])) for r in rows],
                      'High': [float(r.get('h', r['c'])) for r in rows],
                      'Low': [float(r.get('l', r['c'])) for r in rows],
                      'Close': [float(r['c']) for r in rows],
                      'Volume': [float(r.get('v', 0) or 0) for r in rows]}, index=idx).sort_index()
    f = f[~f.index.duplicated(keep='last')]
    return f[(f.index >= pd.Timestamp(start)) & (f.index < pd.Timestamp(end) + pd.Timedelta(days=1))]


def load_bars(req: Dict[str, Any], symbols: Sequence[str], benchmark: Optional[str], start: str, end: str,
              interval: str) -> RunBars:
    """Bars of the traded `symbols` and of `benchmark`, all as price_store.normalize_symbol() spells them.
    At most one price-store call; raises what get_bars() raises for a bad date or interval."""
    from base.price_store import get_bars, normalize_symbol
    typed: Dict[str, str] = {}
    for s in req.get('symbols') or []:
        typed.setdefault(normalize_symbol(s), str(s))
    candles = req.get('brokerCandles') if isinstance(req.get('brokerCandles'), dict) else {}
    refused = dict(req.get('brokerErrors') or {})
    broker = str(req.get('brokerDataSource') or 'the broker')

    out = RunBars()
    from_broker: List[str] = []
    for s in symbols:
        name = typed.get(s, s)
        if not candles.get(name):
            continue
        f = _frame(candles[name], start, end)
        if len(f) < _MIN_BARS:
            refused[name] = f'only {len(f)} bars in the period'
            continue
        out.frames[s] = f
        out.provenance[s] = {'bars': len(f), 'firstBar': str(f.index[0])[:10], 'lastBar': str(f.index[-1])[:10],
                             'source': f'broker:{broker}'}
        from_broker.append(s)

    want = []
    for s in symbols:
        if s in out.frames:
            continue
        exchange = typed.get(s, s).upper().partition(':')[0]
        if exchange in _CONTRACT_EXCHANGES:
            why = refused.get(typed[s])
            out.errors[s] = f'Yahoo Finance has no prices of {exchange} contracts' + (f'; {broker}: {why}' if why else '')
        else:
            want.append(s)
    others = list(want)
    if benchmark and benchmark not in out.frames and benchmark not in want:
        others.append(benchmark)
    if others:
        res = get_bars(others, start, end, interval=interval)
        out.frames.update(res.frames)
        out.provenance.update(res.provenance)
        out.errors.update({s: str(e) for s, e in res.errors.items()})
        out.network_calls = res.network_calls

    for s in want:
        why = refused.get(typed.get(s, s))
        if not why:
            continue
        if s in res.frames:
            out.warnings.append({'code': 'BROKER_BARS_MISSING', 'severity': 'warn', 'symbol': s,
                                 'message': f'{broker} gave no bars ({why}); Yahoo Finance was used instead.'})
        else:
            out.errors[s] = f'{out.errors.get(s, "no bars")}; {broker}: {why}'
    if from_broker:
        rest = [s for s in others if s in out.frames]
        out.warnings.append({'code': 'BROKER_BARS', 'severity': 'info', 'symbol': None,
                             'message': f'{", ".join(from_broker)}: bars from {broker} as it delivers them, not adjusted '
                                        f'here for splits or dividends.' +
                                        (f' {", ".join(rest)}: Yahoo Finance, adjusted for both, so dividends count '
                                         f'only there.' if rest else '')})
    out.source = combined_source([f'broker:{broker}' if s in from_broker else YAHOO
                                  for s in symbols if s in out.frames])
    return out

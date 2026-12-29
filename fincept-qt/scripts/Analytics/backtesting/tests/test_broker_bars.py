"""Bars of a run from the user's broker and from the price store (base.broker_bars): which symbol comes
from where, on which dates, and that the result says so. No network: the store is a stand-in."""
import json
import subprocess
import sys

import numpy as np
import pandas as pd
import pytest

from conftest import BT_DIR
import base.price_store as PS
from base.broker_bars import load_bars

START, END = '2024-01-01', '2024-03-29'
DAYS = pd.bdate_range(START, END)


def _candles(price, days=DAYS):
    """As the terminal sends them: seconds of the exchange's clock, a daily bar at its session's midnight."""
    p = price * np.exp(np.cumsum(np.tile([0.01, -0.006, 0.004, -0.009, 0.006], len(days)))[:len(days)])
    return [{'t': int(d.timestamp()), 'o': x, 'h': x * 1.01, 'l': x * 0.99, 'c': x, 'v': 1000}
            for d, x in zip(days, p)]


@pytest.fixture
def store(monkeypatch):
    """Price store with SPY (400), HAL of New York (35), RELIANCE.NS (1200) and GOLD the US share (18)."""
    asked = []

    def get_bars(symbols, start, end, interval='1d', **_):
        asked.append(list(symbols))
        out = PS.BarsResult(network_calls=1)
        for s in symbols:
            p = {'SPY': 400.0, 'HAL': 35.0, 'RELIANCE.NS': 1200.0, 'GOLD': 18.0}.get(s)
            if p is None:
                out.errors[s] = PS.PriceDataError(s, 'UNKNOWN_SYMBOL', f'{s} is not known')
                continue
            out.frames[s] = pd.DataFrame({c: p for c in ('Open', 'High', 'Low', 'Close')} | {'Volume': 1e6}, index=DAYS)
            out.provenance[s] = {'bars': len(DAYS), 'source': 'yahoo'}
        return out
    monkeypatch.setattr(PS, 'get_bars', get_bars)
    return asked


def _load(symbols, benchmark=None, interval='1d', **req):
    return load_bars({'symbols': symbols, 'brokerDataSource': 'zerodha', **req},
                     [PS.normalize_symbol(s) for s in symbols], benchmark, START, END, interval)


def test_a_mixed_basket_takes_each_symbol_from_its_own_source(store):
    r = _load(['RELIANCE.NS', 'SPY'], '^NSEI', brokerCandles={'RELIANCE.NS': _candles(2500)})
    assert store == [['SPY', '^NSEI']]
    assert r.frames['RELIANCE.NS']['Close'].iloc[0] > 2000 and r.frames['SPY']['Close'].iloc[0] == 400
    assert r.source == 'broker:zerodha + yahoo'
    assert r.provenance['RELIANCE.NS']['source'] == 'broker:zerodha' and r.provenance['SPY']['source'] == 'yahoo'
    assert [w['code'] for w in r.warnings] == ['BROKER_BARS']
    assert 'dividends count only there' in r.warnings[0]['message']


def test_the_same_name_in_new_york_is_another_company(store):
    r = _load(['HAL', 'HAL.NS'], brokerCandles={'HAL.NS': _candles(4000)})
    assert r.frames['HAL']['Close'].iloc[0] == 35 and r.frames['HAL.NS']['Close'].iloc[0] > 3000


def test_a_name_is_found_as_it_was_typed(store):
    r = _load(['NSE:RELIANCE'], brokerCandles={'NSE:RELIANCE': _candles(2500)})
    assert list(r.frames) == ['RELIANCE.NS'] and r.source == 'broker:zerodha' and store == []


def test_without_an_answer_of_the_broker_yahoo_is_used_and_named(store):
    r = _load(['RELIANCE.NS', 'SPY'], brokerErrors={'RELIANCE.NS': 'The session has expired.'})
    assert r.source == 'yahoo' and r.frames['RELIANCE.NS']['Close'].iloc[0] == 1200
    assert [(w['code'], w['symbol']) for w in r.warnings] == [('BROKER_BARS_MISSING', 'RELIANCE.NS')]
    assert 'The session has expired.' in r.warnings[0]['message'] and 'Yahoo Finance was used' in r.warnings[0]['message']


def test_neither_has_it(store):
    r = _load(['XYZ.NS'], brokerErrors={'XYZ.NS': 'unknown name'})
    assert not r.frames and r.errors['XYZ.NS'] == 'XYZ.NS is not known; zerodha: unknown name'


def test_a_contract_is_never_read_as_a_us_share(store):
    r = _load(['MCX:GOLD'], brokerErrors={'MCX:GOLD': 'no permission'})
    assert not r.frames and store == [] and 'no permission' in r.errors['GOLD']
    r = _load(['MCX:GOLD'], brokerCandles={'MCX:GOLD': _candles(62000)})
    assert r.frames['GOLD']['Close'].iloc[0] > 50000


def test_too_few_bars_count_as_none(store):
    r = _load(['RELIANCE.NS'], brokerCandles={'RELIANCE.NS': _candles(2500, DAYS[:3])})
    assert r.source == 'yahoo' and 'only 3 bars' in r.warnings[0]['message']


def test_bars_lie_on_the_exchanges_clock_and_in_the_period(store):
    days = pd.bdate_range('2023-12-20', '2024-04-10')
    f = _load(['RELIANCE.NS'], brokerCandles={'RELIANCE.NS': _candles(2500, days)}).frames['RELIANCE.NS']
    assert f.index.equals(DAYS) and f.index.tz is None
    opens = pd.date_range('2024-03-28 09:15', periods=25, freq='15min')
    f = _load(['RELIANCE.NS'], interval='15m',
              brokerCandles={'RELIANCE.NS': _candles(2500, opens)}).frames['RELIANCE.NS']
    assert f.index[0] == pd.Timestamp('2024-03-28 09:15') and len(f) == 25


@pytest.mark.parametrize('engine', ['vectorbt', 'bt', 'zipline', 'backtestingpy'])
def test_every_engine_states_the_source_and_the_adjustment(engine):
    """The provider process as the terminal runs it; every symbol from the broker, so nothing is downloaded."""
    if engine == 'bt':
        pytest.importorskip('bt')
    if engine == 'backtestingpy':
        pytest.importorskip('backtesting')
    req = {'symbols': ['NSE:RELIANCE'], 'startDate': START, 'endDate': END, 'interval': '1d',
           'initialCapital': 100000, 'riskFreeSource': 'rate', 'riskFreeRate': 0.0,
           'strategy': {'type': 'sma_crossover', 'params': {'fastPeriod': 3, 'slowPeriod': 8}},
           'brokerCandles': {'NSE:RELIANCE': _candles(2500)}, 'brokerDataSource': 'zerodha', 'brokerErrors': {}}
    p = subprocess.run([sys.executable, '-B', str(BT_DIR / engine / f'{engine}_provider.py'), 'run_backtest', '--stdin'],
                       input=json.dumps(req), capture_output=True, text=True, timeout=300)
    out = json.loads(p.stdout.strip().splitlines()[-1])
    assert out.get('success'), (out, p.stderr[-800:])
    prov = out['data']['provenance']
    assert prov['dataSource'] == 'broker:zerodha' and prov['adjustment'] == "the broker's own"
    assert prov['firstBar'] == START and prov['bars'] == len(DAYS)
    assert out['data']['assumptions']['dataSource'].startswith('Bars from zerodha')
    assert any(w['code'] == 'BROKER_BARS' for w in out['data']['warnings'])

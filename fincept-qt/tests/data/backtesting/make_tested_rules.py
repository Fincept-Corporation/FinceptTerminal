"""
Writes tests/data/backtesting/tested_rules.json: on which bars the Python backtest engines hold a position, for
tst_tested_rules.cpp to compare with the Algo Trading rules of src/services/algo_trading/TestedRules.cpp.

    python tests/data/backtesting/make_tested_rules.py        (numpy and pandas; no backtest library needed)

The bars are made up: a random walk with trends and quiet stretches, prices rounded to cents, which
gives every rule something to do. A position is held from the bar whose close decides it.
"""
import json
import os
import sys

import numpy as np
import pandas as pd

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..', '..', 'scripts', 'Analytics', 'backtesting')
sys.dont_write_bytecode = True
for sub in ('', 'vectorbt', 'bt', 'backtestingpy', 'zipline'):
    sys.path.insert(0, os.path.join(ROOT, sub))

import bt_strategies  # noqa: E402
import btp_strategies  # noqa: E402
import vbt_indicators  # noqa: E402
import vbt_strategies  # noqa: E402
import zl_api  # noqa: E402
import zl_strategies  # noqa: E402

N = 420
rng = np.random.default_rng(11)
drift = np.repeat(rng.normal(0, 0.006, N // 30), 30)
close = 100 * np.exp(np.cumsum(drift + rng.normal(0, 0.014, N)))
open_ = np.concatenate([[100.0], close[:-1]]) * (1 + rng.normal(0, 0.003, N))
high = np.maximum(open_, close) * (1 + rng.uniform(0, 0.012, N))
low = np.minimum(open_, close) * (1 - rng.uniform(0, 0.012, N))
o, h, l, c = (np.round(x, 2) for x in (open_, high, low, close))
h, l = np.maximum.reduce([h, o, c]), np.minimum.reduce([l, o, c])
v = np.round(rng.uniform(5e5, 2e6, N))

frame = pd.DataFrame({'Open': o, 'High': h, 'Low': l, 'Close': c, 'Volume': v},
                     index=pd.date_range('2023-01-02', periods=N, freq='D'))


def held(entry, exit_):
    """An exit wins over an entry of the same bar, as in all four engines."""
    out, pos = [], False
    for e, x in zip(entry, exit_):
        pos = False if x else (True if e else pos)
        out.append(pos)
    return out


def vectorbt(sid, p):
    return held(*vbt_strategies.build_signals(sid, vbt_indicators.TA(o, h, l, c, v), p))


def bt(sid, p):
    return held(*bt_strategies.BUILDERS[sid](bt_strategies.Bars(o, h, l, c, v), p))


def backtestingpy(sid, p):
    s = btp_strategies.build_signals(sid, btp_strategies.TA(o, h, l, c, v), p)
    return held(s['e'], s['x'] if s['f'] is None else s['x'] | s['f'])


class Panel:
    n = N
    dates = frame.index
    open, high, low, close, volume = (x.reshape(-1, 1) for x in (o, h, l, c, v))


def zipline(sid, p):
    init, handle = zl_strategies.STRATEGIES[sid]['build'](p)
    targets = zl_api.run_algorithm(init, handle, zl_api.Bars(Panel, {'X': frame}, ['X']), p).targets[:, 0]
    out, pos = [], False
    for t in targets:
        pos = pos if np.isnan(t) else bool(t > 0)
        out.append(pos)
    return out


CASES = [
    (vectorbt, 'sma_crossover', {}), (vectorbt, 'sma_crossover', {'fastPeriod': 5, 'slowPeriod': 35}),
    (vectorbt, 'ema_crossover', {}), (vectorbt, 'macd', {}),
    (vectorbt, 'macd', {'fastPeriod': 8, 'slowPeriod': 21, 'signalPeriod': 5}),
    (vectorbt, 'adx_trend', {}), (vectorbt, 'triple_ma', {}), (vectorbt, 'mean_reversion', {'zThreshold': 1.5}),
    (vectorbt, 'bollinger_bands', {}), (vectorbt, 'rsi', {}), (vectorbt, 'stochastic', {}),
    (vectorbt, 'momentum', {}), (vectorbt, 'momentum', {'lookback': 15, 'threshold': 2.5}),
    (vectorbt, 'dual_momentum', {'threshold': 1.0}), (vectorbt, 'breakout', {}),
    (vectorbt, 'macd_adx', {}), (vectorbt, 'bollinger_rsi', {'oversold': 40, 'overbought': 65}),
    (vectorbt, 'williams_r', {}), (vectorbt, 'cci', {}),
    (bt, 'sma_crossover', {}), (bt, 'ema_crossover', {}), (bt, 'macd', {}), (bt, 'adx_trend', {}),
    (bt, 'mean_reversion', {'threshold': 1.5}), (bt, 'mean_reversion', {'threshold': 1.5, 'exitZ': 0.7}),
    (bt, 'bollinger_bands', {}), (bt, 'rsi', {}), (bt, 'stochastic', {}), (bt, 'breakout', {}), (bt, 'momentum', {}),
    (zipline, 'sma_crossover', {}), (zipline, 'ema_crossover', {}), (zipline, 'macd', {}), (zipline, 'adx_trend', {}),
    (zipline, 'triple_ma', {}), (zipline, 'bollinger_bands', {}), (zipline, 'rsi', {}),
    (zipline, 'mean_reversion', {'threshold': 1.5, 'exitZ': -0.4}), (zipline, 'stochastic', {}),
    (zipline, 'williams_r', {}), (zipline, 'cci', {}), (zipline, 'momentum', {}), (zipline, 'macd_zero_cross', {}),
    (zipline, 'breakout', {}), (zipline, 'rsi_macd', {}), (zipline, 'macd_adx', {}),
    (zipline, 'bollinger_rsi', {'rsiOversold': 40}),
    (backtestingpy, 'sma_crossover', {}), (backtestingpy, 'ema_crossover', {}), (backtestingpy, 'macd', {}),
    (backtestingpy, 'macd_zero_cross', {}), (backtestingpy, 'triple_ma', {}), (backtestingpy, 'ichimoku', {}),
    (backtestingpy, 'mean_reversion', {'zThreshold': 1.5}), (backtestingpy, 'bollinger_bands', {}),
    (backtestingpy, 'stochastic', {}), (backtestingpy, 'williams_r', {}), (backtestingpy, 'momentum', {}),
    (backtestingpy, 'dual_momentum', {}), (backtestingpy, 'cci', {}), (backtestingpy, 'breakout', {'atrStop': 0}),
    (backtestingpy, 'mfi', {}),
]

cases = []
for engine, sid, params in CASES:
    pos = engine(sid, params)
    changes = sum(a != b for a, b in zip(pos, pos[1:]))
    if changes < 2:
        sys.exit(f'{engine.__name__} {sid} {params}: only {changes} changes, nothing to compare')
    cases.append({'engine': engine.__name__, 'strategy': sid, 'params': params,
                  'held': ''.join('1' if x else '0' for x in pos)})

with open(os.path.join(HERE, 'tested_rules.json'), 'w', encoding='utf-8', newline='\n') as f:
    json.dump({'bars': [[float(x) for x in row] for row in zip(o, h, l, c, v)], 'cases': cases}, f,
              separators=(',', ':'))
    f.write('\n')
print(len(cases), 'cases', N, 'bars')

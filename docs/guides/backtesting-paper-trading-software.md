# Free backtesting and paper trading software

Fincept Terminal lets you backtest a trading strategy on historical prices and then practise it with a paper trading account, on your own PC, Mac or Linux machine. Both are free and open source.

![Backtesting software showing an equity curve and trade statistics](../../images/Backtesting.png)

## Five backtesting engines

| Engine | What it runs |
|---|---|
| **Backtesting.py** | The backtesting.py library: one symbol, event by event |
| **bt** | Portfolio strategies with the bt library: risk parity, minimum variance, momentum, equal weight |
| **VectorBT style** | Fast vectorized signals and parameter sweeps on Fincept's own simulator |
| **Zipline style** | `initialize` / `handle_data` algorithms and scheduled rebalancing |
| **Fincept** | Python strategies in the QuantConnect LEAN style, including many LEAN examples |

## Checks against overfitting

- **Parameter optimization** with a deflated Sharpe ratio and probability of overfitting
- **Walk-forward analysis**, re-optimized on every training window
- **Monte Carlo simulation** of the trade results
- **Costs included:** commission, slippage and a choice of fill timing

Each result names the engine and the assumptions behind it, so two runs can be compared fairly.

## Paper trading

- Simulated orders for stocks and crypto at market prices
- Positions, profit and loss, and order history
- Algo strategies can run on the paper account before they touch real money

## Quick start

1. [Install Fincept Terminal](install-fincept-terminal-windows-mac-linux.md) and choose the full analytics libraries during setup.
2. Open **Backtesting**, pick an engine and a strategy such as an SMA crossover.
3. Enter a symbol, for example `AAPL`, `SHOP.TO` or `SAP.DE`, and press run.
4. Run the walk-forward test before you trust the result.

## Questions

**Can I backtest Indian, Canadian or European stocks?** Yes, with any symbol your data source covers. See the [exchange symbol list](free-stock-market-data-api-python.md#stock-exchange-symbols).

**Do I need to code?** No. Ready-made strategies have input fields. Python is there when you want it.

**Does a good backtest mean a good strategy?** No. Past results do not predict future returns. That is why the overfitting checks matter.

[Back to Fincept Terminal](../../README.md) · [Algo trading software](algorithmic-trading-software-broker-api.md) · [Options pricing and DCF](options-pricing-dcf-portfolio-optimization.md)

# Open-source algorithmic trading software with broker APIs

Fincept Terminal is free algo trading software for Windows, macOS and Linux. Build a strategy, scan a market, backtest the rules, then run them on paper or through your own broker account.

![Algorithmic trading strategy builder in Fincept Terminal](../../images/AlgoTrading.png)

## From idea to order

1. **Build** entry and exit rules in the strategy builder, without code.
2. **Scan** a list of stocks for the same rules.
3. **Backtest** on historical candles with the native C++ engine.
4. **Deploy on paper** and watch the simulated fills.
5. **Go live** through your broker, with a daily loss limit, a maximum number of entries and a trading window.

Prefer flowcharts? The Node Editor has market data, trading, safety and notification nodes. Prefer Python? Use the [backtesting engines](backtesting-paper-trading-software.md).

## Supported broker APIs

| Region | Brokers |
|---|---|
| **United States** | Alpaca, Interactive Brokers (IBKR), Tradier |
| **Canada** | Interactive Brokers |
| **Europe and United Kingdom** | Saxo Bank, Interactive Brokers |
| **India** | Zerodha (Kite Connect), Angel One (SmartAPI), Upstox, Fyers, Dhan, Groww, Kotak Neo, ICICI Direct, IIFL, 5paisa, AliceBlue, Shoonya, Flattrade, Motilal Oswal, Paytm Money, Samco, Tradejini |
| **Any region** | MetaTrader 4 and MetaTrader 5 accounts |
| **Crypto** | See the [crypto trading terminal](crypto-trading-terminal-prediction-markets.md) |

You need an account and API access with the broker. Some brokers charge for their API, and what you may trade depends on your country and account.

In other markets, including Japan, South Korea, Taiwan, Hong Kong, Singapore and Indonesia, research, backtesting and paper trading work without a local broker connection.

## Safety

- Every strategy starts in paper mode; live mode shows a clear real-money warning.
- Broker keys are stored encrypted on your computer.
- Orders go from your computer to your broker, not through a Fincept trading server.

## Questions

**Is there free algo trading software for Zerodha or Angel One?** Yes. Connect either account in Equity Trading. The broker's own API terms and fees still apply.

**Can I use Alpaca paper trading?** Yes, and the terminal also has its own paper account that needs no broker.

**Is algorithmic trading legal?** In most countries, yes, but the rules differ. In India, check SEBI's rules for retail API trading; elsewhere, ask your broker.

[Back to Fincept Terminal](../../README.md) · [Install](install-fincept-terminal-windows-mac-linux.md) · [MCP server for AI agents](mcp-server-stock-market-data.md)

<sub>Trading can lose money. Nothing here is investment advice.</sub>

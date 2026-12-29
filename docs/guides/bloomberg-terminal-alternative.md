# Free, open-source Bloomberg Terminal alternative

Fincept Terminal is a free Bloomberg Terminal alternative for individual investors, students, quants and small teams. It is a native desktop app for Windows, macOS and Linux, and the full source code is on GitHub under AGPL-3.0.

![Fincept Terminal dashboard, a free Bloomberg Terminal alternative](../../images/Dashboard.png)

## Fincept Terminal vs Bloomberg Terminal

| | Fincept Terminal (open source) | Bloomberg Terminal |
|---|---|---|
| **Price** | Free | [About $31,980 a year for one seat](https://www.koyfin.com/blog/bloomberg-terminal-cost/) (2026, reported) |
| **Source code** | Open, AGPL-3.0 | Closed |
| **Market data** | Your own sources: broker, exchange feeds, Yahoo Finance, 204 connectors | Licensed by Bloomberg, real-time |
| **AI** | 37 agents, your own LLM key or a local model | Built in |
| **Trading** | Paper trading, live trading through your broker | Professional execution network |
| **Extend it** | Python scripts, C++ screens, node editor, MCP | Excel add-in, API |
| **Chat network** | No | Yes |

**Choose Bloomberg** if you need its licensed real-time data, bond liquidity or chat network.
**Choose Fincept Terminal** if you want research, valuation, backtesting and economic data without a subscription.

## What replaces what

| You need | In Fincept Terminal |
|---|---|
| Company overview, financials, estimates, peers | Equity Research |
| Discounted cash flow and quality scores | Equity Research › Valuation |
| Option chains and Greeks | Derivatives, Surface Analytics |
| Stock screening | Screener |
| Economic series and calendars | Economics, DBnomics, Gov Data |
| Portfolio risk and attribution | Portfolio |
| News | News, with RSS feeds you choose |
| Automation | Node Editor, Algo Trading, Python |

## Looking for an OpenBB alternative?

OpenBB [announced in August 2026](https://didierlopes.com/blog/openbb-is-shutting-down-and-going-open-source/) that it was winding down its company and open-sourcing its products. The two projects differ in shape: OpenBB is a Python data platform, while Fincept Terminal is a ready-made desktop app with screens, trading and AI agents. An OpenBB connector is included if you want both.

## Questions

**Is there a free Bloomberg Terminal for students?** Many universities offer Bloomberg access in their library. At home, Fincept Terminal is free and needs no student status.

**Is the data real-time?** It depends on the source you connect. Broker and crypto exchange feeds stream live; free sources such as Yahoo Finance can be delayed.

**Can a company use it?** Yes, under AGPL-3.0. Firms that want no copyleft duties use [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise).

## Next steps

- [Install on Windows, macOS or Linux](install-fincept-terminal-windows-mac-linux.md)
- [AI stock analysis and agents](ai-stock-analysis-agents.md)
- [Free stock market data APIs](free-stock-market-data-api-python.md)
- [Back to Fincept Terminal](../../README.md)

<sub>Bloomberg and Bloomberg Terminal are trademarks of Bloomberg Finance L.P. Fincept is not affiliated with Bloomberg or OpenBB.</sub>

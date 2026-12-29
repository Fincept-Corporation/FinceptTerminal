# China A-share data with AkShare in Python

Fincept Terminal has a built-in AkShare screen and 25 AkShare modules for Chinese market data: A-shares (A股), Hong Kong stocks, funds, bonds, futures and macro data. No API key is needed.

```bash
pip install akshare
cd fincept-qt/scripts
python akshare_economics_china.py get_all_endpoints
python akshare_data.py get_all_endpoints
```

## What is covered

| Data | Script |
|---|---|
| **A-shares and Hong Kong stocks** | `akshare_data.py`, `akshare_stocks_realtime.py`, `akshare_stocks_historical.py` |
| **Financial statements and shareholders** | `akshare_stocks_financial.py`, `akshare_stocks_holders.py` |
| **Money flow, margin trading, Dragon-Tiger list** | `akshare_analysis.py`, `akshare_stocks_funds.py`, `akshare_stocks_margin.py` |
| **Sector and concept boards** | `akshare_stocks_board.py` |
| **Funds and ETFs** | `akshare_funds_expanded.py` |
| **Bonds and convertibles** | `akshare_bonds.py` |
| **Futures and options** | `akshare_futures.py`, `akshare_derivatives.py` |
| **China macro: GDP, CPI, PPI, PMI, trade** | `akshare_economics_china.py`, `akshare_macro.py` |
| **News and sentiment** | `akshare_news.py`, `akshare_alternative.py` |
| **BaoStock daily bars** | `baostock_data.py` (install the `baostock` package first) |
| **China, Hong Kong and US: statements, ready-made ratios, announcements, screener** | `wmshare_data.py` (works as a guest; your own WinMale keys raise the allowance) |

## Chinese exchanges

| Exchange | Code | Trades |
|---|---|---|
| Shanghai Stock Exchange | SSE | A-shares, STAR Market, bonds, ETFs |
| Shenzhen Stock Exchange | SZSE | A-shares, ChiNext |
| Hong Kong Exchange | HKEX | Main Board, GEM |
| Shanghai Futures Exchange | SHFE | Metals, energy |
| Dalian and Zhengzhou exchanges | DCE, CZCE | Agriculture, chemicals |
| China Financial Futures Exchange | CFFEX | Index and bond futures |

## Good to know

- AkShare collects public web pages. A source can change or block a request without notice.
- Some answers are in Chinese.
- The website of the National Bureau of Statistics refuses automated clients, so macro data comes through AkShare.

## Questions

**Can an AI agent use AkShare?** Yes. The terminal's [MCP server](mcp-server-stock-market-data.md) lets Claude Code or Codex run these scripts.

**Can I trade A-shares?** There is no A-share broker connection. You can research, backtest and use paper trading.

[Back to Fincept Terminal](../../README.md) · [简体中文](../translations/README.zh-CN.md) · [繁體中文](../translations/README.zh-TW.md) · [Global stock data](free-stock-market-data-api-python.md)

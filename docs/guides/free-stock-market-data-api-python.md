# Free stock market data APIs in Python

Fincept Terminal ships ready-made Python connectors for stock market data: quotes, price history, fundamentals, SEC filings, options and news. Run them inside the terminal or on the command line. Each one prints JSON.

```bash
cd fincept-qt/scripts
python yfinance_data.py quote AAPL        # stock quote, no API key
python sec_data.py cik_map AAPL           # SEC EDGAR
python cftc_data.py cot_data              # Commitments of Traders
python fetch_company_news.py topic BUSINESS
```

## Without an API key

| Source | Script | Data |
|---|---|---|
| **Yahoo Finance** | `yfinance_data.py` | Global stocks, ETFs, indices, forex, crypto, options |
| **SEC EDGAR** | `sec_data.py`, `sec_xbrl_data.py` | 10-K, 10-Q, 8-K, insider trades, company facts |
| **Cboe VIX** | `cboe_vix_data.py` | VIX history and term structure |
| **CFTC** | `cftc_data.py` | Futures positioning (COT reports) |
| **CoinGecko** | `coingecko.py` | Crypto prices and market cap |
| **Multpl** | `multpl_data.py` | S&P 500 P/E ratio and yield history |
| **OpenFIGI** | `openfigi_data.py` | Instrument identifiers |
| **Company news** | `fetch_company_news.py` | Headlines by company or topic |

There are also connectors for Nasdaq (`nasdaq_data.py`) and Cboe quotes (`cboe_data.py`), but these sites often refuse automated requests.

## With your own key

Alpha Vantage (`alphavantage_data.py`), Financial Modeling Prep (`fmp_data.py`), Trading Economics (`trading_economics_data.py`), Polygon.io, Finnhub, Tiingo, Twelve Data, EODHD, Intrinio, Marketstack, SimFin and Quiver Quantitative. Several have a free tier. Save keys in **Settings › Credentials**.

## Stock exchange symbols

With Yahoo Finance, add the suffix of the exchange to the ticker:

| Market | Suffix | Example |
|---|---|---|
| **United States** (NYSE, Nasdaq) | none | `AAPL` |
| **Canada** (Toronto, TSX) | `.TO` | `SHOP.TO` |
| **United Kingdom** (London) | `.L` | `HSBA.L` |
| **Germany** (Xetra) | `.DE` | `SAP.DE` |
| **France** (Paris) | `.PA` | `MC.PA` |
| **Italy** (Milan) | `.MI` | `ENEL.MI` |
| **Spain** (Madrid) | `.MC` | `ITX.MC` |
| **Netherlands** (Amsterdam) | `.AS` | `ASML.AS` |
| **Switzerland** (SIX) | `.SW` | `NESN.SW` |
| **India** (NSE, BSE) | `.NS`, `.BO` | `RELIANCE.NS` |
| **Japan** (Tokyo) | `.T` | `7203.T` |
| **Hong Kong** | `.HK` | `0700.HK` |
| **China** (Shanghai, Shenzhen) | `.SS`, `.SZ` | `600519.SS` |
| **Taiwan** | `.TW` | `2330.TW` |
| **South Korea** (KRX) | `.KS` | `005930.KS` |
| **Singapore** (SGX) | `.SI` | `D05.SI` |
| **Indonesia** (IDX) | `.JK` | `BBCA.JK` |
| **Australia** (ASX) | `.AX` | `BHP.AX` |

## Questions

**Is Yahoo Finance data real-time?** Some of it. Many exchanges are delayed. For live prices, connect a [broker](algorithmic-trading-software-broker-api.md).

**May I publish this data?** Usually not. Each source has its own terms, and most free data is for personal use.

**Where is the full list?** In the terminal under **Data Sources › Catalog**: 205 connectors, of which 144 work without a key. See also [economic data](free-economic-data-api-fred-imf-world-bank.md), [China A-shares](china-a-share-data-akshare.md) and [alternative data](satellite-maritime-geopolitical-data.md).

[Back to Fincept Terminal](../../README.md) · [Script reference](../../fincept-qt/scripts/README.md)

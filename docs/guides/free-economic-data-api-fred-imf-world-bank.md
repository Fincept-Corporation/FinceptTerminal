# Free economic data APIs: FRED, IMF, World Bank, ECB, OECD

Fincept Terminal connects to official economic data from central banks, statistics offices and international organisations. Chart GDP, inflation, interest rates, jobs and trade in the desktop app, or call the same connectors from Python and get JSON.

![Economic data screen with FRED, IMF and World Bank sources](../../images/Economics.png)

```bash
cd fincept-qt/scripts
python worldbank_data.py countries
python imf_data.py comprehensive_economic_data USA
python oecd_data.py gdp_real
python ecb_data.py available_categories
python fred_data.py series GDP            # needs a free FRED API key
```

## Global sources

| Source | Script | Key | Data |
|---|---|---|---|
| **World Bank** | `worldbank_data.py` | No | Development indicators for 200+ countries |
| **IMF** | `imf_data.py` | No | World Economic Outlook, reserves, trade |
| **OECD** | `oecd_data.py` | No | GDP, prices and jobs in member countries |
| **WTO** | `wto_data.py` | No | World trade |
| **WITS** | `wits_trade_data.py` | No | Tariffs and trade flows |
| **UNESCO** | `unesco_data.py` | No | Education and science |
| **EconDB** | `econdb_data.py` | No for lists | Macro series for many countries |
| **Economic calendar** | `economic_calendar.py` | No | Upcoming releases |

## By country and region

| Region | Sources |
|---|---|
| **United States** | FRED (`fred_data.py`, key), BLS (`bls_data.py`, key), BEA (`bea_data.py`, key), Federal Reserve (`federal_reserve_data.py`), Treasury (`fiscal_data.py`, `government_us_data.py`), EIA energy (`eia_data.py`), Census (key), Congress.gov (`congress_gov_data.py`, key) |
| **Canada** | Statistics Canada (`statcan_data.py`), Bank of Canada (`boc_data.py`), Open Government (`canada_gov_api.py`) |
| **United Kingdom** | ONS (`ons_data.py`), Bank of England, data.gov.uk (`datagovuk_api.py`) |
| **European Union** | ECB (`ecb_data.py`), Eurostat (`eurostat_data.py`), ENTSO-E power (key) |
| **Germany, France, Spain** | GovData (`govdata_de_api_complete.py`), data.gouv.fr (`french_gov_api.py`), datos.gob.es (`spain_data.py`) |
| **Switzerland and Nordics** | Swiss National Bank, opendata.swiss (`swiss_gov_api.py`), Statistics Sweden (`scb_data.py`), Riksbank, Norges Bank, Statistics Finland |
| **Japan** | e-Stat (`estat_japan_api.py`, key), Bank of Japan (`boj_fetcher.py`) |
| **Asia-Pacific** | Asian Development Bank (`adb_data.py`), Singapore (`datagovsg_data.py`), Hong Kong (`data_gov_hk_api.py`), Bank Negara Malaysia, Australia (`datagov_au_api.py`), Reserve Bank of Australia |
| **China** | See [China A-share and macro data](china-a-share-data-akshare.md) |
| **Africa and Latin America** | openAFRICA (`openafrica_api.py`), Banco Central do Brasil |
| **Any CKAN portal** | `universal_ckan_api.py` for open-data portals in several countries |

## Add a key

Request a free key from [FRED](https://fred.stlouisfed.org/docs/api/api_key.html), [BEA](https://apps.bea.gov/API/signup/) or [BLS](https://www.bls.gov/developers/), then save it in **Settings › Credentials**.

## Questions

**Is there a free alternative to a paid macro data API?** Yes. Most official sources above are free and need no key.

**Can I download the data?** Yes. Every connector returns JSON, and the terminal exports tables.

[Back to Fincept Terminal](../../README.md) · [Stock market data APIs](free-stock-market-data-api-python.md) · [Satellite and maritime data](satellite-maritime-geopolitical-data.md)

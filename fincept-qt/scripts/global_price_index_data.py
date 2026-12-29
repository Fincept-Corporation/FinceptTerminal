"""
Global Price Index Data Fetcher
Various global price indices: Big Mac Index, Economist commodity indices,
CPI comparisons, PPP rates — fetched from public sources.
"""
import sys
import json
import os
import requests
from typing import Dict, Any, Optional, List

import fincept_connector as fc

BASE_URL = "https://raw.githubusercontent.com"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)
session.headers.update({"Accept": "application/json, text/csv, */*"})

BIG_MAC_CSV_URL = "https://raw.githubusercontent.com/TheEconomist/big-mac-data/master/output-data/big-mac-full-index.csv"
IMF_WEO_BASE = "https://www.imf.org/external/datamapper/api/v1"
WB_API_BASE = "https://api.worldbank.org/v2"


def _make_request(endpoint: str, params: Dict = None) -> Any:
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.HTTPError as e:
        return {"error": f"HTTP {e.response.status_code}: {str(e)}"}
    except requests.exceptions.RequestException as e:
        return {"error": f"Request failed: {str(e)}"}
    except (json.JSONDecodeError, ValueError) as e:
        return {"error": f"JSON decode error: {str(e)}"}


def _fetch_csv_as_records(url: str, limit: int = None) -> Any:
    """Every row of a CSV (quoted fields with commas handled), numeric columns as numbers."""
    import csv
    import io

    try:
        resp = session.get(url, timeout=30)
        resp.raise_for_status()
        reader = csv.DictReader(io.StringIO(resp.text.strip()))
        records = []
        for row in reader:
            records.append({(k or "").strip(): (v or "").strip() for k, v in row.items() if k})
            if limit and len(records) >= limit:
                break
        if not records:
            return {"error": "Empty CSV"}
        fc.numeric_columns(records)
        return records
    except Exception as e:
        return {"error": f"CSV fetch failed: {str(e)}"}


def get_big_mac_index(year: int = None) -> Any:
    """The latest Big Mac release (one row per country), or every release of `year`."""
    records = _fetch_csv_as_records(BIG_MAC_CSV_URL)
    if isinstance(records, dict) and "error" in records:
        return records
    if year:
        records = [r for r in records if str(r.get("date", "")).startswith(str(year))]
    else:
        latest = max((str(r.get("date", "")) for r in records), default="")
        records = [r for r in records if str(r.get("date", "")) == latest]
    return {"index": "Big Mac Index", "source": "The Economist",
            "year_filter": year, "count": len(records), "data": records}


# type -> column of the World Bank Pink Sheet's index table (2010=100)
COMMODITY_INDICES = {
    "energy": "Energy",
    "non_energy": "Non-energy",
    "agriculture": "Agriculture",
    "metals": "Metals & Minerals",
    "food": "Food",
    "precious_metals": "Precious Metals",
    "total": "Total Index",
}


def get_economist_commodity_index(type_: str = "energy",
                                    start_date: str = None, end_date: str = None) -> Any:
    """Monthly World Bank commodity price index (the Economist's own index is not public)."""
    import world_bank_commodity_data as pink

    name = COMMODITY_INDICES.get(type_.lower())
    if name is None:
        return {"error": f"Unknown index {type_!r}. Choose one of: {', '.join(COMMODITY_INDICES)}", "code": "bad_args"}
    try:
        start_year = int(start_date[:4]) if start_date else 2000
        end_year = int(end_date[:4]) if end_date else None
    except ValueError:
        return {"error": "start_date and end_date must begin with a year, such as 2020-01", "code": "bad_args"}
    answer = pink.get_commodity_index(start_year, end_year)
    if "error" in answer:
        return answer
    # The workbook writes "Metals  & Minerals" with two blanks
    series = {" ".join(k.split()): v for k, v in answer["data"].items()}.get(name)
    if not series:
        return {"error": f"The World Bank has no index named {name!r} in this period", "code": "no_data"}
    return {"index_type": type_, "indicator": name, "unit": f"Index, {answer['base']}", "updated": answer["updated"],
            "source": "World Bank Pink Sheet", "data": series}


def _wb_values(country: str, indicator: str, date: str = None) -> Any:
    """[{year, value}, ...] newest first (without `date` only the latest value), or {"error": ...}."""
    url = f"{WB_API_BASE}/country/{country}/indicator/{indicator}"
    params = {"format": "json", "per_page": 200, **({"date": date} if date else {"mrnev": 1})}
    try:
        response = session.get(url, params=params, timeout=30)
        response.raise_for_status()
        data = response.json()
    except requests.exceptions.RequestException as e:
        message = fc.request_error("World Bank API", e)
        return {"error": message, "code": fc.classify_error(message)}
    except ValueError:
        return {"error": "World Bank API returned a response that is not JSON", "code": "upstream_down"}
    rows = [{"country": (r.get("country") or {}).get("value"), "year": r.get("date"), "value": r["value"]}
            for r in (data[1] if isinstance(data, list) and len(data) > 1 and data[1] else []) if r.get("value") is not None]
    return rows or {"error": f"The World Bank has no data for {country}", "code": "no_data"}


def get_cpi_comparison(countries: str = "US,GB,DE,JP", year: int = None) -> Any:
    """The CPI of each country in a year; without one its latest, and the row says which year that is."""
    country_list = [c.strip().upper() for c in countries.split(',') if c.strip()]
    results = {}
    for country in country_list:
        rows = _wb_values(country, "FP.CPI.TOTL", str(year) if year else None)
        results[country] = rows if isinstance(rows, dict) else {"country": rows[0]["country"], "year": rows[0]["year"],
                                                                "cpi": rows[0]["value"]}
    return {"indicator": "CPI (2010=100)", "year": year or "latest", "countries": results}


def get_ppp_rates(country: str = "US", year: int = None) -> Any:
    rows = _wb_values(country, "PA.NUS.PPP", f"2015:{year or fc.ago(fmt='%Y')}")
    if isinstance(rows, dict):
        return rows
    return {"country": country, "indicator": "PPP conversion factor (LCU per intl $)",
            "data": [{"year": r["year"], "ppp_rate": r["value"]} for r in rows]}


def get_price_level_index(country: str = "US", year: int = None) -> Any:
    """The price level against the United States: PPP conversion factor over market exchange rate (0.25 = a
    dollar changed at the bank buys four times as much). Both are published; their ratio no longer is."""
    period = f"2015:{year or fc.ago(fmt='%Y')}"
    ppp = _wb_values(country, "PA.NUS.PPP", period)
    rate = _wb_values(country, "PA.NUS.FCRF", period)
    for rows in (ppp, rate):
        if isinstance(rows, dict):
            return rows
    by_year = {r["year"]: r["value"] for r in rate}
    return {"country": country, "country_name": ppp[0]["country"],
            "indicator": "Price level ratio of PPP conversion factor (GDP) to market exchange rate",
            "data": [{"year": r["year"], "price_level": round(r["value"] / by_year[r["year"]], 4)}
                     for r in ppp if by_year.get(r["year"])]}


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "big_mac":
        year = int(args[1]) if len(args) > 1 and args[1] else None
        result = get_big_mac_index(year)
    elif command == "commodity_index":
        type_ = args[1] if len(args) > 1 else "energy"
        start_date = args[2] if len(args) > 2 and args[2] else None
        end_date = args[3] if len(args) > 3 and args[3] else None
        result = get_economist_commodity_index(type_, start_date, end_date)
    elif command == "cpi_comparison":
        countries = args[1] if len(args) > 1 else "US,GB,DE,JP"
        year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_cpi_comparison(countries, year)
    elif command == "ppp":
        country = args[1] if len(args) > 1 else "US"
        year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_ppp_rates(country, year)
    elif command == "price_level":
        country = args[1] if len(args) > 1 else "US"
        year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_price_level_index(country, year)
    print(json.dumps(result))


if __name__ == "__main__":
    main()

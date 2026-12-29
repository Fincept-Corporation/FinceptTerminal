"""
Our World in Data CO2 & Energy Data Fetcher
CO2 emissions, energy mix, per-capita emissions for all countries
via OWID GitHub raw CSV (no key required).
CO2 columns are in million tonnes, per-capita columns in tonnes per person.

Commands (without an end year: up to the latest published):
  country_co2 [country] [start_year] [end_year]
  global_co2 [start_year] [end_year]
  energy_mix [country] [year]
  per_capita [country] [start_year] [end_year]
  cumulative [country]
  countries
"""
import sys
import json
import io
import requests
from typing import Dict, Any, List

import fincept_connector as fc

BASE_URL = "https://raw.githubusercontent.com/owid/co2-data/master"
ENERGY_URL = "https://raw.githubusercontent.com/owid/energy-data/master/owid-energy-data.csv"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)

_CACHE = {}


def _load_owid_csv(url: str = f"{BASE_URL}/owid-co2-data.csv") -> Any:
    if url in _CACHE:
        return _CACHE[url]
    try:
        resp = session.get(url, timeout=60)
        resp.raise_for_status()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("Our World in Data", e)}
    import csv
    records = [{(k or "").strip(): (v or "").strip() for k, v in row.items() if k}
               for row in csv.DictReader(io.StringIO(resp.text.strip()))]
    _CACHE[url] = records
    return records


def _typed(rows: List[Dict]) -> List[Dict]:
    """The CSV is all text: copies of `rows` with the numeric columns (year, population, gdp,
    co2...) as numbers and empty cells as null; names and ISO codes stay text."""
    return fc.numeric_columns([dict(r) for r in rows])


def get_country_co2(country: str = "United States", start_year: int = 2000,
                     end_year: int = None) -> Any:
    end_year = end_year or int(fc.ago(fmt="%Y"))
    records = _load_owid_csv()
    if isinstance(records, dict) and "error" in records:
        return records
    filtered = [r for r in records
                if r.get("country", "").lower() == country.lower()
                and start_year <= int(r.get("year", 0) or 0) <= end_year]
    if not filtered:
        return _nothing(country, records)
    return {"country": country, "start_year": start_year, "end_year": end_year,
            "count": len(filtered), "data": _typed(filtered)}


def _nothing(country: str, records: List[Dict]) -> Dict:
    known = any(r.get("country", "").lower() == country.lower() for r in records)
    return {"error": f"No data for {country} in these years" if known else
            f"No data for {country!r}: see countries for the names Our World in Data uses"}


def get_global_co2(start_year: int = 1990, end_year: int = None) -> Any:
    end_year = end_year or int(fc.ago(fmt="%Y"))
    records = _load_owid_csv()
    if isinstance(records, dict) and "error" in records:
        return records
    filtered = [r for r in records
                if r.get("country", "").lower() == "world"
                and start_year <= int(r.get("year", 0) or 0) <= end_year]
    return {"region": "World", "start_year": start_year, "end_year": end_year,
            "count": len(filtered), "data": _typed(filtered)}


def get_energy_mix(country: str = "United States", year: int = None) -> Any:
    """Primary energy by source: consumption (TWh, substitution method) and share of the total (percent)."""
    records = _load_owid_csv(ENERGY_URL)
    if isinstance(records, dict) and "error" in records:
        return records
    rows = [r for r in records if r.get("country", "").lower() == country.lower() and r.get("primary_energy_consumption")]
    row = next((r for r in rows if int(r["year"]) == year), None) if year else max(rows, key=lambda r: int(r["year"]), default=None)
    if not row:
        return {"error": f"No energy mix for {country} in {year}" if year and rows else f"No energy mix for {country!r}"}
    mix = {k: fc.number(v) for k, v in row.items()
           if k == "primary_energy_consumption" or (k.endswith(("_share_energy", "_consumption")) and v)}
    return {"country": row["country"], "year": int(row["year"]),
            "units": {"*_consumption": "TWh", "*_share_energy": "percent of primary energy"}, "energy_mix": mix}


def get_per_capita(country: str = "United States", start_year: int = 2000,
                    end_year: int = None) -> Any:
    end_year = end_year or int(fc.ago(fmt="%Y"))
    records = _load_owid_csv()
    if isinstance(records, dict) and "error" in records:
        return records
    per_capita_fields = [k for k in (records[0].keys() if records else [])
                         if "per_capita" in k.lower() or "percapita" in k.lower()]
    filtered = []
    for r in records:
        if r.get("country", "").lower() == country.lower():
            yr = int(r.get("year", 0) or 0)
            if start_year <= yr <= end_year:
                row_data = {"year": r.get("year"), "country": r.get("country")}
                for f in per_capita_fields:
                    row_data[f] = r.get(f)
                filtered.append(row_data)
    if not filtered:
        return _nothing(country, records)
    return {"country": country, "start_year": start_year, "end_year": end_year,
            "fields": per_capita_fields, "count": len(filtered), "data": _typed(filtered)}


def get_cumulative_co2(country: str = "United States") -> Any:
    records = _load_owid_csv()
    if isinstance(records, dict) and "error" in records:
        return records
    filtered = [r for r in records if r.get("country", "").lower() == country.lower()]
    cumulative_fields = [k for k in (filtered[0].keys() if filtered else [])
                          if "cumulative" in k.lower()]
    if not filtered:
        return {"error": f"No data found for {country}"}
    latest = sorted(filtered, key=lambda x: int(x.get("year", 0) or 0), reverse=True)
    result = {"country": country, "latest_year": latest[0].get("year") if latest else None,
              "cumulative_fields": cumulative_fields,
              "cumulative_data": {f: fc.number(latest[0].get(f)) for f in cumulative_fields} if latest else {}}
    result["latest_year"] = fc.number(result["latest_year"])
    return result


def get_available_countries() -> Any:
    records = _load_owid_csv()
    if isinstance(records, dict) and "error" in records:
        return records
    countries = sorted(set(r.get("country", "") for r in records if r.get("country")))
    return {"count": len(countries), "countries": countries}


def _arg(args, index, default=None):
    """One argument; the default when it is missing or empty."""
    return args[index] if len(args) > index and args[index] else default


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided"}))
        return
    command = args[0]
    result = {"error": f"Unknown command: {command}"}
    if command == "country_co2":
        country = _arg(args, 1, "United States")
        start_year = int(_arg(args, 2, 2000))
        end_year = int(_arg(args, 3) or 0)
        result = get_country_co2(country, start_year, end_year)
    elif command == "global_co2":
        start_year = int(_arg(args, 1, 1990))
        end_year = int(_arg(args, 2) or 0)
        result = get_global_co2(start_year, end_year)
    elif command == "energy_mix":
        country = _arg(args, 1, "United States")
        year = int(_arg(args, 2) or 0)
        result = get_energy_mix(country, year)
    elif command == "per_capita":
        country = _arg(args, 1, "United States")
        start_year = int(_arg(args, 2, 2000))
        end_year = int(_arg(args, 3) or 0)
        result = get_per_capita(country, start_year, end_year)
    elif command == "cumulative":
        country = _arg(args, 1, "United States")
        result = get_cumulative_co2(country)
    elif command == "countries":
        result = get_available_countries()
    print(json.dumps(result))


if __name__ == "__main__":
    main()

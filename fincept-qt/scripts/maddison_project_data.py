"""
Maddison Project Data Fetcher
Fetches long-run GDP per capita estimates for 169 countries back to year 1 from the
Maddison Project Database, as published by Our World in Data (MPD 2023, to 2022).

Usage:
  top [year] [n=10]
"""
import csv
import io
import sys
import json
import requests
from typing import Dict, Any, List

import fincept_connector as fc

GRAPHER_URL = "https://ourworldindata.org/grapher/gdp-per-capita-maddison-project-database"
UNIT = "International dollars in 2011 prices"
SOURCE = "Maddison Project Database 2023 (Bolt and van Zanden), via Our World in Data"

session = fc.http_session()
session.headers["User-Agent"] = "Fincept-Terminal/1.0"

WORLD_REGIONS = {
    "western_europe": ["GBR", "DEU", "FRA", "ITA", "ESP", "NLD", "BEL", "SWE", "NOR", "DNK", "FIN", "AUT", "CHE", "PRT", "IRL", "GRC"],
    "eastern_europe": ["POL", "CZE", "HUN", "ROU", "BGR", "SVK", "HRV", "SRB", "UKR", "RUS"],
    "north_america": ["USA", "CAN", "MEX"],
    "latin_america": ["BRA", "ARG", "CHL", "COL", "PER", "VEN", "URY", "ECU", "BOL", "PRY"],
    "east_asia": ["CHN", "JPN", "KOR", "TWN", "HKG", "SGP"],
    "south_asia": ["IND", "PAK", "BGD", "LKA", "NPL"],
    "southeast_asia": ["IDN", "THA", "MYS", "PHL", "VNM", "MMR", "KHM"],
    "middle_east": ["TUR", "EGY", "IRN", "IRQ", "SAU", "SYR", "ISR", "LBN"],
    "africa": ["ZAF", "NGA", "ETH", "GHA", "KEN", "TZA", "MOZ", "MDG", "CIV", "CMR"],
    "oceania": ["AUS", "NZL"],
}

COUNTRY_NAMES = {
    "USA": "United States", "GBR": "United Kingdom", "DEU": "Germany",
    "FRA": "France", "JPN": "Japan", "CHN": "China", "IND": "India",
    "BRA": "Brazil", "RUS": "Russia", "CAN": "Canada", "AUS": "Australia",
    "KOR": "South Korea", "ESP": "Spain", "ITA": "Italy", "MEX": "Mexico",
    "IDN": "Indonesia", "NLD": "Netherlands", "SAU": "Saudi Arabia",
    "CHE": "Switzerland", "SWE": "Sweden", "NOR": "Norway", "DNK": "Denmark",
    "FIN": "Finland", "BEL": "Belgium", "AUT": "Austria", "POL": "Poland",
    "TUR": "Turkey", "ZAF": "South Africa", "ARG": "Argentina", "NGA": "Nigeria",
    "EGY": "Egypt", "SGP": "Singapore", "HKG": "Hong Kong", "TWN": "Taiwan",
    "MYS": "Malaysia", "THA": "Thailand", "PHL": "Philippines", "VNM": "Vietnam",
    "BGD": "Bangladesh", "PAK": "Pakistan", "GRC": "Greece", "PRT": "Portugal",
    "IRL": "Ireland", "CZE": "Czech Republic", "HUN": "Hungary", "ROU": "Romania",
    "BGR": "Bulgaria", "HRV": "Croatia", "UKR": "Ukraine", "CHL": "Chile",
    "COL": "Colombia", "PER": "Peru",
}

def _load() -> Any:
    """[{"country", "code", "year", "value"}] of every country and year, or {"error": ...}."""
    try:
        response = session.get(GRAPHER_URL + ".csv", params={"csvType": "full", "useColumnShortNames": "true"}, timeout=60)
        response.raise_for_status()
    except requests.exceptions.RequestException as e:
        message = fc.request_error("Our World in Data", e)
        return {"error": message, "code": fc.classify_error(message)}
    rows = []
    for r in csv.DictReader(io.StringIO(response.text)):
        value = fc.number(r.get("gdp_per_capita") or "")
        if isinstance(value, (int, float)):
            rows.append({"country": r.get("entity", ""), "code": r.get("code", ""), "year": int(r["year"]), "value": value})
    return rows or {"error": f"The Maddison data could not be read. Open it at {GRAPHER_URL}", "code": "upstream_down"}


def _is_country(row: Dict) -> bool:
    """False for the world and its regions (OWID_WRL, MADDISON_WE, ...)."""
    return len(row["code"]) == 3


def _select(rows: List[Dict], country: str, start_year: int = 1, end_year: int = None) -> List[Dict]:
    want = country.strip().lower()
    return sorted((r for r in rows if want in (r["code"].lower(), r["country"].lower())
                   and r["year"] >= start_year and (not end_year or r["year"] <= end_year)), key=lambda r: r["year"])


def _history(country: str, start_year: int, end_year: int = None) -> Dict:
    rows = _load()
    if isinstance(rows, dict):
        return rows
    own = _select(rows, country, start_year, end_year)
    if not own:
        return {"error": f"The Maddison data have nothing for {country!r} in this period: use a three-letter code or "
                         f"the country's name", "code": "no_data"}
    return {"country": own[0]["code"], "country_name": own[0]["country"], "start_year": own[0]["year"],
            "end_year": own[-1]["year"], "unit": UNIT, "source": SOURCE, "data_points": len(own),
            "data": [{"year": r["year"], "gdp_per_capita_2011usd": r["value"]} for r in own]}


def get_gdp_per_capita(country: str, start_year: int = 1820, end_year: int = None) -> Dict:
    return _history(country, start_year, end_year)


def get_global_gdp(start_year: int = 1820, end_year: int = None) -> Dict:
    return _history("World", start_year, end_year)


def get_regional_gdp(region: str, start_year: int = 1820, end_year: int = None) -> Dict:
    region_lower = region.lower().replace(" ", "_")
    country_codes = WORLD_REGIONS.get(region_lower, [])
    if not country_codes:
        return {
            "error": f"Unknown region: {region}",
            "available_regions": list(WORLD_REGIONS.keys()),
        }
    rows = _load()
    if isinstance(rows, dict):
        return rows
    data = [{"year": r["year"], "country": r["country"], "code": r["code"], "gdp_per_capita_2011usd": r["value"]}
            for code in country_codes for r in _select(rows, code, start_year, end_year)]
    if not data:
        return {"error": f"No Maddison data for {region} in this period", "code": "no_data"}
    return {
        "region": region,
        "start_year": min(r["year"] for r in data),
        "end_year": max(r["year"] for r in data),
        "countries_in_region": country_codes,
        "unit": UNIT,
        "source": SOURCE,
        "available_regions": list(WORLD_REGIONS.keys()),
        "data": data,
    }


def get_top_economies(year: int = None, n: int = 10) -> Dict:
    """The countries with the highest GDP per capita in a year (without one: the newest)."""
    rows = _load()
    if isinstance(rows, dict):
        return rows
    year = year or max(r["year"] for r in rows)
    ranked = sorted((r for r in rows if r["year"] == year and _is_country(r)), key=lambda r: r["value"], reverse=True)
    if not ranked:
        return {"error": f"No Maddison data for {year}", "code": "no_data"}
    return {
        "year": year,
        "top_n": n,
        "countries_with_data": len(ranked),
        "unit": UNIT,
        "source": SOURCE,
        "economies": [{"rank": i + 1, "country": r["code"], "name": r["country"], "gdppc_2011usd": r["value"]}
                      for i, r in enumerate(ranked[:n])],
        "note": "Ranked by GDP per capita among the countries with an estimate for that year.",
    }


def get_growth_rates(country: str, period: str = None) -> Dict:
    """Average yearly growth between two years ("1950-2018"; without a period from 1950 to the newest year)."""
    try:
        start, end = (int(p) for p in period.split("-")) if period else (1950, None)
    except ValueError:
        return {"error": f"{period!r} is not a period: write it as 1950-2018", "code": "bad_args"}
    rows = _load()
    if isinstance(rows, dict):
        return rows
    by_year = {r["year"]: r for r in _select(rows, country)}
    if not by_year:
        return {"error": f"The Maddison data have no country {country!r}", "code": "bad_args"}
    end = end or max(by_year)
    if start not in by_year or end not in by_year or end <= start:
        return {"error": f"No Maddison estimate for {country} in both {start} and {end}", "code": "no_data"}
    a, b = by_year[start], by_year[end]
    return {
        "country": a["code"],
        "country_name": a["country"],
        "period": f"{start}-{end}",
        "annual_growth_rate_pct": round(((b["value"] / a["value"]) ** (1 / (end - start)) - 1) * 100, 2),
        "gdp_per_capita_start": a["value"],
        "gdp_per_capita_end": b["value"],
        "unit": "Average annual GDP per capita growth (%)",
        "source": SOURCE,
    }


def get_countries() -> Dict:
    rows = _load()
    if isinstance(rows, dict):
        return rows
    seen: Dict[str, Dict] = {}
    for r in rows:
        if _is_country(r):
            c = seen.setdefault(r["code"], {"code": r["code"], "country": r["country"], "first_year": r["year"],
                                            "last_year": r["year"]})
            c["first_year"], c["last_year"] = min(c["first_year"], r["year"]), max(c["last_year"], r["year"])
    return {"total_countries": len(seen), "countries": [seen[c] for c in sorted(seen)], "regions": WORLD_REGIONS,
            "source": SOURCE}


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
    if command == "gdp_per_capita":
        country = args[1] if len(args) > 1 else "USA"
        start_year = int(args[2]) if len(args) > 2 and args[2] else 1820
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_gdp_per_capita(country, start_year, end_year)
    elif command == "global":
        start_year = int(args[1]) if len(args) > 1 and args[1] else 1820
        end_year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_global_gdp(start_year, end_year)
    elif command == "regional":
        region = args[1] if len(args) > 1 else "western_europe"
        start_year = int(args[2]) if len(args) > 2 and args[2] else 1820
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_regional_gdp(region, start_year, end_year)
    elif command == "top":
        year = _arg(args, 1)
        n = int(_arg(args, 2, 10))
        result = get_top_economies(int(year) if year else None, n)
    elif command == "growth":
        country = args[1] if len(args) > 1 else "USA"
        period = args[2] if len(args) > 2 and args[2] else None
        result = get_growth_rates(country, period)
    elif command == "countries":
        result = get_countries()
    print(json.dumps(result))


if __name__ == "__main__":
    main()
